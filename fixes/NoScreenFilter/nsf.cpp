// No Screen Filter: takes the game's screen filters off.
//
// The vignette, the screen gradient, the warm color temperature, film grain, lens effects and heat haze are all
// timecycle values: one float each, worked out every frame from the weather and then from the game's timecycle
// modifiers. VISE (0.4.0 and newer, with the 1.0.2.1 profile's timecycle hook) writes any value a mod holds into that
// frame after the modifiers have run, and keeps writing it until the mod clears it. This fix uses only VISE's three
// timecycle natives; it has no patches or hooks of its own.
//
// For every effect the ini switches off, the fix holds each of its values for as long as it runs:
//   - off (1/true): at the value's neutral number;
//   - part strength (a number between 0 and 1): neutral + strength * (the game's value - neutral), recomputed ten times
//     a second from the game's own value (VISE reports the game's value even while the override is held).
// Every value is set again every 2 s, in case something else cleared it. A compare key gives everything back until it
// is pressed again.
#include <windows.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "vf.h"

// The compare key reads the keyboard and the foreground window.
#pragma comment(lib, "user32.lib")

#define NSF_ID "NoScreenFilter"
#define LOG(...) vf::log(NSF_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(NSF_ID, __VA_ARGS__)

namespace nsf {
namespace {

// VISE's timecycle natives (core/include/vise/timecycle_vars.hpp in VISE).
constexpr uint64_t kSetVar = 0x5649534554435631ull;    // VISE::_SET_TIMECYCLE_VAR_OVERRIDE (u32 hash, f32) -> bool
constexpr uint64_t kClearVar = 0x5649534554435630ull;  // VISE::_CLEAR_TIMECYCLE_VAR_OVERRIDE (u32 hash) -> bool
constexpr uint64_t kGetVar = 0x5649534554435647ull;    // VISE::_GET_TIMECYCLE_VAR (u32 hash) -> f32 (NaN: unknown)

constexpr ULONGLONG kReassertMs = 2000;   // every held value is set again this often
constexpr ULONGLONG kFollowMs = 100;      // part-strength values follow the game's value this often
constexpr ULONGLONG kGameReportMs = 300000;  // the game's own values go to the log this often

// The game's name hash (one-at-a-time over the lower-cased name), as its timecycle name table and VISE use it.
constexpr uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (; *s; ++s) {
        char c = *s;
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        h += uint8_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}
// Checked against the game's own name table in game_scarlett_master.exe 1.0.2.1.
static_assert(joaat("postfx_vignette_intensity") == 0xC51C8494u, "joaat");
static_assert(joaat("hh_ly1_maxIntensity") == 0x1B08B712u, "joaat");

struct TcValue {
    const char* name;  // as the game's timecycle files spell it
    float off;         // the number at which it adds nothing
};

// Vignette: the vignette itself and the screen gradient (a color multiplier per band, 1 = none, plus the dynamic
// darkening of the bands and edges that the game's effects switch on, 0 = none, and the switch for that heuristic).
constexpr TcValue kVignetteValues[] = {
    {"postfx_vignette_intensity", 0.f},
    {"postfx_grad_top_col_mult", 1.f},
    {"postfx_grad_middle_col_mult", 1.f},
    {"postfx_grad_bottom_col_mult", 1.f},
    {"postfx_grad_top_dynamic_mult", 0.f},
    {"postfx_grad_middle_dynamic_mult", 0.f},
    {"postfx_grad_bot_dynamic_mult", 0.f},
    {"postfx_grad_left_dynamic_mult", 0.f},
    {"postfx_grad_center_dynamic_mult", 0.f},
    {"postfx_grad_right_dynamic_mult", 0.f},
    {"postfx_grad_dynamic_contrast_heuristic_enable", 0.f},
};
// Color filter: the warm color temperature offset and its tint.
constexpr TcValue kColorValues[] = {
    {"color_temperature_target", 0.f},
    {"color_temperature_tint", 0.f},
};
constexpr TcValue kGrainValues[] = {
    {"postfx_noise", 0.f},
};
// Lens: chromatic aberration and lens distortion.
constexpr TcValue kLensValues[] = {
    {"chrom_aberration_coeff", 0.f},
    {"chrom_aberration_coeff2", 0.f},
    {"lens_dist_coeff", 0.f},
    {"lens_dist_cube_coeff", 0.f},
};
// Heat haze: the least and most strength of each of its four layers.
constexpr TcValue kHazeValues[] = {
    {"hh_ly1_minIntensity", 0.f}, {"hh_ly1_maxIntensity", 0.f}, {"hh_ly2_minIntensity", 0.f},
    {"hh_ly2_maxIntensity", 0.f}, {"hh_ly3_minIntensity", 0.f}, {"hh_ly3_maxIntensity", 0.f},
    {"hh_ly4_minIntensity", 0.f}, {"hh_ly4_maxIntensity", 0.f},
};

struct Effect {
    const char* key;    // ini key
    const char* oldKey; // the key's spelling in 0.1.0 inis, read when the new one is missing (or nullptr)
    const char* label;  // for the log
    bool offByDefault;
    const TcValue* values;
    int count;
};
#define NSF_EFFECT(key, old, label, def, arr) {key, old, label, def, arr, int(sizeof(arr) / sizeof(arr[0]))}
constexpr Effect kEffects[] = {
    NSF_EFFECT("Vignette", nullptr, "vignette", true, kVignetteValues),
    NSF_EFFECT("ColorFilter", "ColourFilter", "color filter", true, kColorValues),
    NSF_EFFECT("FilmGrain", nullptr, "film grain", false, kGrainValues),
    NSF_EFFECT("LensEffects", nullptr, "lens effects", false, kLensValues),
    NSF_EFFECT("HeatHaze", nullptr, "heat haze", false, kHazeValues),
};
#undef NSF_EFFECT
constexpr int kEffectCount = int(sizeof(kEffects) / sizeof(kEffects[0]));
constexpr int kMaxSlots = 32;  // every value of every effect (26) fits

struct Slot {
    const TcValue* value = nullptr;
    int effect = 0;
    float strength = 0.f;  // how much of the game's value stays: 0 = the off number
    uint32_t hash = 0;
    bool held = false;
    bool absent = false;  // the game has no such value
    float game = NAN;     // the game's own value, last read
};

Slot g_slots[kMaxSlots];
int g_slotCount = 0;
float g_strength[kEffectCount] = {};  // 1 = left to the game
bool g_anyPartial = false;
int g_compareKey = 0;
char g_compareName[32] = "";
bool g_compareDown = false;
bool g_comparing = false;
bool g_dead = false;  // VISE refused a timecycle native: nothing more is done
bool g_firstReportDone = false;
ULONGLONG g_lastSet = 0, g_lastFollow = 0, g_lastGameReport = 0;

// An effect's ini value: 1/true = off (strength 0), 0/false = the game's (strength 1), between = that share kept.
// (The ini counts how much to take away; the strength is how much stays.)
float strengthFromIni(const Effect& e) {
    char text[32];
    char def[32];
    strcpy(def, e.offByDefault ? "1" : "0");
    if (e.oldKey) vf::iniString(NSF_ID, e.oldKey, def, def, sizeof(def));
    vf::iniString(NSF_ID, e.key, def, text, sizeof(text));
    if (!_stricmp(text, "true") || !_stricmp(text, "yes") || !_stricmp(text, "on")) return 0.f;
    if (!_stricmp(text, "false") || !_stricmp(text, "no") || !_stricmp(text, "off")) return 1.f;
    char* end = nullptr;
    const double v = strtod(text, &end);
    if (end == text || !std::isfinite(v)) {
        LOG("%s=%s should be 1, 0 or a number between; using %s", e.key, text, def);
        return e.offByDefault ? 0.f : 1.f;
    }
    if (v >= 1.0) return 0.f;
    if (v <= 0.0) return 1.f;
    return float(1.0 - v);
}

bool menuOpen() {
    const vise_host_api_v1* h = vf::host();
    if (!h || h->size < offsetof(vise_host_api_v1, is_menu_open) + sizeof(h->is_menu_open) || !h->is_menu_open)
        return false;
    int32_t open = 0;
    return h->is_menu_open(h->ctx, &open) == VISE_OK && open != 0;
}

bool compareKeyDown() {
    if (!g_compareKey) return false;
    HWND w = GetForegroundWindow();
    if (!w) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId()) return false;
    return (GetAsyncKeyState(g_compareKey) & 0x8000) != 0;
}

void dropAll();

void fail(const char* native) {
    if (g_dead) return;
    g_dead = true;
    LOG("VISE refused %s; the screen filters are left to the game until it restarts", native);
    dropAll();
}

// The game's own value of a timecycle value; false if the call itself failed.
bool gameValue(uint32_t hash, float& out) {
    vf::Native n;
    n.arg(unsigned(hash));
    if (!n.call(kGetVar)) return false;
    out = n.retFloat();
    return true;
}

// Sets one slot's override. `first`: also say why a value can't be held.
void setSlot(Slot& s, bool first) {
    float target = s.value->off;
    if (first || s.strength > 0.f) {
        if (!gameValue(s.hash, s.game)) {
            fail("VISE::_GET_TIMECYCLE_VAR");
            return;
        }
        if (std::isnan(s.game)) {
            if (first) {
                s.absent = true;
                LOG("%s: the game has no timecycle value %s; skipped", kEffects[s.effect].label, s.value->name);
            }
            if (s.strength > 0.f) return;
        }
        if (s.strength > 0.f) target = s.value->off + s.strength * (s.game - s.value->off);
    }
    if (s.absent) return;
    vf::Native n;
    n.arg(unsigned(s.hash)).arg(target);
    if (!n.call(kSetVar)) {
        fail("VISE::_SET_TIMECYCLE_VAR_OVERRIDE");
        return;
    }
    if (n.retBool()) {
        if (!s.held) DEBUG("holding %s at %.3f", s.value->name, double(target));
        s.held = true;
    } else if (first || s.held) {
        // VISE holds at most 64 values at once, shared by every mod.
        LOG("%s: %s couldn't be held (no free VISE override slot)", kEffects[s.effect].label, s.value->name);
        s.held = false;
    }
}

// Sets every slot (onlyPartial: just the part-strength ones). The first time, logs what each effect got.
void setAll(bool first, bool onlyPartial = false) {
    for (int i = 0; i < g_slotCount && !g_dead; ++i) {
        if (onlyPartial && g_slots[i].strength <= 0.f) continue;
        setSlot(g_slots[i], first);
    }
    if (!first || g_dead) return;
    for (int e = 0; e < kEffectCount; ++e) {
        if (g_strength[e] >= 1.f) {
            LOG("%s: left to the game", kEffects[e].label);
            continue;
        }
        int held = 0;
        for (int i = 0; i < g_slotCount; ++i) held += (g_slots[i].effect == e && g_slots[i].held) ? 1 : 0;
        if (g_strength[e] > 0.f)
            LOG("%s at %.0f%% of the game's: %d of %d values held", kEffects[e].label, double(g_strength[e]) * 100.0,
                held, kEffects[e].count);
        else
            LOG("%s off: %d of %d values held", kEffects[e].label, held, kEffects[e].count);
    }
}

void dropAll() {
    for (int i = 0; i < g_slotCount; ++i) {
        Slot& s = g_slots[i];
        if (!s.held) continue;
        s.held = false;
        vf::Native n;
        n.arg(unsigned(s.hash));
        if (!n.call(kClearVar)) LOG("couldn't give %s back to the game", s.value->name);
    }
}

// Logs the game's own value of each fully-off held value that differs from what is held, a few per line.
void logGameValues(const char* head) {
    char line[256];
    int len = 0, inLine = 0, total = 0;
    for (int i = 0; i < g_slotCount; ++i) {
        Slot& s = g_slots[i];
        if (!s.held || s.strength > 0.f) continue;
        float g = NAN;
        if (!gameValue(s.hash, g) || std::isnan(g) || std::fabs(g - s.value->off) < 0.005f) continue;
        const char* shortName = strncmp(s.value->name, "postfx_", 7) ? s.value->name : s.value->name + 7;
        len += snprintf(line + len, sizeof(line) - size_t(len), "%s%s %.2f", inLine ? ", " : "", shortName, double(g));
        ++total;
        if (++inLine == 4 || len > int(sizeof(line)) - 64) {
            LOG("%s%s", head, line);
            len = inLine = 0;
        }
    }
    if (inLine) LOG("%s%s", head, line);
    if (!total) LOG("%sthe same as held", head);
}

bool start() {
    g_dead = g_comparing = g_firstReportDone = g_anyPartial = false;
    g_slotCount = 0;
    for (int e = 0; e < kEffectCount; ++e) {
        g_strength[e] = strengthFromIni(kEffects[e]);
        if (g_strength[e] >= 1.f) continue;
        g_anyPartial = g_anyPartial || g_strength[e] > 0.f;
        for (int k = 0; k < kEffects[e].count && g_slotCount < kMaxSlots; ++k) {
            Slot& s = g_slots[g_slotCount++];
            s = Slot{};
            s.value = &kEffects[e].values[k];
            s.effect = e;
            s.strength = g_strength[e];
            s.hash = joaat(s.value->name);
        }
    }
    char* key = g_compareName;
    vf::iniString(NSF_ID, "CompareKey", "U", key, sizeof(g_compareName));
    g_compareKey = vf::parseKey(key);
    if (key[0] && !g_compareKey) LOG("CompareKey=%s isn't a key this mod knows; no compare key", key);
    LOG("compare key: %s", g_compareKey ? key : "none");

    float probe = 0.f;
    if (!gameValue(joaat("postfx_vignette_intensity"), probe)) {
        LOG("this VISE has no timecycle overrides (VISE::_GET_TIMECYCLE_VAR); nothing to do");
        return false;
    }
    if (!g_slotCount) {
        LOG("every filter is left to the game");
        return true;
    }
    setAll(true);
    if (g_dead) return false;
    g_compareDown = compareKeyDown();
    g_lastSet = g_lastFollow = g_lastGameReport = GetTickCount64();
    return true;
}

void tick(double) {
    if (g_dead || !g_slotCount) return;
    const ULONGLONG now = GetTickCount64();

    const bool down = compareKeyDown();
    if (down && !g_compareDown && !menuOpen()) {
        g_comparing = !g_comparing;
        if (g_comparing) {
            dropAll();
            LOG("compare: the game's own filters (press %s again for these settings)", g_compareName);
        } else {
            setAll(false);
            g_lastSet = g_lastFollow = now;
            LOG("compare: these settings again");
        }
    }
    g_compareDown = down;
    if (g_comparing || g_dead) return;

    if (now - g_lastSet >= kReassertMs) {
        g_lastSet = g_lastFollow = now;
        setAll(false);
        if (!g_firstReportDone && !g_dead) {
            g_firstReportDone = true;
            logGameValues("the game had: ");
        }
    }
    if (g_anyPartial && now - g_lastFollow >= kFollowMs) {
        g_lastFollow = now;
        setAll(false, true);
    }
    if (now - g_lastGameReport >= kGameReportMs) {
        g_lastGameReport = now;
        logGameValues("the game's own values now: ");
    }
}

void stop() {
    dropAll();
    g_comparing = false;
    LOG("gave the screen filters back to the game");
}

}  // namespace
}  // namespace nsf

VF_FIX(NoScreenFilter) = {
    NSF_ID,
    "No Screen Filter",
    "Takes the game's vignette and warm color filter off; grain, lens effects and heat haze optional.",
    "0.2.0",
    true,
    "; Each filter: 1 (or true) takes it off, 0 (or false) leaves the game's, and a number between 0 and 1 takes that\r\n"
    "; share of it away (0.5 leaves half).\r\n"
    "; The dark edges and the darker top of the screen (the vignette and the screen gradient).\r\n"
    "Vignette=1\r\n"
    "; The warm yellow-green color filter (color temperature and tint).\r\n"
    "ColorFilter=1\r\n"
    "; Film grain that some of the game's screen effects add.\r\n"
    "FilmGrain=0\r\n"
    "; Color fringes at the edges (chromatic aberration) and lens distortion.\r\n"
    "LensEffects=0\r\n"
    "; The shimmer over hot roads and ground.\r\n"
    "HeatHaze=0\r\n"
    "; Press to see the game's own filters, press again for these settings. Empty for none.\r\n"
    "CompareKey=U\r\n",
    nsf::start,
    nsf::tick,
    nsf::stop,
};
