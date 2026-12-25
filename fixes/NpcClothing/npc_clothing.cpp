// NPC Clothing in Shops: meant to let Jason and Lucia buy, in the game's own clothing stores, pieces the game only puts
// on NPCs or on the other lead.
//
// THIS BUILD IS A PROBE. It does not add NPC clothing to any shop yet.
//
// GTA VI 1.0.2.1 has no GTA V style component natives (no SET_PED_COMPONENT_VARIATION, no drawable counts). Clothing is
// item based: items of the item database (ITEMDATABASE_*), owned in the player's inventory (INVENTORY_*), gated by
// unlocks (UNLOCK_*) and tags (_ITEMDATABASE_DOES_ITEM_HAVE_TAG), shown on peds through outfit collections and kits.
// Shop stock is built by the shop scripts from those natives, so the way to widen stock is to change what those natives
// answer while a clothing shop is open. Which answers matter is not known without a run in game.
//
// What it does:
//  1. Passive watch (always, while running). It hooks the script handlers of the natives a shop script would use to
//     build and sell its stock. Every hook calls the game's own handler first and, by default, changes nothing. While a
//     shop is open (between the game's _TELEMETRY_SHOP_ENTRY and _TELEMETRY_SHOP_EXIT calls, or between two presses of
//     CaptureKey) it records which items, tags and unlocks the shop script asked about and what the game answered.
//     When the shop closes it logs a summary: how many distinct items the shop looked at (its stock), how many it
//     found locked or invisible, which tags it filtered on, and what a purchase sent to the inventory.
//  2. Experiments, all OFF by default (ini only): while a shop the probe saw is open, answer "unlocked/visible" to
//     every unlock query (UnlockInShops=1), or force chosen item tags to yes/no (ForceTagsTrue= / ForceTagsFalse=).
//     These change only what the shop script is told, only during a shop visit. They can make a shop sell items the
//     game had locked, and a bought item is a normal item of the game's own database, so a save keeps no foreign data.
//     They are still untested; see NOTES.md before using them, and keep a save backup.
//
// stop() removes every hook; nothing in memory is left changed.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "vf.h"

#define NC_ID "NpcClothing"
#define LOG(...) vf::log(NC_ID, __VA_ARGS__)
#define DBG(...) vf::debug(NC_ID, __VA_ARGS__)

namespace nc {
namespace {

// ---- natives called directly (start only) ----------------------------------------------------------------------------
constexpr uint64_t kPlayerId = 0xBE0F39BFDF49C015ull;              // PLAYER::PLAYER_ID () -> int
constexpr uint64_t kGetPlayerCharacterHash = 0x6BB683FC651CCE47ull;  // PLAYER::_GET_PLAYER_CHARACTER_HASH (int) -> hash
constexpr uint64_t kGetPartnerCharacterHash = 0xD619914E19AA62DDull; // PLAYER::_GET_PARTNER_PLAYER_CHARACTER_HASH () -> hash
constexpr uint64_t kInventoryIdFromPed = 0x5C09919CEC2DCB5Dull;     // INVENTORY::_INVENTORY_GET_INVENTORY_ID_FROM_PED (ped)

// ---- watched native handlers (RVAs for 1.0.2.1) ----------------------------------------------------------------------
// Every handler has the same shape: void handler(ctx), ctx+0 -> argument cells (8 bytes each), ctx+8 -> return cell,
// ctx+0x10 = int; negative means the "name query" path, which writes the native's hash into the first cell. The
// expected bytes run from the entry through the `js` to that path.
enum Kind : int {
    kShopEntry, kShopExit, kViewedCategory, kUnlocked, kVisible, kKeyValid, kHasTag, kCostsCount, kShopCost,
    kCreateCollection, kComponentItem, kInvFilter, kQuantity, kFillInfo, kGarments, kAddByGuid, kCommitRequest,
    kCommitChange, kPurchase, kWatchCount
};

#define P2(sub, js) 0x56, 0x57, 0x48, 0x83, 0xEC, sub, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89, 0xCE, 0x78, js
struct Watch {
    const char* name;
    uint64_t native;  // the native's hash (for the log)
    uint64_t rva;
    uint8_t expect[18];
    uint8_t n;
    bool rare;  // logged on each call (shop open/close, purchases, commits), not only summed
};
const Watch kWatch[kWatchCount] = {
    {"_TELEMETRY_SHOP_ENTRY", 0x4A08B8D89855593Dull, 0x044CAFC0, {P2(0x38, 0x35)}, 15, true},
    {"_TELEMETRY_SHOP_EXIT", 0xD7E9B1D714DD08B9ull, 0x044CB020, {0x56, 0x48, 0x83, 0xEC, 0x20, 0x83, 0x79, 0x10, 0x00, 0x78, 0x21}, 11, true},
    {"_STAT_RECORD_VIEWED_SHOP_CATEGORY", 0x96EBBC979964A1E8ull, 0x044647A0, {P2(0x28, 0x27)}, 15, true},
    {"UNLOCK_IS_UNLOCKED", 0x49FBF18A3B499F38ull, 0x044CB870, {P2(0x28, 0x34)}, 15, false},
    {"UNLOCK_IS_VISIBLE", 0x8A50F6947A775EB4ull, 0x044CB930, {P2(0x28, 0x34)}, 15, false},
    {"_ITEMDATABASE_IS_KEY_VALID", 0x77CCC02E92A2AE4Eull, 0x03E8E030, {P2(0x28, 0x34)}, 15, false},
    {"_ITEMDATABASE_DOES_ITEM_HAVE_TAG", 0xA52A97A900A04A9Full, 0x03E8CA90, {P2(0x28, 0x38)}, 15, false},
    {"_ITEMDATABASE_GET_ACQUIRE_COSTS_COUNT", 0x6D2FBEBBFE02252Cull, 0x03E8D040, {P2(0x28, 0x33)}, 15, false},
    {"_ITEMDATABASE_GET_ITEM_SHOP_COST", 0xD69755B93B2427DEull, 0x03E8DA70, {P2(0x38, 0x4E)}, 15, false},
    {"_ITEMDATABASE_CREATE_ITEM_COLLECTION", 0x65186BF78E105866ull, 0x03E8C990, {P2(0x78, 0x6B)}, 15, true},
    {"_ITEMDATABASE_GET_COMPONENT_ITEM", 0x8DF3D1BE78AF0965ull, 0x03E8D880, {P2(0x28, 0x38)}, 15, false},
    {"_INVENTORY_CREATE_ITEM_COLLECTION_WITH_FILTER", 0xC1A5C0029BF076F3ull, 0x03E89D00, {P2(0x28, 0x38)}, 15, true},
    {"_INVENTORY_GET_ITEM_QUANTITY_WITH_ITEMID", 0x0368842118780FA2ull, 0x03E8A820, {P2(0x28, 0x39)}, 15, false},
    {"ITEMDATABASE_FILLOUT_ITEM_INFO", 0x4023EC4D016F5443ull, 0x03E8CF10, {P2(0x28, 0x39)}, 15, false},
    {"_GET_GARMENTS_OF_KIT", 0xE7622B4886266059ull, 0x03E85850, {P2(0x28, 0x3A)}, 15, false},
    {"_INVENTORY_ADD_ITEM_BY_GUID", 0x89A26B655BE4EE2Cull, 0x03E89270,
     {0x56, 0x48, 0x83, 0xEC, 0x30, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89, 0xCE, 0x0F, 0x88, 0x92, 0x00, 0x00, 0x00}, 18, true},
    {"_INVENTORY_COMMIT_ITEM_REQUEST", 0xC9EDCC5CD8AED9FDull, 0x03E898E0,
     {0x56, 0x48, 0x83, 0xEC, 0x30, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89, 0xCE, 0x0F, 0x88, 0x92, 0x00, 0x00, 0x00}, 18, true},
    {"_INVENTORY_COMMIT_ITEM_CHANGE", 0xFE42D314AE5BFD32ull, 0x03E89820,
     {0x56, 0x48, 0x83, 0xEC, 0x30, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89, 0xCE, 0x0F, 0x88, 0x92, 0x00, 0x00, 0x00}, 18, true},
    {"_STAT_RECORD_PURCHASE", 0xC9DF3FBD9F04C379ull, 0x04464420, {P2(0x28, 0x2F)}, 15, true},
};
#undef P2

using HandlerFn = void (*)(void* ctx);
HandlerFn g_orig[kWatchCount] = {};       // written by VISE before a hook goes live; never cleared (VISE keeps it valid)
vise_handle_t g_hook[kWatchCount] = {};
std::atomic<uint64_t> g_calls[kWatchCount];
std::atomic<int> g_rareLogged[kWatchCount];
constexpr int kMaxRareLines = 60;  // per native, per game session

// ---- settings -------------------------------------------------------------------------------------------------------
constexpr int kMaxList = 16;
struct Config {
    int captureKey = 0;
    bool unlockInShops = false;
    uint32_t forceTrue[kMaxList] = {};
    int forceTrueCount = 0;
    uint32_t forceFalse[kMaxList] = {};
    int forceFalseCount = 0;
    uint32_t shops[kMaxList] = {};  // experiments only in these shops (empty: any shop the game reports)
    int shopCount = 0;
    int listLimit = 300;
};
Config g_cfg;

int parseHexList(const char* key, uint32_t* out) {
    char v[512];
    vf::iniString(NC_ID, key, "", v, sizeof(v));
    int n = 0;
    for (char* p = v; *p && n < kMaxList;) {
        char* end = nullptr;
        const unsigned long h = strtoul(p, &end, 16);
        if (end == p) {
            ++p;
            continue;
        }
        if (h) out[n++] = uint32_t(h);
        p = end;
    }
    return n;
}
bool inList(const uint32_t* list, int n, uint32_t v) {
    for (int i = 0; i < n; ++i)
        if (list[i] == v) return true;
    return false;
}

// ---- capture state (any thread) -------------------------------------------------------------------------------------
std::atomic<bool> g_running{false};
std::atomic<bool> g_capturing{false};
std::atomic<bool> g_dumpPending{false};
std::atomic<bool> g_manual{false};
std::atomic<uint32_t> g_shop{0};  // the shop hash the game reported, 0 = none / manual capture
std::atomic<ULONGLONG> g_captureStart{0};
std::atomic<int> g_overrides{0};

// Distinct (native, a0, a1, a2, answer) calls of one capture, with how often each happened.
struct Entry {
    uint32_t a0, a1, a2, ret;
    uint32_t count;
    int16_t kind;  // -1 = empty
    int16_t changed;  // an experiment changed the answer
};
constexpr int kTableSize = 16384;  // power of two
Entry g_table[kTableSize];
int g_used = 0;
uint64_t g_dropped = 0;
SRWLOCK g_lock = SRWLOCK_INIT;

void clearTableLocked() {
    for (Entry& e : g_table) e.kind = -1;
    g_used = 0;
    g_dropped = 0;
}

void record(int kind, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t ret, bool changed) {
    uint32_t h = 2166136261u;
    for (uint32_t v : {uint32_t(kind), a0, a1, a2, ret}) h = (h ^ v) * 16777619u;
    AcquireSRWLockExclusive(&g_lock);
    for (int probe = 0; probe < 64; ++probe) {
        Entry& e = g_table[(h + probe) & (kTableSize - 1)];
        if (e.kind == -1) {
            if (g_used >= kTableSize * 3 / 4) break;
            e = Entry{a0, a1, a2, ret, 1, int16_t(kind), int16_t(changed ? 1 : 0)};
            ++g_used;
            ReleaseSRWLockExclusive(&g_lock);
            return;
        }
        if (e.kind == kind && e.a0 == a0 && e.a1 == a1 && e.a2 == a2 && e.ret == ret) {
            ++e.count;
            ReleaseSRWLockExclusive(&g_lock);
            return;
        }
    }
    ++g_dropped;
    ReleaseSRWLockExclusive(&g_lock);
}

void beginCapture(uint32_t shop, bool manual) {
    AcquireSRWLockExclusive(&g_lock);
    clearTableLocked();
    ReleaseSRWLockExclusive(&g_lock);
    g_shop.store(shop);
    g_manual.store(manual);
    g_overrides.store(0);
    g_captureStart.store(GetTickCount64());
    g_capturing.store(true);
}

// ---- reading a handler's context (SEH: the cells are script memory) -------------------------------------------------
struct Ctx {
    uint64_t* args;
    uint64_t* ret;
    int32_t count;
};
bool readCtx(void* ctx, Ctx& c) {
    __try {
        const auto* p = static_cast<const uint8_t*>(ctx);
        memcpy(&c.args, p, 8);
        memcpy(&c.ret, p + 8, 8);
        memcpy(&c.count, p + 0x10, 4);
        return c.count >= 0 && c.args;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool cell(const Ctx& c, int i, uint64_t& out) {
    __try {
        out = c.args[i];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool retCell(const Ctx& c, uint64_t& out) {
    if (!c.ret) return false;
    __try {
        out = *c.ret;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool setRet(const Ctx& c, uint64_t v) {
    if (!c.ret) return false;
    __try {
        *c.ret = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// The 32-bit value a cell points at (a script "Hash*" / "int*" out argument), or 0.
uint32_t pointee(uint64_t p) {
    if (p < 0x10000 || (p >> 47)) return 0;
    uint32_t v = 0;
    return vf::readMem(reinterpret_cast<const void*>(p), &v, 4) ? v : 0;
}
void hexOf(uint64_t p, size_t n, char* out, size_t cap) {
    out[0] = 0;
    uint8_t b[64] = {};
    if (n > sizeof(b)) n = sizeof(b);
    if (p < 0x10000 || (p >> 47) || !vf::readMem(reinterpret_cast<const void*>(p), b, n)) {
        snprintf(out, cap, "(unreadable)");
        return;
    }
    size_t o = 0;
    for (size_t i = 0; i < n && o + 4 < cap; ++i) o += size_t(snprintf(out + o, cap - o, "%02X%s", b[i], (i % 8 == 7) ? " " : ""));
}

bool experimentsApply() {
    const uint32_t shop = g_shop.load();
    if (!shop || g_manual.load()) return false;
    return g_cfg.shopCount == 0 || inList(g_cfg.shops, g_cfg.shopCount, shop);
}

bool rareLine(int kind) { return g_rareLogged[kind].fetch_add(1) < kMaxRareLines; }

// ---- after the game's handler ran -----------------------------------------------------------------------------------
void after(int kind, void* ctx) {
    g_calls[kind].fetch_add(1, std::memory_order_relaxed);
    if (!g_running.load(std::memory_order_relaxed)) return;
    const bool capturing = g_capturing.load(std::memory_order_relaxed);
    if (!capturing && !kWatch[kind].rare) return;
    Ctx c{};
    if (!readCtx(ctx, c)) return;
    uint64_t a[11] = {};
    const int want = kind == kCreateCollection ? 11 : 6;
    for (int i = 0; i < want && i < c.count; ++i) cell(c, i, a[i]);
    uint64_t r = 0;
    retCell(c, r);
    bool changed = false;

    switch (kind) {
    case kShopEntry: {
        const uint32_t shop = uint32_t(a[0]);
        LOG("shop opened: 0x%08X (capture %s)", shop, g_capturing.load() ? "continues" : "starts");
        if (!g_capturing.load()) beginCapture(shop, false);
        else g_shop.store(shop);
        return;
    }
    case kShopExit:
        if (g_capturing.load() && !g_manual.load()) {
            g_capturing.store(false);
            g_dumpPending.store(true);
        }
        LOG("shop closed");
        return;
    case kViewedCategory:
        if (rareLine(kind)) LOG("shop category viewed: 0x%08X", uint32_t(a[0]));
        return;
    case kUnlocked:
    case kVisible:
        if (capturing && g_cfg.unlockInShops && (r & 0xFF) == 0 && experimentsApply() && setRet(c, 1)) {
            changed = true;
            g_overrides.fetch_add(1);
        }
        break;
    case kHasTag: {
        const uint32_t tag = uint32_t(a[1]);
        if (capturing && experimentsApply()) {
            if ((r & 0xFF) == 0 && inList(g_cfg.forceTrue, g_cfg.forceTrueCount, tag) && setRet(c, 1)) changed = true;
            else if ((r & 0xFF) != 0 && inList(g_cfg.forceFalse, g_cfg.forceFalseCount, tag) && setRet(c, 0)) changed = true;
            if (changed) g_overrides.fetch_add(1);
        }
        break;
    }
    case kCreateCollection:
        if (rareLine(kind)) {
            LOG("%s(%llX %llX %llX %llX %llX %llX %llX %llX %llX %llX %llX) -> %lld; size out %u", kWatch[kind].name,
                a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], (long long)int32_t(r), pointee(a[8]));
            char hx[200];
            hexOf(a[2], 48, hx, sizeof(hx));
            DBG("  filter data at arg 2: %s", hx);
        }
        break;
    case kComponentItem:
        // (collection, index, &key): keep the key the game wrote, not the pointer.
        a[2] = pointee(a[2]);
        break;
    case kInvFilter:
        if (rareLine(kind)) {
            char hx[200];
            hexOf(a[1], 48, hx, sizeof(hx));
            LOG("%s(inventory %lld) -> %lld, %u items; filter: %s", kWatch[kind].name, (long long)int32_t(a[0]),
                (long long)int32_t(r), pointee(a[2]), hx);
        }
        break;
    case kAddByGuid:
    case kCommitRequest:
    case kCommitChange:
        if (rareLine(kind)) {
            char hx[200];
            hexOf(a[1], 64, hx, sizeof(hx));
            LOG("%s(inventory %lld) -> %lld; request: %s", kWatch[kind].name, (long long)int32_t(a[0]),
                (long long)int32_t(r), hx);
        }
        break;
    case kPurchase:
        if (rareLine(kind))
            LOG("purchase recorded: category 0x%08X, value %lld, p2 0x%llX (shop 0x%08X)", uint32_t(a[0]),
                (long long)a[1], a[2], g_shop.load());
        break;
    default:
        break;
    }
    if (capturing) record(kind, uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(r), changed);
}

template <int K>
void detour(void* ctx) {
    g_orig[K](ctx);
    after(K, ctx);
}
#define NC_D(k) reinterpret_cast<void*>(&detour<k>)
void* const kDetours[] = {NC_D(0),  NC_D(1),  NC_D(2),  NC_D(3),  NC_D(4),  NC_D(5),  NC_D(6),
                          NC_D(7),  NC_D(8),  NC_D(9),  NC_D(10), NC_D(11), NC_D(12), NC_D(13),
                          NC_D(14), NC_D(15), NC_D(16), NC_D(17), NC_D(18)};
#undef NC_D
static_assert(sizeof(kDetours) / sizeof(void*) == kWatchCount, "one detour per watched native");

// ---- the summary, on the script thread ------------------------------------------------------------------------------
Entry g_copy[kTableSize];

struct Agg {
    uint32_t key, key2;
    uint32_t yes, no;
};
int addAgg(Agg* list, int n, int cap, uint32_t key, uint32_t key2, bool yes) {
    for (int i = 0; i < n; ++i)
        if (list[i].key == key && list[i].key2 == key2) {
            (yes ? list[i].yes : list[i].no)++;
            return n;
        }
    if (n >= cap) return n;
    list[n] = Agg{key, key2, yes ? 1u : 0u, yes ? 0u : 1u};
    return n + 1;
}

void dump() {
    int used;
    uint64_t dropped;
    AcquireSRWLockShared(&g_lock);
    memcpy(g_copy, g_table, sizeof(g_table));
    used = g_used;
    dropped = g_dropped;
    ReleaseSRWLockShared(&g_lock);

    const double secs = double(GetTickCount64() - g_captureStart.load()) / 1000.0;
    LOG("---- capture of shop 0x%08X%s ended after %.0f s: %d distinct calls (%llu not kept), %d answers changed ----",
        g_shop.load(), g_manual.load() ? " (manual)" : "", secs, used, (unsigned long long)dropped, g_overrides.load());

    int distinct[kWatchCount] = {}, nonzero[kWatchCount] = {}, changed[kWatchCount] = {};
    uint64_t calls[kWatchCount] = {};
    for (const Entry& e : g_copy) {
        if (e.kind < 0) continue;
        distinct[e.kind]++;
        calls[e.kind] += e.count;
        if (e.ret) nonzero[e.kind]++;
        if (e.changed) changed[e.kind]++;
    }
    for (int k = 0; k < kWatchCount; ++k)
        if (distinct[k])
            LOG("  %-46s calls %-7llu distinct %-5d answered non-zero %-5d changed %d", kWatch[k].name,
                (unsigned long long)calls[k], distinct[k], nonzero[k], changed[k]);

    // Items the shop looked at (its stock, as far as these natives show it).
    static Agg items[4096];
    int ni = 0;
    for (const Entry& e : g_copy) {
        if (e.kind == kFillInfo || e.kind == kQuantity || e.kind == kShopCost || e.kind == kComponentItem) {
            const uint32_t item = e.kind == kQuantity ? e.a1 : e.kind == kComponentItem ? e.a2 : e.a0;
            if (item) ni = addAgg(items, ni, 4096, item, 0, e.kind == kQuantity && e.ret != 0);
        }
    }
    int owned = 0;
    for (int i = 0; i < ni; ++i)
        if (items[i].yes) ++owned;
    LOG("  items the shop asked about (info, quantity, cost or collection): %d, of them owned (quantity > 0): %d", ni, owned);

    // Unlock answers.
    for (int k : {int(kUnlocked), int(kVisible)}) {
        static Agg un[4096];
        int nu = 0;
        for (const Entry& e : g_copy)
            if (e.kind == k) nu = addAgg(un, nu, 4096, e.a0, 0, e.ret != 0);
        int locked = 0;
        for (int i = 0; i < nu; ++i)
            if (!un[i].yes) ++locked;
        if (nu) LOG("  %s: %d distinct hashes, %d answered no at least once", kWatch[k].name, nu, locked);
        int shown = 0;
        for (int i = 0; i < nu && shown < g_cfg.listLimit; ++i)
            if (!un[i].yes) {
                DBG("    %s no: 0x%08X", kWatch[k].name, un[i].key);
                ++shown;
            }
    }

    // Tag filters: which tags the shop tested and how often items had them.
    static Agg tags[512];
    int nt = 0;
    for (const Entry& e : g_copy)
        if (e.kind == kHasTag) nt = addAgg(tags, nt, 512, e.a1, e.a2, e.ret != 0);
    if (nt) LOG("  tags tested (tag / tag type: items with it / without it):");
    for (int i = 0; i < nt && i < 80; ++i)
        LOG("    tag 0x%08X type 0x%08X: %u yes / %u no", tags[i].key, tags[i].key2, tags[i].yes, tags[i].no);

    // Raw distinct calls, for the next step (DebugLog=1).
    if (vf::debugOn()) {
        int shown = 0;
        for (const Entry& e : g_copy) {
            if (e.kind < 0 || e.kind == kUnlocked || e.kind == kVisible) continue;
            if (shown++ >= g_cfg.listLimit * 4) {
                DBG("    ... more not listed (ListLimit)");
                break;
            }
            DBG("    %s(%08X, %08X, %08X) -> %08X x%u%s", kWatch[e.kind].name, e.a0, e.a1, e.a2, e.ret, e.count,
                e.changed ? " (changed)" : "");
        }
    }
    LOG("---- end of capture ----");
}

// ---- fix --------------------------------------------------------------------------------------------------------------
bool gameHasFocus() {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    return w && pid == GetCurrentProcessId();
}
bool g_keyWas = false;

void logPlayer() {
    vf::Native id;
    const int player = id.call(kPlayerId) ? id.retInt() : -1;
    uint32_t ch = 0, partner = 0;
    if (player >= 0) {
        vf::Native n;
        n.arg(player);
        if (n.call(kGetPlayerCharacterHash)) ch = uint32_t(n.ret());
    }
    {
        vf::Native n;
        if (n.call(kGetPartnerCharacterHash)) partner = uint32_t(n.ret());
    }
    int inv = -1;
    const vf::Entity ped = vf::playerPed();
    if (ped.valid()) {
        vf::Native n;
        n.arg(ped);
        if (n.call(kInventoryIdFromPed)) inv = n.retInt();
    }
    LOG("player %d: character 0x%08X, partner 0x%08X, inventory id %d", player, ch, partner, inv);
}

void unhookAll() {
    for (int k = 0; k < kWatchCount; ++k) vf::unhook(g_hook[k]);
}

bool start() {
    g_cfg = Config{};
    char key[32];
    vf::iniString(NC_ID, "CaptureKey", "", key, sizeof(key));
    g_cfg.captureKey = vf::parseKey(key);
    g_cfg.unlockInShops = vf::iniBool(NC_ID, "UnlockInShops", false);
    g_cfg.forceTrueCount = parseHexList("ForceTagsTrue", g_cfg.forceTrue);
    g_cfg.forceFalseCount = parseHexList("ForceTagsFalse", g_cfg.forceFalse);
    g_cfg.shopCount = parseHexList("ExperimentShops", g_cfg.shops);
    g_cfg.listLimit = vf::iniInt(NC_ID, "ListLimit", 300);
    if (g_cfg.listLimit < 10) g_cfg.listLimit = 10;

    if (!vf::gameBase()) {
        LOG("not running: the game isn't build 1.0.2.1");
        return false;
    }
    int ok = 0;
    for (int k = 0; k < kWatchCount; ++k) {
        const Watch& w = kWatch[k];
        if (!vf::bytesAre(w.rva, w.expect, w.n)) {
            LOG("%s handler at +%08llX has other bytes than build 1.0.2.1: not watched", w.name,
                (unsigned long long)w.rva);
            continue;
        }
        g_hook[k] = vf::hook(NC_ID, w.rva, kDetours[k], reinterpret_cast<void**>(&g_orig[k]), w.expect, w.n);
        if (g_hook[k].id) {
            ++ok;
            DBG("watching %s (0x%016llX) at +%08llX", w.name, (unsigned long long)w.native, (unsigned long long)w.rva);
        }
    }
    const bool gate = g_hook[kShopEntry].id && g_hook[kShopExit].id;
    if (!ok || (!gate && !g_cfg.captureKey)) {
        LOG("not running: %d of %d handlers hooked%s", ok, int(kWatchCount),
            gate ? "" : ", and without the shop entry/exit hooks a CaptureKey is needed");
        unhookAll();
        return false;
    }
    g_running.store(true);
    LOG("probe running: %d of %d native handlers watched; captures %s%s. This build adds no NPC clothing yet.", ok,
        int(kWatchCount), gate ? "each shop visit" : "only with CaptureKey", g_cfg.captureKey ? " and CaptureKey presses" : "");
    if (g_cfg.unlockInShops || g_cfg.forceTrueCount || g_cfg.forceFalseCount)
        LOG("EXPERIMENT ON: UnlockInShops=%d, %d tag(s) forced yes, %d forced no, in %s. Keep a save backup.",
            g_cfg.unlockInShops ? 1 : 0, g_cfg.forceTrueCount, g_cfg.forceFalseCount,
            g_cfg.shopCount ? "the listed shops" : "every shop the game reports");
    logPlayer();
    return true;
}

void tick(double) {
    if (g_cfg.captureKey) {
        const bool down = gameHasFocus() && (GetAsyncKeyState(g_cfg.captureKey) & 0x8000) != 0;
        if (down && !g_keyWas) {
            if (g_capturing.load()) {
                g_capturing.store(false);
                g_dumpPending.store(true);
                LOG("capture stopped by key");
            } else {
                beginCapture(0, true);
                LOG("capture started by key (experiments stay off in a manual capture)");
            }
        }
        g_keyWas = down;
    }
    if (g_dumpPending.exchange(false)) {
        dump();
        logPlayer();
    }
}

void stop() {
    g_running.store(false);
    if (g_capturing.exchange(false)) dump();
    unhookAll();
    LOG("stopped: every hook removed");
}

}  // namespace
}  // namespace nc

VF_FIX(NpcClothing) = {
    NC_ID,
    "NPC clothing in shops",
    "Probe: logs how clothing shops build their stock, the first step to selling NPC and other-lead clothing.",
    "0.1.0",
    false,
    "; A key that starts and stops a capture by hand, for shops the game doesn't report (e.g. F7). Empty: none.\r\n"
    "CaptureKey=\r\n"
    "; How many hashes a list in the log may show (with DebugLog=1).\r\n"
    "ListLimit=300\r\n"
    "; EXPERIMENT, untested: while a shop is open, tell the shop every unlock is unlocked and visible. Keep a save backup.\r\n"
    "UnlockInShops=0\r\n"
    "; EXPERIMENT, untested: item tags (hex, comma separated) the shop is told an item has / doesn't have.\r\n"
    "ForceTagsTrue=\r\n"
    "ForceTagsFalse=\r\n"
    "; Shops (hex hashes from the log) the experiments act in. Empty: every shop the game reports.\r\n"
    "ExperimentShops=\r\n",
    nc::start,
    nc::tick,
    nc::stop,
};
