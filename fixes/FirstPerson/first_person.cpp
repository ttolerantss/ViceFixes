// First Person: the game's own first-person camera, switched from the game's camera menu, plus a horizontal FOV setting.
//
// Build 1.0.2.1 already has a complete first-person mode and a camera-menu prompt for it (action 0x5596A781): the view
// update reads that prompt and switches the point of view itself. The prompt is just never added to the menu. This fix:
//   1. adds the first-person prompt next to the camera prompts the view update adds each frame;
//   2. changes one return value (image+0x36CA407) so the menu allows it;
//   3. keeps first person on once the player picked it: when the game drops back to third person by itself (vehicles,
//      short camera holds), first person is put back as soon as the game allows it again; picking the prompt again
//      turns it off and goes back to the third-person view the player prefers;
//   4. leaves out the camera "blink" effect that first person would otherwise play when nothing changes;
//   5. sets the horizontal field of view of the gameplay camera (first person on foot / in vehicles, and optionally
//      third person), in tan space so the game's zoom still works.
//
// Every game function is hooked at its start through VISE. Two of them are called from many places, so their detours act
// only for the one call site that matters (the return address).
//
// When the host already has a first-person view of its own (VODKA's "First-person view" option rewrites the same call
// sites), the call sites no longer call the game's functions; the fix then leaves first person (or the FOV) to the host.
#include <windows.h>

#include <intrin.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "vf.h"
#include "vf_internal.h"
#include "vise_gameui.h"

#pragma intrinsic(_ReturnAddress)

#define FP_ID "FirstPerson"
#define LOG(...) vf::log(FP_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(FP_ID, __VA_ARGS__)

namespace fp {
namespace {

// ---- build 1.0.2.1 --------------------------------------------------------------------------------------------------
// The view update (image+0x42240E0) and what it calls.
constexpr uint64_t kBeforePrompts = 0x20B9640;      // void (view, ped): the last call before the update reads the prompts
constexpr uint64_t kBeforePromptsCall = 0x42242BA;  // its one caller
constexpr uint64_t kAddPrompt = 0x417E80;           // (prompt list, action hash, context): adds a prompt to the menu
constexpr uint64_t kAddPromptCall = 0x422426F;      // the update adding the 0xB36375C2 camera prompt
constexpr uint64_t kAddPromptReturn = kAddPromptCall + 5;
constexpr uint64_t kMenuAllow = 0x36CA407;          // mov eax,198h in the camera menu's availability function
constexpr uint64_t kPromptList = 0xA9B3E18;         // global: the prompt list (count +0xE94, entries +0xE98)
constexpr uint64_t kPromptPicked = 0x14C9A0;        // u8 (count, entries, hash): that prompt was picked this frame
constexpr uint64_t kSetPov = 0x5711080;             // void (view, pov)
constexpr uint64_t kPreferredView = 0x6DE5D0;       // u32 (view): the third-person view the player prefers
constexpr uint64_t kApplyView = 0x5710FC0;          // void (view, third-person view, 1)
constexpr uint64_t kBroadcast = 0x4224500;          // void (view): pushes the point of view to the per-context views
constexpr uint64_t kDominantDirector = 0x98C14E8;   // global: the camera director in charge
constexpr uint64_t kGameplayDirector = 0x99FECE8;   // global: the gameplay director
// The camera effect start (90 callers) and the one call that plays the first-person blink.
constexpr uint64_t kFxStart = 0xB2CB00;
constexpr uint64_t kFxStartCall = 0x4238A7D;
constexpr uint64_t kFxStartReturn = kFxStartCall + 5;
// The final camera frame handoff, and what the FOV code reads.
constexpr uint64_t kPublish = 0xF51CB0;     // void (frame): frame +0x50 is the vertical FOV in degrees
constexpr uint64_t kPublishCall = 0xC6CB20;  // its one caller (frame = rsp+1D0h there)
constexpr uint64_t kViewGetter = 0x5073C20;  // view* (): the point-of-view system
constexpr uint64_t kViewTable = 0x65B7D70;
constexpr uint64_t kGameplayTable = 0x65B6020;
constexpr uint64_t kDirectorCount = 0x98C14F4;  // u32
constexpr uint64_t kCamera = 0x98C1580;         // the rendered camera
constexpr uint64_t kCameraClass = 0x98C1590;    // u32: its class hash
constexpr uint64_t kCameraCount = 0x98C15B4;    // u32
constexpr uint32_t kClassOnFoot = 0xA2E92989;
constexpr uint32_t kClassInVehicle = 0x1F13C983;

constexpr uint32_t kFirstPersonAction = 0x5596A781;
constexpr uint32_t kBlinkLayer = 0x11;

// The point-of-view system's fields.
constexpr size_t kHoldOwner = 0x30;   // with +0x38: a camera hold; held when both are set and *(+0x38) != 0
constexpr size_t kHoldFlag = 0x38;
constexpr size_t kPov = 0x98;          // u32: 0 third person, 2 first person
constexpr size_t kRequestPov = 0xA8;   // i32: the point of view a camera request asks for
constexpr size_t kScriptBlock = 0xD3;  // first person not allowed (scripts)
constexpr size_t kComeBack = 0xD4;     // first person taken away, comes back when allowed
constexpr size_t kRequestOn = 0xD6;    // a camera request is active
constexpr size_t kPrefersThird = 0xD8;
constexpr size_t kPedBlock = 0xDE;     // first person not allowed (the ped)
constexpr size_t kUserPicked = 0xDF;
constexpr size_t kUsePreferred = 0xE8;
constexpr size_t kDirectorOwns = 0xE9;  // another director decides the view
constexpr uint32_t kPovThird = 0;
constexpr uint32_t kPovFirst = 2;
constexpr uint32_t kDefaultThirdView = 2;
// The gameplay director's fields.
constexpr size_t kGdMeta = 0x270;          // its settings; +0x190 = the first-person blink effect hash
constexpr size_t kGdMetaBlink = 0x190;
constexpr size_t kGdFirstActive = 0xBEC;
constexpr size_t kGdToThird = 0xBF1;       // switching to third person this frame
constexpr size_t kGdToFirst = 0xBF2;       // switching to first person this frame
constexpr size_t kGdFrameFov = 0x1D0;      // the director's own frame (+0x180), FOV +0x50
constexpr size_t kGdMode = 0x258, kGdFlag = 0x25E, kGdCameraA = 0x238, kGdCameraB = 0x910;
constexpr size_t kFrameFov = 0x50;

// Expected bytes.
constexpr uint8_t kBeforePromptsStart[16] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0xC6, 0x81,
                                             0xED, 0x00, 0x00, 0x00, 0x00, 0x48, 0x85, 0xD2};
constexpr uint8_t kAddPromptStart[24] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83,
                                         0xEC, 0x30, 0x48, 0x8D, 0xB1, 0x88, 0x01, 0x04, 0x00, 0x48, 0x89, 0xCF};
constexpr uint8_t kFxStartStart[24] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                                       0x48, 0x83, 0xEC, 0x78, 0xC5, 0xF8, 0x29, 0x74, 0x24, 0x60, 0xC5, 0xF8};
constexpr uint8_t kPublishStart[18] = {0x56, 0x57, 0x48, 0x81, 0xEC, 0xF8, 0x00, 0x00, 0x00,
                                       0xC5, 0x78, 0x29, 0xBC, 0x24, 0xE0, 0x00, 0x00, 0x00};
constexpr uint8_t kMenuAllowOld[5] = {0xB8, 0x98, 0x01, 0x00, 0x00};
constexpr uint8_t kMenuAllowNew[5] = {0xB8, 0x01, 0x00, 0x00, 0x00};
constexpr uint8_t kSetPovStart[11] = {0x8B, 0x81, 0x98, 0x00, 0x00, 0x00, 0x39, 0xD0, 0x75, 0x01, 0xC3};
constexpr uint8_t kPublishArg[8] = {0x48, 0x8D, 0x8C, 0x24, 0xD0, 0x01, 0x00, 0x00};  // lea rcx,[rsp+1D0h]
struct Check {
    uint64_t rva;
    uint8_t bytes[9];
    size_t n;
};
constexpr Check kFovChecks[] = {
    {0xF5202A, {0xE8, 0x81, 0xD8, 0x45, 0x04}, 5},                          // a call of the FOV writer
    {0x53AFAC5, {0xC5, 0xFA, 0x11, 0x41, 0x50}, 5},                         // vmovss [rcx+50h],xmm0
    {kViewGetter, {0x48, 0x83, 0xEC, 0x28, 0xE8, 0xA7, 0x00, 0x00, 0x00}, 9},
};

// IS_PED_IN_ANY_VEHICLE as VISE 0.9.x takes it (ped, 3 flags).
constexpr uint64_t kNativeInAnyVehicle = 0xE2DA35F466854298ull;

// ---- settings -------------------------------------------------------------------------------------------------------
constexpr int kFovMin = 70, kFovMax = 120, kFovMaxUnlocked = 150, kFovDefault = 90;
std::atomic<int> g_fovFoot{0};          // 0 = default (90)
std::atomic<int> g_fovVehicle{0};       // 0 = default (90)
std::atomic<int> g_fovThird{0};         // 0 = the game's own
std::atomic<int> g_fovThirdVehicle{0};  // 0 = same as g_fovThird
std::atomic<bool> g_unlockCap{false};
std::atomic<int> g_firstDefault{kFovDefault};  // first person "default": the host's slider value when it has one, else 90
std::atomic<bool> g_hostChain{false};          // the host rewrote the call but jumps on to the game's function
bool g_fovRow = false;  // also a row in the pause menu (the Settings row is always there)
int g_toggleKey = 0;
bool g_followHost = true;

// ---- state ----------------------------------------------------------------------------------------------------------
using BeforePromptsFn = void (*)(uint8_t* view, void* ped);
using AddPromptFn = uint64_t (*)(uint64_t list, uint32_t hash, uint64_t ctx);
using FxStartFn = uint64_t (*)(uint32_t fx, uint32_t layer, uint32_t a3, float a4, uint8_t a5);
using PublishFn = void (*)(uint8_t* frame);
using SetPovFn = void (*)(uint8_t* view, uint32_t pov);
using PreferredViewFn = uint32_t (*)(uint8_t* view);
using ApplyViewFn = void (*)(uint8_t* view, uint32_t thirdView, uint32_t one);
using BroadcastFn = void (*)(uint8_t* view);
using PickedFn = uint8_t (*)(uint32_t count, uint64_t entries, uint32_t hash);
using ViewGetterFn = uint8_t* (*)();

void* g_beforePromptsOrig = nullptr;
void* g_addPromptOrig = nullptr;
void* g_fxStartOrig = nullptr;
void* g_publishOrig = nullptr;
vise_handle_t g_hBeforePrompts{}, g_hAddPrompt{}, g_hFxStart{}, g_hPublish{};
vf::Patch g_allowPatch;

std::atomic<bool> g_fpLive{false};   // the first-person detours act
std::atomic<bool> g_fovLive{false};  // the FOV detour acts
std::atomic<bool> g_want{false};     // the player wants first person
std::atomic<bool> g_applied{false};  // first person is (or was last) on because of the player's choice
std::atomic<uint8_t*> g_view{nullptr};
std::atomic<int> g_vehicleState{0};  // 0 unknown, 1 on foot, 2 in a vehicle (from the script thread)

// Counters for the log (the detours never write the log themselves).
std::atomic<uint32_t> g_updates{0}, g_promptsAdded{0}, g_picks{0}, g_forcedOn{0}, g_restored{0}, g_blinks{0};
std::atomic<uint32_t> g_fovApplied{0};
std::atomic<int> g_lastFovLogged{-1};

bool g_fpOn = false, g_fovOn = false, g_hostFp = false, g_hostFov = false;
uint32_t g_seenUpdates = 0, g_seenAdded = 0, g_seenPicks = 0, g_seenOn = 0, g_seenOff = 0, g_seenBlinks = 0;
bool g_saidPrompt = false, g_saidNoPrompt = false, g_saidFov = false;
double g_clock = 0, g_nextPoll = 0, g_noPromptSince = -1;
bool g_keyDown = false;

// ---- memory ---------------------------------------------------------------------------------------------------------
bool ptrOk(uint64_t p) { return p >= 0x10000 && p < 0x00007FFFFFFF0000ull; }
template <class T>
bool rd(const void* at, T& out) {
    return vf::readMem(at, &out, sizeof(T));
}
template <class T>
bool rdOff(const uint8_t* base, size_t off, T& out) {
    return rd(base + off, out);
}
uint64_t globalPtr(uint64_t rva) {
    uint64_t v = 0;
    return rd(vf::rva(rva), v) ? v : 0;
}
// A call rel32 at `site` that goes to `target`.
bool callsTo(uint64_t site, uint64_t target) {
    uint8_t b[5] = {};
    if (!vf::readMem(vf::rva(site), b, sizeof(b)) || b[0] != 0xE8) return false;
    int32_t rel = 0;
    memcpy(&rel, b + 1, 4);
    return site + 5 + int64_t(rel) == target;
}
template <class F>
F fn(uint64_t rva) {
    return reinterpret_cast<F>(vf::rva(rva));
}
bool cameFrom(void* ret, uint64_t rvaReturn) { return reinterpret_cast<uint64_t>(ret) == vf::gameBase() + rvaReturn; }

// The gameplay director is the one in charge of the camera.
bool gameplayInCharge() {
    const uint64_t gd = globalPtr(kGameplayDirector);
    return ptrOk(gd) && globalPtr(kDominantDirector) == gd;
}

// The first-person prompt was picked in the camera menu this frame.
bool promptPicked() {
    const uint64_t list = globalPtr(kPromptList);
    if (!ptrOk(list)) return false;
    uint32_t count = 0;
    uint64_t entries = 0;
    const uint8_t* l = reinterpret_cast<const uint8_t*>(list);
    if (!rdOff(l, 0xE94, count) || !rdOff(l, 0xE98, entries) || !count || !ptrOk(entries)) return false;
    return fn<PickedFn>(kPromptPicked)(count, entries, kFirstPersonAction) != 0;
}

// ---- first person: after the last call before the prompts are read ----------------------------------------------------
void pushPov(uint8_t* view, uint32_t pov, bool restoreView) {
    fn<SetPovFn>(kSetPov)(view, pov);
    if (restoreView) {
        uint8_t usePreferred = 0;
        rdOff(view, kUsePreferred, usePreferred);
        if (usePreferred) {
            const uint32_t v = fn<PreferredViewFn>(kPreferredView)(view);
            fn<ApplyViewFn>(kApplyView)(view, v ? v : kDefaultThirdView, 1);
        }
    }
    view[kUserPicked] = 1;
    view[kPrefersThird] = pov == kPovThird ? 1 : 0;
    fn<BroadcastFn>(kBroadcast)(view);
}

void keepChoice(uint8_t* view) {
    uint32_t pov = 0;
    int32_t requestPov = 0;
    uint8_t scriptBlock = 0, comeBack = 0, requestOn = 0, pedBlock = 0, directorOwns = 0;
    uint64_t holdOwner = 0, holdFlag = 0;
    if (!rdOff(view, kPov, pov) || !rdOff(view, kRequestPov, requestPov) || !rdOff(view, kScriptBlock, scriptBlock) ||
        !rdOff(view, kComeBack, comeBack) || !rdOff(view, kRequestOn, requestOn) || !rdOff(view, kPedBlock, pedBlock) ||
        !rdOff(view, kDirectorOwns, directorOwns) || !rdOff(view, kHoldOwner, holdOwner) ||
        !rdOff(view, kHoldFlag, holdFlag))
        return;
    bool held = false;
    if (holdOwner && ptrOk(holdFlag)) {
        uint8_t h = 0;
        held = rd(reinterpret_cast<const void*>(holdFlag), h) && h;
    }
    const bool inCharge = gameplayInCharge();
    const bool cantEnter = scriptBlock || pedBlock || (requestOn && requestPov == int32_t(kPovThird));
    const bool notNow = cantEnter || comeBack || directorOwns || held;

    // The game itself switches right after this when the prompt was picked; only follow what it will do.
    if (promptPicked()) {
        g_picks.fetch_add(1);
        if (inCharge && !directorOwns) {
            if (pov == kPovFirst) {
                g_want.store(false);
                g_applied.store(false);
            } else if (!notNow) {
                g_want.store(true);
                g_applied.store(true);
            }
        }
        return;
    }
    if (g_want.load()) {
        if (inCharge && !notNow && (!g_applied.load() || pov == kPovThird)) {
            pushPov(view, kPovFirst, false);
            g_applied.store(true);
            g_forcedOn.fetch_add(1);
        }
        return;
    }
    if (!g_applied.load()) return;
    // Turned off from outside the menu (the toggle key, the fix being stopped): back to third person once allowed.
    view[kComeBack] = 0;
    if (!inCharge || directorOwns) return;
    g_applied.store(false);
    pushPov(view, kPovThird, true);
    g_restored.fetch_add(1);
}

void beforePromptsDetour(uint8_t* view, void* ped) {
    reinterpret_cast<BeforePromptsFn>(g_beforePromptsOrig)(view, ped);
    if (!g_fpLive.load() || !ptrOk(reinterpret_cast<uint64_t>(view))) return;
    g_view.store(view);
    g_updates.fetch_add(1);
    keepChoice(view);
}

// ---- first person: the prompt ---------------------------------------------------------------------------------------
uint64_t addPromptDetour(uint64_t list, uint32_t hash, uint64_t ctx) {
    const AddPromptFn original = reinterpret_cast<AddPromptFn>(g_addPromptOrig);
    if (g_fpLive.load() && cameFrom(_ReturnAddress(), kAddPromptReturn) && hash != kFirstPersonAction &&
        ptrOk(list) && ptrOk(ctx)) {
        original(list, kFirstPersonAction, ctx);
        g_promptsAdded.fetch_add(1);
    }
    return original(list, hash, ctx);
}

// ---- first person: no blink while nothing changes --------------------------------------------------------------------
uint64_t fxStartDetour(uint32_t fx, uint32_t layer, uint32_t a3, float a4, uint8_t a5) {
    const FxStartFn original = reinterpret_cast<FxStartFn>(g_fxStartOrig);
    if (layer == kBlinkLayer && g_fpLive.load() && cameFrom(_ReturnAddress(), kFxStartReturn)) {
        const uint64_t gd = globalPtr(kGameplayDirector);
        uint64_t meta = 0;
        uint32_t blink = 0;
        uint8_t active = 0, toThird = 0, toFirst = 0;
        const uint8_t* g = reinterpret_cast<const uint8_t*>(gd);
        if (ptrOk(gd) && rdOff(g, kGdMeta, meta) && ptrOk(meta) &&
            rdOff(reinterpret_cast<const uint8_t*>(meta), kGdMetaBlink, blink) && rdOff(g, kGdFirstActive, active) &&
            rdOff(g, kGdToThird, toThird) && rdOff(g, kGdToFirst, toFirst) && blink && fx == blink && active &&
            !toThird && !toFirst && gameplayInCharge()) {
            fx = 0;
            g_blinks.fetch_add(1);
        }
    }
    return original(fx, layer, a3, a4, a5);
}

// ---- FOV --------------------------------------------------------------------------------------------------------------
int fovCap() { return g_unlockCap.load() ? kFovMaxUnlocked : kFovMax; }

// The vertical FOV that gives `horizontal` degrees at 16:9 for a camera whose own vertical FOV is `native`, scaled in
// tan space against the game's 54-degree baseline (so zoom and lens changes keep their ratio). 0 if out of range.
float scaledFov(float native, int horizontal) {
    if (horizontal < kFovMin || horizontal > fovCap() || !(native >= 1.0f && native <= 130.0f)) return 0;
    const double rad = 3.14159265358979323846 / 180.0;
    const double k = std::tan(horizontal * rad / 2) * (9.0 / 16.0) / std::tan(27.0 * rad);
    const double v = 2.0 * std::atan(std::tan(native * rad / 2) * k) / rad;
    if (!std::isfinite(v) || v < 1.0) return 0;
    const double top = fovCap() > kFovMax ? 145.0 : 130.0;
    return float(v < top ? v : top);
}

// The horizontal FOV wanted for this camera, or 0 to leave it.
int wantedFov(bool first, bool inVehicle) {
    if (first) {
        const int v = (inVehicle ? g_fovVehicle : g_fovFoot).load();
        return v ? v : g_firstDefault.load();
    }
    const int tv = g_fovThirdVehicle.load();
    if (inVehicle && tv) return tv;
    return g_fovThird.load();
}

void publishDetour(uint8_t* frame) {
    if (g_fovLive.load() && ptrOk(reinterpret_cast<uint64_t>(frame))) {
        // Only the plain gameplay camera: one director (the gameplay one) and one camera, on foot or in a vehicle.
        const uint64_t gd = globalPtr(kGameplayDirector), dom = globalPtr(kDominantDirector);
        const uint64_t cam = globalPtr(kCamera);
        uint32_t directors = 0, cameras = 0, cls = 0;
        rd(vf::rva(kDirectorCount), directors);
        rd(vf::rva(kCameraCount), cameras);
        rd(vf::rva(kCameraClass), cls);
        if (directors == 1 && cameras == 1 && gd && dom == gd && ptrOk(cam) &&
            (cls == kClassOnFoot || cls == kClassInVehicle)) {
            const uint8_t* g = reinterpret_cast<const uint8_t*>(gd);
            uint64_t table = 0, camA = 0, camB = 0;
            uint32_t mode = 0;
            uint8_t flag = 1;
            float native = 0;
            if (rd(g, table) && table == vf::gameBase() + kGameplayTable && rdOff(g, kGdMode, mode) && mode == 1 &&
                rdOff(g, kGdFlag, flag) && !flag && rdOff(g, kGdCameraA, camA) && camA == cam &&
                rdOff(g, kGdCameraB, camB) && camB == cam && rdOff(g, kGdFrameFov, native)) {
                uint8_t* view = fn<ViewGetterFn>(kViewGetter)();
                uint64_t viewTable = 0;
                uint32_t pov = 0;
                if (ptrOk(reinterpret_cast<uint64_t>(view)) && rd(view, viewTable) &&
                    viewTable == vf::gameBase() + kViewTable && rdOff(view, kPov, pov)) {
                    const int vs = g_vehicleState.load();
                    const bool inVehicle = vs ? vs == 2 : cls == kClassInVehicle;
                    const int want = wantedFov(pov == kPovFirst, inVehicle);
                    float* lens = reinterpret_cast<float*>(frame + kFrameFov);
                    float now = 0;
                    const float to = want ? scaledFov(native, want) : 0.0f;
                    // Only while the frame still has the director's own value: blends and zooms are left alone.
                    if (to > 0 && rd(lens, now) && now != to && (now == native || g_hostChain.load())) {
                        *lens = to;
                        g_fovApplied.store(uint32_t(want) | (pov == kPovFirst ? 0x100u : 0u) |
                                           (inVehicle ? 0x200u : 0u));
                    }
                }
            }
        }
    }
    reinterpret_cast<PublishFn>(g_publishOrig)(frame);
}

// ---- settings ---------------------------------------------------------------------------------------------------------
// "default" -> 0, a number in range -> it, anything else -> `bad`.
int parseFov(const char* s, int bad) {
    if (!*s || !_stricmp(s, "default")) return 0;
    char* end = nullptr;
    const double d = strtod(s, &end);
    if (end == s || !std::isfinite(d)) return bad;
    const int v = int(std::lround(d));
    return v >= kFovMin && v <= fovCap() ? v : bad;
}

void readSettings(bool first) {
    char buf[64];
    g_unlockCap.store(vf::iniBool(FP_ID, "UnlockFovCap", false));
    const int foot = parseFov(vf::iniString(FP_ID, "FovOnFoot", "default", buf, sizeof(buf)), kFovDefault);
    const int veh = parseFov(vf::iniString(FP_ID, "FovInVehicle", "default", buf, sizeof(buf)), kFovDefault);
    const int third = parseFov(vf::iniString(FP_ID, "FovThirdPerson", "default", buf, sizeof(buf)), 0);
    const int thirdVeh = parseFov(vf::iniString(FP_ID, "FovThirdPersonVehicle", "default", buf, sizeof(buf)), 0);
    const bool changed = foot != g_fovFoot.load() || veh != g_fovVehicle.load() || third != g_fovThird.load() ||
                         thirdVeh != g_fovThirdVehicle.load();
    g_fovFoot.store(foot);
    g_fovVehicle.store(veh);
    g_fovThird.store(third);
    g_fovThirdVehicle.store(thirdVeh);
    g_toggleKey = vf::parseKey(vf::iniString(FP_ID, "ToggleKey", "", buf, sizeof(buf)));
    g_followHost = vf::iniBool(FP_ID, "FollowHostFov", true);
    g_fovRow = vf::iniBool(FP_ID, "FovPauseRow", false);
    if (first || changed) {
        char tp[48] = "the game's own";
        if (third || thirdVeh) snprintf(tp, sizeof(tp), "%d, in vehicles %d", third, thirdVeh ? thirdVeh : third);
        LOG("FOV (horizontal at 16:9): first person on foot %d, in vehicles %d; third person %s",
            foot ? foot : kFovDefault, veh ? veh : kFovDefault, tp);
    }
}

// The host's own first-person FOV slider (VODKA F10 -> Display -> Camera; Tequila's menu, Classic and native alike:
// settings.ini [picture] first_person_fov in LARP_DATA_DIR\7952987A, which both launchers set).
// When the player moves it during play, both first-person values follow and are saved.
struct HostFov {
    char path[MAX_PATH] = {};
    FILETIME stamp{};
    int last = -2;  // -2 not read yet
} g_host;

bool fileStamp(const char* path, FILETIME& out) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return false;
    out = a.ftLastWriteTime;
    return true;
}

void findHostSettings() {
    g_host = HostFov{};
    char dir[MAX_PATH] = {};
    const char* tail = "\\7952987A\\settings.ini";
    FILETIME t{};
    if (GetEnvironmentVariableA("LARP_DATA_DIR", dir, sizeof(dir)) && dir[0]) {
        snprintf(g_host.path, sizeof(g_host.path), "%s%s", dir, tail);
        if (fileStamp(g_host.path, t)) return;
    }
    // Without LARP_DATA_DIR: the launchers' own folders, Tequila's first when the program is Tequila's.
    bool tequila = false;
    if (GetModuleFileNameA(nullptr, dir, sizeof(dir))) {
        const char* name = strrchr(dir, '\\');
        tequila = name && !_strnicmp(name + 1, "tequila", 7);
    }
    if (GetEnvironmentVariableA("APPDATA", dir, sizeof(dir)) && dir[0]) {
        const char* const order[2] = {tequila ? "app.tequila.launcher" : "app.skuza.vodka",
                                      tequila ? "app.skuza.vodka" : "app.tequila.launcher"};
        for (const char* app : order) {
            snprintf(g_host.path, sizeof(g_host.path), "%s\\%s\\data%s", dir, app, tail);
            if (fileStamp(g_host.path, t)) return;
        }
    }
    if (GetModuleFileNameA(nullptr, dir, sizeof(dir))) {
        for (int up = 0; up < 8; ++up) {
            char* slash = strrchr(dir, '\\');
            if (!slash) break;
            *slash = 0;
            static const char* const kSubs[] = {"\\data", "\\gta-save"};
            for (const char* sub : kSubs) {
                snprintf(g_host.path, sizeof(g_host.path), "%s%s%s", dir, sub, tail);
                if (fileStamp(g_host.path, t)) return;
            }
        }
    }
    g_host.path[0] = 0;
}

int readHostFov() {
    char v[32] = {};
    GetPrivateProfileStringA("picture", "first_person_fov", "", v, sizeof(v), g_host.path);
    if (!v[0]) return 0;
    return parseFov(v, -1);
}

void pollHostFov() {
    if (!g_followHost || !g_host.path[0]) return;
    FILETIME t{};
    if (!fileStamp(g_host.path, t)) return;
    if (g_host.last != -2 && CompareFileTime(&t, &g_host.stamp) == 0) return;
    g_host.stamp = t;
    const int v = readHostFov();
    if (v < 0) return;  // not a value we take
    if (g_host.last == -2) {
        g_host.last = v;  // only changes made while playing are followed
        return;
    }
    if (v == g_host.last) return;
    g_host.last = v;
    char s[16];
    if (v) snprintf(s, sizeof(s), "%d", v);
    else strcpy(s, "default");
    vf::iniWrite(FP_ID, "FovOnFoot", s);
    vf::iniWrite(FP_ID, "FovInVehicle", s);
    LOG("the host's first-person FOV slider moved to %s: both first-person FOV values follow", s);
    readSettings(false);
}

// ---- start / stop -------------------------------------------------------------------------------------------------------
// The host offers first person in the camera menu itself: it rewrote the call that adds the camera prompt. (Tequila 2.0
// does that only with its `first_person_prompt` setting on.)
bool hostOwnsFirstPerson() { return !callsTo(kAddPromptCall, kAddPrompt); }
// The host runs its own code at the call before the prompts are read. Tequila 2.0 always does (with its first person off
// too): it calls the game's function first and then its own step, so our hook on that function still runs, and its step
// reads the same camera prompt (0x5596A781) this fix adds. Not a reason to stand down.
bool hostAtBeforePrompts() { return !callsTo(kBeforePromptsCall, kBeforePrompts); }
// A host that rewrote the call site but still jumps on to the game's function at the end (VODKA, and Tequila Classic and
// native: their stub saves the registers, runs their own FOV code, then `jmp [rip+0]` to +F51CB0). Our hook there runs after the host's change, so the
// FOV stays ours to set.
bool hostChainsToPublish() {
    uint8_t b[5] = {};
    if (!vf::readMem(vf::rva(kPublishCall), b, sizeof(b)) || b[0] != 0xE8) return false;
    int32_t rel = 0;
    memcpy(&rel, b + 1, 4);
    const uint64_t stub = reinterpret_cast<uint64_t>(vf::rva(kPublishCall)) + 5 + int64_t(rel);
    uint8_t c[256] = {};
    if (!vf::readMem(reinterpret_cast<const void*>(stub), c, sizeof(c))) return false;
    const uint64_t want = reinterpret_cast<uint64_t>(vf::rva(kPublish));
    for (size_t i = 0; i + 14 <= sizeof(c); ++i) {
        if (c[i] == 0xFF && c[i + 1] == 0x25 && !c[i + 2] && !c[i + 3] && !c[i + 4] && !c[i + 5]) {
            uint64_t to = 0;
            memcpy(&to, c + i + 6, 8);
            if (to == want) return true;
        }
    }
    return false;
}
bool hostOwnsFov() { return !callsTo(kPublishCall, kPublish) && !hostChainsToPublish(); }

void stopFirstPerson(bool turnOff) {
    g_fpLive.store(false);
    vf::unhook(g_hBeforePrompts);
    vf::unhook(g_hAddPrompt);
    vf::unhook(g_hFxStart);
    // Put the menu byte back only if it is still ours (a host may have written the same change).
    if (g_allowPatch.applied && vf::bytesAre(kMenuAllow, kMenuAllowNew, sizeof(kMenuAllowNew)) && !g_hostFp)
        g_allowPatch.restore();
    if (turnOff && g_applied.load()) {
        uint8_t* view = g_view.load();
        uint32_t pov = 0;
        if (view && rdOff(view, kPov, pov) && pov == kPovFirst) {
            fn<SetPovFn>(kSetPov)(view, kPovThird);
            LOG("first person off (the fix was switched off)");
        }
    }
    g_want.store(false);
    g_applied.store(false);
    g_fpOn = false;
}

void stopFov() {
    g_fovLive.store(false);
    vf::unhook(g_hPublish);
    g_fovOn = false;
}

bool startFirstPerson() {
    if (hostOwnsFirstPerson()) {
        g_hostFp = true;
        LOG("the host already offers first person in the camera menu (its own first-person prompt option is on): first person is "
            "left to the host");
        return false;
    }
    if (hostAtBeforePrompts())
        LOG("the host runs its own camera code where the game updates the view (Tequila 2.0 does, also with its first person "
            "off); this fix runs alongside it");
    if (!vf::bytesAre(kMenuAllow, kMenuAllowOld, sizeof(kMenuAllowOld)) &&
        !vf::bytesAre(kMenuAllow, kMenuAllowNew, sizeof(kMenuAllowNew))) {
        LOG("the camera menu code at +%08llX isn't build 1.0.2.1's; first person stays off", (unsigned long long)kMenuAllow);
        return false;
    }
    if (!vf::bytesAre(kSetPov, kSetPovStart, sizeof(kSetPovStart))) {
        LOG("the point-of-view setter isn't build 1.0.2.1's; first person stays off");
        return false;
    }
    g_hBeforePrompts = vf::hook(FP_ID, kBeforePrompts, reinterpret_cast<void*>(&beforePromptsDetour),
                                &g_beforePromptsOrig, kBeforePromptsStart, sizeof(kBeforePromptsStart));
    g_hAddPrompt = vf::hook(FP_ID, kAddPrompt, reinterpret_cast<void*>(&addPromptDetour), &g_addPromptOrig,
                            kAddPromptStart, sizeof(kAddPromptStart));
    if (!g_hBeforePrompts.id || !g_hAddPrompt.id) {
        LOG("first person stays off (a function it needs couldn't be hooked; another mod or the host may hook it)");
        stopFirstPerson(false);
        return false;
    }
    if (vf::bytesAre(kMenuAllow, kMenuAllowOld, sizeof(kMenuAllowOld)) &&
        !g_allowPatch.apply(kMenuAllow, kMenuAllowNew, sizeof(kMenuAllowNew), kMenuAllowOld)) {
        LOG("couldn't change the camera menu byte at +%08llX; first person stays off", (unsigned long long)kMenuAllow);
        stopFirstPerson(false);
        return false;
    }
    g_hFxStart = vf::hook(FP_ID, kFxStart, reinterpret_cast<void*>(&fxStartDetour), &g_fxStartOrig, kFxStartStart,
                          sizeof(kFxStartStart));
    if (!g_hFxStart.id) LOG("the first-person blink can't be left out (hook refused); first person works anyway");
    g_want.store(false);
    g_applied.store(false);
    g_fpLive.store(true);
    g_fpOn = true;
    return true;
}

bool startFov() {
    if (hostOwnsFov()) {
        g_hostFov = true;
        LOG("the host already sets the camera FOV at the same place; the FOV settings are left to the host");
        return false;
    }
    g_hostChain.store(!callsTo(kPublishCall, kPublish));
    if (g_hostChain.load()) LOG("the host has its own FOV code at the camera frame and then calls the game's: ours is set after it");
    bool ok = vf::bytesAre(kPublishCall - 8, kPublishArg, sizeof(kPublishArg));
    for (const Check& c : kFovChecks) ok = ok && vf::bytesAre(c.rva, c.bytes, c.n);
    if (!ok) {
        LOG("the camera FOV code isn't build 1.0.2.1's; the FOV settings stay off");
        return false;
    }
    g_hPublish = vf::hook(FP_ID, kPublish, reinterpret_cast<void*>(&publishDetour), &g_publishOrig, kPublishStart,
                          sizeof(kPublishStart));
    if (!g_hPublish.id) {
        LOG("the FOV settings stay off (the camera frame function couldn't be hooked)");
        return false;
    }
    g_fovLive.store(true);
    g_fovOn = true;
    return true;
}

// ---- the FOV page: a pause menu row that opens an alert page to set the first-person FOV ---------------------------------
// Scripts are paused while the pause menu is up, so the pick is handled in the row's callback and the page is watched by a
// thread of ours, as Quit Game does. g_pageLock guards the page state between the callback, that thread and tick.
SRWLOCK g_pageLock = SRWLOCK_INIT;
vise_handle_t g_fovEntry{};
uint64_t g_fovEntryRetry = 0;
uint64_t g_fovPage = 0;
uint64_t g_fovPageQuiet = 0;  // picks right after the page closes are the same press
HANDLE g_fovWatch = nullptr;
std::atomic<bool> g_fovWatchStop{false};
constexpr const char* kFovRowLabel = "First Person FOV";
constexpr const char* kFovButtons[] = {"Wider", "Done", "Narrower", "Default"};  // A, B, X, Y
constexpr int kFovStep = 5;

int currentFirstFov() {
    const int v = g_fovFoot.load();
    return v ? v : g_firstDefault.load();
}

void fovPageText(char* body, size_t n) {
    if (!g_fovOn) {
        snprintf(body, n, "The FOV can't be set right now: First Person is switched off, or the game's camera code isn't "
                 "build 1.0.2.1's.");
        return;
    }
    const int foot = currentFirstFov(), veh = g_fovVehicle.load() ? g_fovVehicle.load() : g_firstDefault.load();
    if (foot == veh)
        snprintf(body, n, "First-person field of view: %d degrees (on foot and in vehicles). Default is %d, range %d to %d.",
                 foot, g_firstDefault.load(), kFovMin, fovCap());
    else
        snprintf(body, n, "First-person field of view: %d degrees on foot, %d in vehicles. Wider or Narrower sets both. "
                 "Default is %d, range %d to %d.", foot, veh, g_firstDefault.load(), kFovMin, fovCap());
}

// Both first-person values to `v` (0 = default), saved in the ini.
void setFirstFov(int v) {
    char s[16];
    if (v) snprintf(s, sizeof(s), "%d", v);
    else strcpy(s, "default");
    g_fovFoot.store(v);
    g_fovVehicle.store(v);
    vf::iniWrite(FP_ID, "FovOnFoot", s);
    vf::iniWrite(FP_ID, "FovInVehicle", s);
    LOG("FOV page: first person set to %s", v ? s : "default");
}

void closeFovPage() {
    if (!g_fovPage) return;
    vf::GameUi ui;
    if (vf::gameUi(ui) && VF_UI_HAS(ui, page_close)) ui.page_close(ui.ctx, g_fovPage);
    g_fovPage = 0;
}

bool showFovPage() {
    vf::GameUi ui;
    if (!vf::gameUi(ui) || !VF_UI_HAS(ui, page_show) || !VF_UI_HAS(ui, page_poll) || !VF_UI_HAS(ui, page_close)) {
        LOG("FOV page: this VISE has no alert pages");
        return false;
    }
    char body[256];
    fovPageText(body, sizeof(body));
    uint64_t handle = 0;
    const vise_status_t st = ui.page_show(ui.ctx, kFovRowLabel, body, kFovButtons, 4, 0, 2, &handle);
    if (st != VISE_OK || !handle) {
        LOG("FOV page: the game's alert screen refused it (%s)", vise_status_name(st));
        return false;
    }
    g_fovPage = handle;
    return true;
}

// After a change: new text on the open page, or the page again if the press closed it.
void refreshFovPage() {
    vf::GameUi ui;
    char body[256];
    fovPageText(body, sizeof(body));
    if (vf::gameUi(ui) && VF_UI_HAS(ui, page_update) && ui.page_update(ui.ctx, g_fovPage, kFovRowLabel, body) == VISE_OK)
        return;
    g_fovPage = 0;
    showFovPage();
}

// Called with g_pageLock held.
void pollFovPage() {
    vf::GameUi ui;
    int32_t slot = 0;
    vise_status_t st = VISE_ERR_UNAVAILABLE;
    if (vf::gameUi(ui) && VF_UI_HAS(ui, page_poll)) st = ui.page_poll(ui.ctx, g_fovPage, &slot);
    if (st == VISE_OK && slot >= 1 && !g_fovOn) {
        closeFovPage();
        g_fovPageQuiet = GetTickCount64() + 500;
    } else if (st == VISE_OK && (slot == 1 || slot == 3)) {
        int v = currentFirstFov() + (slot == 1 ? kFovStep : -kFovStep);
        if (v < kFovMin) v = kFovMin;
        if (v > fovCap()) v = fovCap();
        setFirstFov(v == g_firstDefault.load() ? 0 : v);
        refreshFovPage();
    } else if (st == VISE_OK && slot == 4) {
        setFirstFov(0);
        refreshFovPage();
    } else if (st == VISE_OK && slot >= 2) {
        closeFovPage();
        g_fovPageQuiet = GetTickCount64() + 500;
    } else if (st == VISE_ERR_NOT_FOUND || st == VISE_ERR_INVALID_ARG || st == VISE_ERR_NOT_SUPPORTED) {
        g_fovPage = 0;  // closed by the game
        g_fovPageQuiet = GetTickCount64() + 500;
    }
}

DWORD WINAPI watchFovPage(void*) {
    while (!g_fovWatchStop.load()) {
        AcquireSRWLockExclusive(&g_pageLock);
        if (g_fovPage) pollFovPage();
        const bool open = g_fovPage != 0;
        ReleaseSRWLockExclusive(&g_pageLock);
        if (!open) break;
        Sleep(30);
    }
    return 0;
}

int32_t VISE_CALL onFovRow(void*, vise_handle_t) {
    AcquireSRWLockExclusive(&g_pageLock);
    if (!g_fovPage && GetTickCount64() >= g_fovPageQuiet && showFovPage()) {
        if (!g_fovWatch || WaitForSingleObject(g_fovWatch, 0) != WAIT_TIMEOUT) {
            if (g_fovWatch) CloseHandle(g_fovWatch);
            g_fovWatchStop.store(false);
            g_fovWatch = CreateThread(nullptr, 0, &watchFovPage, nullptr, 0, nullptr);
        }
    }
    ReleaseSRWLockExclusive(&g_pageLock);
    return 1;  // handled: the copied Settings action never runs for this row
}

// The row in the game's Settings screen, right after First Person's own switch.
void onFovButton() { onFovRow(nullptr, vise_handle_t{}); }
struct FovButtonAtLoad {
    FovButtonAtLoad() { vf::settingsButton(FP_ID, kFovRowLabel, &onFovButton); }
} g_fovButtonAtLoad;

void fovRowStop();
void fovRowTick() {
    AcquireSRWLockExclusive(&g_pageLock);
    if (g_fovPage) pollFovPage();  // also here, in case the watcher couldn't start
    ReleaseSRWLockExclusive(&g_pageLock);
    if (!g_fovRow || !g_fovOn) {
        const vise_host_api_v1* h = vf::host();
        if (vise_handle_valid(g_fovEntry) && VF_HOST_HAS(h, unregister_pause_entry)) h->unregister_pause_entry(h->ctx, g_fovEntry);
        g_fovEntry = vise_handle_t{};
        return;
    }
    const vise_host_api_v1* h = vf::host();
    const uint64_t now = GetTickCount64();
    if (vise_handle_valid(g_fovEntry) || now < g_fovEntryRetry || !VF_HOST_HAS(h, register_pause_entry)) return;
    g_fovEntryRetry = now + 5000;
    if (!vf::hasCapability("pause_menu")) return;
    vise_pause_entry_desc_v1 d{};
    d.size = sizeof(d);
    d.flags = VISE_PAUSE_ENTRY_FLAG_TOP_LEVEL;
    d.label = vise_str_view_t{kFovRowLabel, strlen(kFovRowLabel)};
    d.on_select = &onFovRow;
    d.icon_kind = VISE_PAUSE_ICON_DEFAULT;
    vise_handle_t handle{};
    const vise_status_t st = h->register_pause_entry(h->ctx, &d, &handle);
    if (st == VISE_OK && vise_handle_valid(handle)) {
        g_fovEntry = handle;
        LOG("pause menu row \"%s\" added", kFovRowLabel);
    } else {
        DEBUG("the FOV pause row couldn't be added: %s; trying again in 5 s", vise_status_name(st));
    }
}

void fovRowStop() {
    g_fovWatchStop.store(true);
    if (g_fovWatch) {
        WaitForSingleObject(g_fovWatch, 2000);
        CloseHandle(g_fovWatch);
        g_fovWatch = nullptr;
    }
    const vise_host_api_v1* h = vf::host();
    if (vise_handle_valid(g_fovEntry) && VF_HOST_HAS(h, unregister_pause_entry)) h->unregister_pause_entry(h->ctx, g_fovEntry);
    g_fovEntry = vise_handle_t{};
    AcquireSRWLockExclusive(&g_pageLock);
    closeFovPage();
    ReleaseSRWLockExclusive(&g_pageLock);
}

bool start() {
    g_hostFp = g_hostFov = false;
    g_clock = g_nextPoll = 0;
    g_noPromptSince = -1;
    g_saidPrompt = g_saidNoPrompt = g_saidFov = false;
    g_seenUpdates = g_updates.load();
    g_seenAdded = g_promptsAdded.load();
    g_seenPicks = g_picks.load();
    g_seenOn = g_forcedOn.load();
    g_seenOff = g_restored.load();
    g_seenBlinks = g_blinks.load();
    g_keyDown = false;
    if (!vf::gameBase()) {
        LOG("this isn't game build 1.0.2.1; the fix stays off");
        return false;
    }
    readSettings(true);
    findHostSettings();
    if (g_host.path[0]) {
        g_host.last = -2;
        pollHostFov();
        DEBUG("host settings: %s (first_person_fov %d)", g_host.path, g_host.last);
    }
    g_firstDefault.store(g_host.last > 0 ? g_host.last : kFovDefault);
    const bool fp = startFirstPerson();
    const bool fov = startFov();
    if (!fp && !fov) return false;
    LOG("ready: %s; %s", fp ? "first person is in the camera menu (gamepad: open the camera menu, pick first person)"
                            : "first person is not added",
        fov ? "FOV settings on" : "FOV settings off");
    if (fp && g_toggleKey) LOG("ToggleKey also switches first person");
    return true;
}

bool gameFocused() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

void tick(double dt) {
    g_clock += dt;
    fovRowTick();

    // On foot or in a vehicle, for the FOV.
    const vf::Entity ped = vf::playerPed();
    if (!ped.valid()) {
        g_vehicleState.store(0);
    } else {
        vf::Native n;
        if (n.arg(ped).arg(false).arg(false).arg(false).call(kNativeInAnyVehicle)) g_vehicleState.store(n.retBool() ? 2 : 1);
    }

    // The toggle key: the same choice as the menu prompt, kept by the camera update.
    if (g_fpOn && g_toggleKey) {
        const bool down = (GetAsyncKeyState(g_toggleKey) & 0x8000) != 0 && gameFocused();
        if (down && !g_keyDown) {
            const bool want = !g_want.load();
            if (want) g_applied.store(false);
            g_want.store(want);
            DEBUG("toggle key: first person %s", want ? "wanted" : "not wanted");
        }
        g_keyDown = down;
    }

    // What the detours did since the last frame.
    const uint32_t updates = g_updates.load(), added = g_promptsAdded.load(), picks = g_picks.load();
    const uint32_t on = g_forcedOn.load(), off = g_restored.load(), blinks = g_blinks.load();
    if (g_fpOn && added != g_seenAdded && !g_saidPrompt) {
        g_saidPrompt = true;
        LOG("the first-person prompt is in the camera menu");
    }
    if (picks != g_seenPicks) DEBUG("first-person prompt picked (now %s)", g_want.load() ? "on" : "off");
    if (on != g_seenOn) DEBUG("first person put back on");
    if (off != g_seenOff) DEBUG("first person off, back to third person");
    if (blinks != g_seenBlinks && g_seenBlinks == 0) DEBUG("first-person blink left out (first time)");
    if (g_fpOn && !g_saidPrompt && !g_saidNoPrompt && updates != g_seenUpdates) {
        if (g_noPromptSince < 0) g_noPromptSince = g_clock;
        else if (g_clock - g_noPromptSince > 20) {
            g_saidNoPrompt = true;
            LOG("the camera updates, but the camera menu hasn't asked for its prompts in 20 s (normal until the camera "
                "menu is opened)");
        }
    }
    g_seenUpdates = updates;
    g_seenAdded = added;
    g_seenPicks = picks;
    g_seenOn = on;
    g_seenOff = off;
    g_seenBlinks = blinks;
    const uint32_t applied = g_fovApplied.exchange(0);
    if (applied && int(applied) != g_lastFovLogged.load()) {
        g_lastFovLogged.store(int(applied));
        if (!g_saidFov) {
            g_saidFov = true;
            LOG("FOV applied to the camera");
        }
        DEBUG("FOV %u (%s, %s)", applied & 0xFF, (applied & 0x100) ? "first person" : "third person",
              (applied & 0x200) ? "in a vehicle" : "on foot");
    }

    // Once a second: settings, the host's FOV slider, and whether the host took over the camera code.
    if (g_clock < g_nextPoll) return;
    g_nextPoll = g_clock + 1.0;
    readSettings(false);
    pollHostFov();
    if (g_fpOn && hostOwnsFirstPerson()) {
        g_hostFp = true;
        LOG("the host now offers first person in the camera menu itself; this fix leaves first person to it");
        stopFirstPerson(false);
    }
    if (g_fovOn && hostOwnsFov()) {
        g_hostFov = true;
        LOG("the host now sets the camera FOV; this fix leaves the FOV to it");
        stopFov();
    }
}

void stop() {
    fovRowStop();
    stopFirstPerson(true);
    stopFov();
}

}  // namespace
}  // namespace fp

VF_FIX(FirstPerson) = {
    FP_ID,
    "First Person",
    "Adds the game's own first-person view to the camera menu, with a field-of-view page in the game's Settings.",
    "0.3.1",
    true,
    "; Horizontal field of view at 16:9 in first person: default (90) or 70-120 (70-150 with UnlockFovCap=1).\r\n"
    "FovOnFoot=default\r\n"
    "FovInVehicle=default\r\n"
    "; Third person: default leaves the game's camera alone, or 70-120.\r\n"
    "FovThirdPerson=default\r\n"
    "; Third person in vehicles: default uses FovThirdPerson.\r\n"
    "FovThirdPersonVehicle=default\r\n"
    "; 1 = allow FOV values up to 150.\r\n"
    "UnlockFovCap=0\r\n"
    "; 1 = when the host's own first-person FOV slider is moved while playing, both first-person values follow.\r\n"
    "FollowHostFov=1\r\n"
    "; The FOV is set in game from the \"First Person FOV\" row in Settings > Vice Fixes. 1 = also a row in the pause menu.\r\n"
    "FovPauseRow=0\r\n"
    "; A keyboard key that also switches first person (empty = none).\r\n"
    "ToggleKey=\r\n",
    fp::start,
    fp::tick,
    fp::stop,
};
