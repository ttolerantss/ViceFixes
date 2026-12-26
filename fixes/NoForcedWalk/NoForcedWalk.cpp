// No Forced Walk: run and sprint where the game makes the player walk (hotels, shops, apartments, clubs, restricted
// areas), for whichever character is being played. Outside missions every move-speed cap the game's scripts put on the
// player is lifted; inside a mission scripted walking scenes are left alone unless InMissions=1.
//
// How the game slows the player, two ways:
//   a) two ped config flags on the player: PCF_CanSprintInInterior (535, false = no sprinting indoors) and
//      PCF_EnableShopSpeedRestrictions (507, true = walk in shops). The fix keeps them at true / false for the player
//      (SprintIndoors=1, RunInShops=1), in and out of missions, and puts back what the ped had when it stops.
//   b) scripts call PED::SET_PED_MAX_MOVE_BLEND_RATIO(ped, cap) (walk 1, run 2, sprint 3).
// In this build the cap stays until _CLEAR_PED_MAX_MOVE_BLEND_RATIO (a flag byte and a float in a ped component).
// For b) the fix:
//   1. each frame, while it is active and the player is on foot, sets the player's cap back to 3 (sprint);
//   2. hooks the native's handler so a script asking for a lower cap on the player is ignored while it is active,
//      whatever order the scripts run in (BlockScriptCaps=1);
//   3. clears a script move-rate slowdown (_CLEAR_PED_MOVE_RATE_OVERRIDE) and switches the sprint button back on each
//      frame, while the player is in control (ClearMoveRate=1, EnableSprintButton=1).
// "In a mission" is the byte MISC::SET_MISSION_FLAG writes; 1.0.2.1 has no getter native, so it is read from the address
// in the setter's own code, after the setter's bytes are checked.
//
// Nothing in the game files or the save is changed. Stopping clears the cap it held and removes the hook; scripts then
// cap the player again the next time they ask.
#include <windows.h>

#include <atomic>
#include <cstring>

#include "vf.h"

#define NFW_ID "NoForcedWalk"
#define LOG(...) vf::log(NFW_ID, __VA_ARGS__)
#define DBG(...) vf::debug(NFW_ID, __VA_ARGS__)

namespace nfw {
namespace {

using vf::Entity;
using vf::Native;

// ---- natives (GTA VI Xbox 1.0.2.1 hashes) -------------------------------------------------------------------------
constexpr uint64_t kPlayerId = 0xBE0F39BFDF49C015ull;                // PLAYER::PLAYER_ID () -> int
constexpr uint64_t kIsPlayerControlOn = 0xBF3072E0CFFAE89Eull;       // PLAYER::IS_PLAYER_CONTROL_ON (int) -> bool
constexpr uint64_t kSetPedMaxMoveBlendRatio = 0xBD882D146BFE0D2Dull; // PED::SET_PED_MAX_MOVE_BLEND_RATIO (ped, float)
constexpr uint64_t kClearPedMaxMoveBlendRatio = 0x213B0A1D34B279B2ull;  // PED::_CLEAR_PED_MAX_MOVE_BLEND_RATIO (ped)
constexpr uint64_t kClearPedMoveRateOverride = 0xA61F8F084BE6748Aull;   // PED::_CLEAR_PED_MOVE_RATE_OVERRIDE (ped)
constexpr uint64_t kEnableControlAction = 0xA29B3EAACAEDDFDAull;     // PAD::ENABLE_CONTROL_ACTION (int, hash, bool)
constexpr uint32_t kInputSprint = 0x8FFC75D6u;                       // joaat("INPUT_SPRINT")
constexpr float kSprintRatio = 3.0f;                                 // walk 1, run 2, sprint 3
constexpr uint64_t kGetPedConfigFlag = 0x376D4AEC811ACEE7ull;        // PED::GET_PED_CONFIG_FLAG (ped, int) -> bool
constexpr uint64_t kSetPedConfigFlag = 0x40BE3B9CE6EC01B3ull;        // PED::SET_PED_CONFIG_FLAG (ped, int, bool)
// ePedScriptConfigFlags ids, read from the game's own enum table (joaat(name) -> value) in 1.0.2.1.
constexpr int kPcfCanSprintInInterior = 535;          // joaat("PCF_CanSprintInInterior") = 0x3651C2F2
constexpr int kPcfEnableShopSpeedRestrictions = 507;  // joaat("PCF_EnableShopSpeedRestrictions") = 0x711A97FB
// For the "held sprint but didn't sprint" report.
constexpr uint64_t kIsControlPressed = 0x6A8DA5B50C5DE432ull;      // PAD::IS_CONTROL_PRESSED (int, hash) -> bool
constexpr uint64_t kIsPedSprinting = 0xD3F03E97A81BA832ull;        // PED::IS_PED_SPRINTING (ped) -> bool
constexpr uint64_t kIsPedRunning = 0xE890D75D3AD79003ull;          // PED::IS_PED_RUNNING (ped) -> bool
constexpr uint64_t kGetPedDesiredMbr = 0x357AEC127AE82B59ull;      // PED::GET_PED_DESIRED_MOVE_BLEND_RATIO (ped) -> float
constexpr uint64_t kGetEntitySpeed = 0x5ACC207E04945AEFull;        // ENTITY::GET_ENTITY_SPEED (entity) -> float
constexpr uint64_t kGetInteriorFromEntity = 0xA89B909E4BE89767ull; // INTERIOR::GET_INTERIOR_FROM_ENTITY (entity) -> int
constexpr uint64_t kGetPedStamina = 0x76C5574A88A5E358ull;         // PED::_GET_PED_STAMINA (ped) -> float

// ---- game code (RVAs for 1.0.2.1) -----------------------------------------------------------------------------------
// The SET_PED_MAX_MOVE_BLEND_RATIO handler. ctx+0 points at the script's arguments: two cells of ped handle, then the
// float in the low 4 bytes of the third cell. ctx+0x10 is negative on the handler's error path.
constexpr uint64_t kMaxMbrHandlerRva = 0x04BD9930;
const uint8_t kMaxMbrHandlerBytes[20] = {
    0x56,                                // push rsi
    0x48, 0x83, 0xEC, 0x40,              // sub rsp, 40h
    0xC5, 0xF8, 0x29, 0x74, 0x24, 0x30,  // vmovaps [rsp+30h], xmm6
    0x83, 0x79, 0x10, 0x00,              // cmp dword [rcx+10h], 0
    0x48, 0x89, 0xCE,                    // mov rsi, rcx
    0x78, 0x5B,                          // js error path
};
// The setter SET_MISSION_FLAG's handler calls: cmp [flag], cl / je +6 / mov [flag], cl / ret.
constexpr uint64_t kMissionFlagSetterRva = 0x03E95DE0;
const uint8_t kMissionFlagSetterHead[2] = {0x38, 0x0D};      // cmp byte ptr [rip+disp32], cl
const uint8_t kMissionFlagSetterMid[4] = {0x74, 0x06, 0x88, 0x0D};  // je +6 / mov byte ptr [rip+disp32], cl
constexpr uint64_t kMissionFlagExpectedRva = 0x09E40E38;  // where both displacements point in 1.0.2.1

// ---- settings -------------------------------------------------------------------------------------------------------
struct Config {
    bool inMissions = false;
    bool blockScriptCaps = true;
    bool clearMoveRate = true;
    bool enableSprintButton = true;
    bool sprintIndoors = true;
    bool runInShops = true;
};
Config g_cfg;

void loadConfig() {
    g_cfg.inMissions = vf::iniBool(NFW_ID, "InMissions", false);
    g_cfg.blockScriptCaps = vf::iniBool(NFW_ID, "BlockScriptCaps", true);
    g_cfg.clearMoveRate = vf::iniBool(NFW_ID, "ClearMoveRate", true);
    g_cfg.enableSprintButton = vf::iniBool(NFW_ID, "EnableSprintButton", true);
    g_cfg.sprintIndoors = vf::iniBool(NFW_ID, "SprintIndoors", true);
    g_cfg.runInShops = vf::iniBool(NFW_ID, "RunInShops", true);
}

// ---- state ----------------------------------------------------------------------------------------------------------
Entity g_ped;            // the player ped we last saw
bool g_held = false;     // we set g_ped's cap to sprint and haven't let go
int g_lastMission = -1;  // -1 unknown, 0 free roam, 1 mission
bool g_lastActive = false;
// The two config flags as the ped had them before the fix changed them (restored on stop or a ped change).
struct SavedFlags {
    bool have = false;
    bool canSprint = false;
    bool shopSpeed = true;
} g_saved;
uint8_t* g_missionFlag = nullptr;  // null when the setter didn't match: then the fix treats the game as free roam

// What the hook reads (written on the script thread in tick, read on the script thread in the hook).
std::atomic<bool> g_block{false};
std::atomic<uint64_t> g_blockA{0}, g_blockB{0};
std::atomic<uint32_t> g_blocked{0};  // script caps on the player ignored since the last report
std::atomic<uint32_t> g_seen{0};     // script calls of the native (any ped, any value) since the last report
bool g_selfCall = false;             // our own SET_PED_MAX_MOVE_BLEND_RATIO is running (same thread as the hook)

using HandlerFn = uint64_t (*)(void* ctx);
HandlerFn g_origMaxMbr = nullptr;
vise_handle_t g_hook{};

// ---- helpers --------------------------------------------------------------------------------------------------------
float bitsToFloat(uint32_t b) {
    float f;
    memcpy(&f, &b, 4);
    return f;
}

// Copies the handler's three argument cells. False on its error path or if the memory can't be read.
bool readHandlerArgs(void* ctx, uint64_t out[3]) {
    __try {
        if (*reinterpret_cast<const int32_t*>(static_cast<const uint8_t*>(ctx) + 0x10) < 0) return false;
        const uint64_t* args = *static_cast<const uint64_t* const*>(ctx);
        if (!args) return false;
        out[0] = args[0];
        out[1] = args[1];
        out[2] = args[2];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint64_t hookMaxMbr(void* ctx) {
    if (g_selfCall) return g_origMaxMbr(ctx);
    g_seen.fetch_add(1, std::memory_order_relaxed);
    if (g_block.load(std::memory_order_acquire) && ctx) {
        uint64_t a[3];
        if (readHandlerArgs(ctx, a) && (a[0] || a[1]) && a[0] == g_blockA.load(std::memory_order_relaxed) &&
            a[1] == g_blockB.load(std::memory_order_relaxed)) {
            const float cap = bitsToFloat(uint32_t(a[2]));
            if (cap < kSprintRatio) {  // a cap below sprint: drop it
                g_blocked.fetch_add(1, std::memory_order_relaxed);
                return 0;  // void native: the VM ignores the value
            }
        }
    }
    return g_origMaxMbr(ctx);
}

uint8_t* findMissionFlag() {
    const uint64_t base = vf::gameBase();
    if (!base) return nullptr;
    uint8_t code[15];
    if (!vf::readMem(vf::rva(kMissionFlagSetterRva), code, sizeof(code))) return nullptr;
    if (memcmp(code, kMissionFlagSetterHead, 2) != 0 || memcmp(code + 6, kMissionFlagSetterMid, 4) != 0 || code[14] != 0xC3) {
        LOG("SET_MISSION_FLAG's setter isn't the expected code; missions can't be told apart (InMissions has no effect)");
        return nullptr;
    }
    int32_t d1, d2;
    memcpy(&d1, code + 2, 4);
    memcpy(&d2, code + 10, 4);
    const uint64_t t1 = kMissionFlagSetterRva + 6 + int64_t(d1);
    const uint64_t t2 = kMissionFlagSetterRva + 14 + int64_t(d2);
    if (t1 != t2 || t1 != kMissionFlagExpectedRva) {
        LOG("SET_MISSION_FLAG's setter points at +%08llX/+%08llX, not +%08llX; missions can't be told apart",
            (unsigned long long)t1, (unsigned long long)t2, (unsigned long long)kMissionFlagExpectedRva);
        return nullptr;
    }
    return static_cast<uint8_t*>(vf::rva(t1));
}

int missionState() {
    if (!g_missionFlag) return 0;
    uint8_t v = 0;
    if (!vf::readMem(g_missionFlag, &v, 1)) return 0;
    return v ? 1 : 0;
}

bool menuOpen() {
    const vise_host_api_v1* h = vf::host();
    if (!h || h->size < offsetof(vise_host_api_v1, is_menu_open) + sizeof(h->is_menu_open) || !h->is_menu_open) return false;
    int32_t open = 0;
    return h->is_menu_open(h->ctx, &open) == VISE_OK && open;
}

bool playerInControl() {
    Native id;
    if (!id.call(kPlayerId)) return false;
    Native on;
    on.arg(id.retInt());
    return on.call(kIsPlayerControlOn) && on.retBool();
}

void setSprintCap(const Entity& ped) {
    Native n;
    n.arg(ped).arg(kSprintRatio);
    g_selfCall = true;
    n.call(kSetPedMaxMoveBlendRatio);
    g_selfCall = false;
}

void clearCap(const Entity& ped) {
    Native n;
    n.arg(ped);
    n.call(kClearPedMaxMoveBlendRatio);
}

void clearMoveRate(const Entity& ped) {
    Native n;
    n.arg(ped);
    n.call(kClearPedMoveRateOverride);
}

void enableSprintButton() {
    Native n;
    n.arg(0).arg(kInputSprint).arg(false);
    n.call(kEnableControlAction);
}

bool getFlag(const Entity& ped, int id, bool def) {
    Native n;
    n.arg(ped).arg(id);
    return n.call(kGetPedConfigFlag) ? n.retBool() : def;
}

void setFlag(const Entity& ped, int id, bool on) {
    Native n;
    n.arg(ped).arg(id).arg(on);
    n.call(kSetPedConfigFlag);
}

// Keeps the player's sprint-indoors and shop-walk flags off the game's restriction; remembers the first values seen.
void applyFlags(const Entity& ped) {
    if (!g_cfg.sprintIndoors && !g_cfg.runInShops) return;
    const bool canSprint = getFlag(ped, kPcfCanSprintInInterior, true);
    const bool shopSpeed = getFlag(ped, kPcfEnableShopSpeedRestrictions, false);
    if (!g_saved.have) {
        g_saved = SavedFlags{true, canSprint, shopSpeed};
        DBG("player flags before: CanSprintInInterior=%d EnableShopSpeedRestrictions=%d", canSprint, shopSpeed);
    }
    if (g_cfg.sprintIndoors && !canSprint) {
        setFlag(ped, kPcfCanSprintInInterior, true);
        DBG("set PCF_CanSprintInInterior on the player");
    }
    if (g_cfg.runInShops && shopSpeed) {
        setFlag(ped, kPcfEnableShopSpeedRestrictions, false);
        DBG("cleared PCF_EnableShopSpeedRestrictions on the player");
    }
}

void restoreFlags(const Entity& ped) {
    if (g_saved.have && ped.valid() && vf::exists(ped)) {
        if (g_cfg.sprintIndoors) setFlag(ped, kPcfCanSprintInInterior, g_saved.canSprint);
        if (g_cfg.runInShops) setFlag(ped, kPcfEnableShopSpeedRestrictions, g_saved.shopSpeed);
    }
    g_saved = SavedFlags{};
}

void setBlockTarget(const Entity& ped, bool on) {
    g_blockA.store(ped.a, std::memory_order_relaxed);
    g_blockB.store(ped.b, std::memory_order_relaxed);
    g_block.store(on && ped.valid(), std::memory_order_release);
}

// Sprint held, moving, but not sprinting for a while: log what the game says, so the real limit can be found.
float g_noSprint = 0;
ULONGLONG g_nextReport = 0;
int g_reports = 0;

float pedFloat(uint64_t id, const Entity& ped) {
    Native n;
    n.arg(ped);
    return n.call(id) ? n.retFloat() : -1.0f;
}
bool pedBool(uint64_t id, const Entity& ped) {
    Native n;
    n.arg(ped);
    return n.call(id) && n.retBool();
}

void watchSprint(const Entity& ped, double dt) {
    if (g_reports >= 40) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    const bool front = pid == GetCurrentProcessId();
    Native c;
    c.arg(0).arg(kInputSprint);
    const bool ctl = c.call(kIsControlPressed) && c.retBool();
    const bool held = ctl || (front && (GetAsyncKeyState(VK_SHIFT) & 0x8000));
    const float speed = pedFloat(kGetEntitySpeed, ped);
    if (!held || speed < 0.5f || pedBool(kIsPedSprinting, ped)) {
        g_noSprint = 0;
        return;
    }
    g_noSprint += float(dt);
    const ULONGLONG now = GetTickCount64();
    if (g_noSprint < 1.5f || now < g_nextReport) return;
    g_nextReport = now + 10000;
    ++g_reports;
    Native in;
    in.arg(ped);
    const int interior = in.call(kGetInteriorFromEntity) ? in.retInt() : -1;
    LOG("sprint held %.1f s but not sprinting: speed %.2f m/s, running %d, desired move ratio %.2f, sprint control %d, "
        "interior %d, CanSprintInInterior %d, EnableShopSpeedRestrictions %d, stamina %.1f, mission %d, scripts capping "
        "the player since last report %u",
        g_noSprint, speed, pedBool(kIsPedRunning, ped) ? 1 : 0, pedFloat(kGetPedDesiredMbr, ped), ctl ? 1 : 0, interior,
        getFlag(ped, kPcfCanSprintInInterior, false) ? 1 : 0, getFlag(ped, kPcfEnableShopSpeedRestrictions, false) ? 1 : 0,
        pedFloat(kGetPedStamina, ped), missionState(), g_blocked.load());
}

// ---- the fix --------------------------------------------------------------------------------------------------------
bool start() {
    loadConfig();
    g_ped = {};
    g_held = false;
    g_lastMission = -1;
    g_lastActive = false;
    g_saved = SavedFlags{};
    g_noSprint = 0;
    g_reports = 0;
    g_blocked.store(0);
    g_seen.store(0);
    setBlockTarget({}, false);

    if (!vf::gameBase()) {
        LOG("this isn't game build 1.0.2.1; the fix stays off");
        return false;
    }
    g_missionFlag = findMissionFlag();
    if (g_missionFlag) DBG("mission flag at +%08llX", (unsigned long long)kMissionFlagExpectedRva);

    if (g_cfg.blockScriptCaps) {
        if (!vf::bytesAre(kMaxMbrHandlerRva, kMaxMbrHandlerBytes, sizeof(kMaxMbrHandlerBytes))) {
            LOG("SET_PED_MAX_MOVE_BLEND_RATIO's handler isn't the expected code; script caps are only overridden each frame");
        } else {
            g_hook = vf::hook(NFW_ID, kMaxMbrHandlerRva, reinterpret_cast<void*>(&hookMaxMbr),
                              reinterpret_cast<void**>(&g_origMaxMbr), kMaxMbrHandlerBytes, 16);
            if (!g_hook.id) LOG("no hook on SET_PED_MAX_MOVE_BLEND_RATIO; script caps are only overridden each frame");
        }
    }
    LOG("ready: sprint indoors %s, run in shops %s", g_cfg.sprintIndoors ? "on" : "off", g_cfg.runInShops ? "on" : "off");
    LOG("ready: in missions %s, script caps %s, move rate %s, sprint button %s", g_cfg.inMissions ? "lifted" : "left alone",
        g_hook.id ? "ignored (hook)" : "overridden each frame", g_cfg.clearMoveRate ? "cleared" : "left alone",
        g_cfg.enableSprintButton ? "re-enabled" : "left alone");
    return true;
}

void tick(double dt) {
    const Entity ped = vf::playerPed();
    if (!ped.valid()) {
        setBlockTarget({}, false);
        return;
    }

    // A character switch (or a respawn) gives a new player ped: let go of the old one.
    if (ped != g_ped) {
        if (g_held && g_ped.valid() && vf::exists(g_ped)) clearCap(g_ped);
        restoreFlags(g_ped);
        if (g_ped.valid()) LOG("player ped changed (character switch or respawn); following the new one");
        g_ped = ped;
        g_held = false;
    }

    applyFlags(ped);

    const int mission = missionState();
    const bool active = !mission || g_cfg.inMissions;
    if (mission != g_lastMission) {
        if (mission)
            DBG("mission flag on: walking scenes are %s", g_cfg.inMissions ? "lifted too (InMissions=1)" : "left alone");
        else
            DBG("mission flag off: free roam, speed caps lifted");
        g_lastMission = mission;
    }
    if (active != g_lastActive) {
        LOG("%s", active ? "active" : "paused for the mission");
        g_lastActive = active;
    }
    setBlockTarget(ped, active && g_hook.id);

    if (!active) {
        // Entering a mission: the cap we left is sprint, which is no cap; the mission sets its own when it wants one.
        g_held = false;
        return;
    }

    const bool onFoot = !vf::vehicleOf(ped).valid();
    if (!onFoot) return;
    if (vf::playerProne()) {  // Prone caps the speed while lying down and getting up: leave it to Prone
        setBlockTarget(ped, false);
        g_noSprint = 0;
        return;
    }

    setSprintCap(ped);
    g_held = true;
    if (g_cfg.clearMoveRate) clearMoveRate(ped);
    if (g_cfg.enableSprintButton && playerInControl() && !menuOpen()) enableSprintButton();

    watchSprint(ped, (dt > 0 && dt < 1.0) ? dt : 0.0);

    if (vf::debugOn()) {
        static ULONGLONG next = 0;
        const ULONGLONG now = GetTickCount64();
        if (now >= next) {
            next = now + 5000;
            const uint32_t n = g_blocked.exchange(0);
            const uint32_t seen = g_seen.exchange(0);
            if (n || seen) DBG("last 5 s: %u SET_PED_MAX_MOVE_BLEND_RATIO call(s), %u of them slowing the player (ignored)", seen, n);
        }
    }
}

void stop() {
    setBlockTarget({}, false);
    vf::unhook(g_hook);
    g_origMaxMbr = nullptr;
    if (g_held && g_ped.valid() && vf::exists(g_ped)) clearCap(g_ped);
    restoreFlags(g_ped);
    g_held = false;
    g_ped = {};
    g_lastMission = -1;
    g_lastActive = false;
}

}  // namespace
}  // namespace nfw

VF_FIX(NoForcedWalk) = {
    NFW_ID,
    "No Forced Walk",
    "Run and sprint in hotels, shops, apartments, clubs and restricted areas, like outside.",
    "0.1.1",
    true,
    "; Let the player sprint inside interiors (the game's PCF_CanSprintInInterior flag). Applies in missions too.\r\n"
    "SprintIndoors=1\r\n"
    "; Let the player run in shops (turns off the game's PCF_EnableShopSpeedRestrictions flag). Applies in missions too.\r\n"
    "RunInShops=1\r\n"
    "; Also lift script walking caps during missions. 0 leaves scripted walking scenes in missions as the game made them.\r\n"
    "InMissions=0\r\n"
    "; Ignore script requests to slow the player while the fix is active (a hook on the native). 0 = only set the cap\r\n"
    "; back every frame.\r\n"
    "BlockScriptCaps=1\r\n"
    "; Clear script slowdowns of the player's movement rate.\r\n"
    "ClearMoveRate=1\r\n"
    "; Switch the sprint button back on where the game turns it off (only while you control the player).\r\n"
    "EnableSprintButton=1\r\n",
    nfw::start,
    nfw::tick,
    nfw::stop,
};
