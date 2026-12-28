// Prone: hold crouch to lie down, crawl, aim, shoot and reload while lying down. Everything on screen is the game's own
// prone stance, transition clips and aim data; the fix decides when, plays the right transition and fills the gaps the
// game left in its prone aim.
//
// See NOTES.md for where every address, hash and number comes from.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "vf.h"

#define PRONE_ID "Prone"
#define LOG(...) vf::log(PRONE_ID, __VA_ARGS__)
#define EVT(...)                                                                   \
    do {                                                                           \
        if (g_set.detailed || vf::debugOn()) vf::log(PRONE_ID, __VA_ARGS__);       \
    } while (0)

namespace prone {
namespace {

using vf::Entity;
using vf::Native;

// ---- natives (1.0.2.1; cells as the handlers read them) --------------------------------------------------------------
constexpr uint64_t N_FORCE_MOTION_STATE = 0xB0A8F2350D769A2Full;  // (ped, state hash, bool reset, int, bool)
constexpr uint64_t N_REQUEST_DICT = 0xCDE06B4B579D5D52ull;        // (dict hash)
constexpr uint64_t N_DICT_LOADED = 0xFF64BF35D8009017ull;         // (dict hash) -> bool
constexpr uint64_t N_PLAY_SCRIPTED = 0xB818030E885E113Aull;       // (ped, parameter block*)
constexpr uint64_t N_ANIM_TIME = 0x61D7758C9D8ADFC7ull;           // (ped, dict, clip) -> phase
constexpr uint64_t N_PLAYING_ANIM = 0x593B6EB7211B62A3ull;        // (ped, dict, clip, flags) -> bool
constexpr uint64_t N_STOP_ANIM = 0x2BF15FF56800C95Eull;           // (ped, dict, clip, blend)
constexpr uint64_t N_STOP_PLAYBACK = 0x2DC73A2E11F7366Dull;       // (ped, skipped cell, bool secondary)
constexpr uint64_t N_PRESSED = 0x6A8DA5B50C5DE432ull;             // IS_CONTROL_PRESSED (pad, control) -> bool
constexpr uint64_t N_JUST_PRESSED = 0xE224B6D0A7FBE8EFull;        // IS_CONTROL_JUST_PRESSED
constexpr uint64_t N_DISABLE = 0xF863094301664992ull;             // DISABLE_CONTROL_ACTION (pad, control, bool)
constexpr uint64_t N_NORMAL = 0xACD84A9C13C36472ull;              // GET_CONTROL_NORMAL (pad, control) -> float
constexpr uint64_t N_VALUE_NEXT_FRAME = 0x045C4FA1175DA798ull;    // SET_CONTROL_VALUE_NEXT_FRAME (pad, control, float)
constexpr uint64_t N_SPEED = 0x5ACC207E04945AEFull;               // GET_ENTITY_SPEED (entity) -> m/s
constexpr uint64_t N_IN_VEHICLE = 0xE2DA35F466854298ull;          // IS_PED_IN_ANY_VEHICLE (ped, bool)
constexpr uint64_t N_SWIMMING = 0xED6A4B3D621CD89Cull;
constexpr uint64_t N_FALLING = 0x0E3B205C046D5EFDull;
constexpr uint64_t N_RAGDOLL = 0xA7E3A4AAB81B1688ull;
constexpr uint64_t N_SHOOTING = 0x32F80E5ECB9E97D7ull;
constexpr uint64_t N_RUNNING = 0xE890D75D3AD79003ull;
constexpr uint64_t N_SPRINTING = 0xD3F03E97A81BA832ull;
constexpr uint64_t N_MAX_MBR = 0xBD882D146BFE0D2Dull;             // SET_PED_MAX_MOVE_BLEND_RATIO (ped, float)
constexpr uint64_t N_CLEAR_MAX_MBR = 0x213B0A1D34B279B2ull;       // _CLEAR_PED_MAX_MOVE_BLEND_RATIO (ped)

// controls (joaat of the INPUT_ names)
constexpr uint32_t C_DUCK = 0xDB096B85u, C_JUMP = 0xD9D0E1C0u, C_AIM = 0xF84FA74Fu, C_ATTACK = 0x07CE1E61u;
constexpr uint32_t C_SPRINT = 0x8FFC75D6u, C_MOVE_UD = 0xFDA83190u, C_MOVE_LR = 0x4D8FB4C1u;
constexpr uint32_t C_MELEE[] = {0xB2F377E8u, 0x215BD5F2u, 0x72C288E6u, 0xB5EEEFB7u, 0x2277FAE9u, 0xADEAF48Cu, 0xFEDBB790u};

// motion states
constexpr uint32_t MS_IDLE = 0x9072A713u, MS_WALK = 0xD827C3DBu, MS_RUN = 0xFFF7E7A4u;
constexpr uint32_t MS_CROUCH_IDLE = 0x43FB099Eu, MS_CROUCH_WALK = 0x08C31A98u, MS_CROUCH_RUN = 0x3593CF09u;
constexpr uint32_t MS_PRONE_IDLE = 0x67F65CA9u, MS_PRONE_WALK = 0x86C9EB50u, MS_PRONE_RUN = 0xAE5197DBu;

// weapon states on the aim request
constexpr uint32_t WS_AIM = 0xB01E2F36u, WS_RELOAD_PRONE = 0xAE2016C6u, WS_RELOAD = 0x5DA46B68u;

// ---- game code and data (1.0.2.1 RVAs) -------------------------------------------------------------------------------
// entity handle -> ped; ped+0x9C id -> locomotion component; and the locomotion request for the stance in the slots
constexpr uint64_t RVA_PED_FROM_HANDLE = 0x0526E340, RVA_MOTION_FROM_ID = 0x04D9F7C0, RVA_PICK_LOCOMOTION = 0x05C193F0;
const uint8_t B_PED_FROM_HANDLE_AT_0F[] = {0x48, 0x89, 0xC6, 0x48, 0x8B, 0x00, 0xBA, 0x59, 0x16, 0x82, 0x94};
const uint8_t B_MOTION_FROM_ID_AT_0E[] = {0x81, 0xE1, 0xFF, 0xFF, 0x01, 0x00, 0x0F, 0xAF, 0x0D, 0xF1, 0xF6, 0xE1, 0x05};
const uint8_t B_PICK_LOCOMOTION[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x68};
constexpr size_t PED_MOTION_ID = 0x9C;
constexpr size_t MO_STANCE = 0x14;        // two u32 slots: 0 stand, 1 crouch, 2 prone
constexpr size_t MO_SLOT = 0x40;          // which slot is live (bit 0)
constexpr size_t MO_AIM_REQUEST = 0x1EB0; // -> the aim request
constexpr size_t RQ_POSE = 0x78, RQ_STATE = 0xE8, RQ_NEXT_STATE = 0xF0;

// the one stance setter (motion component, stance, ...)
constexpr uint64_t RVA_SET_STANCE = 0x00A00F00;
const uint8_t B_SET_STANCE[] = {0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28};

// the crouch-hold prompt: its "hold finished" handler is entry 63 of a function table
constexpr uint64_t RVA_PROMPT_TABLE = 0x064CA9D0, RVA_PROMPT_FIRED = 0x036FC360;
constexpr int PROMPT_FIRED_ENTRY = 63;
const uint8_t B_PROMPT_FIRED[] = {0xC6, 0x05, 0x5E, 0x91, 0x24, 0x07, 0x01, 0xC3};
// the prompt's conditions
constexpr uint64_t RVA_CALL_STILL = 0x00CAE4EF, RVA_FN_STILL = 0x00CAE6B0;
constexpr uint64_t RVA_CALL_STARTSTOP = 0x00CAE4FC, RVA_FN_STARTSTOP = 0x00B8DE00;
constexpr uint64_t RVA_CALL_PLAYERSTATE = 0x00CAEA36, RVA_FN_PLAYERSTATE = 0x0048DEF0;
constexpr uint64_t RVA_PLAYER_STATE = 0x0A94542C;
constexpr uint32_t PLAYER_STATE_RUNNING = 5;
constexpr uint64_t RVA_ON_PROP = 0x00CAEBEA;
const uint8_t B_ON_PROP[] = {0x0F, 0x82, 0xA2, 0x00, 0x00, 0x00};
constexpr uint64_t RVA_SPOT = 0x02043069;
const uint8_t B_SPOT[] = {0x80, 0x3D, 0xC1, 0x26, 0x90, 0x08, 0x01, 0x75, 0x50};
// the prompt's label text lookup
constexpr uint64_t RVA_LABEL = 0x00C3F49E;
const uint8_t B_LABEL[] = {0x48, 0x8B, 0x7C, 0x24, 0x40, 0x8A, 0x4E, 0x2F};
constexpr uint32_t LABEL_REST = 0x36118290u;

// "may this ped use its weapon": three prone refusals (jne -> return 0)
struct Refusal {
    uint64_t rva;
    uint8_t code[6];
};
const Refusal kRefusals[] = {
    {0x00C7B0FD, {0x0F, 0x85, 0x93, 0x01, 0x00, 0x00}},
    {0x00C7B113, {0x0F, 0x85, 0x7D, 0x01, 0x00, 0x00}},
    {0x00C7B128, {0x0F, 0x85, 0x68, 0x01, 0x00, 0x00}},
};

// the aim tree and the body pose controller
constexpr uint64_t RVA_SELECTOR = 0x00AE9890;
const uint8_t B_SELECTOR[] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC};
constexpr uint64_t RVA_WALK = 0x042B9CEC, RVA_WALK_NOTHING = 0x042B9D93;
const uint8_t B_WALK[] = {0x48, 0x85, 0xC0, 0x0F, 0x84, 0x9E, 0x00, 0x00, 0x00};
constexpr uint64_t RVA_POSE_PICK = 0x00F24E36;
const uint8_t B_POSE_PICK[] = {0x49, 0x89, 0xC6, 0xC6, 0x87, 0xCF, 0x00, 0x00, 0x00, 0x01};
constexpr uint64_t RVA_NO_TABLE = 0x00F248D0;
const uint8_t B_NO_TABLE[] = {0x48, 0x83, 0xB9, 0xA0, 0x00, 0x00, 0x00, 0x00, 0x48, 0x89, 0xD6};
constexpr uint32_t KEY_LONG_ARMS = 0x2CA88393u, KEY_SHORT_ARMS = 0x74D02303u;

// aim definition / entry type words, the pose set registry, the rifle's prone pose set
constexpr uint64_t RVA_DEF_TYPE = 0x0634A698, RVA_ENTRY_TYPE = 0x066A69C0;
constexpr uint64_t RVA_POSE_TABLE_TYPE = 0x0634A508, RVA_BODY_POSE_TYPE = 0x0634CEF8;
constexpr uint64_t RVA_POSE_SETS = 0x07C26480;
constexpr uint32_t SET_RIFLE_PRONE = 0xC686A03Fu, ID_POSE_TABLE = 0x99E25FB1u, ID_BODY_POSE = 0x5C7759F3u;

// ---- settings --------------------------------------------------------------------------------------------------------
struct Settings {
    bool holdCrouch = true;
    int styleKey = 0;
    float downStill = 0.8f, downWalk = 0.8f, downRun = 0.8f;
    float upStill = 0.8f, upWalk = 0.8f, upRun = 0.8f;
    float walkAbove = 0.4f, runAbove = 3.0f;
    uint64_t shotDelayMs = 150;
    bool detailed = false;
};
Settings g_set;

float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

int keyFromName(const char* s) {
    static const struct {
        const char* name;
        int vk;
    } extra[] = {{"NumpadPlus", VK_ADD}, {"NumpadMinus", VK_SUBTRACT}, {"NumpadStar", VK_MULTIPLY},
                 {"NumpadSlash", VK_DIVIDE}, {"NumpadDot", VK_DECIMAL}};
    for (const auto& e : extra)
        if (_stricmp(s, e.name) == 0) return e.vk;
    return vf::parseKey(s);
}

void readSettings() {
    Settings s;
    s.holdCrouch = vf::iniBool(PRONE_ID, "HoldCrouch", true);
    char key[48];
    vf::iniString(PRONE_ID, "HandgunStyle", "", key, sizeof(key));
    s.styleKey = key[0] ? keyFromName(key) : 0;
    if (key[0] && !s.styleKey) LOG("HandgunStyle=%s isn't a key name; no style key", key);
    struct {
        const char* name;
        float* to;
    } speeds[] = {{"GetDownStillSpeed", &s.downStill}, {"GetDownWalkingSpeed", &s.downWalk},
                  {"GetDownRunningSpeed", &s.downRun}, {"GetUpStillSpeed", &s.upStill},
                  {"GetUpWalkingSpeed", &s.upWalk}, {"GetUpRunningSpeed", &s.upRun}};
    for (auto& sp : speeds) *sp.to = clampf(vf::iniFloat(PRONE_ID, sp.name, *sp.to), 0.5f, 1.5f);
    s.walkAbove = clampf(vf::iniFloat(PRONE_ID, "WalkTransitionAbove", s.walkAbove), 0.1f, 3.0f);
    s.runAbove = clampf(vf::iniFloat(PRONE_ID, "RunTransitionAbove", s.runAbove), 1.0f, 8.0f);
    int delay = vf::iniInt(PRONE_ID, "ShotDelay", 150);
    s.shotDelayMs = uint64_t(delay < 0 ? 0 : delay > 1000 ? 1000 : delay);
    s.detailed = vf::iniBool(PRONE_ID, "DetailedLog", false);
    g_set = s;
}

// ---- small helpers ---------------------------------------------------------------------------------------------------
uint64_t nowMs() { return GetTickCount64(); }

uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (; *s; ++s) {
        const char c = (*s >= 'A' && *s <= 'Z') ? char(*s + 32) : *s;
        h += uint8_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

// Committed, readable memory, asked of Windows (a read that faults is logged by VODKA as an exception).
bool memOk(const void* at, size_t n) {
    uint64_t p = uint64_t(at);
    if (p < 0x10000 || p > 0x7FFFFFFFFFFFull) return false;
    const uint64_t end = p + n;
    while (p < end) {
        MEMORY_BASIC_INFORMATION m{};
        if (!VirtualQuery(reinterpret_cast<void*>(p), &m, sizeof(m)) || m.State != MEM_COMMIT) return false;
        if (m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
        if (!(m.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                           PAGE_EXECUTE_WRITECOPY)))
            return false;
        p = uint64_t(m.BaseAddress) + m.RegionSize;
    }
    return true;
}

template <typename T>
T at(const void* base, size_t off) {
    T v;
    memcpy(&v, static_cast<const uint8_t*>(base) + off, sizeof(T));
    return v;
}

bool pedQuery(uint64_t id, const Entity& ped) {
    Native n;
    n.arg(ped);
    return n.call(id) && n.retBool();
}

bool controlQuery(uint64_t id, uint32_t control) {
    Native n;
    n.arg(0).arg(control);
    return n.call(id) && n.retBool();
}

void disableControl(uint32_t control) {
    Native n;
    n.arg(0).arg(control).arg(true);
    n.call(N_DISABLE);
}

float controlNormal(uint32_t control) {
    Native n;
    n.arg(0).arg(control);
    return n.call(N_NORMAL) ? n.retFloat() : 0.0f;
}

bool steering() {
    const float ud = controlNormal(C_MOVE_UD), lr = controlNormal(C_MOVE_LR);
    return ud * ud + lr * lr > 0.04f;
}

float speedOf(const Entity& ped) {
    Native n;
    n.arg(ped);
    return n.call(N_SPEED) ? n.retFloat() : 0.0f;
}

bool gameInFront() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

bool canLieDown(const Entity& ped) {
    Native v;
    v.arg(ped).arg(false);
    if (v.call(N_IN_VEHICLE) && v.retBool()) return false;
    return !pedQuery(N_SWIMMING, ped) && !pedQuery(N_FALLING, ped) && !pedQuery(N_RAGDOLL, ped);
}

// ---- the engine's stance ---------------------------------------------------------------------------------------------
using PedFromHandleFn = uint8_t*(__fastcall*)(const uint64_t*);
using MotionFromIdFn = uint8_t*(__fastcall*)(uint32_t);
using PickLocomotionFn = void(__fastcall*)(uint8_t*, int, float);

uint8_t* pedPointer(const Entity& e) {
    if (!e.valid()) return nullptr;
    alignas(16) uint64_t h[2] = {e.a, e.b};
    uint8_t* p = reinterpret_cast<PedFromHandleFn>(vf::rva(RVA_PED_FROM_HANDLE))(h);
    return p && memOk(p + PED_MOTION_ID, 4) ? p : nullptr;
}

uint8_t* motionOf(uint8_t* ped) {
    if (!ped) return nullptr;
    uint8_t* m = reinterpret_cast<MotionFromIdFn>(vf::rva(RVA_MOTION_FROM_ID))(at<uint32_t>(ped, PED_MOTION_ID));
    return m && memOk(m, MO_AIM_REQUEST + 8) ? m : nullptr;
}

uint32_t stanceNow(const uint8_t* mo) { return mo ? at<uint32_t>(mo, MO_STANCE + 4 * (mo[MO_SLOT] & 1)) : 0; }

int stanceFor(uint32_t state) {
    if (state == MS_PRONE_IDLE || state == MS_PRONE_WALK || state == MS_PRONE_RUN) return 2;
    if (state == MS_CROUCH_IDLE || state == MS_CROUCH_WALK || state == MS_CROUCH_RUN) return 1;
    return 0;
}

int gaitFor(uint32_t state) {
    if (state == MS_WALK || state == MS_CROUCH_WALK || state == MS_PRONE_WALK) return 2;
    if (state == MS_RUN || state == MS_CROUCH_RUN || state == MS_PRONE_RUN) return 4;
    return 1;
}

// Both stance slots, then the locomotion request for that stance and gait: what the game's own stance change does.
bool setStance(uint8_t* ped, uint8_t* mo, uint32_t state, float blend) {
    if (!ped || !mo || !vf::bytesAre(RVA_PICK_LOCOMOTION, B_PICK_LOCOMOTION, sizeof(B_PICK_LOCOMOTION))) return false;
    auto* slots = reinterpret_cast<volatile uint32_t*>(mo + MO_STANCE);
    const uint32_t s = uint32_t(stanceFor(state));
    slots[0] = s;
    slots[1] = s;
    reinterpret_cast<PickLocomotionFn>(vf::rva(RVA_PICK_LOCOMOTION))(ped, gaitFor(state), blend);
    return true;
}

bool forceMotionState(const Entity& ped, uint32_t state) {
    Native n;
    n.arg(ped).arg(state).arg(false).arg(0).arg(false);
    return n.call(N_FORCE_MOTION_STATE);
}

uint8_t* aimRequestOf(uint8_t* mo) {
    if (!mo) return nullptr;
    uint8_t* r = at<uint8_t*>(mo, MO_AIM_REQUEST);
    return r && memOk(r, 0x100) ? r : nullptr;
}

uint32_t weaponState(const uint8_t* rq) { return rq ? at<uint32_t>(rq, RQ_STATE) : 0; }

// ---- hooks: one page of ours near the game -----------------------------------------------------------------------------
// Flags and pointers the stubs read and write. The tick sets the inputs; the stubs only compare and count.
struct Shared {
    volatile uint8_t holdDone;      // the crouch-hold prompt finished (set by the stub, taken by the tick)
    volatile uint8_t mayLieDown;    // answer yes to the prompt's conditions
    volatile uint8_t keepProne;     // refuse other stances for `motion`
    volatile uint8_t keepReloadPose;
    uint32_t pad0;
    volatile uint64_t motion;       // the player's locomotion component while prone
    volatile uint64_t ped;          // the player's ped
    volatile uint64_t selector;     // the player's aim selector (last seen)
    volatile uint64_t request;      // the player's aim request while prone
    volatile uint64_t defLong;      // our prone aim definitions (0 = not in use)
    volatile uint64_t defShort;
    volatile uint64_t poseTable;    // the rifle's prone pose table / body pose, for a handgun aim (0 = not in use)
    volatile uint64_t bodyPose;
    volatile uint64_t tableGivenTo; // the controller last given the table
    volatile uint32_t stancesRefused, walks, answered, posesKept, tablesGiven, posesGiven;
    char word[16];                  // the prompt's label
};

uint8_t* g_page = nullptr;  // never freed: a game thread may be inside a stub
Shared* g_sh = nullptr;

uint8_t* pageNearGame() {
    if (g_page) return g_page;
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uint64_t step = si.dwAllocationGranularity;
    const uint64_t base = vf::gameBase();
    // Past the image's end as mapped (Tequila's native version maps it larger than 1.0.2.1's own size).
    const uint64_t end = base + vf::gameImageSize();
    for (uint64_t p = (end + step - 1) & ~(step - 1); p < base + 0x70000000ull; p += step) {
        void* got = VirtualAlloc(reinterpret_cast<void*>(p), 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (got) return g_page = static_cast<uint8_t*>(got);
    }
    return nullptr;
}

bool reaches(uint64_t from, uint64_t to) {
    const int64_t d = int64_t(to) - int64_t(from);
    return d >= INT32_MIN && d <= INT32_MAX;
}

// x64 emitter for the stubs. r11 holds the Shared block wherever a stub needs it (scratch at every site used).
enum : uint8_t { RAX = 0, RCX = 1, RDX = 2, RBX = 3, RSI = 6, RDI = 7 };
enum : uint8_t { JE = 0x84, JNE = 0x85 };

struct Emit {
    uint8_t* p;
    uint64_t here() const { return uint64_t(p); }
    void bytes(std::initializer_list<uint8_t> v) {
        for (uint8_t x : v) *p++ = x;
    }
    void d32(uint32_t v) {
        memcpy(p, &v, 4);
        p += 4;
    }
    void q64(uint64_t v) {
        memcpy(p, &v, 8);
        p += 8;
    }
    void rel(uint64_t to) { d32(uint32_t(int32_t(int64_t(to) - int64_t(here() + 4)))); }
    void jmp(uint64_t to) { bytes({0xE9}), rel(to); }
    void jcc(uint8_t cc, uint64_t to) { bytes({0x0F, cc}), rel(to); }
    uint8_t* jccFwd(uint8_t cc) {
        bytes({0x0F, cc});
        uint8_t* d = p;
        d32(0);
        return d;
    }
    uint8_t* jmpFwd() {
        bytes({0xE9});
        uint8_t* d = p;
        d32(0);
        return d;
    }
    void bind(uint8_t* d) {
        const int32_t r = int32_t(int64_t(here()) - int64_t(uint64_t(d) + 4));
        memcpy(d, &r, 4);
    }
    void sharedR11() { bytes({0x49, 0xBB}), q64(uint64_t(g_sh)); }
    void r11op(uint8_t rex, uint8_t op, uint8_t reg, size_t off) {
        bytes({rex, op, uint8_t(0x80 | ((reg & 7) << 3) | 3)});
        d32(uint32_t(off));
    }
    void cmpWithField(uint8_t reg, size_t off) { r11op(0x49, 0x3B, reg, off); }  // cmp reg, [r11+off]
    void storeField(uint8_t reg, size_t off) { r11op(0x49, 0x89, reg, off); }    // mov [r11+off], reg
    void r10FromField(size_t off) { r11op(0x4D, 0x8B, 2, off); }                 // mov r10, [r11+off]
    void countField(size_t off) { r11op(0x41, 0xFF, 0, off); }                   // inc dword [r11+off]
    void testByteField(size_t off) { r11op(0x41, 0x80, 7, off), bytes({0x00}); } // cmp byte [r11+off], 0
    void setByteField(size_t off, uint8_t v) { r11op(0x41, 0xC6, 0, off), bytes({v}); }
};

#define SH(f) offsetof(Shared, f)

struct Stubs {
    uint64_t holdDone, still, startStop, playerState, label, keepStance, selector, walk, posePick, noTable;
};
Stubs g_stub{};

void writeStubs() {
    const uint64_t g = vf::gameBase();
    Emit e{g_page + 0x200};
    auto align = [&] {
        while (e.here() & 15) e.bytes({0xCC});
    };

    // the prompt's "hold finished": note it, nothing else (the game never starts its rest)
    g_stub.holdDone = e.here();
    e.sharedR11();
    e.setByteField(SH(holdDone), 1);
    e.bytes({0xC3});

    // two conditions: call the game's own, then answer yes while lying down is possible
    auto yesWhenAllowed = [&](uint64_t fn) {
        align();
        const uint64_t start = e.here();
        e.bytes({0x48, 0x83, 0xEC, 0x28});  // sub rsp, 28h
        e.bytes({0xE8}), e.rel(fn);
        e.sharedR11();
        e.testByteField(SH(mayLieDown));
        uint8_t* keep = e.jccFwd(JE);
        e.bytes({0xB0, 0x01});  // mov al, 1
        e.bind(keep);
        e.bytes({0x48, 0x83, 0xC4, 0x28, 0xC3});  // add rsp, 28h ; ret
        return start;
    };
    g_stub.still = yesWhenAllowed(g + RVA_FN_STILL);
    g_stub.startStop = yesWhenAllowed(g + RVA_FN_STARTSTOP);

    // the player state condition: running (5) passes while lying down is possible, every other state goes to the game
    align();
    g_stub.playerState = e.here();
    e.bytes({0x48, 0xB8}), e.q64(g + RVA_PLAYER_STATE);  // mov rax, &state
    e.bytes({0x83, 0x38, uint8_t(PLAYER_STATE_RUNNING)});  // cmp dword [rax], 5
    uint8_t* toGame1 = e.jccFwd(JNE);
    e.sharedR11();
    e.testByteField(SH(mayLieDown));
    uint8_t* toGame2 = e.jccFwd(JE);
    e.bytes({0x31, 0xC0, 0xC3});  // xor eax, eax ; ret
    e.bind(toGame1);
    e.bind(toGame2);
    e.jmp(g + RVA_FN_PLAYERSTATE);

    // the label: where the game resolves "Rest", point it at our word
    align();
    g_stub.label = e.here();
    e.bytes({0x48, 0x8B, 0x7C, 0x24, 0x40});                    // mov rdi, [rsp+40h] (replaced)
    e.bytes({0x81, 0x7E, 0x28}), e.d32(LABEL_REST);             // cmp dword [rsi+28h], label
    uint8_t* notRest = e.jccFwd(JNE);
    e.bytes({0x48, 0xBF}), e.q64(uint64_t(g_sh->word));         // mov rdi, word
    e.bind(notRest);
    e.jmp(g + RVA_LABEL + 5);

    // the stance setter: while we keep the player prone, any other stance for their component is dropped
    align();
    g_stub.keepStance = e.here();
    e.sharedR11();
    e.testByteField(SH(keepProne));
    uint8_t* s1 = e.jccFwd(JE);
    e.cmpWithField(RCX, SH(motion));
    uint8_t* s2 = e.jccFwd(JNE);
    e.bytes({0x83, 0xFA, 0x02});  // cmp edx, 2
    uint8_t* s3 = e.jccFwd(JE);
    e.countField(SH(stancesRefused));
    e.bytes({0xC3});
    e.bind(s1);
    e.bind(s2);
    e.bind(s3);
    e.bytes({0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28});  // replaced prologue
    e.jmp(g + RVA_SET_STANCE + sizeof(B_SET_STANCE));

    // aim selector entry (rcx selector, rdx ped): remember the player's selector
    align();
    g_stub.selector = e.here();
    e.sharedR11();
    e.cmpWithField(RDX, SH(ped));
    uint8_t* notPlayer = e.jccFwd(JNE);
    e.storeField(RCX, SH(selector));
    e.bind(notPlayer);
    e.bytes({0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53});  // replaced pushes
    e.jmp(g + RVA_SELECTOR + 7);

    // after the tree walk (rax leaf, rbx selector, rdi keys, rsi answer): the tree has no prone branch, so a prone aim
    // of the player that found nothing is answered with our definition for its weapon class
    align();
    g_stub.walk = e.here();
    e.sharedR11();
    e.cmpWithField(RBX, SH(selector));
    uint8_t* w1 = e.jccFwd(JNE);
    e.countField(SH(walks));
    e.bytes({0x48, 0x85, 0xC0});  // test rax, rax
    uint8_t* w2 = e.jccFwd(JNE);
    e.bytes({0x81, 0x7F, 0x10}), e.d32(WS_AIM);  // cmp dword [rdi+10h], aim
    uint8_t* w3 = e.jccFwd(JNE);
    e.r10FromField(SH(defLong));
    e.bytes({0x81, 0x7F, 0x0C}), e.d32(KEY_LONG_ARMS);  // cmp dword [rdi+0Ch], long arms
    uint8_t* haveDef = e.jccFwd(JE);
    e.r10FromField(SH(defShort));
    e.bytes({0x81, 0x7F, 0x0C}), e.d32(KEY_SHORT_ARMS);
    uint8_t* w4 = e.jccFwd(JNE);
    e.bind(haveDef);
    e.bytes({0x4D, 0x85, 0xD2});  // test r10, r10
    uint8_t* w5 = e.jccFwd(JE);
    e.bytes({0x48, 0x85, 0xF6});  // test rsi, rsi
    uint8_t* w6 = e.jccFwd(JE);
    e.bytes({0x4C, 0x89, 0x16});  // mov [rsi], r10
    e.countField(SH(answered));
    e.jmp(g + RVA_WALK_NOTHING);
    for (uint8_t* d : {w1, w2, w3, w4, w5, w6}) e.bind(d);
    e.bytes({0x48, 0x85, 0xC0});  // test rax, rax (replaced)
    e.jcc(JE, g + RVA_WALK_NOTHING);
    e.jmp(g + RVA_WALK + sizeof(B_WALK));

    // body pose pick (rax pick, rsi request, rdi controller): during a prone reload keep the pose in use; going into a
    // prone handgun aim with the rifle's table, pick the rifle's prone body pose
    align();
    g_stub.posePick = e.here();
    e.sharedR11();
    e.cmpWithField(RSI, SH(request));
    uint8_t* p1 = e.jccFwd(JNE);
    e.testByteField(SH(keepReloadPose));
    uint8_t* tryAim1 = e.jccFwd(JE);
    e.bytes({0x4C, 0x8B, 0x97, 0xA8, 0x00, 0x00, 0x00});  // mov r10, [rdi+0A8h]
    e.bytes({0x4D, 0x85, 0xD2});
    uint8_t* tryAim2 = e.jccFwd(JE);
    e.bytes({0x4C, 0x89, 0xD0});  // mov rax, r10
    e.countField(SH(posesKept));
    uint8_t* p2 = e.jmpFwd();
    e.bind(tryAim1);
    e.bind(tryAim2);
    e.cmpWithField(RDI, SH(tableGivenTo));
    uint8_t* p3 = e.jccFwd(JNE);
    e.r10FromField(SH(bodyPose));
    e.bytes({0x4D, 0x85, 0xD2});
    uint8_t* p4 = e.jccFwd(JE);
    e.bytes({0x81, 0xBE, 0xE8, 0x00, 0x00, 0x00}), e.d32(WS_AIM);  // cmp dword [rsi+0E8h], aim
    uint8_t* give = e.jccFwd(JE);
    e.bytes({0x81, 0xBE, 0xF0, 0x00, 0x00, 0x00}), e.d32(WS_AIM);  // cmp dword [rsi+0F0h], aim
    uint8_t* p5 = e.jccFwd(JNE);
    e.bind(give);
    e.bytes({0x4C, 0x89, 0xD0});
    e.countField(SH(posesGiven));
    for (uint8_t* d : {p1, p2, p3, p4, p5}) e.bind(d);
    e.bytes({0x49, 0x89, 0xC6});                          // mov r14, rax (replaced)
    e.bytes({0xC6, 0x87, 0xCF, 0x00, 0x00, 0x00, 0x01});  // mov byte [rdi+0CFh], 1 (replaced)
    e.jmp(g + RVA_POSE_PICK + sizeof(B_POSE_PICK));

    // body pose controller with no table (rcx controller, rdx request): give the player's prone aim the rifle's table
    align();
    g_stub.noTable = e.here();
    e.sharedR11();
    e.cmpWithField(RDX, SH(request));
    uint8_t* t1 = e.jccFwd(JNE);
    e.bytes({0x48, 0x83, 0xB9, 0xA0, 0x00, 0x00, 0x00, 0x00});  // cmp qword [rcx+0A0h], 0
    uint8_t* t2 = e.jccFwd(JNE);
    e.r10FromField(SH(poseTable));
    e.bytes({0x4D, 0x85, 0xD2});
    uint8_t* t3 = e.jccFwd(JE);
    e.bytes({0x81, 0xBA, 0xE8, 0x00, 0x00, 0x00}), e.d32(WS_AIM);
    uint8_t* giveT = e.jccFwd(JE);
    e.bytes({0x81, 0xBA, 0xF0, 0x00, 0x00, 0x00}), e.d32(WS_AIM);
    uint8_t* t4 = e.jccFwd(JNE);
    e.bind(giveT);
    e.bytes({0x4C, 0x89, 0x91, 0xA0, 0x00, 0x00, 0x00});  // mov [rcx+0A0h], r10
    e.storeField(RCX, SH(tableGivenTo));
    e.countField(SH(tablesGiven));
    for (uint8_t* d : {t1, t2, t3, t4}) e.bind(d);
    e.bytes({0x48, 0x83, 0xB9, 0xA0, 0x00, 0x00, 0x00, 0x00});  // replaced: cmp qword [rcx+0A0h], 0
    e.bytes({0x48, 0x89, 0xD6});                                // replaced: mov rsi, rdx
    e.jmp(g + RVA_NO_TABLE + sizeof(B_NO_TABLE));

    if (e.p > g_page + 0x1000) LOG("internal: the stubs overran their page");  // can't happen with this code
    FlushInstructionCache(GetCurrentProcess(), g_page, 0x1000);
}

// A patch of ours, put back only while our bytes are still there.
struct Placed {
    vf::Patch patch;
    uint8_t ours[16] = {};
    const char* what = "";
    bool on() const { return patch.applied; }
};

bool place(Placed& pl, const char* what, uint64_t off, const uint8_t* bytes, size_t n, const uint8_t* expect) {
    pl.what = what;
    if (n > sizeof(pl.ours) || !pl.patch.apply(off, bytes, n, expect)) return false;
    memcpy(pl.ours, bytes, n);
    return true;
}

bool placeJump(Placed& pl, const char* what, uint64_t off, uint64_t stub, const uint8_t* expect, size_t n) {
    const uint64_t site = vf::gameBase() + off;
    if (!reaches(site + 5, stub) || n < 5) return false;
    uint8_t b[16];
    memset(b, 0x90, sizeof(b));
    b[0] = 0xE9;
    const int32_t r = int32_t(int64_t(stub) - int64_t(site + 5));
    memcpy(b + 1, &r, 4);
    return place(pl, what, off, b, n, expect);
}

// A call in the game's code sent to our stub instead of `fn`.
bool placeCall(Placed& pl, const char* what, uint64_t callOff, uint64_t fnOff, uint64_t stub) {
    const uint64_t site = vf::gameBase() + callOff;
    const uint64_t fn = vf::gameBase() + fnOff;
    if (!reaches(site + 5, stub)) return false;
    uint8_t want[5] = {0xE8}, mine[5] = {0xE8};
    const int32_t rw = int32_t(int64_t(fn) - int64_t(site + 5)), rm = int32_t(int64_t(stub) - int64_t(site + 5));
    memcpy(want + 1, &rw, 4);
    memcpy(mine + 1, &rm, 4);
    return place(pl, what, callOff, mine, 5, want);
}

void unplace(Placed& pl) {
    if (!pl.on()) return;
    if (vf::bytesAre(pl.patch.offset, pl.ours, pl.patch.size)) {
        pl.patch.restore();
    } else {
        LOG("%s: +%08llX was changed by something else since; left as it is", pl.what, (unsigned long long)pl.patch.offset);
        pl.patch.applied = false;
    }
}

enum PlaceId {
    P_HOLD_DONE, P_STILL, P_STARTSTOP, P_PLAYERSTATE, P_ON_PROP, P_SPOT, P_LABEL,
    P_KEEP_STANCE, P_REFUSAL0, P_REFUSAL1, P_REFUSAL2,
    P_SELECTOR, P_WALK, P_POSE_PICK, P_NO_TABLE, P_COUNT
};
Placed g_pl[P_COUNT];

void placeHoldCrouch() {
    const uint64_t g = vf::gameBase();
    const uint64_t slotOff = RVA_PROMPT_TABLE + 8ull * PROMPT_FIRED_ENTRY;
    const uint64_t original = g + RVA_PROMPT_FIRED;
    uint8_t want[8], mine[8];
    memcpy(want, &original, 8);
    memcpy(mine, &g_stub.holdDone, 8);
    if (!vf::bytesAre(RVA_PROMPT_FIRED, B_PROMPT_FIRED, sizeof(B_PROMPT_FIRED)) ||
        !place(g_pl[P_HOLD_DONE], "hold crouch", slotOff, mine, 8, want)) {
        LOG("hold crouch: the game's crouch-hold prompt isn't the expected code; there's no way to lie down");
        return;
    }
    if (!placeCall(g_pl[P_STILL], "standing-still rule", RVA_CALL_STILL, RVA_FN_STILL, g_stub.still))
        LOG("hold crouch: the standing-still rule isn't the expected code, left to the game");
    if (!placeCall(g_pl[P_STARTSTOP], "start/stop rule", RVA_CALL_STARTSTOP, RVA_FN_STARTSTOP, g_stub.startStop))
        LOG("hold crouch: the start/stop rule isn't the expected code, left to the game");
    if (!placeCall(g_pl[P_PLAYERSTATE], "player state rule", RVA_CALL_PLAYERSTATE, RVA_FN_PLAYERSTATE, g_stub.playerState))
        LOG("hold crouch: the player state rule isn't the expected code, left to the game (no prone from a run)");
    const uint8_t nops[6] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    if (!place(g_pl[P_ON_PROP], "prop/vehicle rule", RVA_ON_PROP, nops, 6, B_ON_PROP))
        LOG("hold crouch: the prop/vehicle rule isn't the expected code, left to the game");
    if (!vf::bytesAre(RVA_SPOT, B_SPOT, sizeof(B_SPOT)) ||
        !place(g_pl[P_SPOT], "resting spot rule", RVA_SPOT + 7, nops, 2, B_SPOT + 7))
        LOG("hold crouch: the resting spot rule isn't the expected code, left to the game");
    if (!placeJump(g_pl[P_LABEL], "prompt label", RVA_LABEL, g_stub.label, B_LABEL, 5))
        LOG("hold crouch: the label code isn't the expected code; the prompt keeps the game's word");
    LOG("hold crouch: holding crouch lies down (the game's rest is off while this fix is on)");
}

void placeAim() {
    // all three refusals or none: half of them would refuse the aim at random moments
    const uint8_t nops[6] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    bool all = true;
    for (int i = 0; i < 3 && all; ++i)
        all = place(g_pl[P_REFUSAL0 + i], "aim refusal", kRefusals[i].rva, nops, 6, kRefusals[i].code);
    if (!all) {
        for (int i = 0; i < 3; ++i) unplace(g_pl[P_REFUSAL0 + i]);
        LOG("aim: the weapon-use refusals aren't the expected code; no aiming while prone");
        return;
    }
    // the selector first: the other stubs act on what it notes
    const bool sel = placeJump(g_pl[P_SELECTOR], "aim selector", RVA_SELECTOR, g_stub.selector, B_SELECTOR, 7);
    const bool walk = sel && placeJump(g_pl[P_WALK], "aim tree", RVA_WALK, g_stub.walk, B_WALK, sizeof(B_WALK));
    const bool pick = walk && placeJump(g_pl[P_POSE_PICK], "pose pick", RVA_POSE_PICK, g_stub.posePick, B_POSE_PICK,
                                        sizeof(B_POSE_PICK));
    const bool table = walk && placeJump(g_pl[P_NO_TABLE], "pose table", RVA_NO_TABLE, g_stub.noTable, B_NO_TABLE,
                                         sizeof(B_NO_TABLE));
    if (sel && !walk) unplace(g_pl[P_SELECTOR]);
    LOG("aim: %s%s%s", walk ? "prone aim on" : "the aim tree isn't the expected code; aiming while prone has no pose",
        walk && !pick ? ", but no reload side lock" : "", walk && !table ? ", but the handgun aim stops partway right" : "");
}

// ---- prone aim definitions -------------------------------------------------------------------------------------------
// Built once from entries that exist in the game's data; never freed (the game keeps pointing at them).
// Definition, 0x30: type, name, entry list, count | room << 16, blend list, blend count.
// Entry, 0x38: type, +8 pose, +0xC intro (set, item), +0x14 limits, +0x1C extra, +0x28 pose (set, item), +0x30 sweep.
struct HashPair {
    uint32_t set, item;
};
struct AimEntry {
    uint64_t type;
    uint32_t pose;
    HashPair intro, limits, extra;
    uint32_t pad;
    HashPair poseRef, sweep;
};
static_assert(sizeof(AimEntry) == 0x38, "aim entry");
static_assert(offsetof(AimEntry, intro) == 0x0C && offsetof(AimEntry, limits) == 0x14, "aim entry");
static_assert(offsetof(AimEntry, poseRef) == 0x28 && offsetof(AimEntry, sweep) == 0x30, "aim entry");

struct AimData {
    uint64_t longDef[6];
    uint64_t shortDef[6];
    uint64_t longList[2];
    uint64_t shortList[1];
    AimEntry longEntries[2];
    AimEntry handgunInUse;
    AimEntry handgunChest, handgunRaised;
};
AimData* g_aim = nullptr;
int g_handgunStyle = 0;  // 0 chest-down, 1 raised on the side

bool typeWordOk(uint64_t off) {
    const uint64_t g = vf::gameBase();
    uint64_t first = 0;
    if (!memOk(reinterpret_cast<void*>(g + off), 8)) return false;
    memcpy(&first, reinterpret_cast<void*>(g + off), 8);
    return first >= g + 0x1000 && first < g + 0x5F40000;
}

void buildAimData() {
    static bool tried = false;
    if (g_aim || tried) return;
    tried = true;
    if (!typeWordOk(RVA_DEF_TYPE) || !typeWordOk(RVA_ENTRY_TYPE)) {
        LOG("aim: the aim data types aren't where this build has them; no prone aim definitions");
        return;
    }
    auto* d = static_cast<AimData*>(VirtualAlloc(nullptr, sizeof(AimData), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!d) return;
    const uint64_t g = vf::gameBase();
    const uint64_t et = g + RVA_ENTRY_TYPE, dt = g + RVA_DEF_TYPE;
    const HashPair limits{0xF64EC6FEu, 0x81946E07u}, none{0, 0};
    d->longEntries[0] = {et, 0x5C7759F3u, {0x30B75C70u, 0x243C2D87u}, limits, none, 0,
                         {SET_RIFLE_PRONE, 0x5C7759F3u}, {0xF64EC6FEu, 0x12DC1F91u}};
    d->longEntries[1] = {et, 0xA4B5F85Du, {0x30B75C70u, 0xED153FFBu}, limits, none, 0,
                         {SET_RIFLE_PRONE, 0xA4B5F85Du}, {0xF64EC6FEu, 0xD6373976u}};
    d->handgunChest = {et, 0x5C7759F3u, {0x59D562E0u, 0xCBBDF588u}, limits, none, 0,
                       {SET_RIFLE_PRONE, 0x5C7759F3u}, {0x6BFDB276u, 0x67CA466Du}};
    d->handgunRaised = {et, 0xCDC8C228u, {0x8D985375u, 0xFA8FA4E3u}, {0x8D985375u, 0xD33AD1F6u},
                        {0xAC9E7E35u, 0x99EB4537u}, 0, {0x3BEFED58u, 0xCDC8C228u}, {0x8D985375u, 0xFF1F07D7u}};
    d->handgunInUse = g_handgunStyle ? d->handgunRaised : d->handgunChest;
    d->longList[0] = uint64_t(&d->longEntries[0]);
    d->longList[1] = uint64_t(&d->longEntries[1]);
    d->shortList[0] = uint64_t(&d->handgunInUse);
    const uint64_t longDef[6] = {dt, 0x56465031ull, uint64_t(d->longList), 2 | (2 << 16), 0, 0};
    const uint64_t shortDef[6] = {dt, 0x56465032ull, uint64_t(d->shortList), 1 | (1 << 16), 0, 0};
    memcpy(d->longDef, longDef, sizeof(longDef));
    memcpy(d->shortDef, shortDef, sizeof(shortDef));
    g_aim = d;
    LOG("aim: prone aim definitions built");
}

// The rifle's prone pose table or body pose: an object with the given type word and id, inside one of the arrays of
// pose set C686A03F (or pointed to from one). Sets are listed at the registry: sorted {id, set} pairs at +0x128, count
// (u16) at +0x130.
uint64_t findInRiflePoseSet(uint64_t typeOff, uint32_t id) {
    const uint64_t g = vf::gameBase();
    const uint64_t type = g + typeOff;
    const void* regAt = reinterpret_cast<void*>(g + RVA_POSE_SETS);
    if (!memOk(regAt, 8)) return 0;
    const uint64_t reg = at<uint64_t>(regAt, 0);
    if (!memOk(reinterpret_cast<void*>(reg + 0x128), 0x10)) return 0;
    const uint64_t list = at<uint64_t>(reinterpret_cast<void*>(reg), 0x128);
    const uint32_t count = at<uint16_t>(reinterpret_cast<void*>(reg), 0x130);
    if (!count || !memOk(reinterpret_cast<void*>(list), count * 16ull)) return 0;
    auto matches = [&](uint64_t p) {
        return (p & 7) == 0 && memOk(reinterpret_cast<void*>(p), 0x10) && at<uint64_t>(reinterpret_cast<void*>(p), 0) == type &&
               at<uint32_t>(reinterpret_cast<void*>(p), 8) == id;
    };
    for (uint32_t i = 0; i < count; ++i) {
        const auto* item = reinterpret_cast<const uint8_t*>(list + i * 16ull);
        if (at<uint32_t>(item, 0) != SET_RIFLE_PRONE) continue;
        const uint64_t set = at<uint64_t>(item, 8);
        if (!memOk(reinterpret_cast<void*>(set), 0x400)) return 0;
        for (uint64_t off = 0; off < 0x400; off += 8) {
            const uint64_t arr = at<uint64_t>(reinterpret_cast<void*>(set), off);
            if ((arr & 7) || !memOk(reinterpret_cast<void*>(arr), 8)) continue;
            for (uint64_t k = 0; k < 4096; ++k) {
                const uint64_t p = arr + k * 8;
                if ((p & 0xFFF) == 0 && !memOk(reinterpret_cast<void*>(p), 8)) break;
                if (matches(p)) return p;
                const uint64_t q = at<uint64_t>(reinterpret_cast<void*>(p), 0);
                if (q > 0x10000 && matches(q)) return q;
            }
        }
        return 0;
    }
    return 0;
}

// ---- raw input: the learned crouch button, the fire button --------------------------------------------------------------
// While prone the game may not report crouch, so the key or pad button behind it is learned from taps the game does see
// and read directly while prone. Pads come from VODKA's own SDL3 (what the game reads), XInput when SDL3 has none.
struct PadState {
    DWORD packet;
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, PadState*);
using SdlGamepadsFn = uint32_t* (*)(int*);
using SdlFromIdFn = void* (*)(uint32_t);
using SdlButtonFn = bool (*)(void*, int);
using SdlAxisFn = int16_t (*)(void*, int);
using SdlFreeFn = void (*)(void*);

struct Pads {
    bool loaded = false;
    XInputGetStateFn xinput = nullptr;
    SdlGamepadsFn list = nullptr;
    SdlFromIdFn byId = nullptr;
    SdlButtonFn button = nullptr;
    SdlAxisFn axis = nullptr;
    SdlFreeFn release = nullptr;
    uint32_t ids[4] = {};
    int count = 0;
    uint64_t listedAt = 0;
    uint32_t ownId = 0;  // our virtual pad, never read as a player's pad
} g_pads;

template <typename F>
F sdlFn(const char* name) {
    HMODULE m = GetModuleHandleA("SDL3.dll");
    return m ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name))) : nullptr;
}

void loadPads() {
    if (g_pads.loaded) return;
    g_pads.loaded = true;
    g_pads.list = sdlFn<SdlGamepadsFn>("SDL_GetGamepads");
    g_pads.byId = sdlFn<SdlFromIdFn>("SDL_GetGamepadFromID");
    g_pads.button = sdlFn<SdlButtonFn>("SDL_GetGamepadButton");
    g_pads.axis = sdlFn<SdlAxisFn>("SDL_GetGamepadAxis");
    g_pads.release = sdlFn<SdlFreeFn>("SDL_free");
    if (!g_pads.byId || !g_pads.button || !g_pads.axis || !g_pads.release) g_pads.list = nullptr;
    HMODULE x = LoadLibraryA("xinput1_4.dll");
    if (!x) x = LoadLibraryA("xinput1_3.dll");
    if (x) g_pads.xinput = reinterpret_cast<XInputGetStateFn>(reinterpret_cast<void*>(GetProcAddress(x, "XInputGetState")));
    LOG("pads: SDL3 %s, XInput %s", g_pads.list ? "found" : "not found", g_pads.xinput ? "found" : "not found");
}

void relistPads() {
    const uint64_t now = nowMs();
    if (!g_pads.list || (g_pads.listedAt && now - g_pads.listedAt < 1000)) return;
    g_pads.listedAt = now;
    int n = 0;
    uint32_t* ids = g_pads.list(&n);
    g_pads.count = 0;
    for (int i = 0; ids && i < n && g_pads.count < 4; ++i)
        if (ids[i] != g_pads.ownId) g_pads.ids[g_pads.count++] = ids[i];
    if (ids) g_pads.release(ids);
}

// Pad 0..3 in XInput's layout.
bool readPad(int i, PadState& out) {
    loadPads();
    relistPads();
    out = {};
    if (g_pads.count > 0) {
        if (i >= g_pads.count) return false;
        void* pad = g_pads.byId(g_pads.ids[i]);
        if (!pad) return false;
        // SDL button order -> XInput bit: A B X Y, back, guide, start, LS, RS, LB, RB, d-pad up down left right
        static const WORD bit[15] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0020, 0, 0x0010, 0x0040,
                                     0x0080, 0x0100, 0x0200, 0x0001, 0x0002, 0x0004, 0x0008};
        for (int b = 0; b < 15; ++b)
            if (bit[b] && g_pads.button(pad, b)) out.buttons |= bit[b];
        auto trig = [&](int axis) {
            const int v = g_pads.axis(pad, axis);
            return BYTE((v > 0 ? v : 0) * 255 / 32767);
        };
        out.lt = trig(4);
        out.rt = trig(5);
        return true;
    }
    // XInput on an empty slot is slow (milliseconds), so a slot that had no pad is only asked again once a second.
    if (!g_pads.xinput || i < 0 || i > 3) return false;
    static uint64_t emptyUntil[4] = {};
    const uint64_t now = nowMs();
    if (emptyUntil[i] && now < emptyUntil[i]) return false;
    if (g_pads.xinput(DWORD(i), &out) == 0) {
        emptyUntil[i] = 0;
        return true;
    }
    out = {};
    emptyUntil[i] = now + 1000;
    return false;
}

// Ticks each key / pad button has been down (255 = up).
uint8_t g_keyAge[256];
uint8_t g_padAge[4][16];
bool g_agesReady = false;
int g_crouchKey = 0, g_crouchPad = -1, g_crouchBit = -1;

uint8_t older(uint8_t a, bool down) { return uint8_t(!down ? 255 : a == 255 ? 0 : a < 254 ? a + 1 : 254); }

void ageInputs() {
    if (!g_agesReady) {
        memset(g_keyAge, 255, sizeof(g_keyAge));
        memset(g_padAge, 255, sizeof(g_padAge));
        g_agesReady = true;
    }
    for (int vk = 1; vk < 256; ++vk) {
        if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU) continue;  // left/right ones are tracked
        g_keyAge[vk] = older(g_keyAge[vk], (GetAsyncKeyState(vk) & 0x8000) != 0);
    }
    for (int p = 0; p < 4; ++p) {
        PadState s{};
        const WORD btn = readPad(p, s) ? s.buttons : 0;
        for (int b = 0; b < 16; ++b) g_padAge[p][b] = older(g_padAge[p][b], ((btn >> b) & 1) != 0);
    }
}

// A crouch tap the game saw: whatever went down in the last few ticks is the crouch button.
void learnCrouch() {
    int best = 255, key = 0, pad = -1, bit = -1;
    for (int vk = 1; vk < 256; ++vk)
        if (vk != VK_LBUTTON && vk != VK_RBUTTON && g_keyAge[vk] <= 4 && g_keyAge[vk] < best) best = g_keyAge[vk], key = vk;
    for (int p = 0; p < 4; ++p)
        for (int b = 0; b < 16; ++b)
            if (g_padAge[p][b] <= 4 && g_padAge[p][b] < best) best = g_padAge[p][b], key = 0, pad = p, bit = b;
    if (key && key != g_crouchKey) {
        g_crouchKey = key;
        EVT("crouch is key 0x%02X", key);
    } else if (pad >= 0 && (pad != g_crouchPad || bit != g_crouchBit)) {
        g_crouchPad = pad;
        g_crouchBit = bit;
        EVT("crouch is pad %d button bit %d", pad, bit);
    }
}

bool crouchHeldRaw() {
    return (g_crouchKey && g_keyAge[g_crouchKey] != 255) || (g_crouchPad >= 0 && g_padAge[g_crouchPad][g_crouchBit] != 255);
}

// ---- the shot without aim ------------------------------------------------------------------------------------------------
// Firing without aim uses a weapon state with no prone poses, so in prone the attack control stays off, aim is pressed
// for the player and a real press is sent once the aim has been up for ShotDelay: a mouse click (an injected attack
// never fires), or on a controller a right-trigger press on a small virtual pad attached to VODKA's SDL3, so the game
// stays on the controller.
struct VirtualPadDesc {  // SDL_VirtualJoystickDesc, SDL3 x64
    uint32_t version;
    uint16_t type, pad0, vendor, product, axes, buttons, balls, hats, touchpads, sensors, pad1[2];
    uint32_t buttonMask, axisMask;
    const char* name;
    const void* touchpadDescs;
    const void* sensorDescs;
    void* userdata;
    void* callbacks[8];
};
static_assert(sizeof(VirtualPadDesc) == 136, "SDL_VirtualJoystickDesc");
using SdlWasInitFn = uint32_t (*)(uint32_t);
using SdlAttachFn = uint32_t (*)(const VirtualPadDesc*);
using SdlDetachFn = bool (*)(uint32_t);
using SdlOpenFn = void* (*)(uint32_t);
using SdlCloseFn = void (*)(void*);
using SdlSetAxisFn = bool (*)(void*, int, int16_t);
constexpr int kAxisLT = 4, kAxisRT = 5;
constexpr int16_t kTriggerUp = -32768, kTriggerDown = 32767;

struct Clicks {
    bool mouseDown = false;
    uint64_t mouseUpAt = 0;
    void* vpad = nullptr;
    bool vpadFailed = false;
    bool triggerDown = false;
    uint64_t triggerUpAt = 0;
} g_clk;

void mouseButton(bool down) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    SendInput(1, &in, sizeof(in));
    g_clk.mouseDown = down;
}

void trigger(bool down) {
    auto setAxis = sdlFn<SdlSetAxisFn>("SDL_SetJoystickVirtualAxis");
    if (g_clk.vpad && setAxis) setAxis(g_clk.vpad, kAxisRT, down ? kTriggerDown : kTriggerUp);
    g_clk.triggerDown = down;
}

bool virtualPad() {
    if (g_clk.vpad || g_clk.vpadFailed) return g_clk.vpad != nullptr;
    g_clk.vpadFailed = true;
    auto wasInit = sdlFn<SdlWasInitFn>("SDL_WasInit");
    auto attach = sdlFn<SdlAttachFn>("SDL_AttachVirtualJoystick");
    auto open = sdlFn<SdlOpenFn>("SDL_OpenJoystick");
    auto detach = sdlFn<SdlDetachFn>("SDL_DetachVirtualJoystick");
    if (!wasInit || !attach || !open || !detach || !(wasInit(0x2000) & 0x2000)) {
        LOG("shot: no virtual pads in this SDL3; a controller shot is sent as a mouse click");
        return false;
    }
    VirtualPadDesc d{};
    d.version = sizeof(d);
    d.type = 1;  // gamepad
    d.vendor = 0x045E;
    d.product = 0x028E;
    d.axes = 6;
    d.buttons = 15;
    d.name = "ViceFixes shot";
    const uint32_t id = attach(&d);
    void* pad = id ? open(id) : nullptr;
    if (!pad) {
        if (id) detach(id);
        LOG("shot: the virtual pad couldn't be attached; a controller shot is sent as a mouse click");
        return false;
    }
    g_pads.ownId = id;
    g_pads.listedAt = 0;
    g_clk.vpad = pad;
    g_clk.vpadFailed = false;
    if (auto setAxis = sdlFn<SdlSetAxisFn>("SDL_SetJoystickVirtualAxis")) {  // a new trigger sits half pressed
        setAxis(pad, kAxisLT, kTriggerUp);
        setAxis(pad, kAxisRT, kTriggerUp);
    }
    EVT("shot: virtual pad attached");
    return true;
}

void dropVirtualPad() {
    if (!g_clk.vpad) return;
    if (g_clk.triggerDown) trigger(false);
    if (auto close = sdlFn<SdlCloseFn>("SDL_CloseJoystick")) close(g_clk.vpad);
    if (auto detach = sdlFn<SdlDetachFn>("SDL_DetachVirtualJoystick")) detach(g_pads.ownId);
    g_clk.vpad = nullptr;
    g_pads.ownId = 0;
    g_pads.listedAt = 0;
}

void releaseClicks() {
    const uint64_t now = nowMs();
    if (g_clk.mouseDown && (now >= g_clk.mouseUpAt || !gameInFront())) mouseButton(false);
    if (g_clk.triggerDown && now >= g_clk.triggerUpAt) trigger(false);
}

enum class FireFrom { None, Mouse, Pad };

FireFrom fireHeld() {
    if (gameInFront() && !g_clk.mouseDown && nowMs() - g_clk.mouseUpAt > 60 && (GetAsyncKeyState(VK_LBUTTON) & 0x8000))
        return FireFrom::Mouse;
    for (int p = 0; p < 4; ++p) {
        PadState s{};
        if (readPad(p, s) && s.rt > 40) return FireFrom::Pad;
    }
    return FireFrom::None;
}

// ---- transitions ---------------------------------------------------------------------------------------------------------
enum Move { DOWN_STILL, DOWN_CROUCH, DOWN_WALK, DOWN_CROUCH_WALK, DOWN_RUN,
            UP_STAND, UP_WALK, UP_RUN, UP_CROUCH, UP_CROUCH_WALK, UP_CROUCH_RUN, MOVE_COUNT };

struct MoveInfo {
    const char* label;
    const char* dict;  // after gameplay@locomotion@male_generic@normal@prone@transition@
    const char* clip;
    uint32_t endState;
    float Settings::*rate;
};
const MoveInfo kMoves[MOVE_COUNT] = {
    {"get down", "on_foot_to_prone", "idle_transition", MS_PRONE_IDLE, &Settings::downStill},
    {"get down from crouch", "crouch_to_prone", "idle_transition", MS_PRONE_IDLE, &Settings::downStill},
    {"get down walking", "walk_to_prone_walk", "transition_l", MS_PRONE_WALK, &Settings::downWalk},
    {"get down crouch-walking", "crouch_walk_to_prone_walk", "transition_l", MS_PRONE_WALK, &Settings::downWalk},
    {"get down running", "run_to_prone_run", "transition_l", MS_PRONE_RUN, &Settings::downRun},
    {"up to standing", "prone_to_on_foot", "idle_transition", MS_IDLE, &Settings::upStill},
    {"crawl up to walk", "prone_walk_to_walk", "transition_l", MS_WALK, &Settings::upWalk},
    {"fast crawl up to run", "prone_run_to_run", "transition_l", MS_RUN, &Settings::upRun},
    {"up to crouch", "prone_to_crouch", "idle_transition", MS_CROUCH_IDLE, &Settings::upStill},
    {"crawl up to crouch-walk", "prone_walk_to_crouch_walk", "transition_l", MS_CROUCH_WALK, &Settings::upWalk},
    {"fast crawl up to crouch-run", "prone_run_to_crouch_run", "transition_l", MS_CROUCH_RUN, &Settings::upRun},
};
uint32_t g_dictHash[MOVE_COUNT], g_clipHash[MOVE_COUNT];

void hashMoves() {
    for (int i = 0; i < MOVE_COUNT; ++i) {
        char dict[160];
        snprintf(dict, sizeof(dict), "gameplay@locomotion@male_generic@normal@prone@transition@%s", kMoves[i].dict);
        g_dictHash[i] = joaat(dict);
        g_clipHash[i] = joaat(kMoves[i].clip);
    }
}

bool dictReady(int m) {
    Native r;
    r.arg(g_dictHash[m]);
    r.call(N_REQUEST_DICT);
    Native h;
    h.arg(g_dictHash[m]);
    return h.call(N_DICT_LOADED) && h.retBool();
}

// PLAY_ENTITY_SCRIPTED_ANIM's parameter block, filled the way the game's scripts fill it. Static: the game may read it
// after the call returns.
alignas(16) uint8_t g_animBlock[0x90];

template <typename T>
void put(size_t off, T v) {
    memcpy(g_animBlock + off, &v, sizeof(T));
}

void playMove(const Entity& ped, int m, float blendIn, float rate, float startPhase) {
    memset(g_animBlock, 0, sizeof(g_animBlock));
    put<uint32_t>(0x08, g_dictHash[m]);
    put<uint32_t>(0x0C, g_clipHash[m]);
    put<float>(0x10, startPhase);
    put<float>(0x14, rate);
    put<float>(0x18, 1.0f);       // weight
    put<float>(0x20, blendIn);
    put<float>(0x24, 0.25f);      // blend out
    put<int32_t>(0x28, -1);       // duration
    put<uint64_t>(0x40, 1);       // secondary layer (what the game uses for the player)
    put<float>(0x50, -1.0f);
    Native n;
    n.arg(ped).arg(uint64_t(g_animBlock));
    n.call(N_PLAY_SCRIPTED);
}

bool movePlaying(const Entity& ped, int m) {
    Native n;
    n.arg(ped).arg(g_dictHash[m]).arg(g_clipHash[m]).arg(3);
    return n.call(N_PLAYING_ANIM) && n.retBool();
}

float movePhase(const Entity& ped, int m) {
    Native n;
    n.arg(ped).arg(g_dictHash[m]).arg(g_clipHash[m]);
    return n.call(N_ANIM_TIME) ? n.retFloat() : -1.0f;
}

void stopMove(const Entity& ped, int m) {
    Native n;
    n.arg(ped).arg(g_dictHash[m]).arg(g_clipHash[m]).arg(-4.0f);  // a quarter-second blend out
    n.call(N_STOP_ANIM);
}

void stopSecondary(const Entity& ped) {
    Native n;
    n.arg(ped).arg(uint64_t(0)).arg(true);
    n.call(N_STOP_PLAYBACK);
}

struct Job {
    bool on = false, playing = false, switched = false;
    int move = 0;
    float rate = 1.0f, blendIn = 0.0f, startPhase = 0.0f;
    uint64_t since = 0;
    int stillTicks = 0;
};
Job g_job;
bool g_prone = false;  // lying down by our doing, not yet up

void beginMove(const Entity& ped, int m, float blendIn, float startPhase = 0.0f) {
    if (g_job.on) stopMove(ped, g_job.move);
    g_job = Job{};
    g_job.on = true;
    g_job.move = m;
    g_job.rate = g_set.*(kMoves[m].rate);
    g_job.blendIn = blendIn;
    g_job.startPhase = startPhase;
    g_job.since = nowMs();
    EVT("%s: waiting for its clip", kMoves[m].label);
}

void endMove(const Entity& ped, const char* why) {
    const int m = g_job.move;
    if (g_job.switched) {
        stopMove(ped, m);
        stopSecondary(ped);
    } else {
        forceMotionState(ped, kMoves[m].endState);
        stopMove(ped, m);
    }
    EVT("%s: done (%s)", kMoves[m].label, why);
    g_job.on = false;
}

void stepJob(const Entity& ped, uint8_t* pp, uint8_t* mo) {
    if (!g_job.on) return;
    const int m = g_job.move;
    const uint64_t age = nowMs() - g_job.since;
    if (!g_job.playing) {
        if (!dictReady(m)) {
            if (age > 4000) {
                LOG("%s: its clip dictionary didn't load in 4 s", kMoves[m].label);
                g_job.on = false;
            }
            return;
        }
        playMove(ped, m, g_job.blendIn, g_job.rate, g_job.startPhase);
        g_job.playing = true;
        // the stance changes in the same tick the clip starts: later cuts the clip off, sooner shows the target pose
        g_job.switched = setStance(pp, mo, kMoves[m].endState, 0.0f) || forceMotionState(ped, kMoves[m].endState);
        if (!g_job.switched) LOG("%s: the stance couldn't be changed under the clip", kMoves[m].label);
        g_job.since = nowMs();
        return;
    }
    const float phase = movePhase(ped, m);
    const uint32_t end = kMoves[m].endState;
    const bool intoCrawl = end == MS_PRONE_WALK || end == MS_PRONE_RUN;
    const bool upMoving = end == MS_WALK || end == MS_RUN || end == MS_CROUCH_WALK || end == MS_CROUCH_RUN;
    // movement let go during a moving transition: a get-down hands over to the prone locomotion; a get-up still rising
    // (before 60 %) finishes as the still get-up from the matching point (upright at ~85 %), later ones hand over
    if ((intoCrawl || upMoving) && g_job.switched && age > 150 && !steering()) {
        if (++g_job.stillTicks < 3) return;
        if (upMoving && phase < 0.6f) {
            const bool standing = end == MS_WALK || end == MS_RUN;
            const float from = phase / 0.6f * 0.85f;
            EVT("%s: movement let go at %.2f, finishing in place", kMoves[m].label, phase);
            beginMove(ped, standing ? UP_STAND : UP_CROUCH, 0.15f, from);
            return;
        }
        endMove(ped, "movement let go");
        return;
    }
    g_job.stillTicks = 0;
    if ((!movePlaying(ped, m) || phase >= 0.97f) && age > 300)
        endMove(ped, "clip ended");
    else if (age > 4000)
        endMove(ped, "4 s passed");
}

void lieDown(const Entity& ped, bool fromCrouch) {
    const float v = speedOf(ped);
    EVT("lying down at %.2f m/s%s", v, fromCrouch ? " from a crouch" : "");
    if (v >= g_set.runAbove)
        beginMove(ped, DOWN_RUN, 0.0f);
    else if (v >= g_set.walkAbove)
        beginMove(ped, fromCrouch ? DOWN_CROUCH_WALK : DOWN_WALK, 0.0f);
    else
        beginMove(ped, fromCrouch ? DOWN_CROUCH : DOWN_STILL, 0.0f);
    g_prone = true;
}

void getUp(const Entity& ped, bool standing) {
    const float v = speedOf(ped);
    // crawl and fast crawl both move at about 1 m/s; running/sprinting tells them apart
    const bool fast = pedQuery(N_RUNNING, ped) || pedQuery(N_SPRINTING, ped) || v >= 1.2f;
    const bool moving = v >= g_set.walkAbove * 0.5f;
    EVT("getting up to %s at %.2f m/s%s", standing ? "standing" : "crouch", v, fast ? " (fast)" : "");
    dictReady(standing ? UP_STAND : UP_CROUCH);  // loaded in case movement is let go mid get-up
    if (standing)
        beginMove(ped, fast ? UP_RUN : moving ? UP_WALK : UP_STAND, 0.0f);
    else
        beginMove(ped, fast ? UP_CROUCH_RUN : moving ? UP_CROUCH_WALK : UP_CROUCH, 0.0f);
    g_prone = false;
}

// ---- per-tick pieces -----------------------------------------------------------------------------------------------------
Entity g_ped;
uint32_t g_lastStance = 0;
bool g_duckWas = false, g_rawWas = false, g_styleWas = false, g_tookOver = false;
bool g_speedCapped = true;  // clears any cap once at start

void stepControls(const Entity& ped, uint8_t* mo) {
    const uint32_t stanceBefore = g_lastStance;
    g_lastStance = stanceNow(mo);
    ageInputs();
    const bool duck = controlQuery(N_PRESSED, C_DUCK);
    const bool gameTap = duck && !g_duckWas;
    g_duckWas = duck;
    if (gameTap && !g_prone) learnCrouch();
    const bool raw = crouchHeldRaw();
    const bool rawTap = raw && !g_rawWas;
    g_rawWas = raw;
    const bool tap = gameTap || (g_prone && rawTap);

    const bool possible = !g_prone && !g_job.on && canLieDown(ped);
    g_sh->mayLieDown = possible ? 1 : 0;
    const bool held = g_sh->holdDone != 0;
    g_sh->holdDone = 0;
    if (held && possible) {
        EVT("crouch held");
        lieDown(ped, stanceBefore == 1);
    }
    if (!g_prone || g_job.on) return;
    // our get-up buttons first; only then is a stance change read as the game ending prone (ragdoll, fall, water)
    if (controlQuery(N_JUST_PRESSED, C_JUMP)) {
        getUp(ped, true);
    } else if (tap) {
        getUp(ped, false);
    } else if (!canLieDown(ped) || g_lastStance != 2) {
        g_prone = false;
        EVT("the game ended prone");
    }
}

// Once the get-down is over, settle the stance record as the game's own: 2, 2, slot 0. Until then one slot still holds
// the old stance (a reload then picks the standing one), and slot byte 1 raises the camera.
void stepSettle(uint8_t* mo) {
    if (!g_prone || g_job.on || !mo) return;
    auto* s = reinterpret_cast<volatile uint32_t*>(mo + MO_STANCE);
    if (s[0] == 2 && s[1] == 2 && mo[MO_SLOT] == 0) return;
    if (s[0] != 2 && s[1] != 2) return;
    s[0] = 2;
    s[1] = 2;
    mo[MO_SLOT] = 0;
}

void stepAim(uint8_t* pp, uint8_t* mo) {
    if (!g_pl[P_WALK].on()) return;
    g_sh->ped = uint64_t(pp);
    if (g_prone) buildAimData();
    const bool styleDown = g_set.styleKey && gameInFront() && (GetAsyncKeyState(g_set.styleKey) & 0x8000);
    if (styleDown && !g_styleWas) {
        g_handgunStyle ^= 1;
        if (g_aim) g_aim->handgunInUse = g_handgunStyle ? g_aim->handgunRaised : g_aim->handgunChest;  // next aim
        EVT("handgun prone aim: %s", g_handgunStyle ? "raised on the side" : "chest-down");
    }
    g_styleWas = styleDown;
    g_sh->defLong = g_prone && g_aim ? uint64_t(g_aim->longDef) : 0;
    g_sh->defShort = g_prone && g_aim ? uint64_t(g_aim->shortDef) : 0;

    // reload side: while the request is in a reload state, the pose picked for that state is kept (a fresh state gets
    // 120 ms to pick first); prone reloads come as a left/right pair by camera yaw
    static uint32_t lockState = 0;
    static uint64_t stateSince = 0;
    uint8_t* rq = g_prone ? aimRequestOf(mo) : nullptr;
    g_sh->request = uint64_t(rq);
    const uint32_t ws = weaponState(rq);
    if (!rq || (ws != WS_RELOAD_PRONE && ws != WS_RELOAD)) {
        g_sh->keepReloadPose = 0;
        lockState = 0;
    } else if (ws != lockState) {
        g_sh->keepReloadPose = 0;
        lockState = ws;
        stateSince = nowMs();
    } else if (!g_sh->keepReloadPose && nowMs() - stateSince >= 120 && at<uint64_t>(rq, RQ_POSE)) {
        g_sh->keepReloadPose = 1;
        EVT("reload side kept");
    }

    // handgun body pose: the rifle's prone pose table and body pose, looked up once
    if (g_pl[P_NO_TABLE].on()) {
        static bool looked = false;
        static uint64_t table = 0, pose = 0;
        if (!looked) {
            looked = true;
            table = findInRiflePoseSet(RVA_POSE_TABLE_TYPE, ID_POSE_TABLE);
            pose = findInRiflePoseSet(RVA_BODY_POSE_TYPE, ID_BODY_POSE);
            if (!table || !pose) table = pose = 0;
            LOG("%s", table ? "aim: the rifle's prone pose table found for handguns"
                      : "aim: the rifle's prone pose table wasn't found; the handgun aim stops partway right");
        }
        g_sh->poseTable = g_prone ? table : 0;
        g_sh->bodyPose = g_prone ? pose : 0;
    }

    // one line per prone aim, 0.6 s after aim is pressed (detailed log only)
    if (g_set.detailed || vf::debugOn()) {
        static bool was = false;
        static uint64_t checkAt = 0;
        static uint32_t walks0 = 0, answered0 = 0;
        const bool aim = g_prone && controlQuery(N_PRESSED, C_AIM);
        if (aim && !was) checkAt = nowMs() + 600, walks0 = g_sh->walks, answered0 = g_sh->answered;
        was = aim;
        if (checkAt && nowMs() >= checkAt) {
            checkAt = 0;
            if (aim)
                vf::log(PRONE_ID, "prone aim: weapon state %08X, tree asked %u, answered %u, stance %u, selector %s", ws,
                        g_sh->walks - walks0, g_sh->answered - answered0, stanceNow(mo), g_sh->selector ? "known" : "unknown");
        }
    }
}

struct Fire {
    uint64_t keepUntil = 0, aimSince = 0, pendingSince = 0, pulseAt = 0;
    bool pending = false, active = false, wasDown = false, fromPad = false;
} g_fire;

void pressNextFrame(uint32_t control) {
    Native n;
    n.arg(0).arg(control).arg(1.0f);
    n.call(N_VALUE_NEXT_FRAME);
}

void stepFire(const Entity& ped, uint8_t* mo) {
    releaseClicks();
    if (!g_prone || g_job.on) {
        g_fire.keepUntil = g_fire.aimSince = 0;
        g_fire.pending = false;
        return;
    }
    const uint64_t now = nowMs();
    if (controlQuery(N_PRESSED, C_AIM) && now >= g_fire.keepUntil) {  // the player aims
        g_fire.pending = g_fire.active = false;
        g_fire.aimSince = 0;
        return;
    }
    if (weaponState(aimRequestOf(mo)) == WS_AIM) {
        if (!g_fire.aimSince) g_fire.aimSince = now;
    } else {
        g_fire.aimSince = 0;
    }
    const bool ready = g_fire.aimSince && now - g_fire.aimSince >= g_set.shotDelayMs;
    if (!ready) disableControl(C_ATTACK);
    const FireFrom from = fireHeld();
    const bool down = from != FireFrom::None;
    if (down && !g_fire.wasDown) {
        g_fire.pending = true;
        g_fire.pendingSince = now;
        g_fire.fromPad = from == FireFrom::Pad;
    }
    g_fire.wasDown = down;
    // one shot is owed per press until the ped shoots (the game refuses while the gun still swings round), at most 2.5 s
    if (g_fire.pending && (pedQuery(N_SHOOTING, ped) || now - g_fire.pendingSince > 2500)) g_fire.pending = false;
    if (down || g_fire.pending) g_fire.keepUntil = now + 900;
    if (now >= g_fire.keepUntil) {
        if (g_fire.active) EVT("shot without aim: aim let go");
        g_fire.pending = g_fire.active = false;
        return;
    }
    if (!g_fire.active) EVT("shot without aim: aiming for the player");
    g_fire.active = true;
    pressNextFrame(C_AIM);
    if (!g_fire.pending || !ready || down || now < g_fire.pulseAt) return;
    // a press that ended while the aim came up: a 70 ms press every 160 ms until the shot goes, on its own device
    if (g_fire.fromPad && virtualPad()) {
        if (!g_clk.triggerDown) {
            trigger(true);
            g_clk.triggerUpAt = now + 70;
            g_fire.pulseAt = now + 160;
        }
        return;
    }
    if (!g_clk.mouseDown && gameInFront()) {
        mouseButton(true);
        g_clk.mouseUpAt = now + 70;
        g_fire.pulseAt = now + 160;
    }
}

void capSpeed(const Entity& ped, float ratio) {
    Native n;
    n.arg(ped).arg(ratio);
    n.call(N_MAX_MBR);
    g_speedCapped = true;
}

void clearSpeedCap(const Entity& ped) {
    Native n;
    n.arg(ped);
    n.call(N_CLEAR_MAX_MBR);
    g_speedCapped = false;
}

// While a transition plays, the move speed is held to the speed the clip ends in (else the player keeps a run under it
// and slides); while prone, to a run (2), because sprinting prone only slides. No melee while prone (on a keyboard the
// reload key is also melee, and a kick stands the player up).
void stepGuard(const Entity& ped) {
    if (g_job.on) {
        disableControl(C_SPRINT);
        const uint32_t end = kMoves[g_job.move].endState;
        float ratio = 0.0f;
        if (end == MS_CROUCH_RUN) ratio = 2.0f * g_job.rate;
        else if (end == MS_CROUCH_WALK) ratio = 1.0f * g_job.rate;
        else if (end == MS_RUN || end == MS_PRONE_RUN) ratio = 2.0f;
        else if (end == MS_WALK || end == MS_PRONE_WALK) ratio = 1.0f;
        capSpeed(ped, ratio);
    } else if (g_prone) {
        capSpeed(ped, 2.0f);
    } else if (g_speedCapped) {
        clearSpeedCap(ped);
    }
    if (g_prone)
        for (uint32_t c : C_MELEE) disableControl(c);
}

void resetPlayerState() {
    g_job = Job{};
    g_prone = false;
    g_lastStance = 0;
    g_duckWas = g_rawWas = false;
    g_fire = Fire{};
}

bool tickBody() {
    const Entity ped = vf::playerPed();
    if (!ped.valid()) {
        g_sh->mayLieDown = 0;
        g_sh->keepProne = 0;
        return true;
    }
    if (ped != g_ped) {
        if (g_ped.valid()) EVT("player ped changed");
        g_ped = ped;
        resetPlayerState();
        g_tookOver = false;
    }
    uint8_t* pp = pedPointer(ped);
    uint8_t* mo = motionOf(pp);
    if (!g_tookOver) {  // switched on while already lying prone: carry on from there
        g_tookOver = true;
        if (!g_prone && stanceNow(mo) == 2) {
            g_prone = true;
            EVT("the player already lies prone; carrying on");
        }
    }
    stepControls(ped, mo);
    stepJob(ped, pp, mo);
    // hold: only while prone, only the player's component
    g_sh->motion = g_prone ? uint64_t(mo) : 0;
    g_sh->keepProne = g_prone && mo ? 1 : 0;
    stepAim(pp, mo);
    stepSettle(mo);
    stepFire(ped, mo);
    stepGuard(ped);
    return true;
}

int g_faults = 0;
bool g_idle = false;  // HoldCrouch=0: nothing placed, nothing done

bool tickGuarded() {
    __try {
        return tickBody();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void releaseAll() {
    if (g_clk.mouseDown) mouseButton(false);
    if (g_clk.triggerDown) trigger(false);
}

void tick(double dt) {
    (void)dt;
    if (g_idle || g_faults >= 3) return;
    if (!tickGuarded()) {
        ++g_faults;
        releaseAll();
        LOG("a fault in the tick (%d of 3)%s", g_faults, g_faults >= 3 ? "; paused until the fix is switched off and on" : "");
        resetPlayerState();
        if (g_sh) g_sh->keepProne = 0, g_sh->mayLieDown = 0;
    }
    vf::setPlayerProne(g_prone || g_job.on);
}

bool start() {
    readSettings();
    resetPlayerState();
    g_ped = Entity{};
    g_tookOver = false;
    g_faults = 0;
    g_speedCapped = true;
    g_idle = !g_set.holdCrouch;
    if (g_idle) {
        LOG("HoldCrouch=0: holding crouch rests as in the game, and there's no prone");
        return true;
    }
    if (!vf::gameBase()) {
        LOG("not game build 1.0.2.1; the fix can't run");
        return false;
    }
    if (!vf::bytesAre(RVA_PED_FROM_HANDLE + 0x0F, B_PED_FROM_HANDLE_AT_0F, sizeof(B_PED_FROM_HANDLE_AT_0F)) ||
        !vf::bytesAre(RVA_MOTION_FROM_ID + 0x0E, B_MOTION_FROM_ID_AT_0E, sizeof(B_MOTION_FROM_ID_AT_0E)) ||
        !vf::bytesAre(RVA_PICK_LOCOMOTION, B_PICK_LOCOMOTION, sizeof(B_PICK_LOCOMOTION))) {
        LOG("the game's stance code isn't what this build should have; the fix can't run");
        return false;
    }
    if (!pageNearGame()) {
        LOG("no memory near the game for the hooks; the fix can't run");
        return false;
    }
    g_sh = reinterpret_cast<Shared*>(g_page);
    memset(g_page, 0, sizeof(Shared));
    strcpy(g_sh->word, "Prone");
    hashMoves();
    writeStubs();

    if (!placeJump(g_pl[P_KEEP_STANCE], "stance hold", RVA_SET_STANCE, g_stub.keepStance, B_SET_STANCE,
                   sizeof(B_SET_STANCE)))
        LOG("stance hold: the stance setter isn't the expected code; the game may end prone when aiming");
    placeAim();
    placeHoldCrouch();
    LOG("ready: get down %.2f/%.2f/%.2f, get up %.2f/%.2f/%.2f, walking above %.2f m/s, running above %.2f m/s, "
        "shot delay %llu ms, handgun style key %s",
        g_set.downStill, g_set.downWalk, g_set.downRun, g_set.upStill, g_set.upWalk, g_set.upRun, g_set.walkAbove,
        g_set.runAbove, (unsigned long long)g_set.shotDelayMs, g_set.styleKey ? "set" : "none");
    return true;
}

void stopBody() {
    releaseAll();
    dropVirtualPad();
    const Entity ped = g_ped;
    if (ped.valid() && vf::exists(ped)) {
        if (g_job.on) stopMove(ped, g_job.move);
        if (g_prone) {  // nothing would get the player up again: stand up at once
            setStance(pedPointer(ped), motionOf(pedPointer(ped)), MS_IDLE, 0.0f);
            forceMotionState(ped, MS_IDLE);
            LOG("switched off while prone: standing the player up");
        }
        if (g_speedCapped) clearSpeedCap(ped);
    }
}

void stop() {
    if (g_sh) {
        g_sh->keepProne = 0;
        g_sh->mayLieDown = 0;
        g_sh->defLong = g_sh->defShort = 0;
        g_sh->poseTable = g_sh->bodyPose = 0;
        g_sh->request = 0;
        g_sh->keepReloadPose = 0;
    }
    __try {
        stopBody();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    vf::setPlayerProne(false);
    for (int i = P_COUNT - 1; i >= 0; --i) unplace(g_pl[i]);
    resetPlayerState();
    g_ped = Entity{};
}

}  // namespace
}  // namespace prone

VF_FIX(Prone) = {
    PRONE_ID,
    "Prone",
    "Hold crouch to lie down, crawl, aim and shoot while prone, with the game's own prone animations.",
    "0.2.0",
    true,
    "; 1 = holding crouch lies down (tapping still crouches). While prone, crouch gets up into a crouch and jump\r\n"
    "; gets up standing. The game's own rest (hold crouch standing still) isn't available while this is on.\r\n"
    "; 0 = the fix does nothing: holding crouch rests as in the game.\r\n"
    "HoldCrouch=1\r\n"
    "; Key that switches the prone handgun aim between chest-down and raised on the side (looks best behind low\r\n"
    "; cover). A-Z, 0-9, F1-F24, Numpad0-9, NumpadPlus/Minus/Star/Slash/Dot or 0x.. hex. Empty = off.\r\n"
    "HandgunStyle=\r\n"
    "; Animation speed of each get-down and get-up, 0.5 to 1.5 (1.0 = the game's own).\r\n"
    "GetDownStillSpeed=0.8\r\n"
    "GetDownWalkingSpeed=0.8\r\n"
    "GetDownRunningSpeed=0.8\r\n"
    "GetUpStillSpeed=0.8\r\n"
    "GetUpWalkingSpeed=0.8\r\n"
    "GetUpRunningSpeed=0.8\r\n"
    "; Above this speed (m/s, 0.1 to 3.0) getting down plays the walking animation.\r\n"
    "WalkTransitionAbove=0.4\r\n"
    "; Above this speed (m/s, 1.0 to 8.0) getting down plays the running animation.\r\n"
    "RunTransitionAbove=3.0\r\n"
    "; Firing without aiming while prone: wait (ms, 0 to 1000) after the aim is up before the shot.\r\n"
    "; Lower fires sooner but may show a standing pose for a moment.\r\n"
    "ShotDelay=150\r\n"
    "; 1 = write every get-down, get-up and prone aim to the log.\r\n"
    "DetailedLog=0\r\n",
    prone::start,
    prone::tick,
    prone::stop,
};
