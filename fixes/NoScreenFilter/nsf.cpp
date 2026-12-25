// No Screen Filter: takes the game's screen filters off.
//
// Each frame the game works out a set of timecycle values (one float per value: the vignette's strength, the screen
// gradient's colours, the colour temperature, film grain and so on) from the weather and then from its timecycle
// modifiers. VISE 0.4.0 and newer can hold any of those values at a mod's own number after the game's modifiers have
// been applied (VISE::_SET_TIMECYCLE_VAR_OVERRIDE), give it back (VISE::_CLEAR_TIMECYCLE_VAR_OVERRIDE) and read what
// the game wanted (VISE::_GET_TIMECYCLE_VAR). This fix uses only those three natives: no patches and no hooks of its
// own.
//
// Every script frame, for each value of each effect the ini asks to remove, the fix reads the game's value and holds it
// at the value's neutral number (or, for a fraction, at that fraction of the way from neutral to the game's value). A
// value is only held while the game's value differs from neutral, and is given back after it has been neutral for a
// few seconds, so the fix takes as few of VISE's 64 shared override slots as it can.
#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "vf.h"

// The compare key reads the keyboard and the foreground window (build.bat links no user32 itself).
#pragma comment(lib, "user32.lib")

#define NSF_ID "NoScreenFilter"
#define LOG(...) vf::log(NSF_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(NSF_ID, __VA_ARGS__)

namespace nsf {
namespace {

// VISE's own natives (core/include/vise/timecycle_vars.hpp in VISE; registered when the game's profile has
// hooks.timecycle_vars, which profiles/1.0.2.1.json does).
constexpr uint64_t kSetVar = 0x5649534554435631ull;    // VISE::_SET_TIMECYCLE_VAR_OVERRIDE (u32 hash, f32) -> bool
constexpr uint64_t kClearVar = 0x5649534554435630ull;  // VISE::_CLEAR_TIMECYCLE_VAR_OVERRIDE (u32 hash) -> bool
constexpr uint64_t kGetVar = 0x5649534554435647ull;    // VISE::_GET_TIMECYCLE_VAR (u32 hash) -> f32 (NaN: no such value)

// The game's hash of a name (lower-cased one-at-a-time), as the timecycle name table and VISE use it.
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

enum Effect { kVignette, kColour, kGrain, kLens, kHaze, kEffectCount };

struct EffectInfo {
    const char* key;    // its ini key
    const char* label;  // for the log
    bool removeByDefault;
};
constexpr EffectInfo kEffects[kEffectCount] = {
    {"Vignette", "vignette", true},
    {"ColourFilter", "colour filter", true},
    {"FilmGrain", "film grain", false},
    {"LensEffects", "lens effects", false},
    {"HeatHaze", "heat haze", false},
};

struct Var {
    const char* name;  // as the game's timecycle files spell it
    float neutral;     // the value at which it changes nothing
    Effect effect;
};
// Neutral values: the screen gradient's colours and multipliers are 1 (a multiply that changes nothing, and the game's
// own default in its name table); everything else here is a strength or an offset whose neutral, and default, is 0.
constexpr Var kVars[] = {
    // Vignette: the vignette itself and the screen gradient (the darker top and edges).
    {"postfx_vignette_intensity", 0.f, kVignette},
    {"postfx_vignette_bloom_intensity", 0.f, kVignette},
    {"postfx_grad_top_col_r", 1.f, kVignette},
    {"postfx_grad_top_col_g", 1.f, kVignette},
    {"postfx_grad_top_col_b", 1.f, kVignette},
    {"postfx_grad_top_col_mult", 1.f, kVignette},
    {"postfx_grad_middle_col_r", 1.f, kVignette},
    {"postfx_grad_middle_col_g", 1.f, kVignette},
    {"postfx_grad_middle_col_b", 1.f, kVignette},
    {"postfx_grad_middle_col_mult", 1.f, kVignette},
    {"postfx_grad_bottom_col_r", 1.f, kVignette},
    {"postfx_grad_bottom_col_g", 1.f, kVignette},
    {"postfx_grad_bottom_col_b", 1.f, kVignette},
    {"postfx_grad_bottom_col_mult", 1.f, kVignette},
    {"postfx_grad_left_col_r", 1.f, kVignette},
    {"postfx_grad_left_col_g", 1.f, kVignette},
    {"postfx_grad_left_col_b", 1.f, kVignette},
    {"postfx_grad_left_col_mult", 1.f, kVignette},
    {"postfx_grad_right_col_r", 1.f, kVignette},
    {"postfx_grad_right_col_g", 1.f, kVignette},
    {"postfx_grad_right_col_b", 1.f, kVignette},
    {"postfx_grad_right_col_mult", 1.f, kVignette},
    {"postfx_grad_center_col_r", 1.f, kVignette},
    {"postfx_grad_center_col_g", 1.f, kVignette},
    {"postfx_grad_center_col_b", 1.f, kVignette},
    {"postfx_grad_center_col_mult", 1.f, kVignette},
    {"postfx_grad_top_dynamic_mult", 0.f, kVignette},
    {"postfx_grad_middle_dynamic_mult", 0.f, kVignette},
    {"postfx_grad_bot_dynamic_mult", 0.f, kVignette},
    {"postfx_grad_left_dynamic_mult", 0.f, kVignette},
    {"postfx_grad_right_dynamic_mult", 0.f, kVignette},
    {"postfx_grad_center_dynamic_mult", 0.f, kVignette},
    {"postfx_grad_color_min", 0.f, kVignette},
    // Colour filter: the warm colour temperature and its tint.
    {"color_temperature_target", 0.f, kColour},
    {"color_temperature_tint", 0.f, kColour},
    // Film grain.
    {"postfx_noise", 0.f, kGrain},
    // Lens: chromatic aberration and lens distortion.
    {"chrom_aberration_coeff", 0.f, kLens},
    {"chrom_aberration_coeff2", 0.f, kLens},
    {"lens_dist_coeff", 0.f, kLens},
    {"lens_dist_cube_coeff", 0.f, kLens},
    // Heat haze: the strength range of its four layers.
    {"hh_ly1_minIntensity", 0.f, kHaze},
    {"hh_ly1_maxIntensity", 0.f, kHaze},
    {"hh_ly2_minIntensity", 0.f, kHaze},
    {"hh_ly2_maxIntensity", 0.f, kHaze},
    {"hh_ly3_minIntensity", 0.f, kHaze},
    {"hh_ly3_maxIntensity", 0.f, kHaze},
    {"hh_ly4_minIntensity", 0.f, kHaze},
    {"hh_ly4_maxIntensity", 0.f, kHaze},
};
constexpr int kVarCount = int(sizeof(kVars) / sizeof(kVars[0]));

constexpr float kSame = 1e-4f;           // closer than this to neutral counts as neutral
constexpr ULONGLONG kReleaseAfterMs = 3000;  // a neutral value is given back after this long

struct VarState {
    uint32_t hash = 0;
    bool held = false;        // VISE holds it for us
    bool missing = false;     // the game has no such value: left alone
    bool warnedFull = false;  // logged that VISE had no free slot for it
    float sent = 0.f;         // what we asked VISE to hold
    float game = NAN;         // the game's own value, last frame
    ULONGLONG neutralSince = 0;
};

float g_keep[kEffectCount] = {};  // how much of the game's effect stays: 1 = all (left alone), 0 = none
VarState g_vars[kVarCount];
int g_compareKey = 0;
bool g_compareWasDown = false;
bool g_showingGame = false;  // the compare key shows the game's own filters
bool g_broken = false;       // VISE refused a timecycle native mid-game: nothing more is done
ULONGLONG g_startedAt = 0;
bool g_reported = false;
ULONGLONG g_nextDebug = 0;

bool affects(Effect e) { return g_keep[e] < 1.f; }

// The ini value of one effect: 1/true removes it (keep 0), 0/false keeps it (keep 1), a number between keeps that much.
float readKeep(const EffectInfo& e) {
    char text[32];
    vf::iniString(NSF_ID, e.key, e.removeByDefault ? "1" : "0", text, sizeof(text));
    if (!_stricmp(text, "true") || !_stricmp(text, "yes") || !_stricmp(text, "on")) return 0.f;
    if (!_stricmp(text, "false") || !_stricmp(text, "no") || !_stricmp(text, "off")) return 1.f;
    char* end = nullptr;
    const double v = strtod(text, &end);
    if (end == text || !std::isfinite(v)) {
        LOG("%s=%s is not 1, 0 or a number between them; using %s", e.key, text, e.removeByDefault ? "1" : "0");
        return e.removeByDefault ? 0.f : 1.f;
    }
    if (v >= 1.0) return 0.f;
    if (v <= 0.0) return 1.f;
    return float(v);
}

bool gameHasFocus() {
    HWND w = GetForegroundWindow();
    if (!w) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

bool keyDown() { return g_compareKey && gameHasFocus() && (GetAsyncKeyState(g_compareKey) & 0x8000) != 0; }

int releaseAll();

// A VISE timecycle native failed (not a "no" answer: the call itself). VISE turns them off after a fault.
void giveUp(const char* what) {
    if (g_broken) return;
    g_broken = true;
    LOG("VISE refused %s; the screen filters are left to the game until the game restarts", what);
    releaseAll();  // best effort: VISE ignores held values once it has turned these natives off
}

bool readGame(VarState& v) {
    vf::Native n;
    n.arg(unsigned(v.hash));
    if (!n.call(kGetVar)) {
        giveUp("VISE::_GET_TIMECYCLE_VAR");
        return false;
    }
    v.game = n.retFloat();
    return true;
}

void hold(int i, float value) {
    VarState& v = g_vars[i];
    vf::Native n;
    n.arg(unsigned(v.hash)).arg(value);
    if (!n.call(kSetVar)) {
        giveUp("VISE::_SET_TIMECYCLE_VAR_OVERRIDE");
        return;
    }
    if (!n.retBool()) {
        // VISE holds at most 64 values at once, for every mod together. Tried again next frame.
        if (!v.warnedFull) {
            v.warnedFull = true;
            LOG("VISE has no free slot to hold %s (64 at once, shared by every mod); it stays the game's for now",
                kVars[i].name);
        }
        return;
    }
    if (!v.held) DEBUG("holding %s at %.4f (the game's: %.4f)", kVars[i].name, value, v.game);
    v.held = true;
    v.sent = value;
}

void release(int i) {
    VarState& v = g_vars[i];
    if (!v.held) return;
    v.held = false;
    v.neutralSince = 0;
    vf::Native n;
    n.arg(unsigned(v.hash));
    if (!n.call(kClearVar)) {
        LOG("couldn't give %s back to the game", kVars[i].name);
        return;
    }
    DEBUG("gave %s back to the game", kVars[i].name);
}

int releaseAll() {
    int n = 0;
    for (int i = 0; i < kVarCount; ++i) {
        if (!g_vars[i].held) continue;
        release(i);
        ++n;
    }
    return n;
}

int heldCount() {
    int n = 0;
    for (const VarState& v : g_vars) n += v.held ? 1 : 0;
    return n;
}

// One line with the game's values now and what is held, for the log.
void reportValues(const char* why) {
    char line[1536];
    int len = snprintf(line, sizeof(line), "%s: holding %d value(s).", why, heldCount());
    for (int i = 0; i < kVarCount && len > 0 && len < int(sizeof(line)) - 80; ++i) {
        const VarState& v = g_vars[i];
        if (!affects(kVars[i].effect) || v.missing) continue;
        if (!v.held && std::fabs(v.game - kVars[i].neutral) <= kSame) continue;  // neutral and untouched: not news
        if (v.held)
            len += snprintf(line + len, sizeof(line) - size_t(len), " %s %.3f->%.3f", kVars[i].name, double(v.game),
                            double(v.sent));
        else
            len += snprintf(line + len, sizeof(line) - size_t(len), " %s %.3f(not held)", kVars[i].name,
                            double(v.game));
    }
    LOG("%s", line);
}

void update() {
    const ULONGLONG now = GetTickCount64();
    for (int i = 0; i < kVarCount && !g_broken; ++i) {
        const Var& var = kVars[i];
        VarState& v = g_vars[i];
        if (v.missing || !affects(var.effect)) continue;
        if (!readGame(v)) return;
        if (!std::isfinite(v.game)) {
            v.missing = true;
            release(i);
            LOG("the game has no timecycle value %s (0x%08X); it is left alone", var.name, v.hash);
            continue;
        }
        const float keep = g_keep[var.effect];
        const float target = var.neutral + keep * (v.game - var.neutral);
        const bool neutral = std::fabs(v.game - var.neutral) <= kSame;
        if (!neutral) {
            v.neutralSince = 0;
            if (!v.held || std::fabs(target - v.sent) > 1e-6f) hold(i, target);
        } else if (v.held) {
            if (std::fabs(target - v.sent) > 1e-6f) hold(i, target);
            if (!v.neutralSince)
                v.neutralSince = now;
            else if (now - v.neutralSince >= kReleaseAfterMs)
                release(i);
        }
    }
}

bool start() {
    g_broken = false;
    g_showingGame = false;
    g_reported = false;
    g_nextDebug = 0;
    for (int i = 0; i < kVarCount; ++i) {
        g_vars[i] = VarState{};
        g_vars[i].hash = joaat(kVars[i].name);
    }
    bool any = false;
    for (int e = 0; e < kEffectCount; ++e) {
        g_keep[e] = readKeep(kEffects[e]);
        any = any || affects(Effect(e));
    }
    char key[32];
    vf::iniString(NSF_ID, "CompareKey", "U", key, sizeof(key));
    g_compareKey = vf::parseKey(key);
    if (key[0] && !g_compareKey) LOG("CompareKey=%s isn't a key this mod knows; no compare key", key);

    // VISE offers the timecycle natives from 0.4.0 on, for builds whose profile has hooks.timecycle_vars.
    vf::Native probe;
    probe.arg(unsigned(g_vars[0].hash));
    if (!probe.call(kGetVar)) {
        LOG("this VISE doesn't offer VISE::_GET_TIMECYCLE_VAR (it needs VISE 0.4.0 or newer, with the timecycle hook "
            "for game 1.0.2.1); nothing is changed");
        return false;
    }
    if (!std::isfinite(probe.retFloat()))
        LOG("VISE doesn't know postfx_vignette_intensity; each value the game lacks is left alone");

    char what[256];
    int len = 0;
    for (int e = 0; e < kEffectCount; ++e) {
        const float k = g_keep[e];
        char part[64];
        if (k >= 1.f)
            snprintf(part, sizeof(part), "%s kept", kEffects[e].label);
        else if (k <= 0.f)
            snprintf(part, sizeof(part), "%s removed", kEffects[e].label);
        else
            snprintf(part, sizeof(part), "%s at %.0f%%", kEffects[e].label, double(k) * 100.0);
        len += snprintf(what + len, sizeof(what) - size_t(len), "%s%s", e ? ", " : "", part);
    }
    LOG("%s; compare key %s", what, g_compareKey ? key : "none");
    if (!any) LOG("every effect is set to 0, so nothing is removed");
    g_compareWasDown = keyDown();
    g_startedAt = GetTickCount64();
    return true;
}

void tick(double) {
    if (g_broken) return;
    const bool down = keyDown();
    if (down && !g_compareWasDown) {
        g_showingGame = !g_showingGame;
        if (g_showingGame)
            LOG("compare: showing the game's own filters (gave back %d value(s)); press again for ours", releaseAll());
        else
            LOG("compare: our settings again");
    }
    g_compareWasDown = down;
    if (g_showingGame) return;

    update();
    if (g_broken) return;

    const ULONGLONG now = GetTickCount64();
    if (!g_reported && now - g_startedAt >= 5000) {
        g_reported = true;
        reportValues("after 5 s");
    }
    if (vf::debugOn() && now >= g_nextDebug) {
        g_nextDebug = now + 10000;
        reportValues("now");
    }
}

void stop() {
    const int n = releaseAll();
    g_showingGame = false;
    LOG("gave every held value back to the game (%d)", n);
}

}  // namespace
}  // namespace nsf

VF_FIX(NoScreenFilter) = {
    NSF_ID,
    "No Screen Filter",
    "Takes the game's vignette and warm colour filter off; grain, lens effects and heat haze optional.",
    "0.1.0",
    true,
    "; Each effect: 1 (or true) removes it, 0 (or false) keeps the game's, and a number between 0 and 1 keeps that\r\n"
    "; share of the game's effect (0.5 keeps half).\r\n"
    "; The darker edges and top of the screen (the vignette and the screen gradient).\r\n"
    "Vignette=1\r\n"
    "; The warm yellow-green colour filter (colour temperature and tint).\r\n"
    "ColourFilter=1\r\n"
    "; Film grain.\r\n"
    "FilmGrain=0\r\n"
    "; Chromatic aberration (colour fringes) and lens distortion.\r\n"
    "LensEffects=0\r\n"
    "; The shimmer over hot ground.\r\n"
    "HeatHaze=0\r\n"
    "; Compare: press to see the game's own filters, press again for these settings. Empty for none.\r\n"
    "CompareKey=U\r\n",
    nsf::start,
    nsf::tick,
    nsf::stop,
};
