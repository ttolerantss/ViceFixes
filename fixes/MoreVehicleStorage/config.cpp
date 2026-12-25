// More Vehicle Storage: its settings, the [MoreVehicleStorage] section of the ini.
#include <cstdio>
#include <cstdlib>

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
}

}  // namespace mvs
