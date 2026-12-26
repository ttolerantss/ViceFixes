// Prone: lets the player lie down and crawl with the game's own prone stance.
//
// GTA VI has a full prone stance next to standing and crouching: ped mode 2 on the locomotion component, with the
// motion states MotionState_Prone_Idle / _Walk / _Run and the prone get-down / get-up / crawl clips. Story scripts
// never put the player in it. This fix asks for it with the game's own stance native (_SET_PED_MODE_TYPE), reads it
// back with _GET_PED_MODE, and leaves the animation work (which transition, crawl speed, get-up) to the game.
// See NOTES.md for where every hash and number comes from.
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "vf.h"
#include "vf_internal.h"

#define PRONE_ID "Prone"
#define LOG(...) vf::log(PRONE_ID, __VA_ARGS__)
#define TRACE(...)                                          \
    do {                                                    \
        if (g_cfg.trace || vf::debugOn()) vf::log(PRONE_ID, __VA_ARGS__); \
    } while (0)

namespace prone {
namespace {

// ---- natives (GTA VI 1.0.2.1; cells as the handlers read them, see NOTES.md) -----------------------------------------
constexpr uint64_t kPlayerId = 0xBE0F39BFDF49C015ull;            // PLAYER_ID() -> int
constexpr uint64_t kIsPlayerControlOn = 0xBF3072E0CFFAE89Eull;   // (player) -> bool
constexpr uint64_t kIsPedOnFoot = 0x4C80A64DFE011982ull;         // (ped) -> bool
constexpr uint64_t kIsPedRagdoll = 0xA7E3A4AAB81B1688ull;        // (ped) -> bool
constexpr uint64_t kIsPedFalling = 0x0E3B205C046D5EFDull;        // (ped) -> bool
constexpr uint64_t kIsPedSwimming = 0xED6A4B3D621CD89Cull;       // (ped) -> bool
constexpr uint64_t kIsPedClimbing = 0xB74019DCAC1734B0ull;       // (ped) -> bool
constexpr uint64_t kIsPedVaulting = 0x0A8CF4A1EE838F2Eull;       // (ped) -> bool
constexpr uint64_t kIsPedJumping = 0xFF5F4068312543A6ull;        // (ped) -> bool
constexpr uint64_t kIsPedGettingUp = 0x0D0FF113D58B1E2Aull;      // (ped) -> bool
constexpr uint64_t kIsPedDeadOrDying = 0x7736AFC7CCE82124ull;    // (ped, bool) -> bool
constexpr uint64_t kGetEntitySpeed = 0x5ACC207E04945AEFull;      // (entity) -> float, m/s
constexpr uint64_t kIsPlayerFreeAiming = 0xB41E31626C906982ull;  // (player) -> bool
constexpr uint64_t kIsPedShooting = 0x32F80E5ECB9E97D7ull;       // (ped) -> bool
constexpr uint64_t kIsPedReloading = 0x739BA6AEDB4EFF39ull;      // (ped) -> bool
constexpr uint64_t kIsControlPressed = 0x6A8DA5B50C5DE432ull;    // (group, action hash) -> bool
constexpr uint64_t kDisableControl = 0xF863094301664992ull;      // (group, action hash, bool related)
constexpr uint64_t kGetPedMode = 0xC70D608404473FE8ull;          // (ped) -> int: 0 standing, 1 crouching, 2 prone
constexpr uint64_t kSetPedModeType = 0xD1E1C64DF6DEA04Full;      // (ped, mode 0..4, bool instant)
constexpr uint64_t kTaskSetCrouchMovement = 0x19790927DA74AB5Dull;  // (ped, mode 0..4, bool instant), as a task
constexpr uint64_t kForcePedMotionState = 0xB0A8F2350D769A2Full;    // (ped, hash, unused, int, bool) -> bool
constexpr uint64_t kSetPedMoveRateOverride = 0x5AF5C62EF7A407F0ull;   // (ped, float)
constexpr uint64_t kClearPedMoveRateOverride = 0xA61F8F084BE6748Aull; // (ped)

// Motion states (joaat of the names; all found in the game's motion state tables).
constexpr uint32_t kMsIdle = 0x9072A713u;        // MotionState_Idle
constexpr uint32_t kMsCrouchIdle = 0x43FB099Eu;  // MotionState_Crouch_Idle
constexpr uint32_t kMsProneIdle = 0x67F65CA9u;   // MotionState_Prone_Idle

// Ped modes (the stance value _GET_PED_MODE returns).
constexpr int kStand = 0, kCrouch = 1, kProne = 2;

// ---- settings ------------------------------------------------------------------------------------------------------
struct Config {
    bool holdCrouch = true;
    float holdTime = 0.35f;
    int toggleKey = 0;
    int method = 0;  // 0 _SET_PED_MODE_TYPE, 1 TASK_SET_CROUCH_MOVEMENT, 2 FORCE_PED_MOTION_STATE
    bool instant = false;
    bool retryInstant = true;
    float enterTimeout = 2.5f;
    float minProneTime = 0.5f;
    float maxEnterSpeed = 0.0f;
    float stillSpeed = 0.3f;
    float runSpeed = 3.5f;
    float crawlAnimRate = 1.0f;
    bool allowAim = true;
    int group = 0;
    uint32_t crouchCtl = 0xDB096B85u;  // INPUT_DUCK
    uint32_t jumpCtl = 0xD9D0E1C0u;    // INPUT_JUMP
    uint32_t aimCtl = 0xF84FA74Fu;     // INPUT_AIM
    uint32_t attackCtl = 0x07CE1E61u;  // INPUT_ATTACK
    int crouchKey = VK_CONTROL;        // keyboard key read directly (VODKA's bindings.ini: LS = Ctrl)
    int jumpKey = VK_SPACE;            // (X = Space)
    bool padButtons = true;            // also read L3 / X on an XInput controller
    bool trace = false;
};
Config g_cfg;

uint32_t iniHash(const char* key, uint32_t def) {
    char v[32];
    vf::iniString(PRONE_ID, key, "", v, sizeof(v));
    if (!v[0]) return def;
    const char* p = (v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) ? v + 2 : v;
    char* end = nullptr;
    const unsigned long h = strtoul(p, &end, 16);
    return (end != p && h) ? uint32_t(h) : def;
}

float clampf(float v, float lo, float hi, float def) {
    if (!std::isfinite(v)) return def;
    return v < lo ? lo : (v > hi ? hi : v);
}

void loadConfig() {
    Config c;
    c.holdCrouch = vf::iniBool(PRONE_ID, "HoldCrouch", c.holdCrouch);
    c.holdTime = clampf(vf::iniFloat(PRONE_ID, "HoldTime", c.holdTime), 0.1f, 3.0f, 0.35f);
    char key[32];
    vf::iniString(PRONE_ID, "ToggleKey", "", key, sizeof(key));
    c.toggleKey = vf::parseKey(key);
    c.method = vf::iniInt(PRONE_ID, "Method", c.method);
    if (c.method < 0 || c.method > 2) c.method = 0;
    c.instant = vf::iniBool(PRONE_ID, "InstantTransitions", c.instant);
    c.retryInstant = vf::iniBool(PRONE_ID, "RetryInstant", c.retryInstant);
    c.enterTimeout = clampf(vf::iniFloat(PRONE_ID, "EnterTimeout", c.enterTimeout), 0.5f, 10.0f, 2.5f);
    c.minProneTime = clampf(vf::iniFloat(PRONE_ID, "MinProneTime", c.minProneTime), 0.0f, 5.0f, 0.5f);
    c.maxEnterSpeed = clampf(vf::iniFloat(PRONE_ID, "MaxEnterSpeed", c.maxEnterSpeed), 0.0f, 50.0f, 0.0f);
    c.stillSpeed = clampf(vf::iniFloat(PRONE_ID, "StillSpeed", c.stillSpeed), 0.0f, 10.0f, 0.3f);
    c.runSpeed = clampf(vf::iniFloat(PRONE_ID, "RunSpeed", c.runSpeed), 0.0f, 20.0f, 3.5f);
    c.crawlAnimRate = clampf(vf::iniFloat(PRONE_ID, "CrawlAnimRate", c.crawlAnimRate), 0.25f, 3.0f, 1.0f);
    c.allowAim = vf::iniBool(PRONE_ID, "AllowAim", c.allowAim);
    c.group = vf::iniInt(PRONE_ID, "ControlGroup", c.group);
    c.crouchCtl = iniHash("CrouchControl", c.crouchCtl);
    c.jumpCtl = iniHash("JumpControl", c.jumpCtl);
    c.aimCtl = iniHash("AimControl", c.aimCtl);
    c.attackCtl = iniHash("AttackControl", c.attackCtl);
    vf::iniString(PRONE_ID, "CrouchKey", "Ctrl", key, sizeof(key));
    c.crouchKey = vf::parseKey(key);
    vf::iniString(PRONE_ID, "JumpKey", "Space", key, sizeof(key));
    c.jumpKey = vf::parseKey(key);
    c.padButtons = vf::iniBool(PRONE_ID, "PadButtons", c.padButtons);
    c.trace = vf::iniBool(PRONE_ID, "Trace", c.trace);
    g_cfg = c;
}

// ---- native helpers (script thread) --------------------------------------------------------------------------------
bool pedBool(uint64_t id, const vf::Entity& ped) {
    vf::Native n;
    n.arg(ped);
    return n.call(id) && n.retBool();
}

int playerId() {
    vf::Native n;
    return n.call(kPlayerId) ? n.retInt() : -1;
}

bool playerBool(uint64_t id, int player) {
    vf::Native n;
    n.arg(player);
    return n.call(id) && n.retBool();
}

// -1 when the native fails.
int pedMode(const vf::Entity& ped) {
    vf::Native n;
    n.arg(ped);
    return n.call(kGetPedMode) ? n.retInt() : -1;
}

float speedOf(const vf::Entity& ped) {
    vf::Native n;
    n.arg(ped);
    if (!n.call(kGetEntitySpeed)) return 0.0f;
    const float s = n.retFloat();
    return std::isfinite(s) ? s : 0.0f;
}

bool pressed(uint32_t action) {
    vf::Native n;
    n.arg(g_cfg.group).arg(unsigned(action));
    return n.call(kIsControlPressed) && n.retBool();
}

// ---- raw input --------------------------------------------------------------------------------------------------------
// In game, IS_CONTROL_PRESSED(INPUT_DUCK) reads "down" for only ~50 ms however long crouch is held (the game's
// crouch action is a tap), so a hold can't be timed from it. The keys and pad buttons are read directly as well.
bool gameInFront() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

bool keyDown(int vk) { return vk && (GetAsyncKeyState(vk) & 0x8000) != 0; }

struct PadState {
    DWORD packet;
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, PadState*);
XInputGetStateFn g_xinput = nullptr;
bool g_xinputTried = false;
int g_padSlot = -1;     // last slot a pad answered on
ULONGLONG g_padRetry = 0;
constexpr WORD kPadL3 = 0x0040, kPadX = 0x4000;

WORD padButtons() {
    if (!g_cfg.padButtons) return 0;
    if (!g_xinputTried) {
        g_xinputTried = true;
        HMODULE m = LoadLibraryW(L"xinput1_4.dll");
        if (!m) m = LoadLibraryW(L"xinput9_1_0.dll");
        if (m) g_xinput = reinterpret_cast<XInputGetStateFn>(GetProcAddress(m, "XInputGetState"));
        TRACE("controller reading %s", g_xinput ? "ready (XInput)" : "unavailable");
    }
    if (!g_xinput) return 0;
    PadState s{};
    if (g_padSlot >= 0 && g_xinput(DWORD(g_padSlot), &s) == ERROR_SUCCESS) return s.buttons;
    // Polling empty slots is slow, so look for a pad at most once a second.
    const ULONGLONG now = GetTickCount64();
    if (now < g_padRetry) return 0;
    g_padRetry = now + 1000;
    for (DWORD i = 0; i < 4; ++i) {
        if (g_xinput(i, &s) == ERROR_SUCCESS) {
            if (int(i) != g_padSlot) TRACE("controller found in slot %lu", i);
            g_padSlot = int(i);
            return s.buttons;
        }
    }
    g_padSlot = -1;
    return 0;
}

void disable(uint32_t action) {
    vf::Native n;
    n.arg(g_cfg.group).arg(unsigned(action)).arg(false);
    n.call(kDisableControl);
}

const char* modeName(int m) {
    switch (m) {
    case kStand: return "standing";
    case kCrouch: return "crouching";
    case kProne: return "prone";
    case 3: return "mode 3";
    case 4: return "mode 4";
    default: return "unknown";
    }
}

const char* speedClass(float s) {
    if (s < g_cfg.stillSpeed) return "still";
    return s < g_cfg.runSpeed ? "walking" : "running";
}

// The transition clip set the game has for this change at this speed (for the trace; the game picks it itself).
const char* expectedTransition(int from, int to, float s) {
    const bool still = s < g_cfg.stillSpeed, run = s >= g_cfg.runSpeed;
    if (to == kProne) {
        if (from == kCrouch) return still ? "crouch_to_prone" : (run ? "crouch_run_to_prone_run" : "crouch_walk_to_prone_walk");
        return still ? "on_foot_to_prone" : (run ? "run_to_prone_run" : "walk_to_prone_walk");
    }
    if (to == kCrouch) return still ? "prone_to_crouch" : (run ? "prone_run_to_crouch_run" : "prone_walk_to_crouch_walk");
    return still ? "prone_to_on_foot" : (run ? "prone_run_to_run" : "prone_walk_to_walk");
}

// Asks the game for a stance. Methods 0 and 1 change the ped mode (the game plays its transition); method 2 forces a
// motion state instead (fallback for testing).
bool requestStance(const vf::Entity& ped, int mode, bool instant) {
    vf::Native n;
    if (g_cfg.method == 2) {
        const uint32_t state = mode == kProne ? kMsProneIdle : (mode == kCrouch ? kMsCrouchIdle : kMsIdle);
        n.arg(ped).arg(unsigned(state)).arg(0).arg(0).arg(false);
        const bool ok = n.call(kForcePedMotionState) && n.retBool();
        TRACE("FORCE_PED_MOTION_STATE(%08X) -> %d", state, ok ? 1 : 0);
        return ok;
    }
    n.arg(ped).arg(mode).arg(instant);
    const bool ok = n.call(g_cfg.method == 1 ? kTaskSetCrouchMovement : kSetPedModeType);
    TRACE("%s(ped, %d, instant=%d) %s", g_cfg.method == 1 ? "TASK_SET_CROUCH_MOVEMENT" : "_SET_PED_MODE_TYPE", mode,
          instant ? 1 : 0, ok ? "sent" : "failed");
    return ok;
}

// ---- state ---------------------------------------------------------------------------------------------------------
enum class Phase { Idle, Entering, Prone, Leaving };

struct State {
    Phase phase = Phase::Idle;
    vf::Entity ped;
    float hold = 0;          // crouch held this long (s)
    bool holdUsed = false;   // this hold already did something
    bool prevDuck = false, prevJump = false, prevKey = false;
    bool swallowDuck = false, swallowJump = false;  // disable the control until it's let go (and a little after)
    int duckUpFrames = 0, jumpUpFrames = 0;
    float duckGuard = 0, jumpGuard = 0;
    float timer = 0;         // time in the current phase
    float lost = 0;          // prone, but the game says otherwise, for this long
    bool retried = false;
    int target = kStand;     // Leaving: the mode asked for
    int lastMode = -2;
    bool rateSet = false;
    bool aiming = false, shooting = false, reloading = false;
    int refusedLogs = 0;
};
State g_st;

constexpr int kReleaseFrames = 4;    // frames the control must read "up" before it counts as let go
constexpr float kReleaseGuard = 0.2f;  // keep it disabled this long after, so a release isn't taken as a tap

void clearRate(const vf::Entity& ped) {
    if (!g_st.rateSet) return;
    if (ped.valid()) {
        vf::Native n;
        n.arg(ped);
        n.call(kClearPedMoveRateOverride);
    }
    g_st.rateSet = false;
}

void toIdle(const vf::Entity& ped, const char* why) {
    clearRate(ped);
    if (g_st.phase != Phase::Idle) TRACE("-> idle (%s)", why);
    g_st.phase = Phase::Idle;
    g_st.timer = 0;
    g_st.lost = 0;
    g_st.aiming = g_st.shooting = g_st.reloading = false;
}

// Why the player can't go prone now, or nullptr if they can.
const char* blocked(const vf::Entity& ped, int mode, float speed) {
    const int player = playerId();
    if (player >= 0 && !playerBool(kIsPlayerControlOn, player)) return "player control is off";
    if (!pedBool(kIsPedOnFoot, ped)) return "not on foot";
    {
        vf::Native n;
        n.arg(ped).arg(false);
        if (n.call(kIsPedDeadOrDying) && n.retBool()) return "dead or dying";
    }
    if (pedBool(kIsPedRagdoll, ped)) return "ragdoll";
    if (pedBool(kIsPedFalling, ped)) return "falling";
    if (pedBool(kIsPedSwimming, ped)) return "swimming";
    if (pedBool(kIsPedClimbing, ped)) return "climbing";
    if (pedBool(kIsPedVaulting, ped)) return "vaulting";
    if (pedBool(kIsPedJumping, ped)) return "jumping";
    if (pedBool(kIsPedGettingUp, ped)) return "getting up";
    if (mode != kStand && mode != kCrouch) return "not standing or crouching";
    if (g_cfg.maxEnterSpeed > 0 && speed > g_cfg.maxEnterSpeed) return "moving faster than MaxEnterSpeed";
    return nullptr;
}

void startEnter(const vf::Entity& ped, int mode, float speed, const char* how) {
    LOG("going prone (%s; %s, %s at %.2f m/s; the game should play %s)", how, modeName(mode), speedClass(speed), speed,
        expectedTransition(mode, kProne, speed));
    if (!requestStance(ped, kProne, g_cfg.instant)) {
        LOG("the stance request failed");
        return;
    }
    g_st.phase = Phase::Entering;
    g_st.timer = 0;
    g_st.retried = false;
}

void startLeave(const vf::Entity& ped, int to, float speed, const char* how) {
    LOG("leaving prone to %s (%s; %s at %.2f m/s; the game should play %s)", modeName(to), how, speedClass(speed), speed,
        expectedTransition(kProne, to, speed));
    requestStance(ped, to, g_cfg.instant);
    clearRate(ped);
    g_st.phase = Phase::Leaving;
    g_st.target = to;
    g_st.timer = 0;
}

// Tracks one control that we swallow until it's let go. Reads before disabling, so "up" means really up.
void swallowStep(bool down, bool& swallow, int& upFrames, float& guard, uint32_t action, float dt) {
    if (swallow) {
        upFrames = down ? 0 : upFrames + 1;
        if (upFrames >= kReleaseFrames) {
            swallow = false;
            guard = kReleaseGuard;
        }
        disable(action);
    } else if (guard > 0) {
        guard -= dt;
        disable(action);
    }
}

void traceCombat(const vf::Entity& ped) {
    if (!(g_cfg.trace || vf::debugOn())) return;
    const int player = playerId();
    const bool aim = player >= 0 && playerBool(kIsPlayerFreeAiming, player);
    const bool shoot = pedBool(kIsPedShooting, ped);
    const bool reload = pedBool(kIsPedReloading, ped);
    if (aim != g_st.aiming) TRACE("prone: aiming %s (mode %d)", aim ? "started" : "ended", pedMode(ped));
    if (shoot != g_st.shooting) TRACE("prone: shooting %s (mode %d)", shoot ? "started" : "ended", pedMode(ped));
    if (reload != g_st.reloading) TRACE("prone: reloading %s (mode %d)", reload ? "started" : "ended", pedMode(ped));
    g_st.aiming = aim;
    g_st.shooting = shoot;
    g_st.reloading = reload;
}

bool menuOpen() {
    const vise_host_api_v1* h = vf::host();
    if (!VF_HOST_HAS(h, is_menu_open)) return false;
    int32_t open = 0;
    return h->is_menu_open(h->ctx, &open) == VISE_OK && open != 0;
}

void tickBody(double dtIn) {
    const float dt = (dtIn > 0 && dtIn < 1.0) ? float(dtIn) : 0.0f;
    const vf::Entity ped = vf::playerPed();
    if (!ped.valid() || !vf::exists(ped)) {
        g_st = State{};
        return;
    }
    if (ped != g_st.ped) {
        if (g_st.ped.valid()) TRACE("player ped changed");
        g_st = State{};
        g_st.ped = ped;
    }

    const int mode = pedMode(ped);
    if (mode != g_st.lastMode) {
        TRACE("ped mode %d (%s)", mode, modeName(mode));
        g_st.lastMode = mode;
    }

    // Controls: read first, then disable what we swallow this frame.
    const bool duckCtl = pressed(g_cfg.crouchCtl);
    const bool jumpCtl = pressed(g_cfg.jumpCtl);
    const bool front = gameInFront();
    const WORD pad = front ? padButtons() : 0;
    const bool duckRaw = front && (keyDown(g_cfg.crouchKey) || (pad & kPadL3));
    const bool jumpRaw = front && (keyDown(g_cfg.jumpKey) || (pad & kPadX));
    const bool duck = duckCtl || duckRaw;
    const bool jump = jumpCtl || jumpRaw;
    const bool key = front && keyDown(g_cfg.toggleKey);
    const bool keyEdge = key && !g_st.prevKey;
    if (duck != g_st.prevDuck)
        TRACE("crouch %s (control %d, key/pad %d)%s", duck ? "down" : "up", duckCtl ? 1 : 0, duckRaw ? 1 : 0,
              g_st.swallowDuck ? " (swallowed)" : "");
    swallowStep(duck, g_st.swallowDuck, g_st.duckUpFrames, g_st.duckGuard, g_cfg.crouchCtl, dt);
    swallowStep(jump, g_st.swallowJump, g_st.jumpUpFrames, g_st.jumpGuard, g_cfg.jumpCtl, dt);
    const bool duckEdge = duck && !g_st.prevDuck && !g_st.swallowDuck && g_st.duckGuard <= 0;
    const bool jumpEdge = jump && !g_st.prevJump && !g_st.swallowJump && g_st.jumpGuard <= 0;

    if (menuOpen()) {
        g_st.hold = 0;
        g_st.holdUsed = true;  // a hold that began in the menu doesn't count
    } else {
        const float speed = speedOf(ped);
        g_st.timer += dt;
        switch (g_st.phase) {
        case Phase::Idle: {
            if (mode == kProne && g_cfg.method != 2) {
                LOG("the player is already prone; taking over its controls");
                g_st.phase = Phase::Prone;
                g_st.timer = g_cfg.minProneTime;
                break;
            }
            bool want = false;
            const char* how = "";
            if (g_cfg.holdCrouch && duck && !g_st.swallowDuck) {
                g_st.hold += dt;
                if (!g_st.holdUsed && g_st.hold >= g_cfg.holdTime) {
                    g_st.holdUsed = true;
                    want = true;
                    how = "crouch held";
                }
            } else if (!duck) {
                g_st.hold = 0;
                g_st.holdUsed = false;
            }
            if (keyEdge) {
                want = true;
                how = "toggle key";
            }
            if (!want) break;
            const char* why = blocked(ped, mode, speed);
            if (why) {
                if (g_st.refusedLogs < 50) {
                    ++g_st.refusedLogs;
                    LOG("not going prone: %s", why);
                }
                break;
            }
            // From here the crouch control is ours until it's let go: no rest, no crouch toggle on release.
            if (duck) {
                g_st.swallowDuck = true;
                g_st.duckUpFrames = 0;
                disable(g_cfg.crouchCtl);
            }
            startEnter(ped, mode, speed, how);
            break;
        }
        case Phase::Entering: {
            if (g_cfg.method == 2 || mode == kProne) {
                LOG("prone after %.2f s", g_st.timer);
                g_st.phase = Phase::Prone;
                g_st.timer = 0;
                g_st.lost = 0;
                break;
            }
            if (g_st.timer >= g_cfg.enterTimeout) {
                if (!g_cfg.instant && g_cfg.retryInstant && !g_st.retried) {
                    LOG("the game didn't take the prone request in %.1f s (mode %d); asking again with instant=1",
                        g_st.timer, mode);
                    requestStance(ped, kProne, true);
                    g_st.retried = true;
                    g_st.timer = 0;
                } else {
                    LOG("the game didn't take the prone request (mode stayed %d, %s); try Method=1 or Method=2", mode,
                        modeName(mode));
                    toIdle(ped, "request not taken");
                }
            }
            break;
        }
        case Phase::Prone: {
            if (g_cfg.method != 2) {
                if (mode != kProne) {
                    g_st.lost += dt;
                    if (g_st.lost >= 0.25f) {
                        LOG("the game ended prone (mode now %d, %s)", mode, modeName(mode));
                        toIdle(ped, "game changed the stance");
                        break;
                    }
                } else {
                    g_st.lost = 0;
                }
            }
            if (g_cfg.crawlAnimRate != 1.0f) {
                vf::Native n;
                n.arg(ped).arg(g_cfg.crawlAnimRate);
                g_st.rateSet = n.call(kSetPedMoveRateOverride) || g_st.rateSet;
            }
            if (!g_cfg.allowAim) {
                disable(g_cfg.aimCtl);
                disable(g_cfg.attackCtl);
            }
            traceCombat(ped);
            if (g_st.timer < g_cfg.minProneTime) break;
            if (duckEdge || keyEdge) {
                if (duckEdge) {
                    g_st.swallowDuck = true;
                    g_st.duckUpFrames = 0;
                    disable(g_cfg.crouchCtl);
                }
                startLeave(ped, kCrouch, speed, duckEdge ? "crouch pressed" : "toggle key");
            } else if (jumpEdge) {
                g_st.swallowJump = true;
                g_st.jumpUpFrames = 0;
                disable(g_cfg.jumpCtl);
                startLeave(ped, kStand, speed, "jump pressed");
            }
            break;
        }
        case Phase::Leaving: {
            if (g_cfg.method == 2 || mode == g_st.target) {
                LOG("%s after %.2f s", modeName(g_st.target), g_st.timer);
                toIdle(ped, "left prone");
            } else if (mode != kProne && mode >= 0) {
                LOG("left prone to %s (asked for %s)", modeName(mode), modeName(g_st.target));
                toIdle(ped, "left prone");
            } else if (g_st.timer >= g_cfg.enterTimeout) {
                LOG("the game didn't take the get-up request (mode %d); staying prone", mode);
                g_st.phase = Phase::Prone;
                g_st.timer = g_cfg.minProneTime;
            }
            break;
        }
        }
    }

    g_st.prevDuck = duck;
    g_st.prevJump = jump;
    g_st.prevKey = key;
}

bool tickGuarded(double dt) {
    __try {
        tickBody(dt);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int g_faults = 0;

bool start() {
    loadConfig();
    g_st = State{};
    g_faults = 0;
    if (!vf::host()) {
        LOG("no VISE host");
        return false;
    }
    // _GET_PED_MODE is how the fix knows the stance; without it there's nothing safe to do.
    const vf::Entity ped = vf::playerPed();
    if (ped.valid()) {
        vf::Native n;
        n.arg(ped);
        if (!n.call(kGetPedMode)) {
            LOG("this VISE refuses _GET_PED_MODE (0xC70D608404473FE8); the fix can't run");
            return false;
        }
        LOG("player mode at start: %d (%s)", n.retInt(), modeName(n.retInt()));
    }
    const char* methods[] = {"_SET_PED_MODE_TYPE", "TASK_SET_CROUCH_MOVEMENT", "FORCE_PED_MOTION_STATE"};
    LOG("hold crouch %s (%.2f s), toggle key %s, method %s, instant %d, crawl rate %.2f, aim %s, controls %08X/%08X "
        "group %d",
        g_cfg.holdCrouch ? "on" : "off", g_cfg.holdTime, g_cfg.toggleKey ? "set" : "none", methods[g_cfg.method],
        g_cfg.instant ? 1 : 0, g_cfg.crawlAnimRate, g_cfg.allowAim ? "allowed" : "blocked", g_cfg.crouchCtl,
        g_cfg.jumpCtl, g_cfg.group);
    return true;
}

void tick(double dt) {
    if (g_faults >= 3) return;
    if (!tickGuarded(dt)) {
        ++g_faults;
        LOG("a fault in the tick (%d of 3)%s", g_faults, g_faults >= 3 ? "; the fix pauses until it's switched off and on" : "");
        g_st = State{};
    }
}

void stopBody() {
    const vf::Entity ped = g_st.ped;
    if (ped.valid() && vf::exists(ped) && g_st.phase != Phase::Idle) {
        const int mode = pedMode(ped);
        if (mode == kProne || g_cfg.method == 2) {
            LOG("switched off while prone: standing the player up");
            requestStance(ped, kStand, false);
        }
    }
    clearRate(ped);
}

void stop() {
    __try {
        stopBody();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    g_st = State{};
}

}  // namespace
}  // namespace prone

VF_FIX(Prone) = {
    PRONE_ID,
    "Prone",
    "Hold crouch to lie down and crawl, with the game's own prone stance and animations.",
    "0.1.1",
    true,
    "; Hold the crouch control to go prone. Crouch while prone gets you back to a crouch, jump stands you up.\r\n"
    "; While this is on, holding crouch no longer starts the game's rest.\r\n"
    "HoldCrouch=1\r\n"
    "; Seconds crouch must be held. Shorter than the game's own rest hold, so the rest never starts.\r\n"
    "HoldTime=0.35\r\n"
    "; Optional keyboard key that toggles prone (A-Z, 0-9, F1-F24, NumpadN, Insert, Home...). Empty = none.\r\n"
    "ToggleKey=\r\n"
    "; How the stance is asked for: 0 = the game's stance native (best), 1 = the stance task, 2 = force the prone\r\n"
    "; motion state (test only: no proper transitions).\r\n"
    "Method=0\r\n"
    "; 1 = change stance at once, without the get-down / get-up animations.\r\n"
    "InstantTransitions=0\r\n"
    "; 1 = if the game ignores a normal request, ask once more with InstantTransitions.\r\n"
    "RetryInstant=1\r\n"
    "; Seconds to wait for the game to reach the asked stance.\r\n"
    "EnterTimeout=2.5\r\n"
    "; Seconds after lying down before crouch or jump gets you up (stops a held button getting you straight up).\r\n"
    "MinProneTime=0.5\r\n"
    "; Don't go prone faster than this (m/s). 0 = at any speed (the game has running dives into prone).\r\n"
    "MaxEnterSpeed=0\r\n"
    "; Speed thresholds (m/s) for still / walking / running in the log. The game picks the matching\r\n"
    "; get-down and get-up animation itself.\r\n"
    "StillSpeed=0.3\r\n"
    "RunSpeed=3.5\r\n"
    "; Crawl animation speed while prone (1.0 = the game's own, 0.25 to 3.0).\r\n"
    "CrawlAnimRate=1.0\r\n"
    "; 1 = aiming and shooting are left to the game while prone. 0 = blocked while prone, so you stay down.\r\n"
    "AllowAim=1\r\n"
    "; Control actions, as hex hashes: crouch (INPUT_DUCK), jump (INPUT_JUMP), aim (INPUT_AIM), attack (INPUT_ATTACK).\r\n"
    "CrouchControl=DB096B85\r\n"
    "JumpControl=D9D0E1C0\r\n"
    "AimControl=F84FA74F\r\n"
    "AttackControl=07CE1E61\r\n"
    "; Keys read directly, because the game's crouch control only reads \"down\" for a moment however long it's\r\n"
    "; held. Match VODKA's bindings.ini (LS = Ctrl, X = Space). Empty = don't read a key.\r\n"
    "CrouchKey=Ctrl\r\n"
    "JumpKey=Space\r\n"
    "; 1 = also read L3 (crouch) and X (jump) on an Xbox-style controller.\r\n"
    "PadButtons=1\r\n"
    "; Control group the actions are read from (0 = player).\r\n"
    "ControlGroup=0\r\n"
    "; 1 = write every step to the log (same as DebugLog=1, for this fix only).\r\n"
    "Trace=0\r\n",
    prone::start,
    prone::tick,
    prone::stop,
};
