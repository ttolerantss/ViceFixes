// Hide Store: takes the Store row out of the pause menu's sidebar.
//
// The pause page has an "enter" function that the game calls while the page is up. This fix hooks it (through VISE) and,
// after the game's own code has run, finds the sidebar list in the live page, picks out the Store row by its label and
// unlinks it from the list: the rows after it move up one place and the list's count drops by one. The row widget is
// only unlinked, never freed. The game builds the sidebar again (with Store) each time the menu opens, so the check
// runs again every half second while the page is up. Every structure is checked before it's read or written; if
// anything doesn't match, the menu is left alone and the reason is logged.
//
// See NOTES.md for where every address and value comes from.
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <initializer_list>

#include "vf.h"

#define HS_ID "HideStore"
#define LOG(...) vf::log(HS_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(HS_ID, __VA_ARGS__)

namespace hs {
namespace {

// ---- build 1.0.2.1 (RVAs and values; sources in NOTES.md) ------------------------------------------------------------
// The pause page's enter function: (page, a, b, c). Hooked after these 16 bytes are checked.
constexpr uint64_t kEnterFn = 0x057E5680;
constexpr uint8_t kEnterHead[16] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC,
                                    0x38, 0x48, 0x89, 0xCF, 0x8B, 0x89, 0x48, 0x01};
constexpr size_t kPageId = 0x188;     // u32: which page this is
constexpr size_t kPageReady = 0x181;  // byte: 0 while the page is torn down / not set up
constexpr uint32_t kLandingPage = 0xEC2120BE;  // the pause landing page (the one with the sidebar)

// Three small game functions used to reach the live widgets.
// Page key from a page id: `mov [rdx],ecx; ret`, so the key is the id itself. Only its bytes are checked.
constexpr uint64_t kPageKeyFn = 0x00019DA0;
constexpr uint8_t kPageKeyHead[3] = {0x89, 0x0A, 0xC3};
// The live view for a page key: view(key).
constexpr uint64_t kViewFn = 0x0169DA90;
constexpr uint8_t kViewHead[16] = {0x56, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8D, 0x54,
                                   0x24, 0x2C, 0x48, 0x8D, 0x74, 0x24, 0x28, 0x89};
// The child container of a widget: container(widget), or null.
constexpr uint64_t kContainerFn = 0x00593240;
constexpr uint8_t kContainerHead[16] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x8D,
                                        0x7C, 0x24, 0x24, 0x48, 0x89, 0xCE, 0x48, 0x89};
constexpr size_t kKidCount = 0x16C;  // u32 in a container
constexpr size_t kKidArray = 0x170;  // pointer to an array of widget pointers

// Widget classes, by vtable.
constexpr uint64_t kListClass = 0x0631AD00;
constexpr uint64_t kRowClass = 0x06310470;
constexpr uint64_t kTextClass = 0x061A2C90;
constexpr uint64_t kFocusClass = 0x061B9AE0;  // a focus behavior attached to a widget
constexpr size_t kNodeId = 0x134;             // u32 layout id of a widget
constexpr uint32_t kSidebarId = 0x2482E34C;   // the sidebar list
constexpr size_t kTextLabel = 0x198;          // u32 label hash of a text widget
constexpr uint32_t kStoreLabel = 0x487E79D9;
constexpr uint32_t kSettingsLabel = 0x2226FB22;
constexpr size_t kBehaviors = 0x78;  // widget -> behavior set: +0 array, +8 u16 count
constexpr size_t kFocused = 0x40;    // byte in a focus behavior: nonzero while focused

// Limits for the walks (a broken tree must never keep us busy).
constexpr int kFindNodes = 768, kFindDepth = 16;  // looking for the sidebar
constexpr int kRowNodes = 128, kRowDepth = 8;     // inside one row
constexpr uint32_t kMaxKids = 256;
constexpr uint32_t kMinRows = 3, kMaxRows = 64;

constexpr uint64_t kRecheckMs = 500;  // the check runs again this often while the page is up
constexpr int kTriesPerCheck = 24;    // enter calls to wait for the sidebar per check

// ---- state ---------------------------------------------------------------------------------------------------------
using EnterFn = uint64_t(__fastcall*)(void*, uint64_t, uint64_t, uint64_t);
using ViewFn = void*(__fastcall*)(uint32_t);
using ContainerFn = void*(__fastcall*)(void*);

EnterFn g_enterReal = nullptr;
ViewFn g_view = nullptr;
ContainerFn g_container = nullptr;
vise_handle_t g_hook{};
uint64_t g_base = 0, g_end = 0;

std::atomic<bool> g_running{false};
std::atomic<int> g_inside{0};  // detours still inside our check (stop waits for 0)
std::atomic<bool> g_busy{false};

// Touched only inside the check (one at a time, g_busy).
uint64_t g_page = 0;
uint64_t g_checkAt = 0;
bool g_checked = false;
int g_tries = 0;
int g_removed = 0, g_logged = 0;

// ---- memory --------------------------------------------------------------------------------------------------------
template <class T>
bool rd(uint64_t at, T& v) {
    return at >= 0x10000 && vf::readMem(reinterpret_cast<const void*>(at), &v, sizeof(v));
}
bool inImage(uint64_t p) { return p >= g_base && p < g_end; }

bool isCode(uint64_t p) {
    MEMORY_BASIC_INFORMATION mi{};
    if (p < 0x10000 || !VirtualQuery(reinterpret_cast<const void*>(p), &mi, sizeof(mi))) return false;
    const DWORD exec = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return mi.State == MEM_COMMIT && !(mi.Protect & PAGE_GUARD) && (mi.Protect & exec);
}

// The class (vtable RVA) of a widget, or 0 if it doesn't look like a game object.
uint64_t classOf(uint64_t w) {
    uint64_t vt = 0, first = 0;
    if (!rd(w, vt) || !inImage(vt) || !rd(vt, first) || !inImage(first) || !isCode(first)) return 0;
    return vt - g_base;
}

// Swaps an 8- or 4-byte value only if it still holds `was`.
template <class T>
bool swapIf(uint64_t at, T was, T now) {
    T cur{};
    if (!rd(at, cur) || cur != was) return false;
    if (!vf::writeMem(reinterpret_cast<void*>(at), &now, sizeof(now))) return false;
    return rd(at, cur) && cur == now;
}

// ---- the widget tree -----------------------------------------------------------------------------------------------
struct Kids {
    uint64_t p[kMaxKids];
    uint32_t n = 0;
};

// A widget's children through the game's own container lookup. False if anything is unreadable.
bool kidsOf(uint64_t w, Kids& out) {
    out.n = 0;
    if (!classOf(w)) return false;
    const uint64_t c = reinterpret_cast<uint64_t>(g_container(reinterpret_cast<void*>(w)));
    if (!c) return true;  // no children
    uint32_t n = 0;
    uint64_t arr = 0;
    if (!classOf(c) || !rd(c + kKidCount, n) || n > kMaxKids) return false;
    if (n && !rd(c + kKidArray, arr)) return false;
    for (uint32_t i = 0; i < n; ++i) {
        uint64_t k = 0;
        if (!rd(arr + i * 8ull, k) || !k) return false;
        out.p[out.n++] = k;
    }
    return true;
}

// Breadth-first from the live view to the sidebar list.
uint64_t findSidebar(uint64_t view) {
    static uint64_t queue[kFindNodes];
    static int depth[kFindNodes];
    static Kids kids;
    int head = 0, tail = 0;
    queue[tail] = view;
    depth[tail++] = 0;
    while (head < tail) {
        const uint64_t w = queue[head];
        const int d = depth[head++];
        uint32_t id = 0;
        if (classOf(w) == kListClass && rd(w + kNodeId, id) && id == kSidebarId) return w;
        if (d >= kFindDepth || !kidsOf(w, kids)) continue;
        for (uint32_t i = 0; i < kids.n; ++i) {
            bool seen = false;
            for (int j = 0; j < tail && !seen; ++j) seen = queue[j] == kids.p[i];
            if (seen) continue;
            if (tail >= kFindNodes) return 0;
            queue[tail] = kids.p[i];
            depth[tail++] = d + 1;
        }
    }
    return 0;
}

// What one sidebar row is, from its own subtree.
struct RowInfo {
    bool store = false, settings = false;
    bool focused = false;  // or its focus couldn't be read: either way it isn't touched
};

void readFocus(uint64_t w, RowInfo& r) {
    uint64_t set = 0, arr = 0;
    uint16_t n = 0;
    if (!rd(w + kBehaviors, set) || !set) return;
    if (!rd(set, arr) || !rd(set + 8, n) || !arr || n > 64) return;
    for (uint16_t i = 0; i < n; ++i) {
        uint64_t b = 0, vt = 0;
        if (!rd(arr + i * 8ull, b) || !b || !rd(b, vt) || vt != g_base + kFocusClass) continue;
        uint8_t f = 1;
        if (!rd(b + kFocused, f) || f) r.focused = true;
    }
}

bool readRow(uint64_t row, RowInfo& r) {
    static uint64_t stack[kRowNodes];
    static int depth[kRowNodes];
    static uint64_t seen[kRowNodes];
    static Kids kids;
    int top = 0, nSeen = 0;
    stack[top] = row;
    depth[top++] = 0;
    while (top) {
        --top;
        const uint64_t w = stack[top];
        const int d = depth[top];
        bool dup = false;
        for (int j = 0; j < nSeen && !dup; ++j) dup = seen[j] == w;
        if (dup) continue;
        if (nSeen >= kRowNodes || d > kRowDepth) return false;
        const uint64_t cls = classOf(w);
        if (!cls || !kidsOf(w, kids)) return false;
        seen[nSeen++] = w;
        if (cls == kTextClass) {
            uint32_t label = 0;
            if (rd(w + kTextLabel, label)) {
                if (label == kStoreLabel) r.store = true;
                if (label == kSettingsLabel) r.settings = true;
            }
        }
        readFocus(w, r);
        if (top + int(kids.n) > kRowNodes) return false;
        for (uint32_t i = 0; i < kids.n; ++i) {
            stack[top] = kids.p[i];
            depth[top++] = d + 1;
        }
    }
    return true;
}

// ---- the check -----------------------------------------------------------------------------------------------------
// One look at the live sidebar. Returns true when it's done (Store removed, not there, or refused for good this time),
// false when the sidebar isn't ready yet.
bool checkSidebar() {
    const uint64_t view = reinterpret_cast<uint64_t>(g_view(kLandingPage));  // page key == page id (see kPageKeyFn)
    if (!view) return false;
    const uint64_t list = findSidebar(view);
    if (!list) return false;
    static Kids rows;
    if (!kidsOf(list, rows)) return false;

    int storeAt = -1, stores = 0, settings = 0;
    bool storeFocused = false;
    for (uint32_t i = 0; i < rows.n; ++i) {
        if (classOf(rows.p[i]) != kRowClass) continue;
        RowInfo r;
        if (!readRow(rows.p[i], r)) return false;  // a row still being built
        if (r.settings) ++settings;
        if (r.store && !r.settings) {
            ++stores;
            storeAt = int(i);
            storeFocused = r.focused;
        }
    }
    // The Settings row proves this is the sidebar. Rows that VISE adds (Quit Game and the like) are copies of it and
    // may carry its label too, so more than one is fine.
    if (settings < 1) return false;
    if (g_logged < 6) {
        ++g_logged;
        DEBUG("sidebar: %u children, Store at %d, %d Settings-labeled row(s)", rows.n, storeAt, settings);
    }
    if (stores == 0) return true;  // already gone
    if (stores > 1) {
        LOG("more than one Store row: the menu is left alone");
        return true;
    }
    if (storeFocused) {
        DEBUG("the Store row has focus: left alone this time");
        return true;
    }

    // The list must be its own container, and its array must hold exactly what the lookup gave.
    uint32_t count = 0;
    uint64_t arr = 0;
    if (classOf(list) != kListClass || !rd(list + kKidCount, count) || !rd(list + kKidArray, arr) || count != rows.n ||
        count < kMinRows || count > kMaxRows) {
        LOG("the sidebar's count doesn't add up (%u / %u): the menu is left alone", count, rows.n);
        return true;
    }
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t k = 0;
        if (!rd(arr + i * 8ull, k) || k != rows.p[i]) {
            LOG("the sidebar's array isn't what the lookup returned: the menu is left alone");
            return true;
        }
    }

    // Move the later rows up one place (a row is briefly listed twice, never missing), then lower the count.
    uint32_t moved = 0;
    for (uint32_t i = uint32_t(storeAt); i + 1 < count; ++i, ++moved) {
        if (!swapIf<uint64_t>(arr + i * 8ull, rows.p[i], rows.p[i + 1])) break;
    }
    const bool shifted = moved == count - 1 - uint32_t(storeAt);
    if (!shifted || !swapIf<uint32_t>(list + kKidCount, count, count - 1)) {
        for (uint32_t j = moved; j-- > 0;) {
            const uint32_t at = uint32_t(storeAt) + j;
            swapIf<uint64_t>(arr + at * 8ull, rows.p[at + 1], rows.p[at]);
        }
        LOG("couldn't unlink the Store row; put back as it was");
        return true;
    }

    static Kids after;
    bool same = kidsOf(list, after) && after.n == count - 1;
    for (uint32_t i = 0, j = 0; same && i < count; ++i) {
        if (int(i) == storeAt) continue;
        same = after.p[j++] == rows.p[i];
    }
    if (!same) LOG("the sidebar doesn't read back as expected after removing Store; if the menu looks wrong, restart");
    if (g_removed < 3)
        LOG("Store row removed (row %d of %u)", storeAt, count);
    else
        DEBUG("Store row removed (row %d of %u)", storeAt, count);
    ++g_removed;
    return true;
}

void onEnter(uint64_t page) {
    uint32_t id = 0;
    uint8_t ready = 0;
    if (!page || !rd(page + kPageId, id) || id != kLandingPage) return;
    if (page != g_page) {
        g_page = page;
        g_checked = false;
        g_tries = 0;
    }
    if (!rd(page + kPageReady, ready)) return;
    if (!ready) {
        g_checked = false;
        g_tries = 0;
        return;
    }
    const uint64_t now = GetTickCount64();
    if (now - g_checkAt >= kRecheckMs) {
        g_checkAt = now;
        g_checked = false;
        g_tries = 0;
    }
    if (g_checked || g_tries >= kTriesPerCheck) return;
    ++g_tries;
    if (checkSidebar()) g_checked = true;
    else if (g_tries == kTriesPerCheck) DEBUG("the sidebar wasn't ready in %d tries", kTriesPerCheck);
}

uint64_t __fastcall enterDetour(void* page, uint64_t a, uint64_t b, uint64_t c) {
    const uint64_t r = g_enterReal(page, a, b, c);
    ++g_inside;
    if (g_running.load() && !g_busy.exchange(true)) {
        onEnter(reinterpret_cast<uint64_t>(page));
        g_busy.store(false);
    }
    --g_inside;
    return r;
}

// ---- the fix -------------------------------------------------------------------------------------------------------
bool start() {
    g_base = vf::gameBase();
    if (!g_base) {
        LOG("not game build 1.0.2.1: off");
        return false;
    }
    uint32_t pe = 0, size = 0;
    if (!rd(g_base + 0x3C, pe) || !rd(g_base + pe + 0x18 + 0x38, size) || !size) return false;
    g_end = g_base + size;

    if (!vf::bytesAre(kPageKeyFn, kPageKeyHead, sizeof(kPageKeyHead)) ||
        !vf::bytesAre(kViewFn, kViewHead, sizeof(kViewHead)) ||
        !vf::bytesAre(kContainerFn, kContainerHead, sizeof(kContainerHead))) {
        LOG("the pause menu's lookup functions aren't what this fix expects: the Store row stays");
        return false;
    }
    // Each widget class's first four slots must point at game code.
    for (uint64_t cls : {kListClass, kRowClass, kTextClass, kFocusClass}) {
        for (int i = 0; i < 4; ++i) {
            uint64_t fn = 0;
            if (!rd(g_base + cls + i * 8ull, fn) || !inImage(fn) || !isCode(fn)) {
                LOG("the pause menu's widget classes aren't what this fix expects: the Store row stays");
                return false;
            }
        }
    }
    g_view = reinterpret_cast<ViewFn>(g_base + kViewFn);
    g_container = reinterpret_cast<ContainerFn>(g_base + kContainerFn);
    g_page = 0;
    g_checkAt = 0;
    g_checked = false;
    g_tries = 0;
    g_logged = 0;
    g_running.store(true);
    g_hook = vf::hook(HS_ID, kEnterFn, reinterpret_cast<void*>(&enterDetour), reinterpret_cast<void**>(&g_enterReal),
                      kEnterHead, sizeof(kEnterHead));
    if (!vise_handle_valid(g_hook)) {
        g_running.store(false);
        return false;
    }
    LOG("pause menu hooked: the Store row is removed each time the menu opens");
    return true;
}

void stop() {
    g_running.store(false);
    vf::unhook(g_hook);
    for (int i = 0; i < 200 && (g_inside.load() || g_busy.load()); ++i) Sleep(5);
    // A removed row comes back the next time the game builds the sidebar (the next menu opening).
}

}  // namespace
}  // namespace hs

VF_FIX(HideStore) = {
    HS_ID,
    "Hide Store",
    "Removes the Store button from the pause menu.",
    "0.2.0",
    true,
    nullptr,
    hs::start,
    nullptr,
    hs::stop,
};
