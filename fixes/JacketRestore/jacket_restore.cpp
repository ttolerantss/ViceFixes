// Jacket Restore: puts your jacket back on when you take body armor off.
//
// Ported from Auto Jacket Restore by kAly (MIT), commit bcc5699.
// Copyright (c) 2026 kAly. The full MIT notice is in THIRD_PARTY_NOTICES.txt.
//
// Every half second the player's MetaPed outfit is read straight from the game's component pools, twice, and used only
// if both reads agree. While no torso armor is worn, the jacket (outer piece) is remembered. When the armor comes off
// and no outer piece is back, the jacket's item key is rebuilt by the game's own key builder, checked against the item
// database, its pack and the exclusion list (all read-only), the clothing asset is requested, and once it is resident
// it is equipped on the ped. Then the outfit is watched to see the jacket come back. The companion (Jason or Lucia,
// found by their exact model identity) gets the same treatment. Every game function is checked byte for byte right
// before it is called, and anything that doesn't match, or changes in between, stops the attempt (fail closed).
//
// The game calls run from this fix's tick, which VISE runs on the script thread. See NOTES.md for every address.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "vf.h"

#define JR_ID "JacketRestore"
#define LOG(...) vf::log(JR_ID, __VA_ARGS__)
#define VLOG(...)                                       \
    do {                                                \
        if (jr::g_verbose) vf::log(JR_ID, __VA_ARGS__); \
    } while (0)

namespace jr {
namespace {

bool g_verbose = false;

#include "jacket_sigs.inc"

// ---- game build 1.0.2.1 ---------------------------------------------------------------------------------------------
constexpr uint64_t kPlayerWorker = 0x05172940;   // reads the player global (bytes checked only)
constexpr uint64_t kMetaGetter = 0x00FE83B0;     // MetaPed component getter: decoded for the component slot
constexpr uint64_t kPlayerGlobal = 0x0AB56E38;   // the controlled ped
constexpr uint64_t kEcsStride = 0x0ABBEECC;      // u32: components per entity
constexpr uint64_t kEcsIndices = 0x0ABBEED8;     // u16 dense index table
constexpr uint64_t kEcsPools = 0x0ABBEEE8;       // per component: storage pointer, element size
constexpr uint64_t kItemDbRoot = 0x0AB566C0;     // item database headers, 48 bytes per body
constexpr uint64_t kExclusionRoot = 0x0AB56730;  // builder exclusion headers, 48 bytes per body

constexpr uint64_t kBuilder = 0x01A67930;        // build item key: (out, item, gender, pack) -> out
constexpr uint64_t kBuilderTail = 0x01A679B0;
constexpr uint64_t kStreamEquip = 0x02F800E0;    // stream-and-equip body (layout evidence)
constexpr uint64_t kGender = 0x04EAD9E0;         // body -> gender helper (layout evidence)
constexpr uint64_t kLookupEntry = 0x00065FB0;    // item lookup thunk
constexpr uint64_t kLookup00 = 0x03E24460;
constexpr uint64_t kLookup80 = 0x03E244E0;
constexpr uint64_t kLookupReturn = 0x03E24560;
constexpr uint64_t kPackCheck = 0x03E47940;
constexpr uint64_t kExclusionEntry = 0x006D2A80;
constexpr uint64_t kExclusion00 = 0x03E22FC0;
constexpr uint64_t kExclusion80 = 0x03E23040;
constexpr uint64_t kExclusion100 = 0x03E230C0;
constexpr uint64_t kResident = 0x019E4DD0;       // is asset resident: (key) -> bool
constexpr uint64_t kRequest = 0x007A0E80;        // request asset: (out, key, 0, pos, done, failed)
constexpr uint64_t kRequestTail = 0x007A0EE0;
constexpr uint64_t kEquip = 0x019E4E60;          // equip item: (ped, key, 1, 0, done, failed) -> bool
constexpr uint64_t kEquipTail = 0x019E4EE0;

struct Sig {
    uint64_t rva;
    const uint8_t* bytes;
    size_t n;
    const char* name;
};
#define JR_SIG(rva, arr, name) Sig{rva, arr, sizeof(arr), name}
const Sig kStartSigs[] = {
    JR_SIG(kPlayerWorker, kPlayerWorkerBytes, "player worker"),
    JR_SIG(kMetaGetter, kMetaGetterBytes, "MetaPed getter"),
    JR_SIG(kBuilder, kBuilderBytes, "key builder"),
    JR_SIG(kBuilderTail, kBuilderTailBytes, "key builder tail"),
    JR_SIG(kStreamEquip, kStreamEquipBytes, "stream and equip"),
    JR_SIG(kGender, kGenderBytes, "gender helper"),
    JR_SIG(kLookupEntry, kLookupEntryBytes, "item lookup entry"),
    JR_SIG(kLookup00, kLookup00Bytes, "item lookup +00"),
    JR_SIG(kLookup80, kLookup80Bytes, "item lookup +80"),
    JR_SIG(kPackCheck, kPackCheckBytes, "pack check"),
    JR_SIG(kLookupReturn, kLookupReturnBytes, "item lookup return"),
    JR_SIG(kExclusionEntry, kExclusionEntryBytes, "exclusion entry"),
    JR_SIG(kExclusion00, kExclusion00Bytes, "exclusion lookup +00"),
    JR_SIG(kExclusion80, kExclusion80Bytes, "exclusion lookup +80"),
    JR_SIG(kExclusion100, kExclusion100Bytes, "exclusion lookup +100"),
    JR_SIG(kResident, kResidentBytes, "asset resident"),
    JR_SIG(kRequest, kRequestBytes, "asset request"),
    JR_SIG(kRequestTail, kRequestTailBytes, "asset request tail"),
    JR_SIG(kEquip, kEquipBytes, "equip item"),
    JR_SIG(kEquipTail, kEquipTailBytes, "equip item tail"),
};
const Sig kRestoreSigs[] = {
    JR_SIG(kResident, kResidentBytes, "asset resident"),
    JR_SIG(kRequest, kRequestBytes, "asset request"),
    JR_SIG(kRequestTail, kRequestTailBytes, "asset request tail"),
    JR_SIG(kEquip, kEquipBytes, "equip item"),
    JR_SIG(kEquipTail, kEquipTailBytes, "equip item tail"),
};
#undef JR_SIG

template <size_t N>
bool sigsHold(const Sig (&sigs)[N]) {
    for (const Sig& s : sigs)
        if (!vf::bytesAre(s.rva, s.bytes, s.n)) return false;
    return true;
}

using BuilderFn = uint8_t* (*)(uint8_t* out, uint32_t item, uint32_t gender, uint32_t pack);
using ResidentFn = uint8_t (*)(const uint8_t* key);
using RequestFn = void (*)(uint8_t* out, const uint8_t* key, uint32_t flags, const float* pos, const void* done,
                           const void* failed);
using EquipFn = uint8_t (*)(void* ped, uint8_t* key, uint8_t now, uint64_t zero, const void* done, const void* failed);

// Outer pieces (jackets and the like) and torso armor, by MetaPed category.
bool isJacket(uint32_t c) {
    switch (c) {
        case 0xB82D0DBAu: case 0xAD664D61u: case 0x53D302D9u: case 0xE06D30CEu: case 0xECE2D351u: case 0x9DEBFCC2u:
        case 0x485EE834u: case 0x52B16A2Eu: case 0x995B4F19u: case 0xAC641C9Au: case 0x69BE105Fu: case 0x58FED40Cu:
            return true;
        default:
            return false;
    }
}
bool isArmor(uint32_t c) { return c == 0xF8BB65BEu || c == 0xD61925EEu || c == 0x67C09EC8u; }

// The two protagonist models, by exact model metadata.
constexpr uint32_t kRoleNone = 0, kRoleJason = 1, kRoleLucia = 2;

constexpr uint32_t kMaxParts = 256;
constexpr uint32_t kObserveTicks = 12;   // polls to see the jacket come back after equipping
constexpr uint32_t kLoadPolls = 12;      // polls to wait for the asset
constexpr uint32_t kRecentTicks = 4;     // an outer piece seen this recently still counts when armor goes on
constexpr uint32_t kRetryTicks = 24;     // the player's restore waits this long for a companion restore
constexpr uint32_t kPartnerWaitTicks = 12;
constexpr double kPollSeconds = 0.5;

// ---- memory --------------------------------------------------------------------------------------------------------
bool rd(uint64_t addr, void* out, size_t n) {
    if (addr < 0x10000 || addr > 0x7FFFFFFFFFFFull - n) return false;
    return vf::readMem(reinterpret_cast<const void*>(addr), out, n);
}
template <class T>
bool rdv(uint64_t addr, T& v) {
    return rd(addr, &v, sizeof(v));
}
uint32_t u32(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
uint64_t u64(const uint8_t* p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}
bool addr(uint64_t base, uint64_t off, uint64_t& out) {
    if (base < 0x10000 || base > 0x7FFFFFFFFFFFull || off > 0x7FFFFFFFFFFFull - base) return false;
    out = base + off;
    return true;
}
uint64_t G(uint64_t rva) { return vf::gameBase() + rva; }

const char* hex12(const uint8_t* k, char (&buf)[25]) {
    for (int i = 0; i < 12; ++i) snprintf(buf + 2 * i, 3, "%02X", k[i]);
    return buf;
}

// ---- the MetaPed component slot -------------------------------------------------------------------------------------
// The getter is never called. Its code must reference the three component globals, and an imul/add pair in it gives
// the slot's offset (slot*16) and stride (slot*16 + 8) in the pool table.
int decodeSlot() {
    uint8_t c[112];
    if (!rd(G(kMetaGetter), c, sizeof(c)) || memcmp(c, kMetaGetterBytes, sizeof(kMetaGetterBytes)) != 0) return -1;
    auto ripTarget = [&](int at) { return uint32_t(kMetaGetter) + uint32_t(at) + 7u + u32(c + at + 3); };
    bool seenStride = false, seenIndices = false, seenPools = false;
    int slot = -1;
    for (int i = 0; i < 75; ++i) {
        if (c[i] == 0x0F && c[i + 1] == 0xAF && (c[i + 2] & 0xC7) == 5 && ripTarget(i) == kEcsStride) seenStride = true;
        if (c[i] == 0x48 && c[i + 1] == 0x8B && (c[i + 2] & 0xC7) == 5) {
            const uint32_t t = ripTarget(i);
            if (t == kEcsIndices) seenIndices = true;
            if (t == kEcsPools) seenPools = true;
        }
        if (c[i] == 0x48 && c[i + 1] == 0x0F && c[i + 2] == 0xAF) {
            const int mod = c[i + 3] >> 6, rm = c[i + 3] & 7, reg = (c[i + 3] >> 3) & 7;
            const int len = mod == 1 ? 5 : mod == 2 ? 8 : 0;
            if (!len || rm == 4) continue;
            const uint32_t mul = mod == 1 ? uint32_t(c[i + 4]) : u32(c + i + 4);
            const int j = i + len;
            if (c[j] != 0x48 || c[j + 1] != 0x03 || (c[j + 2] & 0x3F) != reg * 8 + rm) continue;
            const int mod2 = c[j + 2] >> 6;
            const uint32_t off = mod2 == 1 ? uint32_t(c[j + 3]) : mod2 == 2 ? u32(c + j + 3) : mod2 == 0 ? 0u : 0xFFFFFFFFu;
            if (off < 77 * 16 && off % 16 == 0 && mul == off + 8) {
                const int s = int(off / 16);
                if (slot >= 0 && slot != s) return -1;
                slot = s;
            }
        }
    }
    return seenStride && seenIndices && seenPools ? slot : -1;
}

// ---- outfits --------------------------------------------------------------------------------------------------------
enum KeyState : uint8_t { kKeyNone, kKeyRecord, kKeyExtended, kKeyAmbiguous, kKeyUnreadable, kKeyNoRecord };

struct Piece {
    uint32_t item, cat;
    uint8_t key[12], derivedKey[12];
    uint8_t derivedValid, keyState, keyOffset;
    uint16_t recordMask;
    uint8_t record[44];
    uint64_t entry, definition, recordPtr;
};
struct Outfit {
    uint64_t ped, model;
    uint32_t ecs, n, body;
    uint8_t bodyValid, gender;
    Piece part[kMaxParts];
};

int g_slot = -1;
uint32_t g_tick = 0;

bool hasArmor(const Outfit& t) {
    for (uint32_t i = 0; i < t.n; ++i)
        if (isArmor(t.part[i].cat)) return true;
    return false;
}
bool pieceLess(const Piece& a, const Piece& b) {
    if (a.cat != b.cat) return a.cat < b.cat;
    if (a.item != b.item) return a.item < b.item;
    return memcmp(a.key, b.key, 12) < 0;
}

// The piece's record, read in two windows (and word by word if a window crosses an unreadable page).
void readRecordWindow(uint64_t at, uint8_t* raw, uint16_t& mask, uint32_t off, uint32_t n) {
    if (rd(at + off, raw + off, n)) {
        for (uint32_t i = off / 4; i < (off + n) / 4; ++i) mask = uint16_t(mask | (1u << i));
        return;
    }
    for (uint32_t i = off; i < off + n; i += 4)
        if (rd(at + i, raw + i, 4)) mask = uint16_t(mask | (1u << (i / 4)));
}
bool windowReadable(uint16_t mask, uint32_t off) {
    for (uint32_t i = off / 4; i <= (off + 11) / 4; ++i)
        if (!(mask & (1u << i))) return false;
    return true;
}
bool looksLikeKey(const uint8_t* k, uint32_t item) {
    return u32(k) == item && (k[8] == 1 || k[8] == 0x11) && k[11] == 0xFF && (k[9] == 0 || k[9] == 4) &&
           (k[10] == 3 || k[10] == 0x0F);
}
// A key inside the record (offset <= 8) wins over one only seen further out; two different keys make it ambiguous.
void recoverKey(Piece& p, uint64_t entry, uint64_t def) {
    p.entry = entry;
    p.definition = def;
    uint64_t rec = 0;
    if (!rdv(entry + 8, rec)) {
        p.keyState = kKeyUnreadable;
        return;
    }
    p.recordPtr = rec;
    if (!rec) {
        p.keyState = kKeyNoRecord;
        return;
    }
    readRecordWindow(rec, p.record, p.recordMask, 0, 20);
    readRecordWindow(rec, p.record, p.recordMask, 20, 24);
    if (!p.recordMask) {
        p.keyState = kKeyUnreadable;
        return;
    }
    for (uint32_t off = 0; off <= 32; ++off) {
        if (!windowReadable(p.recordMask, off) || !looksLikeKey(p.record + off, p.item)) continue;
        const uint8_t state = off <= 8 ? kKeyRecord : kKeyExtended;
        if (p.keyState == kKeyRecord && state == kKeyExtended) continue;
        if (p.keyState == kKeyAmbiguous) continue;
        if (!p.keyState || (p.keyState == kKeyExtended && state == kKeyRecord)) {
            memcpy(p.key, p.record + off, 12);
            p.keyState = state;
            p.keyOffset = uint8_t(off);
        } else if (memcmp(p.key, p.record + off, 12) != 0) {
            memset(p.key, 0, 12);
            p.keyState = kKeyAmbiguous;
        }
    }
}
// The ped's model and body field, read twice. Gender 0 is the body 0 / 0xF6A70676 one.
void readBody(Outfit& t, uint64_t ped) {
    uint64_t model = 0, again = 0;
    uint32_t body = 0, bodyAgain = 0;
    if (!rdv(ped + 0x20, model) || !model || !rdv(model + 0x264, body) || !rdv(ped + 0x20, again) || again != model ||
        !rdv(model + 0x264, bodyAgain) || bodyAgain != body)
        return;
    t.model = model;
    t.body = body;
    t.gender = uint8_t(body != 0 && body != 0xF6A70676u);
    t.bodyValid = 1;
}
// The key the builder should give back: item and pack from the record (the pack seen twice and in the definition),
// then the body's gender, flags 4, full LOD 0x0F, 0xFF.
void deriveKey(Piece& p, const Outfit& t) {
    if (!t.bodyValid || (p.recordMask & 0x1F) != 0x1F || u32(p.record) != p.item || u32(p.record + 12) != p.cat) return;
    const uint32_t pack = u32(p.record + 4);
    if (!pack || pack != u32(p.record + 8)) return;
    uint32_t defPack = 0;
    if (!rdv(p.definition + 0x3C, defPack) || defPack != pack) return;
    memcpy(p.derivedKey, p.record, 8);
    p.derivedKey[8] = uint8_t((t.gender << 4) | 1);
    p.derivedKey[9] = 4;
    p.derivedKey[10] = 0x0F;
    p.derivedKey[11] = 0xFF;
    p.derivedValid = 1;
}

// Reads the outfit of the controlled ped (target 0) or of `target` while `anchor` is the controlled ped. False if
// anything is unreadable, out of range, or changed during the read.
bool snapshot(Outfit& t, uint64_t target = 0, uint64_t anchor = 0) {
    memset(&t, 0, sizeof(t));
    const int slot = g_slot;
    uint64_t ped = 0, indices = 0, pools = 0, storage = 0, es = 0, verify = 0;
    uint32_t ecs = 0, stride = 0, count = 0, again = 0;
    uint8_t type = 0;
    uint16_t dense = 0;
    if (slot < 0 || !rdv(G(kPlayerGlobal), ped) || !ped) return false;
    if (target) {
        if (ped != anchor || ped == target) return false;
        ped = target;
    }
    if (!rdv(ped + 0x30, type) || type != 3 || !rdv(ped + 0x9C, ecs) || (ecs & 0x3E0000) != 0x60000) return false;
    if (!rdv(G(kEcsStride), stride) || stride <= uint32_t(slot) || stride > 512 || !rdv(G(kEcsIndices), indices) ||
        !indices || !rdv(G(kEcsPools), pools) || !pools)
        return false;
    const uint64_t denseAt = indices + 2 * (uint64_t(ecs & 0x1FFFF) * stride + uint64_t(slot));
    if (!rdv(denseAt, dense) || dense == 0xFFFF || !rdv(pools + 16 * uint64_t(slot), storage) || !storage ||
        !rdv(pools + 16 * uint64_t(slot) + 8, es) || es < 0x170 || es > 0x10000)
        return false;
    readBody(t, ped);
    const uint64_t meta = storage + es * dense;
    if (!rdv(meta + 0x160, count) || !count || count > kMaxParts) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t block = 0, def = 0;
        uint32_t ids[2];
        if (!rdv(meta + 0x168 + 8 * (i / 3), block) || !block) return false;
        const uint64_t entry = block + 0x28 * (i % 3);
        if (!rdv(entry, def) || !def || !rd(def + 0x50, ids, 8) || !ids[1]) return false;
        Piece& p = t.part[t.n++];
        p.item = ids[0];
        p.cat = ids[1];
        if (ids[0] && (isJacket(ids[1]) || isArmor(ids[1]))) {
            recoverKey(p, entry, def);
            deriveKey(p, t);
        }
    }
    if (!rdv(meta + 0x160, again) || again != count || !rdv(G(kPlayerGlobal), verify) ||
        verify != (target ? anchor : ped) || !rdv(ped + 0x9C, again) || again != ecs)
        return false;
    if (t.bodyValid) {
        uint64_t m = 0;
        uint32_t v = 0;
        if (!rdv(ped + 0x20, m) || m != t.model || !rdv(m + 0x264, v) || v != t.body) return false;
    }
    if (target) {
        uint64_t v = 0;
        uint32_t d = 0;
        uint16_t idx = 0;
        uint8_t ty = 0;
        if (!t.bodyValid || !rdv(ped + 0x30, ty) || ty != 3 || !rdv(G(kEcsStride), d) || d != stride ||
            !rdv(G(kEcsIndices), v) || v != indices || !rdv(G(kEcsPools), v) || v != pools || !rdv(denseAt, idx) ||
            idx != dense || !rdv(pools + 16 * uint64_t(slot), v) || v != storage ||
            !rdv(pools + 16 * uint64_t(slot) + 8, v) || v != es || !rdv(G(kPlayerGlobal), v) || v != anchor)
            return false;
    }
    t.ped = ped;
    t.ecs = ecs;
    std::stable_sort(t.part, t.part + t.n, pieceLess);
    return true;
}

bool sameOutfit(const Outfit& a, const Outfit& b) {
    if (a.ped != b.ped || a.ecs != b.ecs || a.n != b.n || a.bodyValid != b.bodyValid ||
        (a.bodyValid && (a.model != b.model || a.body != b.body)))
        return false;
    for (uint32_t i = 0; i < a.n; ++i) {
        const Piece &x = a.part[i], &y = b.part[i];
        if (x.item != y.item || x.cat != y.cat || x.keyState != y.keyState || memcmp(x.key, y.key, 12) != 0 ||
            x.derivedValid != y.derivedValid || (x.derivedValid && memcmp(x.derivedKey, y.derivedKey, 12) != 0))
            return false;
    }
    return true;
}

// ---- item database, pack and exclusion list (read-only) ------------------------------------------------------------
// Hash groups of 0xD0 bytes: 16 control bytes, then 16 entries of 12 bytes (item, record index, ...).
// 1 found, 0 not there, -1 unreadable/unsupported, -2 probe limit.
int dbLookup(const uint8_t* h, uint32_t item, uint32_t recordSize, uint64_t& record, uint32_t& index, uint64_t& group) {
    const uint32_t n = u32(h + 0x18);
    const uint64_t map = u64(h + 0x20), records = u64(h + 0x10);
    if (h[0x28] != 1 || !n || n > 0x100000u || (n & (n - 1)) || !map || !records) return -1;
    const uint32_t first = (item >> 7) & (n - 1), tag = item & 0x7F;
    for (uint32_t probe = 0; probe < n && probe < 64; ++probe) {
        uint64_t at;
        uint8_t g[208];
        if (!addr(map, uint64_t((first + probe) & (n - 1)) * 208, at) || !rd(at, g, sizeof(g))) return -1;
        bool empty = false;
        for (uint32_t j = 0; j < 16; ++j) {
            if (g[j] == 0x80) empty = true;
            if (g[j] == tag && u32(g + 16 + j * 12) == item) {
                const uint32_t i = u32(g + 20 + j * 12);
                if (i >= 0x100000u || !addr(records, uint64_t(i) * recordSize, record)) return -1;
                index = i;
                group = at;
                return 1;
            }
        }
        if (empty) return 0;
    }
    return -2;
}

enum DbStatus : uint32_t { kDbUnknown, kDbNotFound, kDbRecordMismatch, kDbPackMissing, kDbPackMatch, kDbLimit };
struct DbResult {
    uint32_t status, item, recordId, index, packOwner, depth, words[4];
    uint64_t group, record;
};
// Follows the item and its parents (at most 8) for a pack entry (0xB8 bytes each) equal to `pack`.
void verifyPack(const uint8_t* h, uint32_t item, uint32_t pack, DbResult& r) {
    memset(&r, 0, sizeof(r));
    r.item = item;
    uint32_t visited[8];
    uint32_t cur = item;
    for (uint32_t depth = 0; depth < 8; ++depth) {
        for (uint32_t j = 0; j < depth; ++j)
            if (visited[j] == cur) {
                r.status = kDbLimit;
                return;
            }
        visited[depth] = cur;
        uint64_t rec = 0, group = 0;
        uint32_t index = 0;
        const int found = dbLookup(h, cur, 88, rec, index, group);
        if (found != 1) {
            r.status = found == 0 ? kDbNotFound : found == -2 ? kDbLimit : kDbUnknown;
            return;
        }
        uint8_t record[24];
        if (!rd(rec, record, sizeof(record))) return;
        const uint32_t id = u32(record), parent = u32(record + 4), count = u32(record + 12);
        const uint64_t packs = u64(record + 16);
        if (depth == 0) {
            r.recordId = id;
            r.record = rec;
            r.group = group;
            r.index = index;
            for (int i = 0; i < 4; ++i) r.words[i] = u32(record + 4 * i);
        }
        if (id != cur) {
            r.status = kDbRecordMismatch;
            return;
        }
        if (count > 256) {
            r.status = kDbLimit;
            return;
        }
        for (uint32_t k = 0; k < count; ++k) {
            uint64_t at;
            uint32_t p = 0;
            if (!addr(packs, uint64_t(184) * k, at) || !rdv(at, p)) return;
            if (p == pack) {
                r.status = kDbPackMatch;
                r.packOwner = cur;
                r.depth = depth;
                return;
            }
        }
        if (!parent) {
            r.status = kDbPackMissing;
            return;
        }
        cur = parent;
    }
    r.status = kDbLimit;
}
// The builder refuses items on this list. 0 not listed, 1 listed, -1 unknown (never taken as clear).
int exclusionCheck(const Outfit& t, uint32_t item) {
    if (!t.bodyValid) return -1;
    uint64_t root = 0, at = 0, again = 0, rec1 = 0, rec2 = 0, grp1 = 0, grp2 = 0;
    uint32_t i1 = 0, i2 = 0;
    uint8_t h[48], h2[48];
    if (!rdv(G(kExclusionRoot), root) || !addr(root, uint64_t(t.gender) * 48, at) || !rd(at, h, 48)) return -1;
    const int a = dbLookup(h, item, 80, rec1, i1, grp1), b = dbLookup(h, item, 80, rec2, i2, grp2);
    if (a != b || rec1 != rec2 || i1 != i2 || grp1 != grp2 || !rdv(G(kExclusionRoot), again) || again != root ||
        !rd(at, h2, 48) || memcmp(h, h2, 48) != 0)
        return -1;
    return a == 0 ? 0 : a == 1 ? 1 : -1;
}

// ---- who is who -----------------------------------------------------------------------------------------------------
uint32_t modelRole(uint64_t model) {
    uint32_t h[3], pair[2], id = 0, detail = 0;
    if (!model || !rd(model + 0x110, h, sizeof(h)) || !rd(model + 0x170, pair, sizeof(pair)) ||
        !rdv(model + 0x218, id) || !rdv(model + 0x25C, detail) || h[0] != h[1] || h[0] != h[2] || h[0] != id)
        return kRoleNone;
    if (id == 0x2FE5AF54u && pair[0] == 0xFF31A8C6u && pair[1] == 0xD058819Fu && detail == 0x1F1BEC15u) return kRoleJason;
    if (id == 0x257E5BACu && pair[0] == 0x2B161C68u && pair[1] == 0x072B3FF4u && detail == 0x080B4E9Bu) return kRoleLucia;
    return kRoleNone;
}
bool identityMatches(uint64_t ped, uint32_t ecs, uint64_t model, uint32_t body) {
    uint64_t m = 0;
    uint32_t e = 0, b = 0;
    uint8_t type = 0;
    return ped && model && rdv(ped + 0x30, type) && type == 3 && rdv(ped + 0x9C, e) && e == ecs &&
           (e & 0x3E0000) == 0x60000 && rdv(ped + 0x20, m) && m == model && rdv(m + 0x264, b) && b == body;
}

// ---- settings and state ---------------------------------------------------------------------------------------------
bool g_restorePartner = true;
bool g_running = false;
bool g_watching = false;  // a stable outfit has been read since start
double g_clock = 0;

Outfit g_a, g_b, g_last;
Piece g_saved[kMaxParts];
uint32_t g_savedN = 0, g_lastOuterTick = 0;
uint64_t g_savedPed = 0, g_savedModel = 0;
uint32_t g_savedEcs = 0, g_savedBody = 0;
uint8_t g_savedBodyValid = 0;
uint32_t g_invalid = 0;

// The one restore in progress (player or companion).
struct Pending {
    uint64_t ped, model;
    uint32_t ecs, body, item, pack, gender;
    uint8_t key[12];
};
enum Result : int { kResNone, kResEquipped, kResRejected, kResChanged, kResCodeChanged, kResRefused, kResTimeout };
Pending g_pend{};
Outfit g_pendOutfit, g_check;
uint64_t g_anchor = 0, g_anchorModel = 0;  // set while the restore is for the companion: the controlled ped
uint32_t g_anchorEcs = 0, g_anchorBody = 0, g_autoRole = 0;
bool g_loading = false;
int g_result = kResNone;
uint32_t g_polls = 0, g_requests = 0, g_observeUntil = 0;
alignas(16) uint8_t g_key[16];
alignas(16) uint8_t g_requestOut[16];

// A player restore that waits for a companion restore to finish.
Piece g_retryPiece;
uint64_t g_retryPed = 0, g_retryModel = 0;
uint32_t g_retryEcs = 0, g_retryBody = 0, g_retryUntil = 0;

// Companion discovery.
struct ProbeId {
    uint64_t ped, model;
    uint32_t ecs, body;
};
struct ProbePart {
    uint32_t cat, item;
};
struct ProbeOutfit {
    uint32_t total, n, armorN, jacketN;
    ProbePart part[kMaxParts];
};
ProbeId g_probeActive{}, g_cand{};
ProbeOutfit g_poA, g_poB, g_poLast;
uint32_t g_probeFailures = 0;
bool g_probeReadable = false, g_partnerAuto = false;

// Companion clothing history.
Outfit g_pfA, g_pfB;
ProbeId g_histId{};
Piece g_pSaved;
uint32_t g_pSavedN = 0, g_pPrevArmor = 0, g_pLastOuter = 0, g_pWaitUntil = 0;
bool g_histValid = false;

void resetPartnerHistory() {
    g_histValid = false;
    g_pSavedN = g_pPrevArmor = g_pLastOuter = g_pWaitUntil = 0;
}

bool busy() { return g_loading || g_observeUntil != 0; }

// ---- the restore ----------------------------------------------------------------------------------------------------
bool pendingTargetMatches() {
    uint64_t active = 0;
    if (!rdv(G(kPlayerGlobal), active)) return false;
    if (g_anchor) {
        if (active != g_anchor || active == g_pend.ped || !identityMatches(active, g_anchorEcs, g_anchorModel, g_anchorBody))
            return false;
        if (g_autoRole && (modelRole(g_pend.model) != g_autoRole || modelRole(g_anchorModel) != 3 - g_autoRole))
            return false;
        return identityMatches(g_pend.ped, g_pend.ecs, g_pend.model, g_pend.body);
    }
    if (active != g_pend.ped) return false;
    uint64_t model = 0;
    uint32_t ecs = 0, body = 0;
    return rdv(active + 0x9C, ecs) && ecs == g_pend.ecs && rdv(active + 0x20, model) && model == g_pend.model &&
           rdv(model + 0x264, body) && body == g_pend.body;
}
bool pendingSnapshotMatches() {
    if (g_anchor && !pendingTargetMatches()) return false;
    if (!snapshot(g_check, g_anchor ? g_pend.ped : 0, g_anchor) || !sameOutfit(g_check, g_pendOutfit)) return false;
    return !g_anchor || pendingTargetMatches();
}

// One step of loading and equipping: equip if the asset is resident, else request it (every other step) until the
// load times out.
void restoreStep() {
    if (!sigsHold(kRestoreSigs)) {
        g_result = kResCodeChanged;
        return;
    }
    if (!pendingSnapshotMatches()) {
        g_result = kResChanged;
        return;
    }
    alignas(32) uint8_t done[32] = {}, failed[32] = {};
    alignas(16) float pos[4] = {};
    if (reinterpret_cast<ResidentFn>(G(kResident))(g_key)) {
        uint64_t proxy = 0;
        if (!rdv(g_pend.ped + 0x28, proxy) || !proxy) {
            g_result = kResChanged;
            return;
        }
        if (g_anchor) {
            uint64_t again = 0;
            if (!pendingSnapshotMatches() || !rdv(g_pend.ped + 0x28, again) || again != proxy) {
                g_result = kResChanged;
                return;
            }
        }
        const uint8_t ok = reinterpret_cast<EquipFn>(G(kEquip))(reinterpret_cast<void*>(g_pend.ped), g_key, 1, 0, done,
                                                                failed);
        g_result = ok ? kResEquipped : kResRefused;
        return;
    }
    if (g_polls++ >= kLoadPolls) {
        g_result = kResTimeout;
        return;
    }
    if (g_polls & 1) {
        memset(g_requestOut, 0, sizeof(g_requestOut));
        reinterpret_cast<RequestFn>(G(kRequest))(g_requestOut, g_key, 0, pos, done, failed);
        ++g_requests;
        if (memcmp(g_requestOut, g_key, 12) != 0) g_result = kResRejected;
    }
}

void finishJob() {
    const char* who = g_anchor ? "companion: " : "";
    switch (g_result) {
        case kResEquipped: LOG("%sjacket equipped (%u asset request(s)); watching for it", who, g_requests); break;
        case kResRejected: LOG("%sthe game rejected the asset request; skipped", who); break;
        case kResChanged: LOG("%scharacter or outfit changed (or no ped proxy); skipped", who); break;
        case kResCodeChanged: LOG("%sgame code doesn't match; skipped", who); break;
        case kResRefused: LOG("%sthe game refused the equip", who); break;
        default: LOG("%sthe jacket asset didn't load in time; skipped", who); break;
    }
    if (g_result == kResEquipped) g_observeUntil = g_tick + kObserveTicks;
    g_loading = false;
}

// Builds the key with the game's builder; it must equal the expected key (with LOD 3). Then the first restore step.
// 1 key matched, 2 builder refused or key differs, 3 character changed, 4 builder code changed.
int buildKey() {
    if (!pendingTargetMatches() || (g_anchor && !pendingSnapshotMatches())) return 3;
    if (!vf::bytesAre(kBuilder, kBuilderBytes, sizeof(kBuilderBytes))) return 4;
    memset(g_key, 0, sizeof(g_key));
    uint8_t* out = reinterpret_cast<BuilderFn>(G(kBuilder))(g_key, g_pend.item, g_pend.gender, g_pend.pack);
    if (out != g_key || u32(g_key) == 0) return 2;
    uint8_t expected[12];
    memcpy(expected, g_pend.key, 12);
    expected[10] = 3;
    if (memcmp(g_key, expected, 12) != 0) return 2;
    if (!vf::bytesAre(kResident, kResidentBytes, sizeof(kResidentBytes))) {
        g_result = kResCodeChanged;
        return 1;
    }
    g_key[10] = 0x0F;  // full LOD mask, as in the worn record
    restoreStep();
    return 1;
}

bool startJob(const Outfit& t, const Piece& p, const Outfit* anchor) {
    if (busy()) {
        LOG("another restore is still running; skipped");
        return false;
    }
    g_autoRole = 0;
    if (anchor && g_partnerAuto) {
        const uint32_t ar = modelRole(anchor->model), pr = modelRole(t.model);
        if (!ar || pr != 3 - ar) {
            LOG("companion: model identity not confirmed; skipped");
            return false;
        }
        g_autoRole = pr;
    }
    g_anchor = anchor ? anchor->ped : 0;
    g_anchorEcs = anchor ? anchor->ecs : 0;
    g_anchorModel = anchor ? anchor->model : 0;
    g_anchorBody = anchor ? anchor->body : 0;
    g_pend.ped = t.ped;
    g_pend.model = t.model;
    g_pend.ecs = t.ecs;
    g_pend.body = t.body;
    g_pend.item = p.item;
    g_pend.pack = u32(p.derivedKey + 4);
    g_pend.gender = t.gender;
    memcpy(g_pend.key, p.derivedKey, 12);
    g_pendOutfit = t;
    g_result = kResNone;
    g_requests = g_polls = 0;

    const char* who = anchor ? "companion: " : "";
    char kb[25];
    const int built = buildKey();
    if (built != 1) {
        if (built == 2) LOG("%sthe game built a different key for item %08X; skipped", who, g_pend.item);
        else if (built == 3) LOG("%scharacter changed before the restore; skipped", who);
        else LOG("%skey builder code doesn't match; skipped", who);
        return false;
    }
    VLOG("%skey confirmed by the game: %s", who, hex12(g_key, kb));
    if (g_result == kResNone) {
        g_loading = true;  // waiting for the asset; a step every poll
        return true;
    }
    finishJob();
    return true;
}

// Every check that doesn't need the game: no outer piece now, no armor, item, pack and exclusion confirmed.
bool restoreValidated(const Outfit& t, const Piece& p, const Outfit* anchor) {
    const char* who = anchor ? "companion: " : "";
    for (uint32_t i = 0; i < t.n; ++i)
        if (isJacket(t.part[i].cat)) {
            if (t.part[i].item == p.item && t.part[i].cat == p.cat) VLOG("%sjacket already worn", who);
            else LOG("%sanother outer piece is worn; skipped", who);
            return false;
        }
    if (hasArmor(t) || !p.derivedValid || !t.bodyValid) {
        LOG("%sidentity or item key not confirmed; skipped", who);
        return false;
    }
    uint64_t root = 0, at = 0, again = 0;
    uint8_t h[48], h2[48];
    DbResult a, b;
    if (!rdv(G(kItemDbRoot), root) || !addr(root, uint64_t(t.gender) * 48, at) || !rd(at, h, 48)) {
        LOG("%sitem database unreadable; skipped", who);
        return false;
    }
    const uint32_t pack = u32(p.derivedKey + 4);
    verifyPack(h, p.item, pack, a);
    verifyPack(h, p.item, pack, b);
    if (!rdv(G(kItemDbRoot), again) || again != root || !rd(at, h2, 48) || memcmp(h, h2, 48) != 0 ||
        memcmp(&a, &b, sizeof(a)) != 0 || a.status != kDbPackMatch) {
        LOG("%sitem %08X pack %08X not confirmed in the item database (status %u); skipped", who, p.item, pack, a.status);
        return false;
    }
    const int excluded = exclusionCheck(t, p.item);
    if (excluded != 0) {
        LOG(excluded == 1 ? "%sitem %08X is on the builder's exclusion list; skipped"
                          : "%sexclusion list for item %08X unreadable; skipped",
            who, p.item);
        return false;
    }
    char kb[25];
    LOG("%srestoring item %08X (key %s)", who, p.item, hex12(p.derivedKey, kb));
    return startJob(t, p, anchor);
}

void observeRestore(const Outfit& t) {
    if (!g_observeUntil) return;
    if (t.ped != g_pend.ped || t.ecs != g_pend.ecs || hasArmor(t)) {
        LOG("stopped watching: character changed or armor back on");
        g_observeUntil = 0;
        return;
    }
    for (uint32_t i = 0; i < t.n; ++i)
        if (isJacket(t.part[i].cat) && t.part[i].item == g_pend.item) {
            LOG(g_anchor ? "companion: jacket is back on" : "jacket is back on");
            g_observeUntil = 0;
            return;
        }
    if (g_tick >= g_observeUntil) {
        LOG("the jacket wasn't seen back on");
        g_observeUntil = 0;
    }
}

void retryTick(const Outfit& t) {
    if (!g_retryUntil) return;
    if (g_tick >= g_retryUntil || !t.bodyValid || t.ped != g_retryPed || t.ecs != g_retryEcs || t.model != g_retryModel ||
        t.body != g_retryBody || hasArmor(t)) {
        g_retryUntil = 0;
        return;
    }
    for (uint32_t i = 0; i < t.n; ++i)
        if (isJacket(t.part[i].cat)) {
            g_retryUntil = 0;
            return;
        }
    if (busy()) return;
    g_retryUntil = 0;
    restoreValidated(t, g_retryPiece, nullptr);
}

void restorePreflight(const Outfit& t) {
    if (!g_savedN) {
        VLOG("armor off with no jacket remembered");
        return;
    }
    if (g_savedN != 1) {
        LOG("more than one outer piece was worn; skipped");
        return;
    }
    if (!g_savedBodyValid || !t.bodyValid || g_savedPed != t.ped || g_savedEcs != t.ecs || g_savedModel != t.model ||
        g_savedBody != t.body) {
        LOG("identity or item key not confirmed; skipped");
        return;
    }
    if (g_anchor && busy()) {
        g_retryPiece = g_saved[0];
        g_retryPed = t.ped;
        g_retryModel = t.model;
        g_retryEcs = t.ecs;
        g_retryBody = t.body;
        g_retryUntil = g_tick + kRetryTicks;
        LOG("waiting for the companion's restore to finish");
        return;
    }
    restoreValidated(t, g_saved[0], nullptr);
}

void logPieces(const Outfit& t) {
    if (!g_verbose) return;
    for (uint32_t i = 0; i < t.n; ++i) {
        const Piece& p = t.part[i];
        if (!isJacket(p.cat) && !isArmor(p.cat)) continue;
        char kb[25];
        LOG("  %s category %08X item %08X key state %u%s%s", isArmor(p.cat) ? "armor " : "jacket", p.cat, p.item,
            p.keyState, p.derivedValid ? " derived " : "", p.derivedValid ? hex12(p.derivedKey, kb) : "");
    }
}

// The player's outfit changed.
void detect(const Outfit& t) {
    if (t.ped != g_last.ped || t.ecs != g_last.ecs || (g_last.bodyValid && t.bodyValid && g_last.model != t.model)) {
        g_savedN = 0;
        g_lastOuterTick = 0;
        LOG("character %s (memory cleared)", modelRole(t.model) == kRoleJason   ? "Jason"
                                             : modelRole(t.model) == kRoleLucia ? "Lucia"
                                                                                : "unknown");
    }
    const bool prev = g_last.ped == t.ped && g_last.ecs == t.ecs &&
                      (!g_last.bodyValid || !t.bodyValid || g_last.model == t.model) && hasArmor(g_last);
    const bool now = hasArmor(t);
    VLOG("outfit changed: %u pieces, armor %s", t.n, now ? "on" : "off");
    logPieces(t);
    if (!prev && now) {
        if (g_tick - g_lastOuterTick > kRecentTicks) g_savedN = 0;
        LOG("armor on; remembered %u outer piece(s)", g_savedN);
    }
    if (prev && !now) {
        LOG("armor off");
        restorePreflight(t);
        g_savedN = 0;
    }
    if (!now) {
        uint32_t n = 0;
        for (uint32_t i = 0; i < t.n; ++i)
            if (isJacket(t.part[i].cat) && t.part[i].item) g_saved[n++] = t.part[i];
        if (n) {
            g_savedN = n;
            g_lastOuterTick = g_tick;
            g_savedPed = t.ped;
            g_savedEcs = t.ecs;
            g_savedModel = t.model;
            g_savedBody = t.body;
            g_savedBodyValid = t.bodyValid;
        } else if (g_tick - g_lastOuterTick > kRecentTicks) {
            g_savedN = 0;
        }
    }
    g_last = t;
}

// ---- the companion --------------------------------------------------------------------------------------------------
bool probeIdentityMatches(const ProbeId& id) { return identityMatches(id.ped, id.ecs, id.model, id.body); }

// The companion's outer pieces and armor, read while the controlled ped stays the same.
bool probeRead(const ProbeId& id, ProbeOutfit& o) {
    memset(&o, 0, sizeof(o));
    const int slot = g_slot;
    uint64_t indices = 0, pools = 0, storage = 0, es = 0, at = 0, denseAt = 0, active = 0, check = 0;
    uint32_t stride = 0, count = 0, again = 0;
    uint16_t dense = 0, checkDense = 0;
    if (!probeIdentityMatches(id) || !rdv(G(kPlayerGlobal), active) || !active || active == id.ped) return false;
    if (slot < 0 || !rdv(G(kEcsStride), stride) || stride <= uint32_t(slot) || stride > 512 ||
        !rdv(G(kEcsIndices), indices) || !rdv(G(kEcsPools), pools) ||
        !addr(indices, 2 * (uint64_t(id.ecs & 0x1FFFF) * stride + uint32_t(slot)), denseAt) || !rdv(denseAt, dense) ||
        dense == 0xFFFF || !addr(pools, 16 * uint64_t(slot), at) || !rdv(at, storage) || !rdv(at + 8, es) ||
        es < 0x170 || es > 0x10000 || !addr(storage, es * dense, at) || !rdv(at + 0x160, count) || !count ||
        count > kMaxParts)
        return false;
    o.total = count;
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t block = 0, entry = 0, def = 0;
        uint32_t ids[2];
        if (!rdv(at + 0x168 + 8 * (i / 3), block) || !addr(block, 0x28 * (i % 3), entry) || !rdv(entry, def) || !def ||
            !rd(def + 0x50, ids, 8) || !ids[1])
            return false;
        if (!isJacket(ids[1]) && !isArmor(ids[1])) continue;
        const ProbePart part{ids[1], ids[0]};
        uint32_t j = o.n++;
        while (j && (o.part[j - 1].cat > part.cat || (o.part[j - 1].cat == part.cat && o.part[j - 1].item > part.item))) {
            o.part[j] = o.part[j - 1];
            --j;
        }
        o.part[j] = part;
        if (isJacket(ids[1]) && ids[0]) ++o.jacketN;
        if (isArmor(ids[1])) ++o.armorN;
    }
    if (!rdv(at + 0x160, again) || again != count || !rdv(G(kEcsStride), again) || again != stride ||
        !rdv(G(kEcsIndices), check) || check != indices || !rdv(G(kEcsPools), check) || check != pools ||
        !rdv(denseAt, checkDense) || checkDense != dense || !rdv(pools + 16 * uint64_t(slot), check) ||
        check != storage || !rdv(pools + 16 * uint64_t(slot) + 8, check) || check != es || !probeIdentityMatches(id) ||
        !rdv(G(kPlayerGlobal), check) || check != active)
        return false;
    return true;
}

// Looks within 8 entity slots (0x100 apart) of the controlled ped for exactly one ped with the other protagonist's
// model and its own live handle. 1 found, 0 none, -1 more than one.
int findPartner(const Outfit& active, ProbeId& out) {
    const uint32_t role = modelRole(active.model);
    uint32_t n = 0;
    uint64_t ped = 0;
    if (!role || !active.bodyValid || !identityMatches(active.ped, active.ecs, active.model, active.body) ||
        !rdv(G(kPlayerGlobal), ped) || ped != active.ped)
        return 0;
    for (int k = -8; k <= 8; ++k) {
        if (!k) continue;
        const uint64_t cand = k < 0 ? active.ped - uint64_t(-k) * 0x100 : active.ped + uint64_t(k) * 0x100;
        ProbeId id{};
        uint8_t ty = 0;
        if (cand < 0x10000 || cand > 0x7FFFFFFFFFFFull - 0x1000 || cand == active.ped || !rdv(cand + 0x30, ty) ||
            ty != 3 || !rdv(cand + 0x9C, id.ecs) || (id.ecs & 0x1FFFFu) == (active.ecs & 0x1FFFFu) ||
            (id.ecs & 0x3E0000) != 0x60000 || !rdv(cand + 0x20, id.model) || id.model == active.model ||
            modelRole(id.model) != 3 - role || !rdv(id.model + 0x264, id.body))
            continue;
        id.ped = cand;
        if (!probeIdentityMatches(id) || modelRole(id.model) != 3 - role) continue;
        if (++n == 1) out = id;
    }
    if (!rdv(G(kPlayerGlobal), ped) || ped != active.ped ||
        !identityMatches(active.ped, active.ecs, active.model, active.body) || modelRole(active.model) != role)
        return 0;
    return n == 1 ? 1 : n > 1 ? -1 : 0;
}

void partnerProbe(const Outfit& cur) {
    if (!cur.bodyValid) return;
    const ProbeId now{cur.ped, cur.model, cur.ecs, cur.body};
    if (!g_probeActive.ped || g_probeActive.ped != now.ped || g_probeActive.ecs != now.ecs ||
        g_probeActive.model != now.model || g_probeActive.body != now.body) {
        g_cand = ProbeId{};
        g_partnerAuto = false;
        // After a character switch, the one just left is the first companion candidate.
        if (g_probeActive.ped && g_probeActive.ped != now.ped && g_probeActive.ecs != now.ecs) {
            g_cand = g_probeActive;
            VLOG("companion: the previous character is the candidate");
        }
        g_probeActive = now;
        g_probeReadable = false;
        g_probeFailures = 0;
    }
    ProbeId found{};
    const int r = findPartner(cur, found);
    if (r == 1) {
        if (memcmp(&found, &g_cand, sizeof(found)) != 0) {
            g_cand = found;
            g_probeReadable = false;
            g_probeFailures = 0;
            LOG("companion found (%s)", modelRole(found.model) == kRoleJason ? "Jason" : "Lucia");
        } else if (!g_partnerAuto) {
            LOG("companion found (%s)", modelRole(found.model) == kRoleJason ? "Jason" : "Lucia");
        }
        g_partnerAuto = true;
    } else if (g_partnerAuto || r < 0) {
        if (g_cand.ped) LOG(r < 0 ? "companion: more than one candidate; skipped" : "companion lost");
        g_cand = ProbeId{};
        g_probeReadable = false;
        g_probeFailures = 0;
        g_partnerAuto = false;
    }
    if (!g_cand.ped) return;
    if (!probeRead(g_cand, g_poA) || !probeRead(g_cand, g_poB) || memcmp(&g_poA, &g_poB, sizeof(g_poA)) != 0) {
        if (++g_probeFailures == 4) {
            VLOG("companion: outfit unreadable; candidate dropped");
            g_cand = ProbeId{};
            g_probeReadable = false;
            g_partnerAuto = false;
        }
        return;
    }
    g_probeFailures = 0;
    if (!g_probeReadable || memcmp(&g_poLast, &g_poB, sizeof(g_poB)) != 0) {
        VLOG("companion outfit: armor %u, jackets %u, pieces %u", g_poB.armorN, g_poB.jacketN, g_poB.total);
        g_poLast = g_poB;
        g_probeReadable = true;
    }
}

// The companion's own armor/jacket history, kept apart from the player's. The player's restore goes first.
void partnerRestoreTick(const Outfit& active) {
    if (!active.bodyValid || !g_probeReadable || g_probeFailures || !g_cand.ped ||
        !snapshot(g_pfA, g_cand.ped, active.ped) || !snapshot(g_pfB, g_cand.ped, active.ped) ||
        !sameOutfit(g_pfA, g_pfB) || !g_pfB.bodyValid || g_pfB.ecs != g_cand.ecs || g_pfB.model != g_cand.model ||
        g_pfB.body != g_cand.body) {
        resetPartnerHistory();
        return;
    }
    const Outfit& t = g_pfB;
    if (!g_histValid || memcmp(&g_histId, &g_cand, sizeof(g_cand)) != 0) {
        resetPartnerHistory();
        g_histValid = true;
        g_histId = g_cand;
    }
    if (g_anchor && g_observeUntil) {
        if (active.ped == g_anchor && t.ped == g_pend.ped) {
            observeRestore(t);
        } else {
            LOG("companion: stopped watching (characters changed)");
            g_observeUntil = 0;
        }
    }
    const uint32_t now = hasArmor(t) ? 1u : 0u;
    uint32_t n = 0;
    const Piece* outer = nullptr;
    for (uint32_t i = 0; i < t.n; ++i)
        if (isJacket(t.part[i].cat) && t.part[i].item) {
            outer = &t.part[i];
            ++n;
        }
    if (now) {
        if (!g_pPrevArmor) {
            g_pWaitUntil = 0;
            if (g_tick - g_pLastOuter > kRecentTicks) g_pSavedN = 0;
            LOG("companion: armor on; remembered %u outer piece(s)", g_pSavedN);
        }
    } else {
        if (g_pPrevArmor) {
            LOG("companion: armor off");
            if (g_pSavedN == 1 && !n) g_pWaitUntil = g_tick + kPartnerWaitTicks;
            else g_pSavedN = 0;
        }
        if (n) {
            g_pWaitUntil = 0;
            g_pSavedN = n;
            g_pLastOuter = g_tick;
            if (n == 1) g_pSaved = *outer;
        } else if (g_pWaitUntil) {
            if (g_tick >= g_pWaitUntil) {
                g_pWaitUntil = g_pSavedN = 0;
                LOG("companion: gave up waiting for a free restore slot");
            } else if (!g_retryUntil && !busy()) {
                restoreValidated(t, g_pSaved, &active);
                g_pWaitUntil = g_pSavedN = 0;
            }
        } else if (g_tick - g_pLastOuter > kRecentTicks) {
            g_pSavedN = 0;
        }
    }
    g_pPrevArmor = now;
}

// ---- the poll (every 0.5 s) -----------------------------------------------------------------------------------------
void poll() {
    ++g_tick;
    if (g_loading) {
        restoreStep();
        if (g_result != kResNone) finishJob();
    }
    if (!snapshot(g_a) || !snapshot(g_b) || !sameOutfit(g_a, g_b)) {
        if (g_observeUntil && g_tick >= g_observeUntil) {
            LOG("the jacket wasn't seen back on");
            g_observeUntil = 0;
        }
        resetPartnerHistory();
        g_retryUntil = 0;
        if (++g_invalid >= 4) {
            memset(&g_last, 0, sizeof(g_last));
            g_savedN = 0;
            g_invalid = 0;
        }
        return;
    }
    g_invalid = 0;
    if (!g_watching) {
        g_watching = true;
        LOG("outfit readable; watching (MetaPed slot %d)", g_slot);
    }
    if (g_restorePartner) partnerProbe(g_b);
    if (!g_anchor) observeRestore(g_b);
    if (!sameOutfit(g_last, g_b)) {
        detect(g_b);
    } else if (!hasArmor(g_b)) {
        for (uint32_t k = 0; k < g_b.n; ++k)
            if (isJacket(g_b.part[k].cat) && g_b.part[k].item) {
                g_lastOuterTick = g_tick;
                break;
            }
    }
    retryTick(g_b);
    if (g_restorePartner) partnerRestoreTick(g_b);
    if (g_anchor && g_observeUntil && g_tick >= g_observeUntil) {
        LOG("companion: the jacket wasn't seen back on");
        g_observeUntil = 0;
    }
}

void resetState() {
    g_tick = 0;
    g_clock = 0;
    g_watching = false;
    memset(&g_last, 0, sizeof(g_last));
    g_savedN = g_lastOuterTick = g_invalid = 0;
    g_savedPed = g_savedModel = 0;
    g_savedEcs = g_savedBody = 0;
    g_savedBodyValid = 0;
    g_pend = Pending{};
    g_anchor = g_anchorModel = 0;
    g_anchorEcs = g_anchorBody = g_autoRole = 0;
    g_loading = false;
    g_result = kResNone;
    g_polls = g_requests = g_observeUntil = 0;
    g_retryUntil = 0;
    g_probeActive = g_cand = ProbeId{};
    g_probeFailures = 0;
    g_probeReadable = g_partnerAuto = false;
    resetPartnerHistory();
}

// ---- the fix --------------------------------------------------------------------------------------------------------
bool start() {
    g_verbose = vf::iniBool(JR_ID, "VerboseLog", false);
    g_restorePartner = vf::iniBool(JR_ID, "RestorePartner", true);
    if (!vf::gameBase()) {
        LOG("not game build 1.0.2.1; off");
        return false;
    }
    bool ok = true;
    for (const Sig& s : kStartSigs)
        if (!vf::bytesAre(s.rva, s.bytes, s.n)) {
            LOG("%s at +%08llX doesn't match", s.name, static_cast<unsigned long long>(s.rva));
            ok = false;
        }
    if (!ok) return false;
    g_slot = decodeSlot();
    if (g_slot < 0) {
        LOG("couldn't decode the MetaPed component slot");
        return false;
    }
    resetState();
    g_running = true;
    LOG("ready (MetaPed slot %d, companion restore %s)", g_slot, g_restorePartner ? "on" : "off");
    return true;
}

void tick(double dt) {
    if (!g_running) return;
    g_clock += dt;
    if (g_clock < kPollSeconds) return;
    g_clock = g_clock >= 2 * kPollSeconds ? 0 : g_clock - kPollSeconds;
    poll();
}

void stop() {
    if (!g_running) return;
    g_running = false;
    if (g_loading) LOG("stopped during a restore; it was dropped");
    resetState();
}

}  // namespace
}  // namespace jr

VF_FIX(JacketRestore) = {
    JR_ID,
    "Jacket restore",
    "Puts your jacket back on when you take body armor off (Jason, Lucia and the companion).",
    "0.1.0",
    true,
    "; Also restore the companion's jacket (Jason or Lucia, when they're with you) (1), or only yours (0).\r\n"
    "RestorePartner=1\r\n"
    "; Log every outfit change and the pieces in it (1), or only what happened (0).\r\n"
    "VerboseLog=0\r\n",
    jr::start,
    jr::tick,
    jr::stop,
};
