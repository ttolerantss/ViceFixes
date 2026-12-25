// Hide Store: meant to take the "Store" row out of the pause menu.
//
// This build does NOT change the menu. No hide or remove operation for a pause menu row is verified on build 1.0.2.1
// (see NOTES.md), and the two places where the list is built (the layout-source parser and the widget attach) are
// already detoured by VISE itself, so a plugin can't hook them. What it does, read-only: each time the pause menu is
// on screen (the first few times), it finds the pause list's widgets, works out which row is Store from its icon, and
// logs the row order and the state bytes a later hide would need. Nothing in the game is written.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <unordered_set>
#include <vector>

#include "vf.h"

#define HS_ID "HideStore"
#define LOG(...) vf::log(HS_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(HS_ID, __VA_ARGS__)

namespace hs {
namespace {

// ---- addresses (build 1.0.2.1; sources in NOTES.md) -----------------------------------------------------------------
constexpr uint64_t kHudSlot = 0x0999ABD8;      // holds the HUD screen manager's address
constexpr uint32_t kPauseMenuHash = 0x01C46AD2;  // "PauseMenu" in the manager's screen table
constexpr uint64_t kRowVtable = 0x06310470;    // pause row widget
constexpr uint64_t kRowVtableFirst = 0x022CC910;  // its first slot, checked before anything is trusted
constexpr uint64_t kIconVtable = 0x0619DBA0;   // pause row icon widget
constexpr uint64_t kIconSet = 0xF12C8D5E71C5119Bull;  // the pause icons' texture set, at icon +0x188
constexpr size_t kIconSetOff = 0x188, kIconHashOff = 0x190;
constexpr size_t kChildCount = 0x16C, kChildArray = 0x170;  // a panel's children

struct IconName { uint32_t normal, focused; const char* name; };
constexpr IconName kIcons[] = {
    {0xEEEF2841u, 0xB832F9A3u, "Settings"}, {0x54853F96u, 0xFB7201DBu, "Map"},
    {0x49F450F8u, 0x93D02962u, "Game"},     {0xFC40FF6Eu, 0x803C5B31u, "Store"},
    {0xBC3F3895u, 0xC07F5D37u, "Help"},     {0x22160851u, 0x4FAF39EFu, "Photo Studio"},
    {0x0BC80642u, 0xBD1D2485u, "Quit"},
};

int g_reports = 0;              // pause menu openings looked at
constexpr int kMaxReports = 3;
bool g_wasShown = false;
std::atomic<bool> g_busy{false};
std::atomic<bool> g_stop{false};
uint64_t g_base = 0, g_end = 0;

template <class T>
bool rd(uint64_t at, T& v) {
    return at && vf::readMem(reinterpret_cast<const void*>(at), &v, sizeof(v));
}
bool plausible(uint64_t p) { return p >= 0x10000 && (p >> 47) == 0 && (p & 7) == 0; }
bool inImage(uint64_t p) { return p >= g_base && p < g_end; }

// The PauseMenu screen component, or 0. Same reads and visibility test VISE documents for its pause gate.
uint64_t pauseComponent(bool* shown) {
    *shown = false;
    uint64_t mgr = 0, table = 0;
    uint16_t count = 0;
    if (!rd(g_base + kHudSlot, mgr) || !plausible(mgr) || !rd(mgr + 0x20, table) || !plausible(table) ||
        !rd(mgr + 0x28, count) || count == 0 || count > 512)
        return 0;
    for (uint16_t i = 0; i < count; ++i) {
        uint32_t hash = 0;
        uint64_t comp = 0;
        if (!rd(table + i * 16ull, hash) || hash != kPauseMenuHash) continue;
        if (!rd(table + i * 16ull + 8, comp) || !plausible(comp)) return 0;
        uint32_t vis = 0;
        uint16_t hidden = 0;
        uint8_t state = 0;
        if (rd(comp + 0x34, vis) && rd(comp + 0x38, hidden) && rd(comp + 0x3A, state))
            *shown = state == 2 && hidden == 0 && ((vis & 2) || !(vis & 1));
        return comp;
    }
    return 0;
}

const char* iconOf(uint64_t node, int depth) {
    uint64_t vt = 0;
    if (depth > 6 || !rd(node, vt)) return nullptr;
    if (vt == g_base + kIconVtable) {
        uint64_t set = 0;
        uint32_t hash = 0;
        if (rd(node + kIconSetOff, set) && set == kIconSet && rd(node + kIconHashOff, hash))
            for (const IconName& n : kIcons)
                if (hash == n.normal || hash == n.focused) return n.name;
    }
    int32_t count = 0;
    uint64_t kids = 0;
    if (!rd(node + kChildCount, count) || count < 1 || count > 32 || !rd(node + kChildArray, kids) || !plausible(kids))
        return nullptr;
    for (int32_t i = 0; i < count; ++i) {
        uint64_t c = 0;
        if (rd(kids + i * 8ull, c) && plausible(c))
            if (const char* n = iconOf(c, depth + 1)) return n;
    }
    return nullptr;
}

// A widget holding six or more pause rows: the pause list.
int rowsIn(uint64_t w) {
    int32_t count = 0;
    uint64_t vt = 0, kids = 0;
    if (!rd(w, vt) || !inImage(vt) || !rd(w + kChildCount, count) || count < 6 || count > 64 || !rd(w + kChildArray, kids) ||
        !plausible(kids))
        return 0;
    int rows = 0;
    for (int32_t i = 0; i < count; ++i) {
        uint64_t r = 0, rvt = 0;
        if (rd(kids + i * 8ull, r) && plausible(r) && rd(r, rvt) && rvt == g_base + kRowVtable) ++rows;
    }
    return rows;
}

void report(uint64_t list) {
    int32_t count = 0;
    uint64_t kids = 0;
    rd(list + kChildCount, count);
    rd(list + kChildArray, kids);
    uint64_t lvt = 0;
    rd(list, lvt);
    LOG("pause list found: widget vtable +%08llX, %d children", (unsigned long long)(lvt - g_base), count);
    int storeAt = -1;
    for (int32_t i = 0; i < count && i < 64; ++i) {
        uint64_t r = 0, rvt = 0;
        if (!rd(kids + i * 8ull, r) || !rd(r, rvt)) continue;
        const bool row = rvt == g_base + kRowVtable;
        const char* icon = row ? iconOf(r, 0) : nullptr;
        uint32_t f148 = 0;
        uint8_t b155 = 0;
        int32_t kidsOfRow = 0;
        rd(r + 0x148, f148);
        rd(r + 0x155, b155);
        rd(r + kChildCount, kidsOfRow);
        uint8_t head[0x40] = {};
        vf::readMem(reinterpret_cast<const void*>(r + 0x140), head, sizeof(head));
        char hex[0x40 * 3 + 1] = {};
        for (int k = 0; k < 0x40; ++k) snprintf(hex + k * 3, 4, "%02X ", head[k]);
        LOG("  child %d: %s icon=%s +0x148=%08X +0x155=%u children=%d", i, row ? "row" : "other",
            icon ? icon : "?", f148, b155, kidsOfRow);
        DEBUG("    +0x140: %s", hex);
        if (icon && !strcmp(icon, "Store")) storeAt = i;
    }
    if (storeAt >= 0)
        LOG("the Store row is child %d of the pause list. Nothing was changed: no verified way to hide a row yet", storeAt);
    else
        LOG("no row with the Store icon was found in the pause list");
}

DWORD WINAPI searchThread(void* p) {
    const uint64_t comp = reinterpret_cast<uint64_t>(p);
    const ULONGLONG t0 = GetTickCount64();
    std::vector<uint64_t> nodes;
    std::unordered_set<uint64_t> seen;
    nodes.push_back(comp);
    seen.insert(comp);
    uint64_t found = 0;
    for (size_t i = 0; i < nodes.size() && nodes.size() < 400000 && !g_stop.load(); ++i) {
        if ((i & 0x3FF) == 0 && GetTickCount64() - t0 > 5000) break;
        if (rowsIn(nodes[i]) >= 6) {
            found = nodes[i];
            break;
        }
        uint64_t buf[0x40];
        if (!vf::readMem(reinterpret_cast<const void*>(nodes[i]), buf, sizeof(buf))) continue;
        for (uint64_t q : buf)
            if (plausible(q) && !inImage(q) && seen.insert(q).second) nodes.push_back(q);
    }
    if (g_stop.load()) {
        g_busy.store(false);
        return 0;
    }
    if (found)
        report(found);
    else
        LOG("the pause list wasn't found from the PauseMenu component (%zu objects, %llu ms)", nodes.size(),
            (unsigned long long)(GetTickCount64() - t0));
    g_busy.store(false);
    return 0;
}

bool start() {
    g_base = vf::gameBase();
    if (!g_base) {
        LOG("the game isn't build 1.0.2.1; not looking");
        return false;
    }
    uint32_t pe = 0, size = 0;
    rd(g_base + 0x3C, pe);
    rd(g_base + pe + 0x18 + 0x38, size);
    g_end = g_base + size;
    uint64_t first = 0;
    if (!rd(g_base + kRowVtable, first) || first != g_base + kRowVtableFirst) {
        LOG("the pause row widget isn't where expected (vtable slot +%08llX holds %016llX); not looking",
            (unsigned long long)kRowVtable, (unsigned long long)first);
        return false;
    }
    LOG("this build only reports where the Store row is; it doesn't hide it yet (see NOTES.md)");
    g_reports = 0;
    g_wasShown = false;
    g_stop.store(false);
    return true;
}

void tick(double) {
    if (g_reports >= kMaxReports || g_busy.load()) return;
    bool shown = false;
    const uint64_t comp = pauseComponent(&shown);
    if (shown && !g_wasShown && comp) {
        ++g_reports;
        DEBUG("pause menu on screen (component %016llX); looking for its list", (unsigned long long)comp);
        g_busy.store(true);
        // If its rows aren't built yet, the next opening is looked at (up to 3).
        HANDLE t = CreateThread(nullptr, 0, &searchThread, reinterpret_cast<void*>(comp), 0, nullptr);
        if (t) CloseHandle(t);
        else g_busy.store(false);
    }
    g_wasShown = shown;
}

void stop() {
    g_stop.store(true);
    for (int i = 0; i < 200 && g_busy.load(); ++i) Sleep(10);  // the search reads only; let it finish
}

}  // namespace
}  // namespace hs

VF_FIX(HideStore) = {
    HS_ID,
    "Hide Store",
    "Not finished: finds the pause menu's Store row and logs it, without changing the menu yet.",
    "0.0.1",
    false,
    nullptr,
    hs::start,
    hs::tick,
    hs::stop,
};
