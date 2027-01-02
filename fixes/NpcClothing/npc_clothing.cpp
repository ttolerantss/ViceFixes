// NPC Clothing in Shops: the game's own clothing stores sell pieces the game otherwise only puts on NPCs.
//
// The pieces (npc_pieces.inc, made by tools/gen_pieces.py) are NPC kit pieces that have no item record of their own.
// For each one, at the start of a session, VISE's clothing natives (VISE 0.9.9 or newer) are asked to:
//   1. give it an item record, cloned from a stand-in item of the same kind and body that the stores already sell
//      (VISE::_ITEM_INFO_ADD), and to wear the piece's own kit instead of the stand-in's (VISE::_ITEM_OWN_KIT);
//   2. list it right after its stand-in in every store rack and wardrobe list that holds the stand-in
//      (VISE::_ITEM_SET_ADD_LIKE), and put it on sale there at a price (VISE::_STORE_ITEM_ADD);
//   3. name it (VISE::_ITEM_SET_NAME).
// A purchase then goes through the game's own store flow; VISE answers the purchase's unlock check for its items.
// Once the player owns a piece it goes on VISE's preload list (VISE::_ITEM_INFO_PRELOAD), so its record exists again
// before the next save loads and the save keeps it.
//
// An NPC piece's kit is only known to the game while a kit that defines it is registered, which happens when an NPC of
// a model wearing it is around. So while a list holding pieces is open (a store rack or the wardrobe), and while the
// player wears a piece, the fix asks for look 0 of a ped model whose kit defines the piece, every few seconds, the way a
// ped of that model would (a "pin"). The game then knows the piece and can show and dress it.
//
// With DebugLog=1 the old shop probe also runs (natives a shop asks while it is open, logged at the shop's exit) with
// its opt-in experiments. Nothing of it runs otherwise.
//
// stop() takes every piece off sale again (VISE::_STORE_ITEM_SHOW) and removes the hooks. The records VISE made stay
// until the game closes; owned pieces stay owned.
#include <algorithm>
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

// ---- the pieces --------------------------------------------------------------------------------------------------------
struct PieceKind {
    const char* name;
};
struct Piece {
    uint32_t item;   // the piece's item hash (= its kit hash)
    uint32_t stand;  // the stand-in item its record is cloned from and that it is listed beside
    uint64_t model;  // a ped model whose kit defines the piece
    uint8_t kind;    // index into kKinds
    uint8_t body;    // 1 men's (Jason), 2 women's (Lucia)
    const char* name;
};
#include "npc_pieces.inc"
constexpr int kPieceCount = int(sizeof(kPieces) / sizeof(kPieces[0]));
constexpr int kKindCount = int(sizeof(kKinds) / sizeof(kKinds[0]));

// Default prices in dollars, by kind (the order of kKinds).
const int kKindPrice[] = {35, 55, 50, 60, 120, 70, 40, 60, 90, 70, 65, 45, 55, 35,
                          40, 85, 15, 30, 90, 30, 60, 80, 150, 200, 90, 120, 35, 75};
static_assert(sizeof(kKindPrice) / sizeof(kKindPrice[0]) == sizeof(kKinds) / sizeof(kKinds[0]), "a price per kind");

int findPiece(uint32_t item) {
    int lo = 0, hi = kPieceCount - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (kPieces[mid].item == item) return mid;
        if (kPieces[mid].item < item) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

// ---- natives ------------------------------------------------------------------------------------------------------------
constexpr uint64_t kInventoryIdFromPed = 0x5C09919CEC2DCB5Dull;  // INVENTORY::_INVENTORY_GET_INVENTORY_ID_FROM_PED (ped) -> int
constexpr uint64_t kItemQuantity = 0x0368842118780FA2ull;        // INVENTORY::_INVENTORY_GET_ITEM_QUANTITY_WITH_ITEMID (inv, item, bool) -> int
// VISE clothing natives (vise_core 0.9.9+, docs/native-wardrobe-store.md). Only the low 32 bits of each argument count.
constexpr uint64_t kViseInfoAdd = 0x5649534549494144ull;    // VISE::_ITEM_INFO_ADD (item, template) -> 1 / 0
constexpr uint64_t kViseOwnKit = 0x56495345494B4954ull;     // VISE::_ITEM_OWN_KIT (item) -> 1 / 0 / -1 not ready
constexpr uint64_t kViseAddLike = 0x564953455341444Cull;    // VISE::_ITEM_SET_ADD_LIKE (item, template) -> lists, -1 not ready, -2 fault
constexpr uint64_t kViseStoreAdd = 0x5649534553544941ull;   // VISE::_STORE_ITEM_ADD (item, price, template) -> 1..4 ok, negative no
constexpr uint64_t kViseStoreShow = 0x5649534553545348ull;  // VISE::_STORE_ITEM_SHOW (item, on) -> 1 / 0 / -1
constexpr uint64_t kViseSetName = 0x56495345494E414Dull;    // VISE::_ITEM_SET_NAME (item, words*) -> 1
constexpr uint64_t kVisePreload = 0x5649534549505245ull;    // VISE::_ITEM_INFO_PRELOAD (item, template) -> 1 / 0 / -1
constexpr uint64_t kViseMemory = 0x564953454D454D47ull;     // VISE::_GAME_MEMORY () -> MB of game memory free, -1 unknown
// VISE holds 256 mod items in all (vise_core native_items.cpp max_items), shared with every other VISE mod, and every
// item it lists copies game tables. 3,700 pieces at once ran the game out of memory (1.1.0, 12-27), so we add few.
constexpr int kViseItemRoom = 256;

bool viseHas(const char* name) {
    const vise_host_api_v1* h = vf::host();
    if (!h || h->abi_minor < 1 || !h->resolve_native_name) return false;
    uint64_t hash = 0;
    const vise_str_view_t s{name, strlen(name)};
    return h->resolve_native_name(h->ctx, s, &hash) == VISE_OK && hash != 0;
}

// ---- game routines for the pins and for reading what the player wears (build 1.0.2.1) --------------------------------
// From Kerosene (MIT) src/metaped.cpp and src/looks.cpp; the first bytes were read again in the 1.0.2.1 exe.
constexpr uint64_t kResolveRva = 0x0526E340;  // CPed* (const u64 ref[2])
constexpr uint64_t kMetaRva = 0x00FE83B0;     // MetaPed object (u32 ecs handle); ped +0x9C holds the handle
constexpr uint64_t kModelRva = 0x000BF810;    // model record (u64 model, u32* number out, u8 1)
constexpr uint64_t kLookRva = 0x05B56080;     // look `index` of model `number` as a 12-byte key (u8 key[12] out, number, index)
constexpr uint64_t kRequestRva = 0x007A0E80;  // asks for an asset's files (key* out, const key*, 0, pos[4], delegate*, delegate*)
const uint8_t kResolveCode[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8, 0x86, 0x8F, 0x1C, 0xFB, 0x48, 0x85};
const uint8_t kMetaCode[] = {0x89, 0xC8, 0x25, 0x00, 0x00, 0x3E, 0x00, 0x3D, 0x00, 0x00, 0x06, 0x00};
const uint8_t kModelCode[] = {0x56, 0x57, 0x55, 0x53, 0x48, 0x85, 0xC9, 0x74, 0x4B, 0x44, 0x8B, 0x15};
const uint8_t kLookCode[] = {0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xCE, 0xC7, 0x41, 0x08, 0x00, 0x00, 0x03, 0xFF};
const uint8_t kRequestCode[] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x78, 0x4C, 0x89, 0xC8, 0x4C, 0x8B, 0x8C, 0x24, 0xB8};
constexpr uint32_t kPedEcsOff = 0x9C, kMetaCountOff = 0x160, kMetaBlocksOff = 0x168, kMetaEntrySize = 0x28;
constexpr uint32_t kDefItemOff = 0x50, kNoModel = 0x3FFFFF;

struct Delegate {
    const void* ctx;
    uint64_t invoke, copy, destroy;
};
using ResolveFn = uint64_t (*)(const void*);
using MetaFn = uint64_t (*)(uint32_t);
using ModelFn = uint64_t (*)(uint64_t, uint32_t*, uint8_t);
using LookFn = uint8_t* (*)(uint8_t*, uint32_t, uint32_t);
using RequestFn = void* (*)(uint8_t*, const uint8_t*, uint32_t, const float*, const Delegate*, const Delegate*);

bool g_canPin = false;   // the model, look and request routines are the build's
bool g_canRead = false;  // the resolver and MetaPed routines are the build's
bool g_routineFault = false;

// 1 asked, 0 no such model / look or the game turned it away, -1 a fault. No C++ objects here (SEH).
int guardedPin(uint64_t model) {
    alignas(16) uint8_t key[16] = {};
    alignas(16) uint8_t out[16] = {};
    alignas(16) float pos[4] = {};
    alignas(16) Delegate none[2] = {};
    __try {
        uint32_t number = kNoModel;
        const uint64_t record = reinterpret_cast<ModelFn>(vf::rva(kModelRva))(model, &number, 1);
        number &= kNoModel;
        if (!record || number == kNoModel) return 0;
        reinterpret_cast<LookFn>(vf::rva(kLookRva))(key, number, 0);
        uint32_t id = 0;
        memcpy(&id, key, 4);
        if (!id) return 0;
        reinterpret_cast<RequestFn>(vf::rva(kRequestRva))(out, key, 0, pos, &none[0], &none[1]);
        return memcmp(out, key, 12) == 0 ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// The player's MetaPed object, 0 if it can't be had. -1 in *fault on a fault.
uint64_t guardedMetaOf(uint64_t a, uint64_t b, int* fault) {
    alignas(16) uint64_t ref[2] = {a, b};
    __try {
        const uint64_t ped = reinterpret_cast<ResolveFn>(vf::rva(kResolveRva))(ref);
        if (!ped) return 0;
        uint32_t ecs = 0;
        if (!vf::readMem(reinterpret_cast<const void*>(ped + kPedEcsOff), &ecs, 4) || !ecs) return 0;
        return reinterpret_cast<MetaFn>(vf::rva(kMetaRva))(ecs);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *fault = -1;
        return 0;
    }
}
// The items of the MetaPed components (at most cap). -1 if unreadable.
int readWornItems(uint64_t meta, uint32_t* out, int cap) {
    uint32_t count = 0;
    if (!vf::readMem(reinterpret_cast<const void*>(meta + kMetaCountOff), &count, 4) || count > 512) return -1;
    int n = 0;
    for (uint32_t i = 0; i < count && n < cap; ++i) {
        uint64_t block = 0, def = 0;
        uint32_t item = 0;
        if (!vf::readMem(reinterpret_cast<const void*>(meta + kMetaBlocksOff + uint64_t(i / 3) * 8), &block, 8) || !block) return -1;
        if (!vf::readMem(reinterpret_cast<const void*>(block + uint64_t(i % 3) * kMetaEntrySize), &def, 8) || !def) return -1;
        if (!vf::readMem(reinterpret_cast<const void*>(def + kDefItemOff), &item, 4)) return -1;
        if (item) out[n++] = item;
    }
    return n;
}

// ---- settings -----------------------------------------------------------------------------------------------------------
struct Config {
    int pricePercent = 100;
    bool free = false;
    bool names = true;
    bool men = true, women = true;
    int perTick = 2;
    int maxPins = 32;
    int maxPieces = 40;
    int memoryUse = 150;  // MB of the free memory at the start this fix may use
};
Config g_cfg;

int priceOf(const Piece& p) {
    if (g_cfg.free) return 0;
    const int base = p.kind < kKindCount ? kKindPrice[p.kind] : 50;
    const long long v = (long long)base * g_cfg.pricePercent / 100;
    return v < 0 ? 0 : v > 1000000 ? 1000000 : int(v);
}

// ---- registration (script thread) ----------------------------------------------------------------------------------------
enum State : uint8_t { kPending, kAdded, kListed, kOnSale, kHidden, kSkipped, kRefused };
uint8_t g_state[kPieceCount];           // kept across stop/start: VISE's records last the whole game session
uint8_t g_tries[kPieceCount];
bool g_preloaded[kPieceCount];
bool g_viseFault = false;
bool g_halted = false;      // stopped adding for the session (memory low, VISE full or the piece limit)
int g_refusedRun = 0;       // records refused in a row
int g_taken[3] = {};        // pieces VISE took, by body (1 men, 2 women)
bool g_sessionStarted = false;
int g_cursor = 0;
ULONGLONG g_nextPass = 0;
int g_passes = 0;
bool g_summaryDone = false;
int g_ownCursor = 0;
int g_inventory = -1;
ULONGLONG g_nextInventory = 0;

bool wanted(const Piece& p) { return (p.body == 1 && g_cfg.men) || (p.body == 2 && g_cfg.women); }

// One step further for piece i. Returns false when VISE said "not ready" (try the piece again on a later pass).
bool advance(int i) {
    const Piece& p = kPieces[i];
    if (g_state[i] == kPending) {
        vf::Native n;
        n.arg(uint64_t(p.item)).arg(uint64_t(p.stand));
        if (!n.call(kViseInfoAdd)) return false;
        if (n.retInt() != 1) {
            g_state[i] = kRefused;
            DBG("record for %08X (%s) refused (stand-in %08X)", p.item, p.name, p.stand);
            if (++g_refusedRun >= 6) {
                g_halted = true;
                LOG("VISE refused 6 pieces in a row (its 256 mod items are likely taken); no more pieces this session");
            }
            return true;
        }
        g_refusedRun = 0;
        ++g_taken[p.body == 2 ? 2 : 1];
        vf::Native k;
        k.arg(uint64_t(p.item));
        if (k.call(kViseOwnKit) && k.retInt() != 1) DBG("own kit for %08X answered %d", p.item, k.retInt());
        if (g_cfg.names && p.name && *p.name) {
            char words[96];
            snprintf(words, sizeof(words), "%s", p.name);
            vf::Native nm;
            nm.arg(uint64_t(p.item)).arg(uint64_t(reinterpret_cast<uintptr_t>(words)));
            if (nm.call(kViseSetName) && nm.retInt() != 1) DBG("name for %08X answered %d", p.item, nm.retInt());
        }
        g_state[i] = kAdded;
    }
    if (g_state[i] == kAdded) {
        vf::Native n;
        n.arg(uint64_t(p.item)).arg(uint64_t(p.stand));
        if (!n.call(kViseAddLike)) return false;
        const int r = n.retInt();
        if (r == -2) {
            g_viseFault = true;
            LOG("VISE reported a fault adding pieces to the lists; no more pieces are added this session");
            return true;
        }
        if (r < 0) return false;  // the lists aren't loaded yet
        if (r == 0 && g_tries[i] < 3) {
            ++g_tries[i];  // its stand-in may not be on any list yet; ask again later
            return false;
        }
        g_state[i] = kListed;
    }
    if (g_state[i] == kListed) {
        vf::Native n;
        n.arg(uint64_t(p.item)).arg(uint64_t(priceOf(p))).arg(uint64_t(p.stand));
        if (!n.call(kViseStoreAdd)) return false;
        const int r = n.retInt();
        if (r < 0 && g_tries[i] < 6) {
            ++g_tries[i];
            return false;
        }
        if (r < 1 || r > 4) {
            g_state[i] = kRefused;
            DBG("sale of %08X (%s) refused: %d", p.item, p.name, r);
            return true;
        }
        g_state[i] = kOnSale;
    }
    if (g_state[i] == kHidden) {
        vf::Native n;
        n.arg(uint64_t(p.item)).arg(uint64_t(1));
        if (!n.call(kViseStoreShow)) return false;
        g_state[i] = kOnSale;
    }
    return true;
}

void summary() {
    int onSale = 0, men = 0, women = 0, refused = 0, waiting = 0;
    for (int i = 0; i < kPieceCount; ++i) {
        switch (g_state[i]) {
        case kOnSale:
            ++onSale;
            (kPieces[i].body == 1 ? men : women)++;
            break;
        case kRefused: ++refused; break;
        case kSkipped: break;
        default: ++waiting; break;
        }
    }
    LOG("%d NPC pieces on sale in the clothing stores (%d men's, %d women's)", onSale, men, women);
    if (refused) LOG("  %d pieces refused (stand-in unknown or no sale record); DebugLog=1 lists them", refused);
    if (waiting) LOG("  %d pieces not added yet (VISE not ready); asked again", waiting);
}

// Room for one more new piece of this body? Both bodies wanted: each gets half the limit.
bool roomFor(const Piece& p) {
    const int both = g_cfg.men && g_cfg.women;
    const int cap = both ? (g_cfg.maxPieces + (p.body == 1 ? 1 : 0)) / 2 : g_cfg.maxPieces;
    return g_taken[p.body == 2 ? 2 : 1] < cap;
}

// False (and adding stops for the session) when adding has used `MemoryUseMB` of the game's free memory, or less than
// 150 MB is left. The free memory at the start differs by host: Tequila 2.0 Native starts with about 370 MB of the main
// heap free, VODKA with more, so a fixed floor (400 MB in 0.3.0) stopped the fix on Tequila before it began.
constexpr int kMemoryFloorMb = 150;
int g_memoryStart = -1;
bool memoryOk() {
    vf::Native n;
    if (!n.call(kViseMemory)) return true;  // no such native: rely on the piece limit
    const int mb = n.retInt();
    if (mb < 0) return true;
    if (g_memoryStart < 0) {
        g_memoryStart = mb;
        LOG("game memory free at the start: %d MB (adding stops below %d MB)", mb,
            std::max(kMemoryFloorMb, mb - g_cfg.memoryUse));
    }
    const int floor = std::max(kMemoryFloorMb, g_memoryStart - g_cfg.memoryUse);
    if (mb >= floor) return true;
    g_halted = true;
    LOG("game memory is down to %d MB of %d MB at the start (stop below %d MB): no more NPC pieces this session", mb,
        g_memoryStart, floor);
    return false;
}

void registerTick() {
    if (g_viseFault) return;
    const ULONGLONG now = GetTickCount64();
    if (now < g_nextPass) return;
    static ULONGLONG nextMemory = 0;
    if (!g_halted && now >= nextMemory) {
        nextMemory = now + 500;
        memoryOk();
    }
    int budget = g_cfg.perTick;
    bool left = false;
    while (budget > 0 && g_cursor < kPieceCount) {
        const int i = g_cursor++;
        const uint8_t s = g_state[i];
        if (s == kOnSale || s == kRefused || s == kSkipped) continue;
        if (!wanted(kPieces[i])) {
            g_state[i] = kSkipped;
            continue;
        }
        if (s == kPending && (g_halted || !roomFor(kPieces[i]))) {
            g_state[i] = kSkipped;  // not new pieces past the limit; ones already in VISE still go on sale
            continue;
        }
        --budget;
        if (!advance(i)) left = true;
        if (g_viseFault) return;
    }
    if (g_cursor < kPieceCount) return;
    // A pass over every piece is through.
    g_cursor = 0;
    ++g_passes;
    bool more = left;
    for (int i = 0; i < kPieceCount && !more; ++i)
        more = g_state[i] == kPending || g_state[i] == kAdded || g_state[i] == kListed || g_state[i] == kHidden;
    if (!more || g_passes >= 60) {
        if (!g_summaryDone) summary();
        g_summaryDone = true;
        g_nextPass = more ? now + 30000 : ~0ull;  // every half minute while some still wait
        if (!more) g_passes = 0;
    } else {
        g_nextPass = now + 2000;
    }
}

// Owned pieces go on VISE's preload list (once a session each), so the next game start knows them before the save loads.
void ownedTick() {
    const ULONGLONG now = GetTickCount64();
    if (now >= g_nextInventory) {
        g_nextInventory = now + 10000;
        const vf::Entity ped = vf::playerPed();
        g_inventory = -1;
        if (ped.valid()) {
            vf::Native n;
            n.arg(ped);
            if (n.call(kInventoryIdFromPed)) g_inventory = n.retInt();
        }
    }
    if (g_inventory < 0) return;
    for (int k = 0; k < 16; ++k) {
        const int i = g_ownCursor;
        g_ownCursor = (g_ownCursor + 1) % kPieceCount;
        if (g_state[i] != kOnSale || g_preloaded[i]) continue;
        vf::Native q;
        q.arg(g_inventory).arg(uint64_t(kPieces[i].item)).arg(true);
        if (!q.call(kItemQuantity) || q.retInt() <= 0) continue;
        vf::Native pl;
        pl.arg(uint64_t(kPieces[i].item)).arg(uint64_t(kPieces[i].stand));
        if (pl.call(kVisePreload) && pl.retInt() == 1) {
            g_preloaded[i] = true;
            LOG("owned: %08X (%s), kept for the next game start", kPieces[i].item, kPieces[i].name);
        } else {
            DBG("preload of %08X answered %d", kPieces[i].item, pl.retInt());
        }
    }
}

// ---- pins (script thread; the list hook only queues) ---------------------------------------------------------------------
struct Pin {
    uint64_t model;
    ULONGLONG used, nextAsk;
    bool worn;
};
constexpr int kPinCap = 64;
constexpr ULONGLONG kPinAskEvery = 3000, kPinIdle = 120000;
Pin g_pins[kPinCap];
int g_pinCount = 0;
int g_pinRefusals = 0;

SRWLOCK g_wantLock = SRWLOCK_INIT;
constexpr int kWantCap = 256;
int g_want[kWantCap];
int g_wantCount = 0;

void queueWant(int piece) {
    AcquireSRWLockExclusive(&g_wantLock);
    bool have = false;
    for (int i = 0; i < g_wantCount && !have; ++i) have = g_want[i] == piece;
    if (!have && g_wantCount < kWantCap) g_want[g_wantCount++] = piece;
    ReleaseSRWLockExclusive(&g_wantLock);
}

void keepPin(uint64_t model, bool worn, ULONGLONG now) {
    for (int i = 0; i < g_pinCount; ++i)
        if (g_pins[i].model == model) {
            g_pins[i].used = now;
            g_pins[i].worn = g_pins[i].worn || worn;
            return;
        }
    if (g_pinCount >= g_cfg.maxPins) {
        // Let the least recently needed pin go, never one for a piece the player wears.
        int drop = -1;
        for (int i = 0; i < g_pinCount; ++i)
            if (!g_pins[i].worn && (drop < 0 || g_pins[i].used < g_pins[drop].used)) drop = i;
        if (drop < 0) return;
        g_pins[drop] = g_pins[--g_pinCount];
    }
    g_pins[g_pinCount++] = Pin{model, now, now, worn};
}

void wornCheck(ULONGLONG now) {
    static ULONGLONG next = 0;
    if (!g_canRead || g_routineFault || now < next) return;
    next = now + 2000;
    for (int i = 0; i < g_pinCount; ++i) g_pins[i].worn = false;
    const vf::Entity ped = vf::playerPed();
    if (!ped.valid()) return;
    int fault = 0;
    const uint64_t meta = guardedMetaOf(ped.a, ped.b, &fault);
    if (fault) {
        g_routineFault = true;
        LOG("reading what the player wears faulted; pins for worn pieces are off this session");
        return;
    }
    if (!meta) return;
    uint32_t items[128];
    const int n = readWornItems(meta, items, 128);
    for (int k = 0; k < n; ++k) {
        const int i = findPiece(items[k]);
        if (i >= 0) keepPin(kPieces[i].model, true, now);
    }
}

void pinTick() {
    if (!g_canPin || g_routineFault) return;
    const ULONGLONG now = GetTickCount64();
    int want[kWantCap];
    int n = 0;
    AcquireSRWLockExclusive(&g_wantLock);
    n = g_wantCount;
    memcpy(want, g_want, sizeof(int) * size_t(n));
    g_wantCount = 0;
    ReleaseSRWLockExclusive(&g_wantLock);
    for (int k = 0; k < n; ++k) keepPin(kPieces[want[k]].model, false, now);
    wornCheck(now);

    for (int i = 0; i < g_pinCount;) {
        Pin& p = g_pins[i];
        if (!p.worn && now - p.used > kPinIdle) {
            g_pins[i] = g_pins[--g_pinCount];
            continue;
        }
        if (now >= p.nextAsk) {
            p.nextAsk = now + kPinAskEvery;
            const int r = guardedPin(p.model);
            if (r < 0) {
                g_routineFault = true;
                LOG("asking for an NPC kit faulted; kit pins are off this session (pieces may show locked)");
                return;
            }
            if (r == 0) {
                if (g_pinRefusals++ < 20) DBG("model %016llX: no look to ask for, pin dropped", (unsigned long long)p.model);
                g_pins[i] = g_pins[--g_pinCount];
                continue;
            }
        }
        ++i;
    }
}

// _ITEMDATABASE_GET_ITEM_SET_ENTRIES (shop type, node, int) -> {const entry* entries; u32 count; u32 stride} in two
// return cells; 24-byte entries, item hash first. A store rack or a wardrobe list asks it when it opens.
constexpr uint64_t kSetEntriesRva = 0x03E8DA00;
const uint8_t kSetEntriesCode[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89, 0xCE, 0x78, 0x44};
using HandlerFn = void (*)(void* ctx);
HandlerFn g_origSetEntries = nullptr;
vise_handle_t g_setEntriesHook{};
std::atomic<bool> g_listWatch{false};

void afterSetEntries(void* ctx) {
    uint64_t retAt = 0;
    int32_t sign = 0;
    if (!vf::readMem(static_cast<const uint8_t*>(ctx) + 8, &retAt, 8) ||
        !vf::readMem(static_cast<const uint8_t*>(ctx) + 0x10, &sign, 4) || sign < 0 || !retAt)
        return;
    struct Span {
        uint64_t entries;
        uint32_t count, stride;
    } span{};
    if (!vf::readMem(reinterpret_cast<const void*>(retAt), &span, sizeof(span))) return;
    if (!span.entries || span.stride != 24 || span.count == 0 || span.count > 20000) return;
    uint8_t chunk[24 * 64];
    int found = 0;
    for (uint32_t at = 0; at < span.count && found < 64; at += 64) {
        const uint32_t take = span.count - at < 64 ? span.count - at : 64;
        if (!vf::readMem(reinterpret_cast<const void*>(span.entries + uint64_t(at) * 24), chunk, size_t(take) * 24)) return;
        for (uint32_t e = 0; e < take && found < 64; ++e) {
            uint32_t item = 0;
            memcpy(&item, chunk + e * 24, 4);
            const int i = findPiece(item);
            if (i >= 0) {
                queueWant(i);
                ++found;
            }
        }
    }
}
void setEntriesDetour(void* ctx) {
    g_origSetEntries(ctx);
    if (g_listWatch.load(std::memory_order_relaxed)) afterSetEntries(ctx);
}

// =========================================================================================================================
// The shop probe (DebugLog=1 only): unchanged from 0.1.0 apart from being optional.
// =========================================================================================================================
constexpr uint64_t kPlayerId = 0xBE0F39BFDF49C015ull;              // PLAYER::PLAYER_ID () -> int
constexpr uint64_t kGetPlayerCharacterHash = 0x6BB683FC651CCE47ull;  // PLAYER::_GET_PLAYER_CHARACTER_HASH (int) -> hash
constexpr uint64_t kGetPartnerCharacterHash = 0xD619914E19AA62DDull; // PLAYER::_GET_PARTNER_PLAYER_CHARACTER_HASH () -> hash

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

HandlerFn g_orig[kWatchCount] = {};  // written by VISE before a hook goes live; never cleared (VISE keeps it valid)
vise_handle_t g_hook[kWatchCount] = {};
std::atomic<uint64_t> g_calls[kWatchCount];
std::atomic<int> g_rareLogged[kWatchCount];
constexpr int kMaxRareLines = 60;  // per native, per game session

constexpr int kMaxList = 16;
struct ProbeConfig {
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
ProbeConfig g_pcfg;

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

std::atomic<bool> g_probeRunning{false};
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
    int16_t kind;     // -1 = empty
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
    return g_pcfg.shopCount == 0 || inList(g_pcfg.shops, g_pcfg.shopCount, shop);
}

bool rareLine(int kind) { return g_rareLogged[kind].fetch_add(1) < kMaxRareLines; }

void after(int kind, void* ctx) {
    g_calls[kind].fetch_add(1, std::memory_order_relaxed);
    if (!g_probeRunning.load(std::memory_order_relaxed)) return;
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
        DBG("shop opened: 0x%08X (capture %s)", shop, g_capturing.load() ? "continues" : "starts");
        if (!g_capturing.load()) beginCapture(shop, false);
        else g_shop.store(shop);
        return;
    }
    case kShopExit:
        if (g_capturing.load() && !g_manual.load()) {
            g_capturing.store(false);
            g_dumpPending.store(true);
        }
        DBG("shop closed");
        return;
    case kViewedCategory:
        if (rareLine(kind)) DBG("shop category viewed: 0x%08X", uint32_t(a[0]));
        return;
    case kUnlocked:
    case kVisible:
        if (capturing && g_pcfg.unlockInShops && (r & 0xFF) == 0 && experimentsApply() && setRet(c, 1)) {
            changed = true;
            g_overrides.fetch_add(1);
        }
        break;
    case kHasTag: {
        const uint32_t tag = uint32_t(a[1]);
        if (capturing && experimentsApply()) {
            if ((r & 0xFF) == 0 && inList(g_pcfg.forceTrue, g_pcfg.forceTrueCount, tag) && setRet(c, 1)) changed = true;
            else if ((r & 0xFF) != 0 && inList(g_pcfg.forceFalse, g_pcfg.forceFalseCount, tag) && setRet(c, 0)) changed = true;
            if (changed) g_overrides.fetch_add(1);
        }
        break;
    }
    case kCreateCollection:
        if (rareLine(kind)) {
            DBG("%s(%llX %llX %llX %llX %llX %llX %llX %llX %llX %llX %llX) -> %lld; size out %u", kWatch[kind].name,
                a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], (long long)int32_t(r), pointee(a[8]));
            char hx[200];
            hexOf(a[2], 48, hx, sizeof(hx));
            DBG("  filter data at arg 2: %s", hx);
        }
        break;
    case kComponentItem:
        a[2] = pointee(a[2]);
        break;
    case kInvFilter:
        if (rareLine(kind)) {
            char hx[200];
            hexOf(a[1], 48, hx, sizeof(hx));
            DBG("%s(inventory %lld) -> %lld, %u items; filter: %s", kWatch[kind].name, (long long)int32_t(a[0]),
                (long long)int32_t(r), pointee(a[2]), hx);
        }
        break;
    case kAddByGuid:
    case kCommitRequest:
    case kCommitChange:
        if (rareLine(kind)) {
            char hx[200];
            hexOf(a[1], 64, hx, sizeof(hx));
            DBG("%s(inventory %lld) -> %lld; request: %s", kWatch[kind].name, (long long)int32_t(a[0]),
                (long long)int32_t(r), hx);
        }
        break;
    case kPurchase:
        if (rareLine(kind))
            DBG("purchase recorded: category 0x%08X, value %lld, p2 0x%llX (shop 0x%08X)", uint32_t(a[0]),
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
    DBG("---- capture of shop 0x%08X%s ended after %.0f s: %d distinct calls (%llu not kept), %d answers changed ----",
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
            DBG("  %-46s calls %-7llu distinct %-5d answered non-zero %-5d changed %d", kWatch[k].name,
                (unsigned long long)calls[k], distinct[k], nonzero[k], changed[k]);

    static Agg items[4096];
    int ni = 0, ours = 0;
    for (const Entry& e : g_copy) {
        if (e.kind == kFillInfo || e.kind == kQuantity || e.kind == kShopCost || e.kind == kComponentItem) {
            const uint32_t item = e.kind == kQuantity ? e.a1 : e.kind == kComponentItem ? e.a2 : e.a0;
            if (item) ni = addAgg(items, ni, 4096, item, 0, e.kind == kQuantity && e.ret != 0);
        }
    }
    int owned = 0;
    for (int i = 0; i < ni; ++i) {
        if (items[i].yes) ++owned;
        if (findPiece(items[i].key) >= 0) ++ours;
    }
    DBG("  items the shop asked about: %d (NPC pieces among them: %d), owned (quantity > 0): %d", ni, ours, owned);

    for (int k : {int(kUnlocked), int(kVisible)}) {
        static Agg un[4096];
        int nu = 0;
        for (const Entry& e : g_copy)
            if (e.kind == k) nu = addAgg(un, nu, 4096, e.a0, 0, e.ret != 0);
        int locked = 0;
        for (int i = 0; i < nu; ++i)
            if (!un[i].yes) ++locked;
        if (nu) DBG("  %s: %d distinct hashes, %d answered no at least once", kWatch[k].name, nu, locked);
        int shown = 0;
        for (int i = 0; i < nu && shown < g_pcfg.listLimit; ++i)
            if (!un[i].yes) {
                DBG("    %s no: 0x%08X", kWatch[k].name, un[i].key);
                ++shown;
            }
    }

    static Agg tags[512];
    int nt = 0;
    for (const Entry& e : g_copy)
        if (e.kind == kHasTag) nt = addAgg(tags, nt, 512, e.a1, e.a2, e.ret != 0);
    if (nt) DBG("  tags tested (tag / tag type: items with it / without it):");
    for (int i = 0; i < nt && i < 80; ++i)
        DBG("    tag 0x%08X type 0x%08X: %u yes / %u no", tags[i].key, tags[i].key2, tags[i].yes, tags[i].no);

    int shown = 0;
    for (const Entry& e : g_copy) {
        if (e.kind < 0 || e.kind == kUnlocked || e.kind == kVisible) continue;
        if (shown++ >= g_pcfg.listLimit * 4) {
            DBG("    ... more not listed (ListLimit)");
            break;
        }
        DBG("    %s(%08X, %08X, %08X) -> %08X x%u%s", kWatch[e.kind].name, e.a0, e.a1, e.a2, e.ret, e.count,
            e.changed ? " (changed)" : "");
    }
    DBG("---- end of capture ----");
}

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
    DBG("player %d: character 0x%08X, partner 0x%08X, inventory id %d", player, ch, partner, g_inventory);
}

void probeUnhook() {
    for (int k = 0; k < kWatchCount; ++k) vf::unhook(g_hook[k]);
}

bool probeStart() {
    g_pcfg = ProbeConfig{};
    char key[32];
    vf::iniString(NC_ID, "CaptureKey", "", key, sizeof(key));
    g_pcfg.captureKey = vf::parseKey(key);
    g_pcfg.unlockInShops = vf::iniBool(NC_ID, "UnlockInShops", false);
    g_pcfg.forceTrueCount = parseHexList("ForceTagsTrue", g_pcfg.forceTrue);
    g_pcfg.forceFalseCount = parseHexList("ForceTagsFalse", g_pcfg.forceFalse);
    g_pcfg.shopCount = parseHexList("ExperimentShops", g_pcfg.shops);
    g_pcfg.listLimit = vf::iniInt(NC_ID, "ListLimit", 300);
    if (g_pcfg.listLimit < 10) g_pcfg.listLimit = 10;

    int ok = 0;
    for (int k = 0; k < kWatchCount; ++k) {
        const Watch& w = kWatch[k];
        if (!vf::bytesAre(w.rva, w.expect, w.n)) {
            DBG("probe: %s handler at +%08llX has other bytes than build 1.0.2.1: not watched", w.name,
                (unsigned long long)w.rva);
            continue;
        }
        g_hook[k] = vf::hook(NC_ID, w.rva, kDetours[k], reinterpret_cast<void**>(&g_orig[k]), w.expect, w.n);
        if (g_hook[k].id) ++ok;
    }
    const bool gate = g_hook[kShopEntry].id && g_hook[kShopExit].id;
    if (!ok || (!gate && !g_pcfg.captureKey)) {
        DBG("probe off: %d of %d handlers hooked", ok, int(kWatchCount));
        probeUnhook();
        return false;
    }
    g_probeRunning.store(true);
    DBG("probe running: %d of %d native handlers watched; captures %s", ok, int(kWatchCount),
        gate ? "each shop visit" : "only with CaptureKey");
    if (g_pcfg.unlockInShops || g_pcfg.forceTrueCount || g_pcfg.forceFalseCount)
        LOG("EXPERIMENT ON: UnlockInShops=%d, %d tag(s) forced yes, %d forced no, in %s. Keep a save backup.",
            g_pcfg.unlockInShops ? 1 : 0, g_pcfg.forceTrueCount, g_pcfg.forceFalseCount,
            g_pcfg.shopCount ? "the listed shops" : "every shop the game reports");
    return true;
}

bool gameHasFocus() {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    return w && pid == GetCurrentProcessId();
}
bool g_keyWas = false;

void probeTick() {
    if (!g_probeRunning.load()) return;
    if (g_pcfg.captureKey) {
        const bool down = gameHasFocus() && (GetAsyncKeyState(g_pcfg.captureKey) & 0x8000) != 0;
        if (down && !g_keyWas) {
            if (g_capturing.load()) {
                g_capturing.store(false);
                g_dumpPending.store(true);
                DBG("capture stopped by key");
            } else {
                beginCapture(0, true);
                DBG("capture started by key (experiments stay off in a manual capture)");
            }
        }
        g_keyWas = down;
    }
    if (g_dumpPending.exchange(false)) {
        dump();
        logPlayer();
    }
}

void probeStop() {
    if (!g_probeRunning.exchange(false)) return;
    if (g_capturing.exchange(false)) dump();
    probeUnhook();
}

// ---- fix ------------------------------------------------------------------------------------------------------------------
bool g_selling = false;

bool start() {
    if (!vf::gameBase()) {
        LOG("not running: the game isn't build 1.0.2.1");
        return false;
    }
    g_cfg = Config{};
    g_cfg.pricePercent = vf::iniInt(NC_ID, "PricePercent", 100);
    if (g_cfg.pricePercent < 0) g_cfg.pricePercent = 0;
    g_cfg.free = vf::iniBool(NC_ID, "Free", false);
    g_cfg.names = vf::iniBool(NC_ID, "Names", true);
    g_cfg.men = vf::iniBool(NC_ID, "MensPieces", true);
    g_cfg.women = vf::iniBool(NC_ID, "WomensPieces", true);
    g_cfg.perTick = vf::iniInt(NC_ID, "PiecesPerFrame", 2);
    if (g_cfg.perTick < 1) g_cfg.perTick = 1;
    if (g_cfg.perTick > 8) g_cfg.perTick = 8;
    g_cfg.maxPieces = vf::iniInt(NC_ID, "MaxPieces", 40);
    if (g_cfg.maxPieces < 1) g_cfg.maxPieces = 1;
    if (g_cfg.maxPieces > kViseItemRoom - 56) g_cfg.maxPieces = kViseItemRoom - 56;  // leave room for other VISE mods
    // (MemoryFloorMB from 0.3.0 is no longer read: a fixed floor doesn't fit every host.)
    g_cfg.memoryUse = vf::iniInt(NC_ID, "MemoryUseMB", 150);
    if (g_cfg.memoryUse < 20) g_cfg.memoryUse = 20;
    if (g_cfg.memoryUse > 400) g_cfg.memoryUse = 400;
    g_cfg.maxPins = vf::iniInt(NC_ID, "MaxKitPins", 32);
    if (g_cfg.maxPins < 4) g_cfg.maxPins = 4;
    if (g_cfg.maxPins > kPinCap) g_cfg.maxPins = kPinCap;

    // VISE 0.9.9 brought what this needs: _ITEM_OWN_KIT, the purchase's unlock answer for VISE items, and one UI table
    // copy per batch instead of per item (0.9.8 copies ~1 MB per item, which thousands of pieces can't afford).
    const char* need[] = {"VISE::_ITEM_INFO_ADD", "VISE::_ITEM_OWN_KIT", "VISE::_ITEM_SET_ADD_LIKE", "VISE::_STORE_ITEM_ADD",
                          "VISE::_STORE_ITEM_SHOW", "VISE::_ITEM_INFO_PRELOAD"};
    const char* missing = nullptr;
    for (const char* n : need)
        if (!missing && !viseHas(n)) missing = n;
    g_selling = missing == nullptr;
    if (!g_selling)
        LOG("no NPC clothing: this VISE has no %s (VISE 0.9.9 or newer is needed; update VISE and restart the game)", missing);

    if (g_selling) {
        g_canPin = vf::bytesAre(kModelRva, kModelCode, sizeof(kModelCode)) && vf::bytesAre(kLookRva, kLookCode, sizeof(kLookCode)) &&
                   vf::bytesAre(kRequestRva, kRequestCode, sizeof(kRequestCode));
        g_canRead = vf::bytesAre(kResolveRva, kResolveCode, sizeof(kResolveCode)) && vf::bytesAre(kMetaRva, kMetaCode, sizeof(kMetaCode));
        if (!g_canPin) LOG("the game's kit routines have other bytes than 1.0.2.1: no kit pins (pieces may show locked)");
        if (!g_canRead) LOG("the game's ped look routines have other bytes than 1.0.2.1: worn pieces aren't pinned");
        if (g_canPin && !g_setEntriesHook.id) {
            if (vf::bytesAre(kSetEntriesRva, kSetEntriesCode, sizeof(kSetEntriesCode)))
                g_setEntriesHook = vf::hook(NC_ID, kSetEntriesRva, reinterpret_cast<void*>(&setEntriesDetour),
                                            reinterpret_cast<void**>(&g_origSetEntries), kSetEntriesCode, sizeof(kSetEntriesCode));
            if (!g_setEntriesHook.id) LOG("couldn't watch the store lists: kits are pinned only for worn pieces");
        }
        g_listWatch.store(true);
        // Pieces taken off sale by an earlier stop() go back on sale; new ones are added.
        for (int i = 0; i < kPieceCount; ++i) {
            if (g_state[i] == kSkipped && wanted(kPieces[i])) g_state[i] = kPending;
            if (g_state[i] == kRefused) continue;
            g_tries[i] = 0;
        }
        g_cursor = 0;
        g_passes = 0;
        g_nextPass = 0;
        g_summaryDone = false;
        LOG("%s up to %d of %d NPC pieces to the clothing stores (%s%s%s), %d%% of the default prices%s", g_sessionStarted ? "putting back" : "adding",
            g_cfg.maxPieces, kPieceCount, g_cfg.men ? "men's" : "", g_cfg.men && g_cfg.women ? " and " : "", g_cfg.women ? "women's" : "",
            g_cfg.pricePercent, g_cfg.free ? " (free)" : "");
        g_sessionStarted = true;
    }

    const bool probe = vf::debugOn() && probeStart();
    if (!g_selling && !probe) return false;
    return true;
}

void tick(double) {
    if (g_selling) {
        registerTick();
        ownedTick();
        pinTick();
    }
    probeTick();
}

void stop() {
    probeStop();
    g_listWatch.store(false);
    vf::unhook(g_setEntriesHook);
    g_pinCount = 0;
    if (g_selling) {
        // Off sale again (they stay registered for the session, and owned ones stay owned).
        int hidden = 0;
        for (int i = 0; i < kPieceCount; ++i) {
            if (g_state[i] != kOnSale) {
                if (g_state[i] == kListed || g_state[i] == kAdded) g_state[i] = kAdded;  // not on sale: list again later
                continue;
            }
            vf::Native n;
            n.arg(uint64_t(kPieces[i].item)).arg(uint64_t(0));
            if (n.call(kViseStoreShow) && n.retInt() == 1) {
                g_state[i] = kHidden;
                ++hidden;
            }
        }
        LOG("stopped: %d NPC pieces taken off sale", hidden);
    }
    g_selling = false;
}

}  // namespace
}  // namespace nc

VF_FIX(NpcClothing) = {
    NC_ID,
    "NPC clothing in shops",
    "Clothing stores also sell a selection of clothes that only NPCs wear, on the racks of their kind. Needs VISE 0.9.9 or newer.",
    "0.3.1",
    false,
    "; Prices of NPC pieces, in percent of the default price for their kind (tops $35, jeans $65, shoes $85 ...).\r\n"
    "PricePercent=100\r\n"
    "; 1: NPC pieces are free.\r\n"
    "Free=0\r\n"
    "; 1: NPC pieces show their own names; 0: the name of the store piece they hang next to.\r\n"
    "Names=1\r\n"
    "; Which NPC pieces: men's (for Jason) and women's (for Lucia).\r\n"
    "MensPieces=1\r\n"
    "WomensPieces=1\r\n"
    "; How many NPC pieces go on sale per session. VISE holds 256 mod items in all, shared with other VISE mods,\r\n"
    "; and each piece costs game memory: thousands at once crashed the game. Split between men's and women's (1-200).\r\n"
    "MaxPieces=40\r\n"
    "; Adding stops for the session once it has used this many MB of the game's free memory (20-400), or below 150 MB.\r\n"
    "MemoryUseMB=150\r\n"
    "; How many pieces are added per frame at the start of a session (1-8).\r\n"
    "PiecesPerFrame=2\r\n"
    "; How many NPC kits are kept loaded at once for the open rack and the pieces you wear (4-64).\r\n"
    "MaxKitPins=32\r\n"
    "; The following only act with DebugLog=1 (shop probe).\r\n"
    "; A key that starts and stops a capture by hand, for shops the game doesn't report (e.g. F7). Empty: none.\r\n"
    "CaptureKey=\r\n"
    "; How many hashes a list in the log may show.\r\n"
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
