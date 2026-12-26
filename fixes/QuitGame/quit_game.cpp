// Quit Game: a "Quit Game" row in the pause menu. Choosing it asks, on the game's own alert screen, whether to quit;
// yes closes the game the way closing its window does, so VODKA runs the console's suspend-and-end path.
//
// See NOTES.md for where every address and behaviour comes from.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>

#include "vf.h"
#include "vf_internal.h"
#include "vise_gameui.h"

#define QG_ID "QuitGame"
#define LOG(...) vf::log(QG_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(QG_ID, __VA_ARGS__)

namespace qg {

using vf::GameUi;
using vf::gameUi;
using vf::kNoticeTip;
#define QG_UI_HAS VF_UI_HAS

namespace {

// ---- settings ------------------------------------------------------------------------------------------------------
bool g_confirm = true;
int g_background = 2;  // the alert picture (VISE page_show background, 0..6)
char g_label[256] = "Quit Game";
int g_forceAfterMs = 15000;

constexpr const char* kHeading = "Quit Game";
constexpr const char* kBody = "Are you sure you want to quit? Any progress since your last save will be lost.";
constexpr const char* kButtons[] = {"Yes", "No"};  // A, B
constexpr uint64_t kArmMs = 5000;                    // the fallback: a second pick within this confirms
constexpr uint64_t kRetryMs = 5000;                  // registering the row again after a refusal

// ---- state ---------------------------------------------------------------------------------------------------------
// Scripts don't run while the pause menu is open, so the pick is handled in the pause menu callback itself and the
// alert is watched by a thread of ours. g_lock guards the state below between the callback, that thread and tick.
SRWLOCK g_lock = SRWLOCK_INIT;
HANDLE g_watch = nullptr;
std::atomic<bool> g_stopWatch{false};
std::atomic<bool> g_quitting{false};
vise_handle_t g_entry{};
uint64_t g_nextTry = 0;
vise_status_t g_lastRefusal = VISE_OK;
uint64_t g_page = 0;           // the open alert, 0 none
uint64_t g_armedAt = 0;        // fallback: when the first pick was made, 0 not armed
uint64_t g_ignoreUntil = 0;    // picks right after the alert closes are the same press
uint32_t g_notice = 0;
bool g_saidNoPage = false;

bool validLabel(const char* s) {
    const size_t n = strlen(s);
    if (n == 0 || n > VISE_PAUSE_ENTRY_MAX_LABEL_BYTES) return false;
    for (size_t i = 0; i < n; ++i)
        if (static_cast<unsigned char>(s[i]) < 0x20 || s[i] == 0x7F) return false;
    return true;
}

int32_t VISE_CALL onSelect(void*, vise_handle_t);  // below: it acts on the pick at once

// ---- the pause menu row --------------------------------------------------------------------------------------------
void tryRegister() {
    const vise_host_api_v1* h = vf::host();
    const uint64_t now = GetTickCount64();
    if (vise_handle_valid(g_entry) || now < g_nextTry) return;
    g_nextTry = now + kRetryMs;
    if (!vf::hasCapability("pause_menu")) {
        if (g_lastRefusal != VISE_ERR_UNAVAILABLE) LOG("VISE's pause menu support isn't live yet; trying again every 5 s");
        g_lastRefusal = VISE_ERR_UNAVAILABLE;
        return;
    }
    vise_pause_entry_desc_v1 d{};
    d.size = sizeof(d);
    d.flags = VISE_PAUSE_ENTRY_FLAG_TOP_LEVEL;
    d.label = vise_str_view_t{g_label, strlen(g_label)};
    d.on_select = &onSelect;
    d.on_command = nullptr;
    d.user = nullptr;
    d.icon_kind = VISE_PAUSE_ICON_STOCK;
    d.icon_index = 6;  // the stock Quit (door) icon
    vise_handle_t handle{};
    vise_status_t st = h->register_pause_entry(h->ctx, &d, &handle);
    if (st == VISE_ERR_INVALID_ARG || st == VISE_ERR_NOT_SUPPORTED) {
        DEBUG("the Quit icon was refused (%s); using the default icon", vise_status_name(st));
        d.icon_kind = VISE_PAUSE_ICON_DEFAULT;
        d.icon_index = 0;
        st = h->register_pause_entry(h->ctx, &d, &handle);
    }
    if (st == VISE_OK && vise_handle_valid(handle)) {
        g_entry = handle;
        g_lastRefusal = VISE_OK;
        LOG("pause menu row \"%s\" added (icon %s)", g_label, d.icon_kind == VISE_PAUSE_ICON_STOCK ? "Quit" : "default");
        return;
    }
    if (st != g_lastRefusal) {
        if (st == VISE_ERR_ALREADY_REGISTERED)
            LOG("another pause row is already called \"%s\" (VISE menu's own Quit Game row?). Turn that one off, or "
                "change Label=; trying again every 5 s",
                g_label);
        else
            LOG("the pause menu row couldn't be added: %s; trying again every 5 s", vise_status_name(st));
    }
    g_lastRefusal = st;
}

void removeRow() {
    const vise_host_api_v1* h = vf::host();
    if (vise_handle_valid(g_entry) && VF_HOST_HAS(h, unregister_pause_entry)) h->unregister_pause_entry(h->ctx, g_entry);
    g_entry = vise_handle_t{};
}

// ---- quitting ------------------------------------------------------------------------------------------------------
struct FindWindowCtx {
    DWORD pid;
    HWND best;
    long long area;
};

BOOL CALLBACK onWindow(HWND w, LPARAM lp) {
    auto* c = reinterpret_cast<FindWindowCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != c->pid || !IsWindowVisible(w) || GetWindow(w, GW_OWNER) != nullptr) return TRUE;
    if (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;  // overlays (VISE's menu window is one)
    RECT r{};
    if (!GetClientRect(w, &r)) return TRUE;
    const long long area = (long long)(r.right - r.left) * (long long)(r.bottom - r.top);
    if (area > c->area) {
        c->area = area;
        c->best = w;
    }
    return TRUE;
}

// The game's window: the largest visible top-level, unowned, non-tool window of this process.
HWND gameWindow() {
    FindWindowCtx c{GetCurrentProcessId(), nullptr, 0};
    EnumWindows(&onWindow, reinterpret_cast<LPARAM>(&c));
    return c.best;
}

DWORD WINAPI forceEnd(void* p) {
    const DWORD ms = DWORD(reinterpret_cast<uintptr_t>(p));
    Sleep(ms);
    LOG("the game was still running %lu s after it was asked to close; ending the process", ms / 1000);
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

void quitNow(const char* why) {
    if (g_quitting.exchange(true)) return;
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t* name = wcsrchr(exe, L'\\');
    name = name ? name + 1 : exe;
    HWND w = gameWindow();
    if (w) {
        wchar_t cls[96] = {};
        GetClassNameW(w, cls, 96);
        RECT r{};
        GetClientRect(w, &r);
        LOG("quitting (%s): asking the game window to close (process %ls, window class %ls, %ldx%ld)", why, name, cls,
            r.right - r.left, r.bottom - r.top);
        // The same request as the window's close button. VODKA takes it on the game's window and runs the console's
        // ending: the title's suspend routines, pending saves written, then the process ends.
        if (!PostMessageW(w, WM_CLOSE, 0, 0)) LOG("the close request couldn't be posted (error %lu)", GetLastError());
    } else {
        LOG("quitting (%s): no game window was found in process %ls", why, name);
    }
    if (g_forceAfterMs > 0 || !w) {
        // The waiting thread runs this module's code: keep it loaded even if VISE unloads plugins meanwhile.
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&forceEnd), &self);
        const DWORD ms = w ? DWORD(g_forceAfterMs) : 0;
        HANDLE t = CreateThread(nullptr, 0, &forceEnd, reinterpret_cast<void*>(uintptr_t(ms)), 0, nullptr);
        if (t) CloseHandle(t);
        else if (!w) TerminateProcess(GetCurrentProcess(), 0);
    }
}

// ---- the question --------------------------------------------------------------------------------------------------
void closePage() {
    if (!g_page) return;
    GameUi ui;
    if (gameUi(ui) && QG_UI_HAS(ui, page_close)) {
        const vise_status_t st = ui.page_close(ui.ctx, g_page);
        if (st != VISE_OK) DEBUG("closing the alert: %s", vise_status_name(st));
    }
    g_page = 0;
}

bool askOnAlert() {
    GameUi ui;
    if (!gameUi(ui)) {
        if (!g_saidNoPage) LOG("VISE's game UI table isn't available (vise_core.dll too old or not ready): no alert screen");
        g_saidNoPage = true;
        return false;
    }
    if (!QG_UI_HAS(ui, page_show) || !QG_UI_HAS(ui, page_poll) || !QG_UI_HAS(ui, page_close)) {
        if (!g_saidNoPage) LOG("this VISE's game UI table has no alert pages");
        g_saidNoPage = true;
        return false;
    }
    uint64_t handle = 0;
    const vise_status_t st = ui.page_show(ui.ctx, kHeading, kBody, kButtons, 2, 0, uint32_t(g_background), &handle);
    if (st != VISE_OK || !handle) {
        if (!g_saidNoPage) {
            const char* why = nullptr;
            if (QG_UI_HAS(ui, status)) ui.status(ui.ctx, &why);
            LOG("the game's alert screen refused the question: %s (VISE game UI: %s)", vise_status_name(st),
                why ? why : "?");
        }
        g_saidNoPage = true;
        return false;
    }
    g_page = handle;
    LOG("asking on the game's alert screen (handle %016llX)", (unsigned long long)handle);
    return true;
}

void fallbackPick(uint64_t now) {
    if (g_armedAt && now - g_armedAt <= kArmMs) {
        g_armedAt = 0;
        quitNow("picked twice");
        return;
    }
    g_armedAt = now;
    LOG("no alert screen: pick \"%s\" again within 5 s to quit", g_label);
    GameUi ui;
    if (gameUi(ui) && QG_UI_HAS(ui, notice_show)) {
        char body[400];
        snprintf(body, sizeof(body), "Choose %s again within 5 seconds to quit. Unsaved progress will be lost.", g_label);
        const vise_status_t st = ui.notice_show(ui.ctx, kNoticeTip, kHeading, body, 0, 5.0f, nullptr, 0, &g_notice);
        if (st != VISE_OK) DEBUG("the reminder notice was refused: %s", vise_status_name(st));
    }
}

// ---- the fix -------------------------------------------------------------------------------------------------------
bool start() {
    const vise_host_api_v1* h = vf::host();
    if (!VF_HOST_HAS(h, register_pause_entry) || !VF_HOST_HAS(h, unregister_pause_entry)) {
        LOG("this VISE has no pause menu entries (VISE ABI 1.5 or newer is needed)");
        return false;
    }
    g_confirm = vf::iniBool(QG_ID, "Confirm", true);
    g_background = vf::iniInt(QG_ID, "AlertBackground", 2);
    if (g_background < 0 || g_background > 6) g_background = 2;
    char label[256];
    vf::iniString(QG_ID, "Label", "Quit Game", label, sizeof(label));
    if (validLabel(label)) {
        snprintf(g_label, sizeof(g_label), "%s", label);
    } else {
        LOG("Label= must be 1 to 255 characters with no control characters; using \"Quit Game\"");
        snprintf(g_label, sizeof(g_label), "Quit Game");
    }
    int secs = vf::iniInt(QG_ID, "ForceQuitAfter", 15);
    if (secs < 0) secs = 0;
    if (secs > 600) secs = 600;
    g_forceAfterMs = secs * 1000;
    g_page = 0;
    g_armedAt = 0;
    g_ignoreUntil = 0;
    g_nextTry = 0;
    g_lastRefusal = VISE_OK;
    g_saidNoPage = false;
    DEBUG("Confirm=%d Label=\"%s\" ForceQuitAfter=%d", g_confirm ? 1 : 0, g_label, secs);
    tryRegister();
    return true;
}

// Called with g_lock held. Reads the alert's answer; true once it is closed.
void pollPage() {
    const uint64_t now = GetTickCount64();
    GameUi ui;
    int32_t slot = 0;
    vise_status_t st = VISE_ERR_UNAVAILABLE;
    if (gameUi(ui) && QG_UI_HAS(ui, page_poll)) st = ui.page_poll(ui.ctx, g_page, &slot);
    if (st == VISE_OK && slot == 1) {
        closePage();
        quitNow("confirmed on the alert");
    } else if (st == VISE_OK && slot >= 2) {
        LOG("the alert was answered no (button %d)", slot);
        closePage();
        g_ignoreUntil = now + 500;
    } else if (st == VISE_ERR_NOT_FOUND || st == VISE_ERR_INVALID_ARG || st == VISE_ERR_NOT_SUPPORTED) {
        LOG("lost track of the alert (%s); closing it", vise_status_name(st));
        closePage();
    }
}

DWORD WINAPI watchPage(void*) {
    while (!g_stopWatch.load()) {
        AcquireSRWLockExclusive(&g_lock);
        if (g_page && !g_quitting.load()) pollPage();
        const bool open = g_page != 0 && !g_quitting.load();
        ReleaseSRWLockExclusive(&g_lock);
        if (!open) break;
        Sleep(30);
    }
    return 0;
}

// Called with g_lock held.
void startWatch() {
    if (g_watch && WaitForSingleObject(g_watch, 0) == WAIT_TIMEOUT) return;  // still running
    if (g_watch) CloseHandle(g_watch);
    g_stopWatch.store(false);
    g_watch = CreateThread(nullptr, 0, &watchPage, nullptr, 0, nullptr);
    if (!g_watch) LOG("couldn't start the alert watcher (error %lu); the answer is read once the game runs again", GetLastError());
}

int32_t VISE_CALL onSelect(void*, vise_handle_t) {
    // The game's pause menu dispatch, while scripts are paused: act now. 1 = handled, so the game's copied Settings
    // action never runs for this row.
    AcquireSRWLockExclusive(&g_lock);
    const uint64_t now = GetTickCount64();
    if (!g_quitting.load() && !g_page && now >= g_ignoreUntil) {
        LOG("the row was picked");
        if (!g_confirm) {
            quitNow("picked, Confirm=0");
        } else if (askOnAlert()) {
            startWatch();
        } else {
            fallbackPick(now);
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
    return 1;
}

void tick(double) {
    if (g_quitting.load()) return;
    tryRegister();
    AcquireSRWLockExclusive(&g_lock);
    if (g_page) pollPage();  // also here, in case the watcher couldn't start
    ReleaseSRWLockExclusive(&g_lock);
}

void stop() {
    g_stopWatch.store(true);
    if (g_watch) {
        WaitForSingleObject(g_watch, 2000);
        CloseHandle(g_watch);
        g_watch = nullptr;
    }
    removeRow();  // no more picks after this
    AcquireSRWLockExclusive(&g_lock);
    if (g_notice) {
        GameUi ui;
        if (gameUi(ui) && QG_UI_HAS(ui, notice_cancel)) ui.notice_cancel(ui.ctx, g_notice);
        g_notice = 0;
    }
    closePage();
    g_armedAt = 0;
    ReleaseSRWLockExclusive(&g_lock);
}

}  // namespace
}  // namespace qg

VF_FIX(QuitGame) = {
    QG_ID,
    "Quit Game",
    "Adds a Quit Game row to the pause menu that asks first, then closes the game cleanly.",
    "0.1.2",
    true,
    "; Ask on the game's alert screen before quitting (1), or quit as soon as the row is picked (0).\r\n"
    "Confirm=1\r\n"
    "; Picture behind the quit alert: 1 to 6 (the game's own alert pictures), 0 = none (the alert is hard to read).\r\n"
    "AlertBackground=2\r\n"
    "; The row's text in the pause menu.\r\n"
    "Label=Quit Game\r\n"
    "; Seconds to let the game close itself before the process is ended anyway. 0 = never force it.\r\n"
    "ForceQuitAfter=15\r\n",
    qg::start,
    qg::tick,
    qg::stop,
};
