// No Flight Limits: takes away the height limit for aircraft and the game's map limit.
//
// The method (four code/data patches and one held value, with their addresses and bytes for build 1.0.2.1) is ported
// from ViceUnbound (MIT, see THIRD_PARTY_NOTICES.txt and NOTES.md):
//   - the air density table (heights 0, 800, 2000 m; densities 1, 1, 0) scales every aerodynamic force, so nothing
//     flies above 2000 m: its last density becomes 1;
//   - the engine-power drain above the ceiling asks a getter how far above it the aircraft is: that getter always
//     answers 0;
//   - the game's own ceiling override object (read by the engine cut and the minimap altimeter) is held at 100000 m;
//   - the entity update deletes anything at or above 5400 m: that height becomes 100000 m;
//   - far from the map, one "out of bounds" state drives every penalty (taking aircraft away from pilots and the rest):
//     it is always given 0.
// Every byte is checked first (already-patched bytes from an earlier load are accepted), and stop() puts all of it back.
#include <windows.h>

#include <cstdint>
#include <cstring>
#include <initializer_list>

#include "vf.h"

#define NFL_ID "NoFlightLimits"
#define LOG(...) vf::log(NFL_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(NFL_ID, __VA_ARGS__)

namespace nfl {
namespace {

// ---- build 1.0.2.1 addresses (RVAs) ----------------------------------------------------------------------------------
// Air density table: 3 heights then 3 densities (floats). The last density is the one changed.
constexpr uint64_t kAirTable = 0x0651C2A0;
constexpr float kAirHead[5] = {0.f, 800.f, 2000.f, 1.f, 1.f};
constexpr uint64_t kAirTopDensity = kAirTable + 5 * sizeof(float);

// "How far above the ceiling" getter: `test rcx,rcx; je +0A; cmp byte [rcx+30],2; je ...`. Its first je becomes jmp.
constexpr uint64_t kAboveCeilingFn = 0x0018F650;
constexpr uint8_t kAboveCeilingHead[15] = {0x48, 0x85, 0xC9, 0x74, 0x0A, 0x80, 0x79, 0x30,
                                           0x02, 0x0F, 0x84, 0x11, 0x00, 0x00, 0x00};
constexpr uint64_t kAboveCeilingJump = kAboveCeilingFn + 3;
constexpr uint8_t kOpJe = 0x74, kOpJmp = 0xEB;

// The ceiling override: a global pointer to an object with a flags byte (bit 0x02 = override on) and a float height.
// Checked through the code that reads it: `mov r14,[global]` and `test byte [r14+452h],2`.
constexpr uint64_t kCeilingReadAt = 0x00B84932;
constexpr uint8_t kCeilingRead[7] = {0x4C, 0x8B, 0x35, 0x27, 0x79, 0x97, 0x06};
constexpr uint64_t kCeilingTestAt = 0x00B84B38;
constexpr uint8_t kCeilingTest[8] = {0x41, 0xF6, 0x86, 0x52, 0x04, 0x00, 0x00, 0x02};
constexpr uint64_t kCeilingGlobal = 0x074FC260;
constexpr size_t kCeilingFlags = 0x452, kCeilingHeight = 0x45C;
constexpr uint8_t kCeilingOn = 0x02;

// The entity-update height cutoff (5400 m), read only by `vmovss xmm2,[cutoff]` at +0037523D.
constexpr uint64_t kCutoff = 0x06161B44;
constexpr uint64_t kCutoffReadAt = 0x0037523D;
constexpr uint8_t kCutoffRead[8] = {0xC5, 0xFA, 0x10, 0x15, 0xFF, 0xC8, 0xDE, 0x05};
constexpr float kStockCutoff = 5400.f;

// The one write of the "out of bounds" state: `mov edi,ecx` becomes `xor edi,edi`. Checked with the 9 bytes before it.
constexpr uint64_t kBoundsWrite = 0x05BB0566;
constexpr uint8_t kBoundsLead[9] = {0x48, 0x85, 0xF6, 0x74, 0x2E, 0x48, 0x83, 0xC6, 0x08};
constexpr uint8_t kBoundsStock[2] = {0x89, 0xCF};  // mov edi, ecx
constexpr uint8_t kBoundsZero[2] = {0x31, 0xFF};   // xor edi, edi

constexpr float kNoLimit = 100000.f;  // the new ceiling and cutoff height
constexpr double kHoldEvery = 0.5;    // seconds between checks of the ceiling override

// ---- patches ---------------------------------------------------------------------------------------------------------
// A small write whose stock and patched bytes are both known, so an earlier load's leftovers are fine and stop() always
// writes the stock bytes back.
struct Swap {
    uint64_t at;
    uint8_t stock[4];
    uint8_t ours[4];
    size_t n;
    const char* what;
    bool on;

    // 1 = stock, 2 = already ours, 0 = neither
    int state() const {
        uint8_t now[4] = {};
        if (!vf::readMem(vf::rva(at), now, n)) return 0;
        if (!memcmp(now, stock, n)) return 1;
        if (!memcmp(now, ours, n)) return 2;
        return 0;
    }
    bool apply() {
        on = vf::writeMem(vf::rva(at), ours, n);
        return on;
    }
    void undo() {
        if (on) vf::writeMem(vf::rva(at), stock, n);
        on = false;
    }
};

template <class T>
void bytesOf(const T& v, uint8_t* out) {
    memcpy(out, &v, sizeof(T));
}

Swap g_air{}, g_above{}, g_cutoff{}, g_bounds{};

void setUpSwaps() {
    g_air = Swap{kAirTopDensity, {}, {}, sizeof(float), "the air density table", false};
    bytesOf(0.f, g_air.stock);
    bytesOf(1.f, g_air.ours);
    g_above = Swap{kAboveCeilingJump, {kOpJe}, {kOpJmp}, 1, "the above-the-ceiling getter", false};
    g_cutoff = Swap{kCutoff, {}, {}, sizeof(float), "the entity height cutoff", false};
    bytesOf(kStockCutoff, g_cutoff.stock);
    bytesOf(kNoLimit, g_cutoff.ours);
    g_bounds = Swap{kBoundsWrite, {kBoundsStock[0], kBoundsStock[1]}, {kBoundsZero[0], kBoundsZero[1]}, 2,
                    "the out-of-bounds state", false};
}

// ---- the ceiling override --------------------------------------------------------------------------------------------
uint8_t* g_ceilObj = nullptr;  // the object we hold, null: none yet
bool g_ceilHadOverride = false;
float g_ceilHadHeight = 0.f;
double g_holdClock = 0;

void holdCeiling() {
    uint8_t* obj = nullptr;
    if (!vf::readMem(vf::rva(kCeilingGlobal), &obj, sizeof(obj)) || !obj) return;
    uint8_t flags = 0;
    float height = 0.f;
    if (!vf::readMem(obj + kCeilingFlags, &flags, 1) || !vf::readMem(obj + kCeilingHeight, &height, sizeof(height)))
        return;
    if (obj != g_ceilObj) {
        // A new object (a new session, or the first look). If it already holds our height, an earlier load left it.
        const bool leftByUs = height == kNoLimit;
        g_ceilObj = obj;
        g_ceilHadOverride = !leftByUs && (flags & kCeilingOn);
        g_ceilHadHeight = leftByUs ? 0.f : height;
        DEBUG("ceiling override object found (game override %s, %.0f m)", g_ceilHadOverride ? "on" : "off",
              g_ceilHadHeight);
    }
    if (height != kNoLimit) vf::writeMem(obj + kCeilingHeight, &kNoLimit, sizeof(kNoLimit));
    if (!(flags & kCeilingOn)) {
        const uint8_t on = uint8_t(flags | kCeilingOn);
        vf::writeMem(obj + kCeilingFlags, &on, 1);
    }
}

void releaseCeiling() {
    if (!g_ceilObj) return;
    uint8_t* obj = nullptr;
    uint8_t flags = 0;
    // Only if the game still uses the same object.
    if (vf::readMem(vf::rva(kCeilingGlobal), &obj, sizeof(obj)) && obj == g_ceilObj &&
        vf::readMem(obj + kCeilingFlags, &flags, 1)) {
        vf::writeMem(obj + kCeilingHeight, &g_ceilHadHeight, sizeof(g_ceilHadHeight));
        const uint8_t back = uint8_t(g_ceilHadOverride ? (flags | kCeilingOn) : (flags & ~kCeilingOn));
        vf::writeMem(obj + kCeilingFlags, &back, 1);
    }
    g_ceilObj = nullptr;
}

// ---- checks ------------------------------------------------------------------------------------------------------------
bool heightCodeKnown() {
    float air[5] = {};
    uint8_t above[sizeof(kAboveCeilingHead)] = {};
    if (!vf::readMem(vf::rva(kAirTable), air, sizeof(air)) || memcmp(air, kAirHead, sizeof(air)) != 0) {
        LOG("the air density table isn't what this fix expects: the height limit stays");
        return false;
    }
    if (!vf::readMem(vf::rva(kAboveCeilingFn), above, sizeof(above))) return false;
    if (above[3] == kOpJmp) above[3] = kOpJe;
    if (memcmp(above, kAboveCeilingHead, sizeof(above)) != 0) {
        LOG("the above-the-ceiling getter isn't what this fix expects: the height limit stays");
        return false;
    }
    if (!vf::bytesAre(kCeilingReadAt, kCeilingRead, sizeof(kCeilingRead)) ||
        !vf::bytesAre(kCeilingTestAt, kCeilingTest, sizeof(kCeilingTest))) {
        LOG("the ceiling override code isn't what this fix expects: the height limit stays");
        return false;
    }
    if (!vf::bytesAre(kCutoffReadAt, kCutoffRead, sizeof(kCutoffRead))) {
        LOG("the entity height cutoff code isn't what this fix expects: the height limit stays");
        return false;
    }
    for (const Swap* s : {&g_air, &g_above, &g_cutoff})
        if (!s->state()) {
            LOG("%s holds an unexpected value: the height limit stays", s->what);
            return false;
        }
    return true;
}

bool boundsCodeKnown() {
    if (!vf::bytesAre(kBoundsWrite - sizeof(kBoundsLead), kBoundsLead, sizeof(kBoundsLead)) || !g_bounds.state()) {
        LOG("the out-of-bounds code isn't what this fix expects: the map limit stays");
        return false;
    }
    return true;
}

// ---- the fix -----------------------------------------------------------------------------------------------------------
bool g_heightOn = false;

void undoAll() {
    g_air.undo();
    g_above.undo();
    g_cutoff.undo();
    g_bounds.undo();
    releaseCeiling();
    g_heightOn = false;
}

bool start() {
    const bool wantHeight = vf::iniBool(NFL_ID, "NoHeightLimit", true);
    const bool wantMap = vf::iniBool(NFL_ID, "NoMapLimit", true);
    if (!wantHeight && !wantMap) {
        LOG("both NoHeightLimit and NoMapLimit are 0: nothing to do");
        return false;
    }
    if (!vf::gameBase()) {
        LOG("not game build 1.0.2.1: off");
        return false;
    }
    setUpSwaps();
    g_ceilObj = nullptr;
    g_holdClock = kHoldEvery;  // look at the ceiling override on the first tick

    bool map = false;
    if (wantHeight && heightCodeKnown()) {
        g_heightOn = g_air.apply() && g_above.apply() && g_cutoff.apply();
        if (!g_heightOn) {
            LOG("couldn't write the height patches: the height limit stays");
            g_air.undo();
            g_above.undo();
            g_cutoff.undo();
        }
    }
    if (wantMap && boundsCodeKnown()) {
        map = g_bounds.apply();
        if (!map) LOG("couldn't write the out-of-bounds patch: the map limit stays");
    }
    if (!g_heightOn && !map) return false;
    LOG("%s%s%s", g_heightOn ? "no altitude limit" : "", g_heightOn && map ? ", " : "", map ? "no map limit" : "");
    return true;
}

void tick(double dt) {
    if (!g_heightOn) return;
    g_holdClock += dt > 0 ? dt : 0;
    if (g_holdClock < kHoldEvery) return;
    g_holdClock = 0;
    holdCeiling();
}

void stop() { undoAll(); }

}  // namespace
}  // namespace nfl

VF_FIX(NoFlightLimits) = {
    NFL_ID,
    "No Flight Limits",
    "No altitude limit for planes and helicopters, and no map limit. Save first: far out the game can crash.",
    "0.2.0",
    true,
    "; Planes and helicopters keep their lift and engine power at any height, and don't vanish above 5400 m.\r\n"
    "; 1 = on, 0 = off.\r\n"
    "NoHeightLimit=1\r\n"
    "; Far from the map the game no longer takes your aircraft away or applies other out-of-bounds penalties.\r\n"
    "; Far outside the map the game can crash: save first. 1 = on, 0 = off.\r\n"
    "NoMapLimit=1\r\n",
    nfl::start,
    nfl::tick,
    nfl::stop,
};
