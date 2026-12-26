// No Forced Walk: run and sprint where the game makes the player walk (shops, hotels, apartments, clubs, a hotel's pool
// deck and other walk-only areas), with the player's usual controls and outdoor speed.
//
// Where the game slows the player (1.0.2.1):
//   a) The movement profile. Every ped has an "area profile" hash (Shop, Apartment, Interior, Indoors, RestrictedArea,
//      Robbery, a walk-only zone, or Default). The game picks the ped's locomotion record from it, and from that record
//      it builds the speed of each gait (walk, run, sprint...) into the ped's motion component. Indoor records have a
//      slow sprint, so holding sprint indoors barely changes anything. PCF 535 ("CanSprintInInterior") makes the
//      profile selector and the interior sprint test use the Default profile for input, but the speed table that was
//      already built stays the slow one.
//   b) Script move-speed caps: SET_PED_MAX_MOVE_BLEND_RATIO (walk 1, run 2, sprint 3), a move-rate override, and
//      disabled sprint control. These are rare in free roam.
//
// What the fix does, while the player is on foot inside an interior or in one of those areas (never during a robbery):
//   1. sets PCF 535 on the player (and clears it again on leaving, if it was the fix that set it);
//   2. writes the speed table the game builds for the Default profile (with the character's fitness) over the slow
//      one in the motion component, and puts the game's own table back on leaving. It only replaces a table that is
//      exactly what the game built for the current area, and leaves it alone once the game rebuilds it;
//   3. optionally clears PCF 507 (shop speed rules).
// Outside missions (or always with InMissions=1) it also lifts script caps as before. Prone owns the speed while the
// player is lying down: everything goes back to the game then.
#include <windows.h>

#include <atomic>
#include <cmath>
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
constexpr uint64_t kIsPedDeadOrDying = 0x7736AFC7CCE82124ull;        // PED::IS_PED_DEAD_OR_DYING (ped, bool) -> bool
constexpr uint64_t kIsPedUsingAnyScenario = 0x7F07AEBCA854B5CFull;   // PED::IS_PED_USING_ANY_SCENARIO (ped, bool) -> bool
constexpr uint64_t kIsPlayerSwitchInProgress = 0xAD6886E212DF34E0ull;  // STREAMING::IS_PLAYER_SWITCH_IN_PROGRESS () -> bool
constexpr uint64_t kIsScreenFadedOut = 0x20D007B80AB8D37Full;        // CAM::IS_SCREEN_FADED_OUT () -> bool
constexpr uint64_t kGetInteriorFromEntity = 0xA89B909E4BE89767ull;   // INTERIOR::GET_INTERIOR_FROM_ENTITY (entity) -> int
// ePedScriptConfigFlags ids, read from the game's own enum table (joaat(name) -> value) in 1.0.2.1.
constexpr int kPcfCanSprintInInterior = 535;          // joaat("PCF_CanSprintInInterior") = 0x3651C2F2; byte 0x52 bit 7
constexpr int kPcfEnableShopSpeedRestrictions = 507;  // joaat("PCF_EnableShopSpeedRestrictions") = 0x711A97FB
// For the "held sprint but didn't sprint" report.
constexpr uint64_t kIsControlPressed = 0x6A8DA5B50C5DE432ull;      // PAD::IS_CONTROL_PRESSED (int, hash) -> bool
constexpr uint64_t kIsPedSprinting = 0xD3F03E97A81BA832ull;        // PED::IS_PED_SPRINTING (ped) -> bool
constexpr uint64_t kIsPedRunning = 0xE890D75D3AD79003ull;          // PED::IS_PED_RUNNING (ped) -> bool
constexpr uint64_t kGetPedDesiredMbr = 0x357AEC127AE82B59ull;      // PED::GET_PED_DESIRED_MOVE_BLEND_RATIO (ped) -> float
constexpr uint64_t kGetEntitySpeed = 0x5ACC207E04945AEFull;        // ENTITY::GET_ENTITY_SPEED (entity) -> float
constexpr uint64_t kGetPedStamina = 0x76C5574A88A5E358ull;         // PED::_GET_PED_STAMINA (ped) -> float

// Area profile hashes (joaat of the name, checked for all but the walk-only zone).
constexpr uint32_t kAreaDefault = 0xE4DF46D5u;     // "Default": what the reader gives when the ped has none
constexpr uint32_t kAreaRobbery = 0xC44A908Au;     // "Robbery": a shop robbery's own movement, left alone
constexpr uint32_t kAreaWalkOnly = 0x823AAD82u;    // unnamed; seen at hotel pool decks (walk-only, outdoors)
struct AreaName {
    uint32_t hash;
    const char* name;
};
const AreaName kWalkAreas[] = {
    {kAreaWalkOnly, "walk-only zone"}, {0x7748019Au, "RestrictedArea"}, {0xDBE4BF79u, "Shop"},
    {0xE2906FC5u, "Apartment"},        {0x216993EAu, "Interior"},       {0xE9091537u, "Indoors"},
};

const char* areaName(uint32_t h) {
    for (const auto& a : kWalkAreas)
        if (a.hash == h) return a.name;
    if (h == kAreaDefault) return "Default";
    if (h == kAreaRobbery) return "Robbery";
    if (h == 0) return "none";
    return "other";
}
bool isWalkArea(uint32_t h) {
    for (const auto& a : kWalkAreas)
        if (a.hash == h) return true;
    return false;
}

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

// Script handle (two cells, 16-byte aligned) -> ped object.
constexpr uint64_t kPedFromHandleRva = 0x0526E340;
const uint8_t kPedFromHandleBytes[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8, 0x86, 0x8F, 0x1C, 0xFB, 0x48, 0x85, 0xC0,
                                       0x74, 0x1E, 0x48, 0x89, 0xC6, 0x48, 0x8B, 0x00, 0xBA, 0x59, 0x16, 0x82, 0x94};
// ped+0x9C id -> motion component (slot 0x2C) and -> config flag component (slot 0x40). Same code, other slot.
constexpr uint64_t kMotionFromIdRva = 0x04D9F7C0;
const uint8_t kMotionFromIdBytes[] = {0x89, 0xC8, 0x25, 0x00, 0x00, 0x3E, 0x00, 0x3D, 0x00, 0x00, 0x06, 0x00, 0x75, 0x3A,
                                      0x81, 0xE1, 0xFF, 0xFF, 0x01, 0x00, 0x0F, 0xAF, 0x0D, 0xF1, 0xF6, 0xE1, 0x05, 0x48,
                                      0x8B, 0x05, 0xF6, 0xF6, 0xE1, 0x05, 0x83, 0xC1, 0x2C};
constexpr uint64_t kFlagsFromIdRva = 0x04EF6280;
const uint8_t kFlagsFromIdBytes[] = {0x89, 0xC8, 0x25, 0x00, 0x00, 0x3E, 0x00, 0x3D, 0x00, 0x00, 0x06, 0x00, 0x75, 0x3A,
                                     0x81, 0xE1, 0xFF, 0xFF, 0x01, 0x00, 0x0F, 0xAF, 0x0D, 0x31, 0x8C, 0xCC, 0x05, 0x48,
                                     0x8B, 0x05, 0x36, 0x8C, 0xCC, 0x05, 0x83, 0xC1, 0x40};
// (out u32*, id): the ped's area profile hash (key 0xEACEA4DE), or Default.
constexpr uint64_t kAreaProfileRva = 0x00575A20;
const uint8_t kAreaProfileBytes[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0x89, 0xD1, 0xE8, 0x11, 0x90, 0x8F,
                                     0x04, 0x48, 0x85, 0xC0, 0x74, 0x22, 0x48, 0x89, 0xC1, 0xE8, 0xB4, 0x8F, 0x8F, 0x04,
                                     0xBA, 0xDE, 0xA4, 0xCE, 0xEA, 0x48, 0x89, 0xC1, 0x49, 0x89, 0xF0, 0xC7, 0x06, 0x00,
                                     0x00, 0x00, 0x00, 0xE8, 0xDE, 0xA6, 0xBC, 0xFF, 0x84, 0xC0, 0x75, 0x06, 0xC7, 0x06,
                                     0xD5, 0x46, 0xDF, 0xE4, 0x48, 0x83, 0xC4, 0x20, 0x5E, 0xC3};
// (record set, id) -> the locomotion record for the ped's area profile; falls back to the Default index. Its tail
// encodes where the Default index byte (+0x08010BC9) and the record registry (+0x08010BB0) live, and that the set's
// index table is at +0x158.
constexpr uint64_t kResolveRecordRva = 0x00575910;
const uint8_t kResolveRecordBytes[] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x8D, 0x7C, 0x24, 0x24, 0x48,
                                       0x89, 0xCE, 0x48, 0x89, 0xF9, 0xE8, 0xFA, 0x00, 0x00, 0x00, 0x8B, 0x17};
constexpr uint64_t kResolveDefaultRva = 0x005759C9;
const uint8_t kResolveDefaultBytes[] = {0x0F, 0xB6, 0x05, 0xF9, 0xB1, 0xA9, 0x07,         // movzx eax, [+08010BC9]
                                        0x48, 0x8B, 0x8E, 0x58, 0x01, 0x00, 0x00,         // mov rcx, [rsi+158h]
                                        0x0F, 0xB7, 0x04, 0x41, 0x66, 0x83, 0xF8, 0xFF,   // movzx eax, [rcx+rax*2]; cmp
                                        0x74, 0x15, 0x48, 0x8B, 0x0D, 0xC8, 0xB1, 0xA9, 0x07};  // je; mov rcx, [+08010BB0]
constexpr uint64_t kDefaultIndexRva = 0x08010BC9, kRecordRegistryRva = 0x08010BB0;
// The game's speed table builder: which motion fields pick the record, the fitness gate, the human-rig test, and the
// per-gait math (low = +0x54, high = lerp(+0x84, +0x94, fitness), gait records 0xD0 apart).
constexpr uint64_t kBuildFitnessRva = 0x000303E5;
const uint8_t kBuildFitnessBytes[] = {0xC5, 0x7A, 0x10, 0x05, 0xEB, 0x6A, 0xF9, 0x05,   // vmovss xmm8, 1.0
                                      0xF6, 0x40, 0x4F, 0x02, 0x75, 0x12,               // test [rax+4Fh], 2
                                      0xF6, 0x80, 0xDB, 0x00, 0x00, 0x00, 0x02, 0x75, 0x09,  // test [rax+0DBh], 2
                                      0xC4, 0x41, 0x7A, 0x10, 0x86, 0xA0, 0x6E, 0x00};  // vmovss xmm8, [r14+6EA0h]
constexpr uint64_t kBuildRigRva = 0x00030405;
const uint8_t kBuildRigBytes[] = {0x48, 0x8B, 0x43, 0x20, 0x8B, 0x88, 0x64, 0x02, 0x00, 0x00};  // [ped+20h]+264h
constexpr uint64_t kBuildPickRva = 0x00030433;
const uint8_t kBuildPickBytes[] = {0x4D, 0x8B, 0xBE, 0x80, 0x2A, 0x00, 0x00, 0x4D, 0x85, 0xFF, 0x0F, 0x85, 0x9E, 0x04,
                                   0x00, 0x00, 0x49, 0x8B, 0x8E, 0x00, 0x63, 0x00, 0x00, 0x48, 0x85, 0xC9, 0x0F, 0x85,
                                   0xD1, 0x05, 0x00, 0x00, 0x49, 0x8B, 0x8E, 0x50, 0x21, 0x00, 0x00};
constexpr uint64_t kBuildMathRva = 0x00030942;
const uint8_t kBuildMathBytes[] = {0xC5, 0xF8, 0x10, 0x47, 0x54, 0xC4, 0xE2, 0x79, 0x18, 0xDE, 0xC5, 0xF8, 0x10,
                                   0x8F, 0x84, 0x00, 0x00, 0x00, 0xC5, 0xF8, 0x10, 0x97, 0x94, 0x00, 0x00, 0x00};
constexpr uint64_t kBuildLerpRva = 0x000309B8;
const uint8_t kBuildLerpBytes[] = {0xC4, 0xC2, 0x79, 0x18, 0xD0, 0xC5, 0xF8, 0x5C, 0xC1, 0xC4, 0xE2, 0x79, 0xA8, 0xD1};
// Where the built table lands in the motion component.
constexpr uint64_t kCopyLowRva = 0x0002FCCE, kCopyHighRva = 0x0002FD13;
const uint8_t kCopyLowBytes[] = {0x48, 0x8D, 0x8E, 0x24, 0x14, 0x00, 0x00};
const uint8_t kCopyHighBytes[] = {0x48, 0x8D, 0x54, 0x24, 0x34, 0x48, 0x8D, 0x8E, 0x38, 0x14, 0x00, 0x00};
constexpr uint32_t kHumanRig = 0xF6A70676u;  // the model class the builder treats as the standard human (or 0)

// Motion component fields.
constexpr size_t MO_LOW = 0x1424, MO_LOW_N = 0x1434, MO_HIGH = 0x1438, MO_HIGH_N = 0x1448;
constexpr size_t MO_HUMAN = 0x1474, MO_RIG_OTHER = 0x1476, MO_REBUILD = 0x148C, MO_PED = 0x14B0;
constexpr size_t MO_RECORD = 0x2A80, MO_SET = 0x6300, MO_SET_FALLBACK = 0x2150, MO_FITNESS = 0x6EA0;
constexpr size_t PED_ID = 0x9C, PED_TYPE = 0x20, TYPE_CLASS = 0x264, SET_INDEX = 0x158;
constexpr size_t GAIT_STRIDE = 0xD0, GAIT_LOW = 0x54, GAIT_HIGH_A = 0x84, GAIT_HIGH_B = 0x94;

// ---- settings -------------------------------------------------------------------------------------------------------
struct Config {
    bool sprintIndoors = true;
    bool outdoorSpeed = true;
    bool runInShops = true;
    bool inMissions = false;
    bool blockScriptCaps = true;
    bool clearMoveRate = true;
    bool enableSprintButton = true;
};
Config g_cfg;

void loadConfig() {
    g_cfg.sprintIndoors = vf::iniBool(NFW_ID, "SprintIndoors", true);
    g_cfg.outdoorSpeed = vf::iniBool(NFW_ID, "OutdoorSpeed", true);
    g_cfg.runInShops = vf::iniBool(NFW_ID, "RunInShops", true);
    g_cfg.inMissions = vf::iniBool(NFW_ID, "InMissions", false);
    g_cfg.blockScriptCaps = vf::iniBool(NFW_ID, "BlockScriptCaps", true);
    g_cfg.clearMoveRate = vf::iniBool(NFW_ID, "ClearMoveRate", true);
    g_cfg.enableSprintButton = vf::iniBool(NFW_ID, "EnableSprintButton", true);
}

// ---- state ----------------------------------------------------------------------------------------------------------
Entity g_ped;            // the player ped we last saw
bool g_held = false;     // we set g_ped's cap to sprint and haven't let go
int g_lastMission = -1;  // -1 unknown, 0 free roam, 1 mission
bool g_lastActive = false;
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

// Indoor state.
bool g_codeOk = false;      // every game function and layout the indoor part uses matched at start
bool g_inArea = false;      // the player is in an interior or walk-only area (not a robbery)
uint32_t g_area = 0;        // the last area profile read
int g_interior = 0;         // the last interior id read
ULONGLONG g_nextArea = 0;   // next area check (every 60 ms)
bool g_flag535Ours = false; // we set PCF 535 and it's ours to clear
bool g_flag507Ours = false; // we cleared PCF 507 and it's ours to set back
int g_areaLogs = 0;

// ---- helpers --------------------------------------------------------------------------------------------------------
float bitsToFloat(uint32_t b) {
    float f;
    memcpy(&f, &b, 4);
    return f;
}

template <typename T>
bool rd(const void* base, size_t off, T& out) {
    return base && vf::readMem(static_cast<const uint8_t*>(base) + off, &out, sizeof(T));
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

bool noArgQuery(uint64_t id) {
    Native n;
    return n.call(id) && n.retBool();
}

bool pedQuery2(uint64_t id, const Entity& ped, bool b) {
    Native n;
    n.arg(ped).arg(b);
    return n.call(id) && n.retBool();
}

int interiorOf(const Entity& ped) {
    Native n;
    n.arg(ped);
    return n.call(kGetInteriorFromEntity) ? n.retInt() : 0;
}

void setBlockTarget(const Entity& ped, bool on) {
    g_blockA.store(ped.a, std::memory_order_relaxed);
    g_blockB.store(ped.b, std::memory_order_relaxed);
    g_block.store(on && ped.valid(), std::memory_order_release);
}

// ---- the speed table ------------------------------------------------------------------------------------------------
// The four gait speeds the game keeps per ped (low and high band, m/s), slow to fast; index 3 is the sprint.
struct Speeds {
    float low[4] = {}, high[4] = {};
};

bool sane(const Speeds& s) {
    for (int i = 0; i < 4; ++i) {
        if (!(s.low[i] > 0.0f && s.high[i] >= s.low[i] && s.high[i] <= 20.0f)) return false;
        if (i > 0 && (s.low[i] < s.low[i - 1] || s.high[i] < s.high[i - 1])) return false;
    }
    return true;
}

bool same(const Speeds& a, const Speeds& b) {
    for (int i = 0; i < 4; ++i)
        if (std::fabs(a.low[i] - b.low[i]) > 0.002f || std::fabs(a.high[i] - b.high[i]) > 0.002f) return false;
    return true;
}

using PedFromHandleFn = uint8_t* (*)(const uint64_t*);
using FromIdFn = uint8_t* (*)(uint32_t);
using AreaProfileFn = void (*)(uint32_t*, uint32_t);
using ResolveFn = uint8_t* (*)(uint8_t*, uint32_t);

// The player's ped object, motion component and id, or false. Checks the component belongs to this ped and that the
// game's own builder last filled its table the usual (human, four gaits) way.
struct Motion {
    uint8_t* ped = nullptr;
    uint8_t* mo = nullptr;
    uint32_t id = 0;
};

// Calls into the game, each behind an exception guard (a bad pointer gives null, never a crash).
uint8_t* callPedFromHandle(const uint64_t* h) {
    __try {
        return reinterpret_cast<PedFromHandleFn>(vf::rva(kPedFromHandleRva))(h);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}
uint8_t* callFromId(uint64_t rvaOf, uint32_t id) {
    __try {
        return reinterpret_cast<FromIdFn>(vf::rva(rvaOf))(id);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}
uint32_t callAreaProfile(uint32_t id) {
    uint32_t v = 0;
    __try {
        reinterpret_cast<AreaProfileFn>(vf::rva(kAreaProfileRva))(&v, id);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        v = 0;
    }
    return v;
}
uint8_t* callResolve(uint8_t* set, uint32_t id) {
    __try {
        return reinterpret_cast<ResolveFn>(vf::rva(kResolveRecordRva))(set, id);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool locate(const Entity& e, Motion& m) {
    if (!g_codeOk || !e.valid()) return false;
    alignas(16) uint64_t h[2] = {e.a, e.b};
    m.ped = callPedFromHandle(h);
    if (!m.ped || !rd(m.ped, PED_ID, m.id) || (m.id & 0x3E0000u) != 0x60000u) return false;
    m.mo = callFromId(kMotionFromIdRva, m.id);
    uint8_t* owner = nullptr;
    return m.mo && rd(m.mo, MO_PED, owner) && owner == m.ped;
}

uint32_t areaProfile(const Motion& m) { return callAreaProfile(m.id); }

bool tableReady(const Motion& m) {
    uint8_t rebuild = 1, other = 1, human = 0;
    int32_t nLow = 0, nHigh = 0;
    return rd(m.mo, MO_REBUILD, rebuild) && rd(m.mo, MO_RIG_OTHER, other) && rd(m.mo, MO_HUMAN, human) &&
           rd(m.mo, MO_LOW_N, nLow) && rd(m.mo, MO_HIGH_N, nHigh) && !rebuild && !other && human == 1 && nLow == 4 &&
           nHigh == 4;
}

bool readTable(const Motion& m, Speeds& s) {
    return vf::readMem(m.mo + MO_LOW, s.low, sizeof(s.low)) && vf::readMem(m.mo + MO_HIGH, s.high, sizeof(s.high));
}

bool writeTable(const Motion& m, const Speeds& s) {
    return vf::writeMem(m.mo + MO_LOW, s.low, sizeof(s.low)) && vf::writeMem(m.mo + MO_HIGH, s.high, sizeof(s.high));
}

// The fitness the builder uses: 1 when the ped's flag component has either bit it tests, else the motion's value.
float fitnessOf(const Motion& m) {
    const uint8_t* flags = callFromId(kFlagsFromIdRva, m.id);
    uint8_t a = 0, b = 0;
    if (flags && rd(flags, 0x4F, a) && rd(flags, 0xDB, b) && ((a & 2) || (b & 2))) return 1.0f;
    float f = -1.0f;
    return rd(m.mo, MO_FITNESS, f) ? f : -1.0f;
}

bool speedsOf(const uint8_t* record, float fitness, Speeds& s) {
    if (!record || !(fitness >= 0.0f && fitness <= 1.0f)) return false;
    for (int g = 0; g < 4; ++g) {
        const size_t at = GAIT_STRIDE * size_t(g);
        float lo = 0, a = 0, b = 0;
        if (!rd(record, at + GAIT_LOW, lo) || !rd(record, at + GAIT_HIGH_A, a) || !rd(record, at + GAIT_HIGH_B, b))
            return false;
        s.low[g] = lo;
        s.high[g] = a + (b - a) * fitness;
    }
    return true;
}

// The Default record of a record set (what the resolver falls back to).
const uint8_t* defaultRecord(const uint8_t* set) {
    if (!set) return nullptr;
    uint8_t which = 0;
    const uint16_t* index = nullptr;
    const uint8_t* const* registry = nullptr;
    uint16_t slot = 0xFFFF;
    const uint8_t* rec = nullptr;
    if (!vf::readMem(vf::rva(kDefaultIndexRva), &which, 1) || !rd(set, SET_INDEX, index) || !index ||
        !vf::readMem(index + which, &slot, 2) || slot == 0xFFFF ||
        !vf::readMem(vf::rva(kRecordRegistryRva), &registry, sizeof(registry)) || !registry ||
        !vf::readMem(registry + slot, &rec, sizeof(rec)))
        return nullptr;
    return rec;
}

// What the game built for the current area (local) and what it builds outdoors (Default), both for this fitness.
bool gameSpeeds(const Motion& m, Speeds& local, Speeds& outdoor) {
    const uint8_t* type = nullptr;
    uint32_t rig = 0;
    if (!rd(m.ped, PED_TYPE, type) || !type || !rd(type, TYPE_CLASS, rig) || (rig != 0 && rig != kHumanRig)) return false;
    const float fitness = fitnessOf(m);
    uint8_t* chosen = nullptr;
    uint8_t* set = nullptr;
    uint8_t* fallback = nullptr;
    if (!rd(m.mo, MO_RECORD, chosen) || !rd(m.mo, MO_SET, set) || !rd(m.mo, MO_SET_FALLBACK, fallback)) return false;
    if (!chosen && set) chosen = callResolve(set, m.id);
    if (!chosen && fallback) chosen = callResolve(fallback, m.id);
    const uint8_t* plain = defaultRecord(set);
    if (!plain) plain = defaultRecord(fallback);
    return chosen && plain && speedsOf(chosen, fitness, local) && speedsOf(plain, fitness, outdoor) && sane(local) &&
           sane(outdoor);
}

// What the fix wrote, and the game's table it replaced.
struct Held {
    bool on = false;
    uint32_t id = 0;
    Speeds game, ours;
} g_speed;

// Puts the outdoor table in place of a slower one the game built for this area. Returns true when it wrote.
bool applySpeeds(const Motion& m) {
    if (!tableReady(m)) {
        g_speed.on = false;  // the game is rebuilding it: our copy is gone
        return false;
    }
    if (g_speed.on && g_speed.id != m.id) g_speed.on = false;
    Speeds now, local, outdoor;
    if (!readTable(m, now) || !gameSpeeds(m, local, outdoor)) return false;
    if (g_speed.on && !same(now, g_speed.ours)) g_speed.on = false;  // rebuilt by the game since
    if (!(outdoor.high[3] > local.high[3] + 0.01f)) return false;   // this area isn't slower
    if (g_speed.on) {
        if (same(g_speed.ours, outdoor)) return false;  // still ours and current
    } else if (!same(now, local)) {
        return false;  // not the table the game built for here (another mod, a script, a rig): leave it
    }
    if (same(now, outdoor) || !writeTable(m, outdoor)) return false;
    g_speed = Held{true, m.id, local, outdoor};
    return true;
}

// Gives the game's own table back if ours is still in place.
void releaseSpeeds(const Entity& ped) {
    if (!g_speed.on) return;
    g_speed.on = false;
    Motion m;
    if (!locate(ped, m) || m.id != g_speed.id || !tableReady(m)) return;
    Speeds now, local, outdoor;
    if (!readTable(m, now) || !same(now, g_speed.ours)) return;
    const Speeds back = gameSpeeds(m, local, outdoor) ? local : g_speed.game;
    if (writeTable(m, back)) DBG("speed table given back (sprint %.2f m/s)", back.high[3]);
}

// ---- the indoor part ------------------------------------------------------------------------------------------------
void leaveArea(const Entity& ped) {
    releaseSpeeds(ped);
    if (ped.valid() && vf::exists(ped)) {
        if (g_flag535Ours && getFlag(ped, kPcfCanSprintInInterior, false)) setFlag(ped, kPcfCanSprintInInterior, false);
        if (g_flag507Ours && !getFlag(ped, kPcfEnableShopSpeedRestrictions, true))
            setFlag(ped, kPcfEnableShopSpeedRestrictions, true);
    }
    g_flag535Ours = false;
    g_flag507Ours = false;
    if (g_inArea) DBG("left the walk area");
    g_inArea = false;
}

bool mayFree(const Entity& ped) {
    return !pedQuery2(kIsPedDeadOrDying, ped, true) && !pedQuery2(kIsPedUsingAnyScenario, ped, false) &&
           !noArgQuery(kIsPlayerSwitchInProgress) && !noArgQuery(kIsScreenFadedOut);
}

void indoorTick(const Entity& ped) {
    if (!g_cfg.sprintIndoors && !g_cfg.runInShops) return;
    const ULONGLONG now = GetTickCount64();
    if (now < g_nextArea) return;
    g_nextArea = now + 60;

    Motion m;
    const bool found = locate(ped, m);
    g_area = found ? areaProfile(m) : 0;
    g_interior = interiorOf(ped);
    const bool in = g_area != kAreaRobbery && (g_interior != 0 || isWalkArea(g_area));
    if (!in || !mayFree(ped)) {
        if (g_inArea || g_speed.on || g_flag535Ours || g_flag507Ours) leaveArea(ped);
        return;
    }
    if (!g_inArea) {
        g_inArea = true;
        if (g_areaLogs < 10) {
            ++g_areaLogs;
            LOG("in a walk area: profile %s (%08X), interior %d", areaName(g_area), g_area, g_interior);
        } else {
            DBG("in a walk area: profile %s (%08X), interior %d", areaName(g_area), g_area, g_interior);
        }
    }

    if (g_cfg.sprintIndoors) {
        // A flag that was already on belongs to the game or a script: never ours to clear.
        if (!getFlag(ped, kPcfCanSprintInInterior, true)) {
            setFlag(ped, kPcfCanSprintInInterior, true);
            if (getFlag(ped, kPcfCanSprintInInterior, false)) {
                if (!g_flag535Ours) DBG("set PCF_CanSprintInInterior on the player");
                g_flag535Ours = true;
            }
        }
        if (g_cfg.outdoorSpeed && found) {
            if (applySpeeds(m)) {
                static int logs = 0;
                if (logs < 10) {
                    ++logs;
                    LOG("outdoor speed table in: run %.2f -> %.2f, sprint %.2f -> %.2f m/s", g_speed.game.high[2],
                        g_speed.ours.high[2], g_speed.game.high[3], g_speed.ours.high[3]);
                }
            }
        }
    }
    if (g_cfg.runInShops && getFlag(ped, kPcfEnableShopSpeedRestrictions, false)) {
        setFlag(ped, kPcfEnableShopSpeedRestrictions, false);
        if (!g_flag507Ours) DBG("cleared PCF_EnableShopSpeedRestrictions on the player");
        g_flag507Ours = true;
    }
}

// ---- report ---------------------------------------------------------------------------------------------------------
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
    Speeds table;
    Motion m;
    const bool haveTable = locate(ped, m) && readTable(m, table);
    LOG("sprint held %.1f s but not sprinting: speed %.2f m/s, running %d, desired move ratio %.2f, sprint control %d, "
        "interior %d, area %s (%08X), CanSprintInInterior %d, EnableShopSpeedRestrictions %d, table run/sprint "
        "%.2f/%.2f m/s (%s), stamina %.1f, mission %d, scripts capping the player since last report %u",
        g_noSprint, speed, pedBool(kIsPedRunning, ped) ? 1 : 0, pedFloat(kGetPedDesiredMbr, ped), ctl ? 1 : 0,
        interiorOf(ped), areaName(g_area), g_area, getFlag(ped, kPcfCanSprintInInterior, false) ? 1 : 0,
        getFlag(ped, kPcfEnableShopSpeedRestrictions, false) ? 1 : 0, haveTable ? table.high[2] : -1.0f,
        haveTable ? table.high[3] : -1.0f, g_speed.on ? "ours" : "game's", pedFloat(kGetPedStamina, ped),
        missionState(), g_blocked.load());
}

// ---- the fix --------------------------------------------------------------------------------------------------------
bool checkIndoorCode() {
    struct Check {
        uint64_t rva;
        const uint8_t* bytes;
        size_t n;
        const char* what;
    } checks[] = {
        {kPedFromHandleRva, kPedFromHandleBytes, sizeof(kPedFromHandleBytes), "ped from handle"},
        {kMotionFromIdRva, kMotionFromIdBytes, sizeof(kMotionFromIdBytes), "motion component"},
        {kFlagsFromIdRva, kFlagsFromIdBytes, sizeof(kFlagsFromIdBytes), "flag component"},
        {kAreaProfileRva, kAreaProfileBytes, sizeof(kAreaProfileBytes), "area profile reader"},
        {kResolveRecordRva, kResolveRecordBytes, sizeof(kResolveRecordBytes), "record resolver"},
        {kResolveDefaultRva, kResolveDefaultBytes, sizeof(kResolveDefaultBytes), "default record"},
        {kBuildFitnessRva, kBuildFitnessBytes, sizeof(kBuildFitnessBytes), "fitness gate"},
        {kBuildRigRva, kBuildRigBytes, sizeof(kBuildRigBytes), "rig test"},
        {kBuildPickRva, kBuildPickBytes, sizeof(kBuildPickBytes), "record pick"},
        {kBuildMathRva, kBuildMathBytes, sizeof(kBuildMathBytes), "gait speeds"},
        {kBuildLerpRva, kBuildLerpBytes, sizeof(kBuildLerpBytes), "fitness blend"},
        {kCopyLowRva, kCopyLowBytes, sizeof(kCopyLowBytes), "table low band"},
        {kCopyHighRva, kCopyHighBytes, sizeof(kCopyHighBytes), "table high band"},
    };
    for (const auto& c : checks) {
        if (!vf::bytesAre(c.rva, c.bytes, c.n)) {
            LOG("the game's %s isn't the expected code (+%08llX); indoor sprinting is off", c.what,
                (unsigned long long)c.rva);
            return false;
        }
    }
    return true;
}

bool start() {
    loadConfig();
    g_ped = {};
    g_held = false;
    g_lastMission = -1;
    g_lastActive = false;
    g_noSprint = 0;
    g_reports = 0;
    g_inArea = false;
    g_area = 0;
    g_interior = 0;
    g_nextArea = 0;
    g_flag535Ours = false;
    g_flag507Ours = false;
    g_speed = Held{};
    g_blocked.store(0);
    g_seen.store(0);
    setBlockTarget({}, false);

    if (!vf::gameBase()) {
        LOG("this isn't game build 1.0.2.1; the fix stays off");
        return false;
    }
    g_codeOk = checkIndoorCode();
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
    LOG("ready: sprint indoors %s, outdoor speed indoors %s, run in shops %s",
        g_cfg.sprintIndoors ? "on" : "off",
        !g_cfg.sprintIndoors || !g_cfg.outdoorSpeed ? "off" : g_codeOk ? "on" : "unavailable",
        g_cfg.runInShops ? "on" : "off");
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
        leaveArea(g_ped);
        if (g_ped.valid()) LOG("player ped changed (character switch or respawn); following the new one");
        g_ped = ped;
        g_held = false;
    }

    const bool onFoot = !vf::vehicleOf(ped).valid();
    if (!onFoot || vf::playerProne()) {
        // In a vehicle, or Prone owns the speed while lying down and getting up: give everything back.
        if (g_inArea || g_speed.on || g_flag535Ours || g_flag507Ours) leaveArea(ped);
        setBlockTarget(ped, false);
        g_noSprint = 0;
        return;
    }

    indoorTick(ped);

    const int mission = missionState();
    const bool active = (!mission || g_cfg.inMissions) && g_area != kAreaRobbery;
    if (mission != g_lastMission) {
        if (mission)
            DBG("mission flag on: script walking caps are %s", g_cfg.inMissions ? "lifted too (InMissions=1)" : "left alone");
        else
            DBG("mission flag off: free roam, script caps lifted");
        g_lastMission = mission;
    }
    if (active != g_lastActive) {
        LOG("%s", active ? "active" : mission ? "script caps paused for the mission" : "script caps paused (robbery)");
        g_lastActive = active;
    }
    setBlockTarget(ped, active && g_hook.id);

    if (active) {
        setSprintCap(ped);
        g_held = true;
        if (g_cfg.clearMoveRate) clearMoveRate(ped);
        if (g_cfg.enableSprintButton && playerInControl() && !menuOpen()) enableSprintButton();
    } else {
        // The cap we left is sprint, which is no cap; the mission sets its own when it wants one.
        g_held = false;
    }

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
    leaveArea(g_ped);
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
    "Run and sprint in shops, hotels, apartments, clubs and walk-only areas at your outdoor speed.",
    "0.2.0",
    true,
    "; Sprint in interiors and walk-only areas (the game's PCF_CanSprintInInterior flag, while you're there).\r\n"
    "SprintIndoors=1\r\n"
    "; With SprintIndoors: use your character's outdoor run and sprint speed there, not the slow indoor one.\r\n"
    "OutdoorSpeed=1\r\n"
    "; Turn off the game's shop speed rules (PCF_EnableShopSpeedRestrictions) while you're in those places.\r\n"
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
