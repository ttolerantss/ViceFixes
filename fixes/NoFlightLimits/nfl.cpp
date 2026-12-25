// No Flight Limits: takes away the height limit for aircraft and the game's map edge.
//
// Height: both of the game's flight models (rotor and wing) ask one small function for an extra downward force each
// physics step. That force grows as the aircraft gets near 2700 m (the game's world ceiling), so climbing gets harder
// and harder. The fix makes that function always answer "no force" (a 1-byte patch, put back by stop()).
//
// Map edge: the game keeps one box for "the world the player may be in" (X and Y from the player tunables, -10000..10000
// by default). Outside it, a vehicle is pushed back towards the middle and a swimming player dies after a timer. The fix
// widens that box (and the tunables it's built from) to just inside the engine's own world size, and switches off the
// swimming check. These are data writes, made again whenever the game changes them back, and undone by stop().
//
// See NOTES.md for where every address comes from.
#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstring>

#include "vf.h"

#define NFL_ID "NoFlightLimits"
#define LOG(...) vf::log(NFL_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(NFL_ID, __VA_ARGS__)

namespace nfl {
namespace {

// ---- build 1.0.2.1 addresses (RVAs) ----------------------------------------------------------------------------------
// The aircraft height push: f(out, climb, z, heightAboveGround). At +0x08: `vxorps; vucomiss xmm3,xmm0; ja +1; ret`.
// The patch turns `ja +1` into `ja +0` (one byte, so it's written in one go): either way the next instruction is that
// `ret`, so the function always returns with its output zeroed.
constexpr uint64_t kCeilingFn = 0x02C9190;
constexpr uint64_t kCeilingCheckAt = kCeilingFn + 0x08;
constexpr uint8_t kCeilingCheck[] = {0xC5, 0xF8, 0x57, 0xC0, 0xC5, 0xF8, 0x2E, 0xD8, 0x77, 0x01, 0xC3};
constexpr uint64_t kCeilingPatchAt = kCeilingFn + 0x11;  // the jump distance of that `ja`
constexpr uint8_t kCeilingOld[] = {0x01};
constexpr uint8_t kCeilingNew[] = {0x00};

// The player world limits.
constexpr uint64_t kTunables = 0x0A9AD760;           // CPlayerInfo tunables (static, size 0xA50)
constexpr uint64_t kTunedLimits = kTunables + 0x328;  // MaxWorldLimitsPlayerX, ...Y, MinWorldLimitsPlayerX, ...Y (floats)
constexpr uint64_t kGuardWorld = kTunables + 0x3A8;   // GuardWorldExtents (bool): the swimming-outside-the-limits check
constexpr uint64_t kLimitsMin = 0x09E24F30;           // (minX, minY, minZ, minX), 16-byte aligned
constexpr uint64_t kLimitsMax = 0x09E24F40;           // (maxX, maxY, maxZ, maxX)
constexpr uint64_t kLimitsBuilt = 0x09E24F50;         // byte: 1 once the box has been built from the tunables

// Code that reads those, checked byte for byte before anything is written: if any differ, this isn't the code we
// studied and the map part stays off.
struct Anchor {
    uint64_t at;
    uint8_t bytes[9];
    size_t n;
    const char* what;
};
constexpr Anchor kMapAnchors[] = {
    // cmp byte ptr [GuardWorldExtents], 1   (is the player outside the limits?)
    {0x097D0D5, {0x80, 0x3D, 0x2C, 0x0A, 0x03, 0x0A, 0x01}, 7, "the outside-the-limits test"},
    // vmovaps xmm1, [limits min] / vcmpleps xmm0, xmm0, [limits max]
    {0x097D0FD, {0xC5, 0xF8, 0x28, 0x0D, 0x2B, 0x7E, 0x4A, 0x09}, 8, "the outside-the-limits test (min)"},
    {0x097D10A, {0xC5, 0xF8, 0xC2, 0x05, 0x2D, 0x7E, 0x4A, 0x09, 0x02}, 9, "the outside-the-limits test (max)"},
    // the vehicle push-back: vmovaps xmm7, [limits min] / vmovaps xmm10, [limits max]
    {0x2839F54, {0xC5, 0xF8, 0x28, 0x3D, 0xD4, 0xAF, 0x5E, 0x07}, 8, "the push-back (min)"},
    {0x2839F5C, {0xC5, 0x78, 0x28, 0x15, 0xDC, 0xAF, 0x5E, 0x07}, 8, "the push-back (max)"},
    // building the box: vmovups xmm0, [MaxWorldLimitsPlayerX] / vmovups xmm1, [MinWorldLimitsPlayerX]
    {0x2838B40, {0xC5, 0xF8, 0x10, 0x05, 0x40, 0x4F, 0x17, 0x08}, 8, "the box builder (max)"},
    {0x2838B48, {0xC5, 0xF8, 0x10, 0x0D, 0x40, 0x4F, 0x17, 0x08}, 8, "the box builder (min)"},
};

// The new X/Y half-size of the box. The engine's own world is +-32768 (it checks that in many places); this stays just
// inside it, so the game's push-back still works as a last guard at the very edge of what the engine can handle.
constexpr float kWide = 32000.0f;

constexpr uint64_t kGetEntityCoords = 0x6C660BB25792A0F9ull;  // GET_ENTITY_COORDS(entity, alive) -> vector

// ---- state ---------------------------------------------------------------------------------------------------------
struct Config {
    bool noAltitude = true;
    bool noMapEdge = true;
};
Config g_cfg;

vf::Patch g_ceiling;
bool g_mapOn = false;

bool g_tunedSaved = false;
float g_tunedOrig[4] = {};
uint8_t g_guardOrig = 1;
bool g_boxSaved = false;
float g_boxMinOrig[4] = {}, g_boxMaxOrig[4] = {};
int g_rewrites = 0;       // how often the game put a value back (for the log)
double g_logClock = 0;    // debug position line
bool g_toldOutside = false;

void* at(uint64_t rva) { return vf::rva(rva); }

bool readFloats(uint64_t rva, float* out, int n) { return vf::readMem(at(rva), out, size_t(n) * sizeof(float)); }

bool sane(float v) { return std::isfinite(v) && std::fabs(v) <= 1.0e6f; }

// A box from the game is believable: finite, not huge, min below max on X and Y, and lane 3 repeats X.
bool saneBox(const float* mn, const float* mx) {
    for (int i = 0; i < 4; ++i)
        if (!sane(mn[i]) || !sane(mx[i])) return false;
    return mn[0] < mx[0] && mn[1] < mx[1] && mn[2] < mx[2] && mn[3] == mn[0] && mx[3] == mx[0];
}

// Writes n floats only if they differ. True if they're right afterwards.
bool hold(uint64_t rva, const float* want, int n, bool* wrote) {
    float now[4];
    if (n > 4 || !readFloats(rva, now, n)) return false;
    if (memcmp(now, want, size_t(n) * sizeof(float)) == 0) return true;
    if (!vf::writeMem(at(rva), want, size_t(n) * sizeof(float))) return false;
    if (wrote) *wrote = true;
    return true;
}

// ---- height --------------------------------------------------------------------------------------------------------
bool startAltitude() {
    if (!vf::bytesAre(kCeilingCheckAt, kCeilingCheck, sizeof(kCeilingCheck))) {
        LOG("the aircraft height code isn't what this fix expects (+%08llX): the height limit stays",
            (unsigned long long)kCeilingCheckAt);
        return false;
    }
    if (!g_ceiling.apply(kCeilingPatchAt, kCeilingNew, sizeof(kCeilingNew), kCeilingOld)) {
        LOG("couldn't patch the aircraft height code (+%08llX): the height limit stays", (unsigned long long)kCeilingPatchAt);
        return false;
    }
    LOG("aircraft height limit off (no extra downward push near 2700 m)");
    return true;
}

// ---- map edge ------------------------------------------------------------------------------------------------------
bool startMapEdge() {
    for (const Anchor& a : kMapAnchors) {
        if (!vf::bytesAre(a.at, a.bytes, a.n)) {
            LOG("%s at +%08llX isn't what this fix expects: the map edge stays", a.what, (unsigned long long)a.at);
            return false;
        }
    }
    float tuned[4];
    uint8_t guard = 0xFF;
    if (!readFloats(kTunedLimits, tuned, 4) || !vf::readMem(at(kGuardWorld), &guard, 1)) {
        LOG("couldn't read the player world limits: the map edge stays");
        return false;
    }
    if (!sane(tuned[0]) || !sane(tuned[1]) || !sane(tuned[2]) || !sane(tuned[3]) || !(tuned[2] < tuned[0]) ||
        !(tuned[3] < tuned[1]) || guard > 1) {
        LOG("the player world limits look wrong (max %.1f,%.1f min %.1f,%.1f guard %u): the map edge stays", tuned[0],
            tuned[1], tuned[2], tuned[3], unsigned(guard));
        return false;
    }
    memcpy(g_tunedOrig, tuned, sizeof(tuned));
    g_guardOrig = guard;
    g_tunedSaved = true;
    g_boxSaved = false;
    LOG("the game's map limits: X %.0f..%.0f, Y %.0f..%.0f (swimming check %s); widening to +-%.0f", tuned[2], tuned[0],
        tuned[3], tuned[1], guard ? "on" : "off", kWide);
    return true;
}

void tickMapEdge() {
    bool wrote = false;
    const float tuned[4] = {kWide, kWide, -kWide, -kWide};
    if (!hold(kTunedLimits, tuned, 4, &wrote)) return;
    const uint8_t off = 0;
    uint8_t guard = 1;
    if (vf::readMem(at(kGuardWorld), &guard, 1) && guard != 0 && vf::writeMem(at(kGuardWorld), &off, 1)) wrote = true;

    uint8_t built = 0;
    if (!vf::readMem(at(kLimitsBuilt), &built, 1) || built != 1) return;  // the box isn't built yet: it'll use our tunables
    float mn[4], mx[4];
    if (!readFloats(kLimitsMin, mn, 4) || !readFloats(kLimitsMax, mx, 4)) return;
    if (!g_boxSaved) {
        if (!saneBox(mn, mx)) {
            LOG("the game's world-limit box looks wrong (%.1f,%.1f,%.1f .. %.1f,%.1f,%.1f): left alone", mn[0], mn[1], mn[2],
                mx[0], mx[1], mx[2]);
            // Put the tunables back too and stop: something here isn't what this fix was written for.
            vf::writeMem(at(kTunedLimits), g_tunedOrig, sizeof(g_tunedOrig));
            vf::writeMem(at(kGuardWorld), &g_guardOrig, 1);
            g_tunedSaved = false;
            g_mapOn = false;
            return;
        }
        memcpy(g_boxMinOrig, mn, sizeof(mn));
        memcpy(g_boxMaxOrig, mx, sizeof(mx));
        g_boxSaved = true;
        DEBUG("world-limit box was X %.0f..%.0f Y %.0f..%.0f Z %.0f..%.0f", mn[0], mx[0], mn[1], mx[1], mn[2], mx[2]);
    }
    // X, Y and the X copy in lane 3 go wide; Z (lane 2) is kept as the game has it.
    const float wantMin[4] = {-kWide, -kWide, mn[2], -kWide};
    const float wantMax[4] = {kWide, kWide, mx[2], kWide};
    hold(kLimitsMin, wantMin, 4, &wrote);
    hold(kLimitsMax, wantMax, 4, &wrote);
    if (wrote) {
        ++g_rewrites;
        if (g_rewrites <= 3)
            LOG("map limits widened%s", g_rewrites > 1 ? " again (the game had set them back)" : "");
        else
            DEBUG("map limits widened again (%d times)", g_rewrites);
    }
}

void stopMapEdge() {
    if (g_tunedSaved) {
        vf::writeMem(at(kTunedLimits), g_tunedOrig, sizeof(g_tunedOrig));
        vf::writeMem(at(kGuardWorld), &g_guardOrig, 1);
    }
    if (g_boxSaved && saneBox(g_boxMinOrig, g_boxMaxOrig)) {
        vf::writeMem(at(kLimitsMin), g_boxMinOrig, sizeof(g_boxMinOrig));
        vf::writeMem(at(kLimitsMax), g_boxMaxOrig, sizeof(g_boxMaxOrig));
    }
    g_tunedSaved = false;
    g_boxSaved = false;
}

// Debug only: where the player is, every 5 s, and once when past the game's old limits.
void tickLog(double dt) {
    if (!vf::debugOn() && g_toldOutside) return;
    g_logClock += dt > 0 ? dt : 0;
    if (g_logClock < 5.0) return;
    g_logClock = 0;
    const vf::Entity ped = vf::playerPed();
    if (!ped.valid()) return;
    const vf::Entity veh = vf::vehicleOf(ped);
    vf::Native n;
    n.arg(veh.valid() ? veh : ped).arg(false);
    if (!n.call(kGetEntityCoords) || n.c.return_count < 2) return;
    float x, y, z;
    const uint64_t r0 = n.ret(0), r1 = n.ret(1);
    const uint32_t xb = uint32_t(r0), yb = uint32_t(r0 >> 32), zb = uint32_t(r1);
    memcpy(&x, &xb, 4);
    memcpy(&y, &yb, 4);
    memcpy(&z, &zb, 4);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    DEBUG("%s at %.0f, %.0f, height %.0f", veh.valid() ? "vehicle" : "player", x, y, z);
    if (g_tunedSaved && !g_toldOutside &&
        (x > g_tunedOrig[0] || y > g_tunedOrig[1] || x < g_tunedOrig[2] || y < g_tunedOrig[3])) {
        g_toldOutside = true;
        LOG("past the game's old map limit (%.0f, %.0f): nothing should push you back now", x, y);
    }
}

// ---- the fix -------------------------------------------------------------------------------------------------------
bool start() {
    g_cfg.noAltitude = vf::iniBool(NFL_ID, "NoHeightLimit", true);
    g_cfg.noMapEdge = vf::iniBool(NFL_ID, "NoMapLimit", true);
    if (!g_cfg.noAltitude && !g_cfg.noMapEdge) {
        LOG("both NoHeightLimit and NoMapLimit are 0: nothing to do");
        return false;
    }
    if (!vf::gameBase()) {
        LOG("not game build 1.0.2.1: off");
        return false;
    }
    const bool alt = g_cfg.noAltitude && startAltitude();
    g_mapOn = g_cfg.noMapEdge && startMapEdge();
    g_rewrites = 0;
    g_logClock = 0;
    g_toldOutside = false;
    if (!alt && !g_mapOn) {
        g_ceiling.restore();
        return false;
    }
    if (g_mapOn) tickMapEdge();
    return true;
}

void tick(double dt) {
    if (g_mapOn) tickMapEdge();
    tickLog(dt);
}

void stop() {
    g_ceiling.restore();
    stopMapEdge();
    g_mapOn = false;
}

}  // namespace
}  // namespace nfl

VF_FIX(NoFlightLimits) = {
    NFL_ID,
    "No Flight Limits",
    "No height limit for planes and helicopters, and no map edge pushing you back. Save first: far out the game can crash.",
    "0.1.0",
    true,
    "; Planes and helicopters are no longer pushed down as they climb towards 2700 m. 1 = on, 0 = off.\r\n"
    "NoHeightLimit=1\r\n"
    "; The map edge no longer pushes vehicles back or drowns you for swimming out (up to the engine's own edge, 32000 m).\r\n"
    "; Far outside the map the game can crash: save first. 1 = on, 0 = off.\r\n"
    "NoMapLimit=1\r\n",
    nfl::start,
    nfl::tick,
    nfl::stop,
};
