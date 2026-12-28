// ViceFixes core: the VISE plugin entry points, the fix list, the settings file, the game's Settings section and the
// VISE menu page.
//
// Built with VF_ONLY=<Id> this is that one fix as its own plugin (<Id>.asi, <Id>.ini, <Id>.log); without it, every fix
// in fixes/fixes.inc (ViceFixes.asi, ViceFixes.ini, ViceFixes.log).
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#include "vf.h"
#include "vf_internal.h"
#include "vise_gameui.h"
#include "vise_menu_ext.h"

#define VF_STR2(x) #x
#define VF_STR(x) VF_STR2(x)

#ifdef VF_ONLY
#define VF_EACH(X) X(VF_ONLY)
#define VF_PLUGIN_NAME VF_STR(VF_ONLY)
#else
#include "fixes.inc"
#define VF_PLUGIN_NAME "ViceFixes"
#endif

// Two steps each, so that VF_ONLY is expanded before it is pasted.
#define VF_DECLARE_(Id) extern const vf::Fix vf_fix_##Id;
#define VF_DECLARE(Id) VF_DECLARE_(Id)
VF_EACH(VF_DECLARE)
#define VF_REF_(Id) &vf_fix_##Id,
#define VF_REF(Id) VF_REF_(Id)
static const vf::Fix* const kFixes[] = {VF_EACH(VF_REF)};
constexpr int kFixCount = int(sizeof(kFixes) / sizeof(kFixes[0]));

#ifndef VF_VERSION
#define VF_VERSION "0.1.0"
#endif

namespace {

enum class State { Off, Running, Failed, Elsewhere };

struct Slot {
    const vf::Fix* fix = nullptr;
    std::atomic<bool> wanted{false};  // the menu toggle / Enabled= (any thread)
    State state = State::Off;         // script thread only
    HANDLE claim = nullptr;           // our hold on this fix in this process (see claim())
    vise_menu_ext_handle_t toggle = 0;
    double slowestMs = 0;
    ULONGLONG lastSlowLog = 0;
    uint32_t settingsRow = 0;          // its switch in the game's Settings screen, 0 none
};

Slot g_slots[kFixCount];
const vise_host_api_v1* g_host = nullptr;
vise_handle_t g_tick{};

// ---- one runner per fix per process ---------------------------------------------------------------------------------
// ViceFixes.asi and a single-fix .asi may both be installed: a named mutex per fix and process lets only the first one
// loaded run it.
HANDLE claim(const char* id) {
    wchar_t name[160];
    swprintf(name, 160, L"Local\\ViceFixes.%hs.%lu", id, GetCurrentProcessId());
    HANDLE h = CreateMutexW(nullptr, FALSE, name);
    if (h && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        return nullptr;
    }
    return h;
}

// ---- the settings file ----------------------------------------------------------------------------------------------
std::string sectionText(const vf::Fix& f) {
    std::string s = "\r\n[";
    s += f.id;
    s += "]\r\n; ";
    s += f.title;
    s += ": ";
    s += f.summary;
    s += "\r\n; 1 = on, 0 = off. Also switched in the game's own Settings screen.\r\nEnabled=";
    s += f.defaultOn ? "1" : "0";
    s += "\r\n";
    if (f.iniDefaults) s += f.iniDefaults;
    return s;
}

bool hasSection(const wchar_t* ini, const char* id) {
    wchar_t ws[128], buf[8];
    swprintf(ws, 128, L"%hs", id);
    return GetPrivateProfileSectionW(ws, buf, 8, ini) > 0;
}

void appendText(const wchar_t* path, const std::string& text, bool fresh) {
    if (FILE* f = _wfopen(path, fresh ? L"wb" : L"ab")) {
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
    }
}

// Writes a new ini, or adds the sections of fixes that are new since it was written. Existing values are kept.
void prepareIni(const wchar_t* ini) {
    const bool fresh = GetFileAttributesW(ini) == INVALID_FILE_ATTRIBUTES;
    std::string text;
    if (fresh) {
        text = "; " VF_PLUGIN_NAME " settings. Changes take effect the next time the game starts.\r\n"
               "[" VF_PLUGIN_NAME "]\r\n"
               "; Write " VF_PLUGIN_NAME ".log next to the plugin (and to the VISE log).\r\n"
               "Log=1\r\n"
               "; More detail in the log, for bug reports.\r\n"
               "DebugLog=0\r\n";
    }
    for (const vf::Fix* f : kFixes)
        if (fresh || !hasSection(ini, f->id)) text += sectionText(*f);
    if (!text.empty()) appendText(ini, text, fresh);
}

// ---- the VISE menu page -----------------------------------------------------------------------------------------------
const vise_menu_ext_v1* g_menu = nullptr;
vise_menu_ext_handle_t g_page = 0;
double g_menuWait = 0;
bool g_menuDone = false;
constexpr const char* kPageId = "vicefixes_" VF_PLUGIN_NAME;

void VISE_CALL onToggle(void* user, int32_t on) {
    Slot* s = static_cast<Slot*>(user);
    s->wanted.store(on != 0);
    vf::iniWrite(s->fix->id, "Enabled", on ? "1" : "0");
}

void attachMenu(double dt) {
    if (g_menuDone) return;
    g_menuWait += dt > 0 ? dt : 0;
    HMODULE m = GetModuleHandleW(L"vise-menu.asi");
    auto get = m ? reinterpret_cast<vise_menu_get_ext_v1_fn>(GetProcAddress(m, "vise_menu_get_ext_v1")) : nullptr;
    const vise_menu_ext_v1* ext = get ? get() : nullptr;
    if (!vise_menu_ext_compatible(ext)) {
        if (g_menuWait > 10.0) g_menuDone = true;  // no VISE menu: the ini still works
        return;
    }
    g_menuDone = true;
    const char* desc = kFixCount == 1 ? kFixes[0]->summary : "Small fixes for GTA VI. Switch each one on or off.";
    const char* title = kFixCount == 1 ? kFixes[0]->title : "ViceFixes";
    if (ext->register_submenu(kPageId, title, desc, &g_page) != VISE_OK) return;
    g_menu = ext;
    for (Slot& s : g_slots) {
        if (s.state == State::Elsewhere) continue;
        ext->register_toggle(kPageId, s.fix->title, s.fix->summary, s.wanted.load() ? 1 : 0, onToggle, &s, &s.toggle);
    }
}

void detachMenu() {
    if (!g_menu) return;
    HMODULE m = GetModuleHandleW(L"vise-menu.asi");  // still loaded? It may unload first at exit.
    if (m && g_page) g_menu->unregister_submenu(g_page);
    g_menu = nullptr;
    g_page = 0;
}

// ---- the game's Settings screen -----------------------------------------------------------------------------------------
// VISE lends the game's Settings screen one extra section with up to 8 on/off switches: one per fix. Settings with
// numbers or keys stay in the ini.
uint32_t g_section = 0;
double g_settingsWait = 0, g_settingsPoll = 0, g_settingsRetry = 0;
bool g_settingsDone = false, g_settingsLost = false;
vise_status_t g_settingsLast = VISE_OK;
constexpr const char* kSectionName = kFixCount == 1 ? nullptr : "Vice Fixes";

// Rows that open something (vf::settingsButton), polled by a thread of ours while the Settings screen pauses scripts.
struct Button {
    const char* fix = nullptr;
    char label[64] = {};
    void (*onPress)() = nullptr;
    std::atomic<uint32_t> row{0};
};
Button g_buttons[4];
std::atomic<int> g_buttonCount{0};
std::atomic<bool> g_buttonWatch{false};

DWORD WINAPI watchButtons(void*) {
    while (g_buttonWatch.load()) {
        Sleep(100);
        vf::GameUi ui;
        if (!vf::gameUi(ui) || !VF_UI_HAS(ui, settings_row_poll)) continue;
        for (int i = 0; i < g_buttonCount.load(); ++i) {
            const uint32_t row = g_buttons[i].row.load();
            if (!row) continue;
            int32_t value = 0, changed = 0;
            if (ui.settings_row_poll(ui.ctx, row, &value, &changed) == VISE_OK && changed && g_buttons[i].onPress) {
                vf::log(g_buttons[i].fix, "\"%s\" picked in the game's Settings", g_buttons[i].label);
                g_buttons[i].onPress();
            }
        }
    }
    return 0;
}

void startButtonWatch() {
    if (!g_buttonCount.load() || g_buttonWatch.exchange(true)) return;
    // The thread runs this module's code: keep the module loaded for it.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&watchButtons), &self);
    HANDLE t = CreateThread(nullptr, 0, &watchButtons, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    else g_buttonWatch.store(false);
}

void attachSettings(double dt) {
    if (g_settingsDone) return;
    g_settingsWait += dt > 0 ? dt : 0;
    g_settingsRetry -= dt > 0 ? dt : 0;
    if (g_settingsRetry > 0) return;
    g_settingsRetry = 2.0;
    if (g_settingsWait > 180.0) {
        g_settingsDone = true;
        vf::log(nullptr, "the game's Settings screen section wasn't available (%s); use the ini", vise_status_name(g_settingsLast));
        return;
    }
    vf::GameUi ui;
    if (!vf::gameUi(ui) || !VF_UI_HAS(ui, settings_section_add) || !VF_UI_HAS(ui, settings_row_poll) ||
        (!VF_UI_HAS(ui, settings_row_add_ex) && !VF_UI_HAS(ui, settings_row_add))) {
        g_settingsLast = VISE_ERR_UNAVAILABLE;
        return;
    }
    uint32_t section = 0;
    const char* name = kSectionName ? kSectionName : kFixes[0]->title;
    const vise_status_t st = ui.settings_section_add(ui.ctx, name, &section);
    if (st != VISE_OK || !section) {
        g_settingsLast = st;
        return;
    }
    g_settingsDone = true;
    g_section = section;
    int added = 0, skipped = 0;
    for (Slot& s : g_slots) {
        if (s.state == State::Elsewhere) continue;
        const int32_t on = s.wanted.load() ? 1 : 0;
        uint32_t row = 0;
        vise_status_t rs = VISE_ERR_NOT_SUPPORTED;
        if (VF_UI_HAS(ui, settings_row_add_ex)) rs = ui.settings_row_add_ex(ui.ctx, section, s.fix->title, 0, on, &row);
        else if (!on) rs = ui.settings_row_add(ui.ctx, section, s.fix->title, &row);  // starts off
        if (rs == VISE_OK && row) {
            s.settingsRow = row;
            ++added;
            for (int i = 0; i < g_buttonCount.load(); ++i) {
                Button& b = g_buttons[i];
                if (strcmp(b.fix, s.fix->id) != 0) continue;
                uint32_t brow = 0;
                if (VF_UI_HAS(ui, settings_row_add_ex) && ui.settings_row_add_ex(ui.ctx, section, b.label, 0, 0, &brow) == VISE_OK && brow) {
                    b.row.store(brow);
                    ++added;
                } else {
                    vf::debug(nullptr, "no Settings row for %s \"%s\"", b.fix, b.label);
                }
            }
        } else {
            ++skipped;
            vf::debug(nullptr, "no Settings switch for %s: %s", s.fix->id, vise_status_name(rs));
        }
    }
    startButtonWatch();
    vf::log(nullptr, "game Settings screen: section \"%s\" with %d row(s)%s", name, added,
            skipped ? " (the rest: ini only)" : "");
}

void pollSettings(double dt) {
    if (!g_section || g_settingsLost) return;
    g_settingsPoll += dt > 0 ? dt : 0;
    if (g_settingsPoll < 0.2) return;
    g_settingsPoll = 0;
    vf::GameUi ui;
    if (!vf::gameUi(ui) || !VF_UI_HAS(ui, settings_row_poll)) return;
    for (Slot& s : g_slots) {
        if (!s.settingsRow) continue;
        int32_t value = 0, changed = 0;
        const vise_status_t st = ui.settings_row_poll(ui.ctx, s.settingsRow, &value, &changed);
        if (st == VISE_ERR_NOT_FOUND) {
            g_settingsLost = true;
            vf::log(nullptr, "another plugin replaced the game Settings section; switch fixes in the ini");
            return;
        }
        if (st != VISE_OK || !changed) continue;
        const bool on = value != 0;
        if (on == s.wanted.load()) continue;
        s.wanted.store(on);
        vf::iniWrite(s.fix->id, "Enabled", on ? "1" : "0");
        vf::log(s.fix->id, "switched %s in the game's Settings", on ? "on" : "off");
        if (g_menu && s.toggle) g_menu->set_toggle_state(s.toggle, on ? 1 : 0);
    }
}

void detachSettings() {
    if (!g_section) return;
    vf::GameUi ui;
    if (!g_settingsLost && vf::gameUi(ui) && VF_UI_HAS(ui, settings_section_remove)) ui.settings_section_remove(ui.ctx, g_section);
    g_section = 0;
    for (Slot& s : g_slots) s.settingsRow = 0;
    for (Button& b : g_buttons) b.row.store(0);
    g_buttonWatch.store(false);
}

// ---- running the fixes ------------------------------------------------------------------------------------------------
void stopFix(Slot& s) {
    if (s.state != State::Running) return;
    if (s.fix->stop) s.fix->stop();
    s.state = State::Off;
    vf::log(s.fix->id, "stopped");
}

// A fix whose tick takes more than 4 ms is named in the log (at most once every 10 s per fix, but always over 50 ms):
// the game waits for it.
void reportSlow(Slot& s, long long ticks) {
    static LARGE_INTEGER freq{};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    const double ms = 1000.0 * double(ticks) / double(freq.QuadPart);
    if (ms > s.slowestMs) s.slowestMs = ms;
    if (ms < 4.0) return;
    const ULONGLONG now = GetTickCount64();
    if (now - s.lastSlowLog < 10000 && ms < 50.0) return;  // a frame over 50 ms is always named
    s.lastSlowLog = now;
    vf::log(nullptr, "slow: %s took %.1f ms in one frame (slowest so far %.1f ms)", s.fix->id, ms, s.slowestMs);
}

void VISE_CALL onTick(void*, double dt) {
    attachMenu(dt);
    attachSettings(dt);
    pollSettings(dt);
    if (!vf::hasCapability("natives")) return;
    for (Slot& s : g_slots) {
        if (s.state == State::Elsewhere || s.state == State::Failed) continue;
        const bool want = s.wanted.load();
        if (want && s.state == State::Off) {
            if (s.fix->start && !s.fix->start()) {
                s.state = State::Failed;
                vf::log(s.fix->id, "couldn't start; it stays off until the game restarts");
                if (g_menu && s.toggle) g_menu->set_toggle_state(s.toggle, 0);
                continue;
            }
            s.state = State::Running;
            vf::log(s.fix->id, "%s running", s.fix->version);
        } else if (!want && s.state == State::Running) {
            stopFix(s);
        }
        if (s.state == State::Running && s.fix->tick) {
            LARGE_INTEGER t0, t1;
            QueryPerformanceCounter(&t0);
            s.fix->tick(dt);
            QueryPerformanceCounter(&t1);
            reportSlow(s, t1.QuadPart - t0.QuadPart);
        }
    }
}

std::wstring modulePathWithout(HMODULE self) {
    wchar_t path[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(self, path, DWORD(sizeof(path) / sizeof(path[0])));
    std::wstring base = n ? std::wstring(path, n) : std::wstring(L"" VF_PLUGIN_NAME ".asi");
    const size_t dot = base.find_last_of(L'.');
    const size_t slash = base.find_last_of(L"\\/");
    if (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash)) base.resize(dot);
    return base;
}

}  // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    // Any VISE 1.x works; each fix checks for what it needs (hooks: ABI 1.6) when it starts.
    if (!host || host->abi_major != VISE_ABI_MAJOR || !info) return VISE_ERR_ABI_MISMATCH;
    if (!VF_HOST_HAS(host, register_tick) || !VF_HOST_HAS(host, unregister_tick) || !VF_HOST_HAS(host, invoke_native) ||
        !VF_HOST_HAS(host, query_capability))
        return VISE_ERR_NOT_SUPPORTED;
    if (g_host) return VISE_ERR_ALREADY_REGISTERED;

    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&onTick), &self);
    const std::wstring base = modulePathWithout(self);
    const std::wstring ini = base + L".ini";
    const std::wstring logPath = base + L".log";
    vf::setPaths(ini.c_str(), logPath.c_str(), VF_PLUGIN_NAME);
    prepareIni(ini.c_str());
    vf::setLogging(vf::iniBool(VF_PLUGIN_NAME, "Log", true), vf::iniBool(VF_PLUGIN_NAME, "DebugLog", false));
    vf::setHost(host);

    for (int i = 0; i < kFixCount; ++i) {
        Slot& s = g_slots[i];
        s.fix = kFixes[i];
        s.claim = claim(s.fix->id);
        if (!s.claim) {
            s.state = State::Elsewhere;
            vf::log(s.fix->id, "another plugin already runs this fix; this one leaves it alone");
            continue;
        }
        s.wanted.store(vf::iniBool(s.fix->id, "Enabled", s.fix->defaultOn));
        if (!s.wanted.load()) vf::log(s.fix->id, "off (Enabled=0)");
    }

    const vise_status_t st = host->register_tick(host->ctx, onTick, nullptr, &g_tick);
    if (st != VISE_OK) {
        vf::setHost(nullptr);
        return st;
    }
    g_host = host;

    info->size = sizeof(*info);
    info->abi_major = VISE_ABI_MAJOR;
    info->abi_minor = VISE_ABI_MINOR;
#ifdef VF_ONLY
    info->version = vise_str_view_t{kFixes[0]->version, strlen(kFixes[0]->version)};
#else
    info->version = vise_str_view_t{VF_VERSION, sizeof(VF_VERSION) - 1};
#endif
    info->name = vise_str_view_t{VF_PLUGIN_NAME, sizeof(VF_PLUGIN_NAME) - 1};
    info->author = vise_str_view_t{"ViceFixes contributors", 22};
    vf::log(nullptr, "%.*s loaded on VISE %u.%u", int(info->version.len), info->version.data, host->abi_major,
            host->abi_minor);
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host) {
    if (!g_host || host != g_host) return;
    host->unregister_tick(host->ctx, g_tick);
    for (Slot& s : g_slots) {
        stopFix(s);
        if (s.claim) CloseHandle(s.claim);
        s.claim = nullptr;
    }
    detachMenu();
    detachSettings();
    vf::setHost(nullptr);
    g_host = nullptr;
}

namespace vf {
void settingsButton(const char* fixId, const char* label, void (*onPress)()) {
    const int i = g_buttonCount.load();
    if (i >= int(sizeof(g_buttons) / sizeof(g_buttons[0])) || !fixId || !label || !onPress) return;
    g_buttons[i].fix = fixId;
    snprintf(g_buttons[i].label, sizeof(g_buttons[i].label), "%s", label);
    g_buttons[i].onPress = onPress;
    g_buttonCount.store(i + 1);
}
}  // namespace vf
