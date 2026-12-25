// First Person: the game's own first-person camera, reached through the normal camera-view control.
//
// The game keeps the player's camera point of view in one camera system (type hash 0x2B95EA5E). Its field +0x98 is 0 for
// the third-person views and 2 for first person, and the rest of the game already reacts to it (the follow cameras, the
// HUD and the vehicle cameras all test it). The view control (Xbox View button) only steps through the third-person
// views (+0xAC, 0..3); first person has its own input that nothing in this build lets the player press, and the script
// command for the view mode refuses anything above 2.
//
// This fix hooks the function that steps to the next view (image+0x42245C0), only when the view control calls it:
//   - after the farthest view, instead of wrapping round to the nearest one, it turns first person on;
//   - in first person, the next press turns it off again, back to the nearest view.
// The game skips the view control while first person is on, so one jump (two bytes at image+0x42243D4) is removed to let
// the press through. Turning first person on and off goes through the game's own setter (image+0x5711080), and the game
// still takes first person away when a mission, cutscene or script asks it to, the same as for its own toggle.
//
// If the host already offers a first-person view of its own, this fix stays out of the way: it checks the bytes of the
// camera code it relies on before it starts (a host that patched them in shows up there), and if first person is ever
// switched on by something other than this fix, it removes its hook and patch and stays off.
#include <windows.h>

#include <intrin.h>

#include <atomic>
#include <cstdint>
#include <cstring>

#include "vf.h"

#pragma intrinsic(_ReturnAddress)

#define FP_ID "FirstPerson"
#define LOG(...) vf::log(FP_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(FP_ID, __VA_ARGS__)

namespace fp {
namespace {

// ---- build 1.0.2.1 --------------------------------------------------------------------------------------------------
constexpr uint64_t kNextView = 0x42245C0;      // void NextView(view*): +0xAC = the next third-person view
constexpr uint64_t kNextViewFromPress = 0x42243DE;  // where the view-control branch of the update returns from it
constexpr uint64_t kPressBranch = 0x42243C8;   // that branch: ...; cmp [rsi+98h],0; jne skip; mov rcx,rsi; call NextView
constexpr uint64_t kPressSkip = 0x42243D4;     // the "jne skip" (75 0F) that leaves out the view control in first person
constexpr uint64_t kSetPov = 0x5711080;        // void SetPov(view*, int): +0x9C = old +0x98, +0x98 = new

// The camera view system's fields.
constexpr size_t kPov = 0x98;            // int: 0 third person, 2 first person
constexpr size_t kHoldOwner = 0x30;      // with +0x38: a camera hold; when both are set, *(+0x38) != 0 means held
constexpr size_t kHoldFlag = 0x38;
constexpr size_t kRequestId = 0xA8;      // int, with +0xD6
constexpr size_t kView = 0xAC;           // int: the third-person view, 0 nearest .. 3
constexpr size_t kScriptBlockA = 0xD3;   // byte: first person not allowed now
constexpr size_t kRequestOn = 0xD6;      // byte: with +0xA8 == 0, first person not allowed now
constexpr size_t kScriptBlockB = 0xDE;   // byte: first person not allowed now
constexpr int kPovThird = 0;
constexpr int kPovFirst = 2;

// _IS_IN_FULL_FIRST_PERSON_MODE: +0x98 == 2, or first person waiting to come back (+0xD4) after the game took it away.
constexpr uint64_t kNativeIsFirstPerson = 0x6BA55EF6A2A154F5ull;

// The hook site: the function's first 32 bytes.
constexpr uint8_t kNextViewStart[32] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x8B, 0x91, 0xAC, 0x00, 0x00,
                                        0x00, 0x48, 0x89, 0xCE, 0xE8, 0x9C, 0x02, 0x00, 0x00, 0x89, 0x86,
                                        0xAC, 0x00, 0x00, 0x00, 0x89, 0xC7, 0x80, 0xBE, 0xD9, 0x00};
// The view-control branch around the jump that is removed.
constexpr uint8_t kPressBranchBytes[22] = {0x80, 0xF3, 0x01, 0x75, 0x18, 0x83, 0xBE, 0x98, 0x00, 0x00, 0x00,
                                           0x00, 0x75, 0x0F, 0x48, 0x89, 0xF1, 0xE8, 0xE2, 0x01, 0x00, 0x00};
constexpr uint8_t kPressSkipOld[2] = {0x75, 0x0F};
constexpr uint8_t kPressSkipNew[2] = {0x90, 0x90};
// The setter, whole.
constexpr uint8_t kSetPovBytes[24] = {0x8B, 0x81, 0x98, 0x00, 0x00, 0x00, 0x39, 0xD0, 0x75, 0x01, 0xC3, 0x89,
                                      0x81, 0x9C, 0x00, 0x00, 0x00, 0x89, 0x91, 0x98, 0x00, 0x00, 0x00, 0xEB};

// The camera view code this fix relies on, as FNV-1a 64 hashes of the original bytes. A host or mod that changed any of
// it (for instance to add its own first-person view) makes the fix stay off.
struct Region {
    const char* name;
    uint64_t rva;
    uint32_t size;
    uint64_t fnv;
};
constexpr Region kRegions[] = {
    {"the camera view update", 0x42240E0, 0x420, 0x663DD05DCBDA4EBEull},
    {"the view broadcast", 0x4224500, 0xC0, 0x1694CDD1658477D8ull},
    {"the next-view function", 0x42245C0, 0x60, 0xE8941DE6AD1EC1D5ull},
    {"the first-person hold check", 0x4224620, 0xE0, 0x78DA7853884ADB43ull},
    {"the point-of-view setter", 0x5711080, 0x18, 0xC92C274EC4CF1BB0ull},
};

// ---- state ----------------------------------------------------------------------------------------------------------
using NextViewFn = void (*)(uint8_t* view);
using SetPovFn = void (*)(uint8_t* view, int pov);

void* g_nextViewOriginal = nullptr;  // VISE fills it in
vise_handle_t g_hook{};
vf::Patch g_pressPatch;

std::atomic<bool> g_live{false};         // the detour acts (otherwise it only calls the original)
std::atomic<uint8_t*> g_view{nullptr};    // the camera view system, as last seen by the detour
std::atomic<bool> g_owned{false};        // first person is on because of this fix
std::atomic<uint32_t> g_changes{0};      // bumped each time the detour changes the point of view
std::atomic<bool> g_inVehicle{false};    // from the script thread
bool g_onFoot = true;                    // settings
bool g_inVehicles = true;

bool g_standingDown = false;  // something else switched first person on: hook and patch removed, the fix idles
bool g_prevFirst = false;
uint32_t g_prevChanges = 0;
int g_nativeFails = 0;

// ---- memory ---------------------------------------------------------------------------------------------------------
bool readI32(const uint8_t* at, int& out) { return vf::readMem(at, &out, sizeof(out)); }
bool readU8(const uint8_t* at, uint8_t& out) { return vf::readMem(at, &out, sizeof(out)); }
bool readPtr(const uint8_t* at, uint64_t& out) { return vf::readMem(at, &out, sizeof(out)); }

uint64_t hashRegion(uint64_t rva, uint32_t size, bool& ok) {
    uint64_t h = 0xCBF29CE484222325ull;
    uint8_t buf[256];
    ok = true;
    for (uint32_t done = 0; done < size;) {
        const uint32_t n = size - done < sizeof(buf) ? size - done : uint32_t(sizeof(buf));
        if (!vf::readMem(vf::rva(rva + done), buf, n)) {
            ok = false;
            return 0;
        }
        for (uint32_t i = 0; i < n; ++i) {
            h ^= buf[i];
            h *= 0x100000001B3ull;
        }
        done += n;
    }
    return h;
}

// Calls the game's setter. No C++ objects here: __try needs a plain frame.
bool setPov(uint8_t* view, int pov) {
    const SetPovFn set = reinterpret_cast<SetPovFn>(vf::rva(kSetPov));
    __try {
        set(view, pov);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Why first person can't come on now, or nullptr. The same conditions under which the game takes it away again.
const char* blockedReason(const uint8_t* view) {
    const bool inVehicle = g_inVehicle.load();
    if (inVehicle && !g_inVehicles) return "off in vehicles (InVehicles=0)";
    if (!inVehicle && !g_onFoot) return "off on foot (OnFoot=0)";
    uint64_t owner = 0, flag = 0;
    if (!readPtr(view + kHoldOwner, owner) || !readPtr(view + kHoldFlag, flag)) return "the camera state can't be read";
    if (owner && flag) {
        uint8_t held = 0;
        if (!readU8(reinterpret_cast<const uint8_t*>(flag), held)) return "the camera state can't be read";
        if (held) return "the game is holding the camera";
    }
    uint8_t a = 0, b = 0, req = 0;
    int reqId = 0;
    if (!readU8(view + kScriptBlockA, a) || !readU8(view + kScriptBlockB, b) || !readU8(view + kRequestOn, req) ||
        !readI32(view + kRequestId, reqId))
        return "the camera state can't be read";
    if (a || b) return "a script has blocked first person";
    if (req == 1 && reqId == 0) return "a camera request doesn't allow first person";
    return nullptr;
}

// ---- the hook -------------------------------------------------------------------------------------------------------
// Runs on the game's thread, in the camera view update.
void nextViewDetour(uint8_t* view) {
    const NextViewFn original = reinterpret_cast<NextViewFn>(g_nextViewOriginal);
    const uint64_t from = reinterpret_cast<uint64_t>(_ReturnAddress());
    // Only the view control: the update also calls this to replace a view that isn't available.
    if (!g_live.load() || !view || from != vf::gameBase() + kNextViewFromPress) {
        original(view);
        return;
    }
    g_view.store(view);
    int pov = 0, before = 0;
    if (!readI32(view + kPov, pov) || !readI32(view + kView, before)) {
        original(view);
        return;
    }
    if (pov == kPovFirst) {
        // Leave first person for the third-person view under it (the nearest one: see below).
        if (setPov(view, kPovThird)) {
            g_owned.store(false);
            g_changes.fetch_add(1);
            DEBUG("first person off, back to view %d", before);
        }
        return;
    }
    if (pov != kPovThird) return;  // as without the patch: the view control does nothing in other states

    original(view);
    int after = before;
    readI32(view + kView, after);
    if (after > before) return;  // still stepping through the third-person views

    // The farthest view came round to the first again: first person comes in between. The nearest view stays set
    // underneath, so leaving first person goes there.
    if (const char* why = blockedReason(view)) {
        DEBUG("view %d -> %d; first person isn't available now: %s", before, after, why);
        return;
    }
    g_owned.store(true);
    if (setPov(view, kPovFirst)) {
        g_changes.fetch_add(1);
        DEBUG("view %d -> first person", before);
    } else {
        g_owned.store(false);
    }
}

// ---- start / stop ---------------------------------------------------------------------------------------------------
void removeAll() {
    g_live.store(false);
    vf::unhook(g_hook);
    g_pressPatch.restore();
}

bool isFirstPerson(bool& out) {
    vf::Native n;
    if (!n.call(kNativeIsFirstPerson)) return false;
    out = n.retBool();
    return true;
}

bool start() {
    g_onFoot = vf::iniBool(FP_ID, "OnFoot", true);
    g_inVehicles = vf::iniBool(FP_ID, "InVehicles", true);
    g_standingDown = false;
    g_nativeFails = 0;
    if (!g_onFoot && !g_inVehicles) {
        LOG("OnFoot=0 and InVehicles=0: nothing to do");
        return false;
    }
    if (!vf::gameBase()) {
        LOG("this isn't game build 1.0.2.1; the fix stays off");
        return false;
    }
    for (const Region& r : kRegions) {
        bool ok = false;
        const uint64_t h = hashRegion(r.rva, r.size, ok);
        if (!ok) {
            LOG("%s (+%08llX) can't be read; the fix stays off", r.name, (unsigned long long)r.rva);
            return false;
        }
        if (h != r.fnv) {
            LOG("%s (+%08llX) isn't the game's original code (hash %016llX, expected %016llX). The host or another mod "
                "has changed it, possibly for a first-person view of its own; this fix stays off so they don't fight",
                r.name, (unsigned long long)r.rva, (unsigned long long)h, (unsigned long long)r.fnv);
            return false;
        }
    }
    if (!vf::bytesAre(kPressBranch, kPressBranchBytes, sizeof(kPressBranchBytes)) ||
        !vf::bytesAre(kSetPov, kSetPovBytes, sizeof(kSetPovBytes)) ||
        !vf::bytesAre(kNextView, kNextViewStart, sizeof(kNextViewStart))) {
        LOG("the camera view code doesn't match build 1.0.2.1; the fix stays off");
        return false;
    }
    bool first = false;
    if (!isFirstPerson(first)) {
        LOG("VISE refused the first-person check (native %016llX); the fix stays off",
            (unsigned long long)kNativeIsFirstPerson);
        return false;
    }
    if (first) {
        LOG("first person is already on, and not from this fix: the host seems to have its own first-person view. "
            "This fix stays off so they don't fight");
        return false;
    }

    g_hook = vf::hook(FP_ID, kNextView, reinterpret_cast<void*>(&nextViewDetour), &g_nextViewOriginal, kNextViewStart,
                      sizeof(kNextViewStart));
    if (!g_hook.id) return false;  // logged by vf::hook
    if (!g_pressPatch.apply(kPressSkip, kPressSkipNew, sizeof(kPressSkipNew), kPressSkipOld)) {
        LOG("couldn't patch the view-control branch at +%08llX; the fix stays off", (unsigned long long)kPressSkip);
        vf::unhook(g_hook);
        return false;
    }
    g_owned.store(false);
    g_prevFirst = false;
    g_prevChanges = g_changes.load();
    g_live.store(true);
    LOG("ready: the camera-view control goes on to first person after the farthest view (on foot %s, in vehicles %s)",
        g_onFoot ? "on" : "off", g_inVehicles ? "on" : "off");
    DEBUG("hook +%08llX, patch +%08llX, setter +%08llX", (unsigned long long)kNextView, (unsigned long long)kPressSkip,
          (unsigned long long)kSetPov);
    return true;
}

void tick(double) {
    if (g_standingDown) return;
    g_inVehicle.store(vf::vehicleOf(vf::playerPed()).valid());

    bool first = false;
    if (!isFirstPerson(first)) {
        if (++g_nativeFails == 300) LOG("the first-person check keeps failing; another first-person view can't be noticed");
        return;
    }
    const uint32_t changes = g_changes.load();
    const bool quiet = changes == g_prevChanges;  // the detour changed nothing since the last frame
    if (first && !g_prevFirst && quiet && !g_owned.load()) {
        // Not this fix, and not the game bringing back first person it took away (that keeps the check true).
        LOG("first person was switched on by something else (the host's own first-person option?). This fix removes "
            "its hook and patch and stays off so the two don't fight");
        removeAll();
        g_standingDown = true;
        return;
    }
    if (!first && quiet && g_owned.load()) {
        g_owned.store(false);  // the game took it away for good (no comeback pending)
        DEBUG("first person ended by the game");
    }
    g_prevFirst = first;
    g_prevChanges = changes;
}

void stop() {
    const bool owned = g_owned.load();
    removeAll();
    uint8_t* view = g_view.load();
    if (owned && view) {
        int pov = 0;
        if (readI32(view + kPov, pov) && pov == kPovFirst && setPov(view, kPovThird))
            LOG("first person off (the fix was switched off)");
    }
    g_owned.store(false);
    g_standingDown = false;
}

}  // namespace
}  // namespace fp

VF_FIX(FirstPerson) = {
    FP_ID,
    "First Person",
    "The camera-view control goes on to the game's own first-person view after the farthest view.",
    "0.1.0",
    true,
    "; First person on foot: 1 = on, 0 = off.\r\n"
    "OnFoot=1\r\n"
    "; First person in vehicles: 1 = on, 0 = off.\r\n"
    "InVehicles=1\r\n",
    fp::start,
    fp::tick,
    fp::stop,
};
