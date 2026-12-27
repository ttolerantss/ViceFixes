// More Vehicle Storage: its settings, the [MoreVehicleStorage] section of the ini.
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

#include "mvs.h"

namespace mvs {
namespace {
Config g_cfg;
}

const Config& cfg() { return g_cfg; }

int largestUpgrade() {
    int m = 0;
    for (int t : kVanillaBags)
        if (g_cfg.upgrade[t] > m) m = g_cfg.upgrade[t];
    return m;
}

void loadConfig() {
    g_cfg = Config{};
    char extra[512];
    vf::iniString(MVS_ID, "ExtraBoxItems", "", extra, sizeof(extra));
    for (char* p = extra; *p && g_cfg.extraBoxCount < 32;) {
        char* end = nullptr;
        const unsigned long h = strtoul(p, &end, 16);
        if (end == p) {
            ++p;
            continue;
        }
        if (h) g_cfg.extraBoxes[g_cfg.extraBoxCount++] = uint32_t(h);
        p = end;
    }
    const int defaults[kMaxBags + 1] = {0, 0, 4, 4, 6, 0, 10, 0, 0, 0, 16};
    for (int t : kVanillaBags) {
        char key[16];
        snprintf(key, sizeof(key), "Trunk%d", t);
        const int v = vf::iniInt(MVS_ID, key, defaults[t] ? defaults[t] : t);
        // Never smaller than the normal trunk: the mod only ever adds space.
        g_cfg.upgrade[t] = (v > t && v <= kMaxBags) ? v : 0;
    }

    g_cfg.backSeats = vf::iniBool(MVS_ID, "BackSeatBags", true);
    vf::iniString(MVS_ID, "PutText", "Put Bag on Back Seat", g_cfg.textPut, sizeof(g_cfg.textPut));
    vf::iniString(MVS_ID, "TakeText", "Take Bag", g_cfg.textTake, sizeof(g_cfg.textTake));
    for (char* text : {g_cfg.textPut, g_cfg.textTake})
        for (char* c = text; *c; ++c)
            if (static_cast<unsigned char>(*c) < 0x20) *c = ' ';  // the game's prompt takes no control characters
    g_cfg.seatX = vf::iniFloat(MVS_ID, "SeatOffsetX", g_cfg.seatX);
    g_cfg.seatY = vf::iniFloat(MVS_ID, "SeatOffsetY", g_cfg.seatY);
    g_cfg.seatZ = vf::iniFloat(MVS_ID, "SeatOffsetZ", g_cfg.seatZ);
    g_cfg.seatTurn = vf::iniFloat(MVS_ID, "SeatTurn", g_cfg.seatTurn);
    g_cfg.minSize = vf::iniFloat(MVS_ID, "MinBagSize", g_cfg.minSize);
    g_cfg.maxSize = vf::iniFloat(MVS_ID, "MaxBagSize", g_cfg.maxSize);
    g_cfg.frontGap = vf::iniFloat(MVS_ID, "FrontGap", g_cfg.frontGap);
    g_cfg.reach = vf::iniFloat(MVS_ID, "Reach", g_cfg.reach);
    g_cfg.sideReach = vf::iniFloat(MVS_ID, "SideReach", g_cfg.sideReach);
    g_cfg.animation = vf::iniBool(MVS_ID, "DoorAnimation", false);
    g_cfg.keepCar = vf::iniBool(MVS_ID, "KeepCar", true);

    g_cfg.tidy = vf::iniBool(MVS_ID, "TidyBags", true);
    g_cfg.tidyAuto = vf::iniBool(MVS_ID, "TidyAuto", false);
    g_cfg.tidyShowNothing = vf::iniBool(MVS_ID, "TidyShowNothing", true);
    g_cfg.tidyMix = vf::iniBool(MVS_ID, "TidyMixKinds", true);
    g_cfg.tidyMovement = vf::iniBool(MVS_ID, "TidyMovement", true);
    g_cfg.tidyShortcut = vf::iniBool(MVS_ID, "TidyShortcut", true);
}

}  // namespace mvs
