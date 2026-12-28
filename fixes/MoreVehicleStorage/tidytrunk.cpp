// More Vehicle Storage: tidy the loot bags in a trunk.
//
// Stand behind your car (trunk open or closed) and the game's own A prompt offers "Tidy bags": the loot in that trunk is
// packed into as few bags as possible. While nothing can be freed the prompt is dark and says "Nothing to tidy" (or is
// not there, TidyShowNothing=0). With TidyAuto=1 the same happens by itself for every trunk when it is turned on and when
// the game starts, and for a trunk you put a bag into. Hold RB and tap D-pad down twice to turn the automatic on and off.
// Bags you carry are never touched, loot is never moved between cars, and nothing is moved unless a bag is freed.
//
// Ported (MIT) from Smart Trunk 1.1.0 by jnsdias (https://github.com/jnsdias/smart-trunk, MIT): its VISE Luau script
// (scripts/smart_trunk.luau, scripts/lib/smart_trunk_core.luau) with the C++ shapes of its Kerosene build
// (kerosene/src/core.h, smart_trunk.cpp): the loot size table, the planner, the watcher, the inventory walk and its
// checks, the current-car cards, the learned car-to-trunk map, the prompt rules, the movement, the shortcut and every
// constant. Its inventory layout and loot sizes come from Merge Da Bags by NaveeleaL (MIT).
// Here the natives are called by the names VISE resolves, the prompt is VISE's Game UI prompt, the cards are read with
// vf::readMem from vf::gameBase(), and the options live in [MoreVehicleStorage] of the ini.
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "mvs.h"
#include "vise_gameui.h"

namespace mvs {
namespace {
using vf::Entity;
using vf::Native;

void tlog(const char* fmt, ...) {
    char text[600];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    vf::log(MVS_ID, "tidy: %s", text);
}

// ==== the planner (Smart Trunk's core: logic only, no game calls) ==================================================
struct Guid {
    uint32_t v[4] = {};
    bool empty() const { return !(v[0] | v[1] | v[2] | v[3]); }
    bool operator==(const Guid& o) const { return v[0] == o.v[0] && v[1] == o.v[1] && v[2] == o.v[2] && v[3] == o.v[3]; }
    bool operator!=(const Guid& o) const { return !(*this == o); }
    bool operator<(const Guid& o) const {
        return std::tie(v[0], v[1], v[2], v[3]) < std::tie(o.v[0], o.v[1], o.v[2], o.v[3]);
    }
};
std::string hex(const Guid& g) {
    char t[40];
    snprintf(t, sizeof(t), "%08X-%08X-%08X-%08X", g.v[0], g.v[1], g.v[2], g.v[3]);
    return t;
}
bool parseGuid(const char* s, Guid& out) {
    unsigned a, b, c, d;
    if (sscanf(s, "%8X-%8X-%8X-%8X", &a, &b, &c, &d) != 4) return false;
    out.v[0] = a;
    out.v[1] = b;
    out.v[2] = c;
    out.v[3] = d;
    return !out.empty();
}

struct Stack {
    Guid guid;
    uint32_t item = 0;
    int64_t quantity = 0;
};
struct Bag {
    Guid id;
    Guid place;  // what the bag lies in (one trunk or one character): only bags in the same place are merged
    uint32_t item = 0;
    bool trunk = false;    // in a car
    bool partial = false;  // not everything in it could be read, so its fill isn't known
    std::vector<Stack> stacks;
};
struct Move {
    int from, stack, to;  // indexes into the bag list given to plan(), and into the bag's stacks
    int64_t n;
};

enum Kind { kMoney, kNarcotics, kJewelry, kOther, kKinds };
// The share of a bag one unit takes. The game doesn't refuse too much loot, so it has to be counted here. Measured by
// NaveeleaL (Merge Da Bags). Loot with size 0 or not listed is never moved.
struct Loot {
    uint32_t item;
    double size;
    Kind kind;
    const char* name;
};
constexpr Loot kLoot[] = {
    {0x8F9D8CFA, 0.08, kNarcotics, "Pills"},
    {0xBEFB879F, 0.08, kNarcotics, "Weed"},
    {0x961EDE90, 0.019, kJewelry, "Jewelry"},
    {0xF0C21B48, 0.019, kJewelry, "Precious Jewelry"},
    {0x8F07F1C7, 0.019, kJewelry, "Imitation Jewelry"},
    {0xC7E59BAC, 0.03, kJewelry, "Jewelry #2"},
    {0xE60D02F5, 0.125, kNarcotics, "Cocaine"},
    {0xC4068DE5, 0.0625, kNarcotics, "Half Brick Cocaine"},
    {0x446B2FFD, 0.08, kNarcotics, "Crystal"},
    {0xED5FEE9F, 0.08, kNarcotics, "Ecstasy"},
    {0x0E75D177, 0.05, kMoney, "Marked Bills"},
    {0x20B875FC, 0.1, kMoney, "Marked Bills #2"},
    {0x38AA25DF, 0.05, kMoney, "Marked Bills #3"},
    {0x4D394EFD, 0.05, kMoney, "Marked Bills #4"},
    {0xFAEF2A6A, 0.05, kMoney, "Marked Bills #5"},
    {0x2344AD8C, 0.05, kNarcotics, "Purple Dank"},
    // Not measured: the biggest size seen, so a bag ends up too empty rather than too full.
    {0xD298FD10, 0.125, kNarcotics, "Skimmed Brick of Cocaine"},
    {0xF7E34C21, 0.125, kNarcotics, "Molly"},
    {0x849EFA14, 0.125, kNarcotics, "Shrooms"},
    {0x1447376B, 0.125, kNarcotics, "Acid"},
    {0xB86E6A13, 0.125, kNarcotics, "Anabolics"},
    // Size not known: never moved.
    {0xB705AF17, 0, kJewelry, "Gems"},
    {0xB6FB86ED, 0, kJewelry, "Gold"},
    {0x661B9048, 0, kMoney, "Cash Stacks"},
};
const Loot* lootOf(uint32_t item) {
    for (const Loot& l : kLoot)
        if (l.item == item) return &l;
    return nullptr;
}
double sizeOf(uint32_t item) {
    const Loot* l = lootOf(item);
    return l ? l->size : 0;
}
Kind kindOf(uint32_t item) {
    const Loot* l = lootOf(item);
    return l ? l->kind : kOther;
}
std::string nameOf(uint32_t item) {
    if (const Loot* l = lootOf(item)) return l->name;
    char t[16];
    snprintf(t, sizeof(t), "%08X", item);
    return t;
}

constexpr double kEps = 0.000001;

// 0..1 (more if the game overfilled it), or -1 when it isn't known.
double fillOf(const Bag& bag) {
    if (bag.partial) return -1;
    double sum = 0;
    for (const Stack& s : bag.stacks) {
        const double size = sizeOf(s.item);
        if (size <= 0) return -1;
        sum += size * double(s.quantity);
    }
    return sum;
}

using Totals = std::map<uint32_t, int64_t>;  // item -> units, over all bags
Totals totalsOf(const std::vector<Bag>& bags) {
    Totals sum;
    for (const Bag& b : bags)
        for (const Stack& s : b.stacks) sum[s.item] += s.quantity;
    return sum;
}

// How kinds of loot may be put together: never, only when that empties a bag, or always.
enum Mixing { kNever, kToEmpty, kAlways };

struct Fill {
    int bag = 0;
    std::vector<int64_t> left;
    std::vector<int> order;  // its stacks, in the order they are poured out
    int64_t kinds[kKinds] = {};
    int64_t units = 0;
    bool known = false;
    double fill = 0;
};
struct Outcome {
    std::vector<Move> moves;
    int freed = 0, mixed = 0;
    double packed = 0;
};

std::vector<Fill> fills(const std::vector<Bag>& bags, const std::vector<int>& order, bool bigFirst) {
    std::vector<Fill> out;
    for (int i : order) {
        Fill f;
        f.bag = i;
        const std::vector<Stack>& st = bags[i].stacks;
        for (size_t s = 0; s < st.size(); ++s) {
            f.left.push_back(st[s].quantity);
            f.order.push_back(int(s));
            f.units += st[s].quantity;
            f.kinds[kindOf(st[s].item)] += st[s].quantity;
        }
        if (bigFirst)
            std::stable_sort(f.order.begin(), f.order.end(),
                             [&](int x, int y) { return sizeOf(st[x].item) > sizeOf(st[y].item); });
        const double now = fillOf(bags[i]);
        f.known = now >= 0;
        f.fill = f.known ? now : 0;
        out.push_back(std::move(f));
    }
    return out;
}

void score(const std::vector<Bag>& bags, const std::vector<Fill>& state, Outcome& r) {
    for (const Fill& f : state) {
        if (f.units == 0 && !bags[f.bag].partial) ++r.freed;
        int kinds = 0;
        for (int64_t u : f.kinds) kinds += u > 0 ? 1 : 0;
        r.mixed += std::max(kinds - 1, 0);
        r.packed += f.fill * f.fill;
    }
}

void pour(const std::vector<Bag>& bags, Fill& into, Fill& from, std::vector<Move>& moves, bool sameKind) {
    for (int s : from.order) {
        const Stack& st = bags[from.bag].stacks[s];
        const double size = sizeOf(st.item);
        const Kind kind = kindOf(st.item);
        if (size <= 0 || from.left[s] <= 0 || (sameKind && into.kinds[kind] <= 0)) continue;
        const double room = std::floor((1 - into.fill) / size + kEps);
        const int64_t n = room < double(from.left[s]) ? int64_t(room) : from.left[s];
        if (n <= 0) continue;
        moves.push_back({from.bag, s, into.bag, n});
        from.left[s] -= n;
        from.units -= n;
        from.kinds[kind] -= n;
        into.units += n;
        into.kinds[kind] += n;
        into.fill += double(n) * size;
        if (from.known) from.fill -= double(n) * size;
    }
}

// Fills the bags in the given order, each from the bags after it. A filled bag is never emptied again, so the moves can
// be carried out one by one without a bag ever getting too full.
Outcome simulate(const std::vector<Bag>& bags, const std::vector<int>& order, bool backwards, bool bigFirst,
                 Mixing mixing) {
    std::vector<Fill> state = fills(bags, order, bigFirst);
    Outcome r;
    const int count = int(state.size());
    for (int to = 0; to < count - 1; ++to) {
        Fill& into = state[to];
        if (!into.known || into.units <= 0) continue;  // the game removes empty bags: never a target
        const int first = backwards ? count - 1 : to + 1, end = backwards ? to : count, dir = backwards ? -1 : 1;
        for (int from = first; from != end; from += dir) pour(bags, into, state[from], r.moves, true);
        if (mixing == kNever) continue;
        for (int from = first; from != end; from += dir)
            if (mixing == kAlways || (state[from].known && into.fill + state[from].fill <= 1 + kEps))
                pour(bags, into, state[from], r.moves, false);
    }
    score(bags, state, r);
    return r;
}

bool better(const Outcome& a, const Outcome& b) {
    if (a.freed != b.freed) return a.freed > b.freed;
    if (a.mixed != b.mixed) return a.mixed < b.mixed;
    if (std::fabs(a.packed - b.packed) > kEps) return a.packed > b.packed;  // few full bags over many half-full ones
    return a.moves.size() < b.moves.size();
}

void permute(std::vector<int>& list, int n, std::vector<std::vector<int>>& out) {
    if (n <= 1) {
        out.push_back(list);
        return;
    }
    for (int i = 0; i < n; ++i) {
        std::swap(list[i], list[n - 1]);
        permute(list, n - 1, out);
        std::swap(list[i], list[n - 1]);
    }
}

Outcome planGroup(const std::vector<Bag>& bags, const std::vector<int>& group, bool apart) {
    std::vector<int> sorted = group;
    std::stable_sort(sorted.begin(), sorted.end(), [&](int x, int y) { return fillOf(bags[x]) > fillOf(bags[y]); });
    std::vector<std::vector<int>> orders;
    if (sorted.size() <= 4) {  // every order is tried
        permute(sorted, int(sorted.size()), orders);
    } else {
        orders.push_back(sorted);
        for (size_t i = 1; i < sorted.size(); ++i) {  // each bag once as the first to be filled
            std::vector<int> o = sorted;
            std::rotate(o.begin(), o.begin() + i, o.begin() + i + 1);
            orders.push_back(std::move(o));
        }
    }
    Outcome asIs;
    score(bags, fills(bags, group, false), asIs);
    Outcome best = asIs;
    for (const std::vector<int>& o : orders)
        for (bool backwards : {true, false})
            for (bool bigFirst : {false, true})
                for (Mixing mixing : {kNever, kToEmpty, kAlways}) {
                    if (apart && mixing != kNever) break;
                    Outcome r = simulate(bags, o, backwards, bigFirst, mixing);
                    if (better(r, best)) best = std::move(r);
                }
    return best.freed > asIs.freed ? best : asIs;  // loot only moves when that frees a bag
}

struct Plan {
    std::vector<Move> moves;
    int freed = 0;
    std::string unknown;  // the name of loot that was left alone, or empty
};

// Moves for all places, or only those in `places`. With `apart` no kind goes in with another. First as few bags as
// possible, then as little mixing as possible, then full bags. No moves when no bag is freed.
Plan plan(const std::vector<Bag>& bags, const std::set<Guid>* places, bool apart) {
    std::vector<std::vector<int>> groups;
    std::map<Guid, size_t> byPlace;
    for (size_t i = 0; i < bags.size(); ++i) {
        const auto added = byPlace.try_emplace(bags[i].place, groups.size());
        if (added.second) groups.emplace_back();
        groups[added.first->second].push_back(int(i));
    }
    Plan out;
    for (const std::vector<int>& group : groups) {
        if (group.size() < 2 || (places && !places->count(bags[group[0]].place))) continue;
        for (int i : group)
            for (const Stack& s : bags[i].stacks)
                if (sizeOf(s.item) <= 0) out.unknown = nameOf(s.item);
        const Outcome r = planGroup(bags, group, apart);
        out.moves.insert(out.moves.end(), r.moves.begin(), r.moves.end());
        out.freed += r.freed;
    }
    return out;
}

// Notices a trunk not seen before, and a bag put into one. A trunk is reported once it looked the same twice in a row,
// so nothing moves while bags are still going in or a save is still loading.
class Watcher {
    using Parts = std::vector<std::tuple<Guid, uint32_t, int64_t>>;
    struct Trunk {
        std::set<Guid> ids;
        int count = 0;
        Parts parts;
    };
    using Trunks = std::map<Guid, Trunk>;
    std::map<Guid, std::set<Guid>> known_;
    std::map<Guid, Parts> pending_;

    static Trunks trunksOf(const std::vector<Bag>& bags) {
        Trunks out;
        for (const Bag& b : bags) {
            if (!b.trunk) continue;
            Trunk& t = out[b.place];
            t.ids.insert(b.id);
            ++t.count;
            for (const Stack& s : b.stacks) t.parts.emplace_back(b.id, s.item, s.quantity);
        }
        for (auto& kv : out) std::sort(kv.second.parts.begin(), kv.second.parts.end());
        return out;
    }
    void remember(const Trunks& now) {
        for (auto& kv : known_) kv.second.clear();  // an emptied trunk stays known, so the next bags in it count as new
        for (const auto& kv : now) known_[kv.first] = kv.second.ids;
    }

public:
    void reset() {
        known_.clear();
        pending_.clear();
    }
    void accept(const std::vector<Bag>& bags) {
        pending_.clear();
        remember(trunksOf(bags));
    }
    std::set<Guid> observe(const std::vector<Bag>& bags) {
        const Trunks now = trunksOf(bags);
        std::set<Guid> ready;
        for (auto p = pending_.begin(); p != pending_.end();) {
            const auto t = now.find(p->first);
            if (t == now.end() || t->second.count < 2) {
                p = pending_.erase(p);
            } else if (t->second.parts == p->second) {
                ready.insert(p->first);
                p = pending_.erase(p);
            } else {
                p->second = t->second.parts;
                ++p;
            }
        }
        for (const auto& kv : now) {
            if (kv.second.count < 2 || ready.count(kv.first)) continue;
            const auto before = known_.find(kv.first);
            for (const Guid& id : kv.second.ids)
                if (before == known_.end() || !before->second.count(id)) {
                    pending_[kv.first] = kv.second.parts;
                    break;
                }
        }
        remember(now);
        return ready;
    }
};

// ==== constants =====================================================================================================
constexpr double kTapTime = 0.5;           // seconds at most between the two taps of the shortcut
constexpr double kWatchEvery = 2;          // seconds between two looks into the trunks
constexpr double kFirstLookAfter = 0.3;    // the prompt waits for the first look
constexpr double kFindCarsEvery = 30;      // until the cars are searched again, when none were found
constexpr double kTrunkCheckEvery = 0.2;   // between two looks at where the player stands
constexpr double kBehindFor = 0.5;         // behind the car this long before the prompt shows (not when passing by)
constexpr double kWaitAfterMove = 0.4;     // the game works a transfer off in a queue
constexpr double kWaitBeforeCheck = 1.5;
constexpr float kLidOpen = 0.3f;           // of 1; with a big spoiler the lid doesn't open all the way
constexpr char kGestureDict[] = "gameplay@interaction_prop@veh_storage@car_sedan@outfit_swap@default@stand@2h@mid";
constexpr uint32_t kGestureClip = 0x4297EC12;
constexpr double kGestureLength = 1.9;
constexpr double kGestureMax = 12;  // seconds, whatever happens
constexpr int kReadsPerTick = 150;
constexpr int kReadsPerTickWatch = 40;
constexpr int kMaxRecords = 40000;
constexpr int kMaxDepth = 10;
constexpr uint32_t kMaxStacks = 64;
constexpr size_t kMaxUsed = 8;

// The game's inventory
constexpr uint32_t kSlotsCharacter[] = {0xD07C7F8D, 0xDEA71BFA};  // Jason, Lucia
constexpr uint32_t kItemCharacter = 0x4F31C2D3;
constexpr uint32_t kItemWardrobe = 0x350BCC77;  // thousands of clothes, never searched
constexpr uint32_t kItemCarried = 0xADD53A2D;
constexpr uint32_t kItemCars = 0x87C367A9;
constexpr uint32_t kSlotLoot = 0xE2F17C38;
constexpr uint32_t kSlotTrunk = 0x23C538BE;

// The game's cards of the current cars, one per character (the ones its Scooter Bros app shows), in 1.0.2.1.
constexpr uint64_t kCardsAt = 0x98C17E0;
constexpr uint64_t kCardsWay[] = {0x28, 0x60, 0x8};
constexpr int kCardCar = 0xB8, kCardHandle = 0xF8;
constexpr int kCardsPerTick = 16;
constexpr int kCardsGiveUp = 60;  // failed reads in a row before going by the cars used instead

// Words
constexpr char kTitle[] = "Trunk";
constexpr char kPromptBright[] = "Tidy bags";
constexpr char kPromptDark[] = "Nothing to tidy";
constexpr char kSayMerged[] = "Loot packed - bags freed: %d";
constexpr char kSayPartial[] = "Loot packed - bags freed: %d. Left alone (size unknown): %s";
constexpr char kSayStopped[] = "Stopped early, no loot lost";
constexpr char kSayChanged[] = "Loot amount changed! Check your bags before saving.";
constexpr char kSayFailed[] = "Bags could not be read";
constexpr char kSayAutoOn[] = "Automatic trunk tidying: ON";
constexpr char kSayAutoOff[] = "Automatic trunk tidying: OFF";
constexpr char kSayFault[] = "Error, trunk tidying is off. Details in the log";

// ==== natives, resolved by name through VISE (the hash if VISE doesn't know the name) =============================
enum Group { kNeeded, kForPrompt, kForMovement, kOptional };
enum Nat {
    kOnFoot, kCoords, kOffset, kModel, kLastVeh, kInvId, kInvGuid, kInvItem, kInvChild, kInvMove, kPromptEnabled,
    kDoorCount, kDoorAngle, kAnimLoaded, kAnimRequest, kAnimRemove, kAnimPlay, kAnimStop, kNatCount
};
struct NatDef {
    const char* name;
    uint64_t hash;
    Group group;
};
const NatDef kNats[kNatCount] = {
    {"PED::IS_PED_ON_FOOT", 0x4C80A64DFE011982ull, kForPrompt},
    {"ENTITY::GET_ENTITY_COORDS", 0x6C660BB25792A0F9ull, kForPrompt},
    {"ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS", 0x4F1ED7B7E7660CD7ull, kForPrompt},
    {"ENTITY::GET_ENTITY_MODEL", 0x6DEF2C9A2589560Cull, kForPrompt},
    {"PLAYER::GET_PLAYERS_LAST_VEHICLE", 0xF4F4E615D069188Dull, kForPrompt},
    {"INVENTORY::_INVENTORY_GET_INVENTORY_ID_FROM_PED", 0x5C09919CEC2DCB5Dull, kNeeded},
    {"INVENTORY::INVENTORY_GET_GUID_FROM_ITEMID", 0xE7A37576779202C1ull, kNeeded},
    {"INVENTORY::INVENTORY_GET_INVENTORY_ITEM", 0x3B546F7668FF1710ull, kNeeded},
    {"INVENTORY::_INVENTORY_GET_INVENTORY_ITEM_CHILD", 0xD4C7C4BB3265B7A0ull, kNeeded},
    {"INVENTORY::_INVENTORY_TRANSFER_ITEM", 0x7145869C1D7EF209ull, kNeeded},
    {"HUD::_UI_PROMPT_SET_ENABLED", 0xC59CF2DE75F04B2Full, kForPrompt},
    {"VEHICLE::GET_NUMBER_OF_VEHICLE_DOORS", 0x187C68171888220Cull, kOptional},
    {"VEHICLE::GET_VEHICLE_DOOR_ANGLE_RATIO", 0x098A5D55219FEBD4ull, kForMovement},
    {"STREAMING::HAS_ANIM_DICT_LOADED", 0xFF64BF35D8009017ull, kForMovement},
    {"STREAMING::REQUEST_ANIM_DICT", 0xCDE06B4B579D5D52ull, kForMovement},
    {"STREAMING::REMOVE_ANIM_DICT", 0xAC5CC2B9B89CEBAFull, kForMovement},
    {"TASK::PLAY_ENTITY_SCRIPTED_ANIM", 0xB818030E885E113Aull, kForMovement},
    {"TASK::STOP_ANIM_TASK", 0x2BF15FF56800C95Eull, kForMovement},
};
uint64_t g_nat[kNatCount] = {};

void resolveNatives() {
    const vise_host_api_v1* h = vf::host();
    const bool byName = h && h->size >= offsetof(vise_host_api_v1, resolve_native_name) + sizeof(h->resolve_native_name) &&
                        h->resolve_native_name;
    for (int i = 0; i < kNatCount; ++i) {
        uint64_t id = 0;
        if (byName) {
            vise_str_view_t name{kNats[i].name, strlen(kNats[i].name)};
            if (h->resolve_native_name(h->ctx, name, &id) != VISE_OK) id = 0;
        }
        if (!id) {
            id = kNats[i].hash;
            if (byName) tlog("VISE doesn't know %s, calling it by its hash", kNats[i].name);
        }
        g_nat[i] = id;
    }
}

constexpr uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (; *s; ++s) {
        char c = *s;
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
        h += uint8_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

struct V3 {
    float x = 0, y = 0, z = 0;
};
uint64_t fbits(float f) {
    uint32_t b;
    memcpy(&b, &f, 4);
    return b;
}
float bitsf(uint64_t v) {
    const uint32_t b = uint32_t(v);
    float f;
    memcpy(&f, &b, 4);
    return f;
}
// A vector takes two cells: x and y in the first, z in the second.
Native& withVec(Native& n, const V3& v) { return n.arg(fbits(v.x) | (fbits(v.y) << 32)).arg(fbits(v.z)); }
V3 vecOf(const Native& n) { return V3{bitsf(n.ret(0)), bitsf(n.ret(0) >> 32), bitsf(n.ret(1))}; }
uint64_t ptr(const void* p) { return uint64_t(reinterpret_cast<uintptr_t>(p)); }

// ==== state =========================================================================================================
struct Record {
    Guid guid, parent;
    uint32_t item = 0, slot = 0, kids = 0;
    int64_t quantity = 0;
};
enum class Mode { kWatch, kAuto, kCheck };  // a look into the trunks, one before tidying, one after it
struct Level {
    Record r;
    uint32_t next = 0;
    int depth = 0;
    bool cars = false, bag = false;
};
struct Found {
    Guid guid;
    int depth = 0;
};
struct Search {
    Mode mode = Mode::kWatch;
    bool allTrunks = false;
    std::set<Guid> places;
    int inv = 0;
    std::vector<Level> stack;
    bool whole = false;
    std::vector<Found> cars;
    std::map<Guid, Guid> trunks;
    std::vector<Bag> found;
    int read = 0;
};
struct Work {
    int inv = 0;
    std::vector<Bag> bags;
    Plan moves;
    Totals totals;
    size_t next = 0;
    double wait = 0;
    bool stopped = false, checkedTwice = false;
};
struct Card {
    Entity car;
    Guid id;
};
enum class Cards { kUnknown, kList, kFailed };

struct State {
    bool running = false, inTick = false;
    bool fault = false;       // something about the inventory or a native is wrong: off until the game restarts
    bool promptOff = false;   // only the prompt is off
    bool gestureOff = false;  // only the movement is off
    bool automatic = false;

    bool searching = false, working = false;
    Search search;
    Work work;
    std::vector<Found> cars;  // where the cars are in the inventory, so a look into the trunks doesn't search everything
    bool carsKnown = false;
    int lastInv = 0;
    Watcher watcher;
    double watchTimer = 0;
    bool tidyAllTrunks = false;  // the automatic was just turned on: every trunk is due once

    bool haveSnapshot = false;
    std::vector<Bag> snapshot;  // the bags as last seen
    int snapshotVisit = -1;
    std::map<Guid, Guid> trunks;  // every trunk of the player's cars that are out (empty ones too) -> its car record
    std::map<Guid, bool> untidy;  // trunks of the snapshot already worked out

    Cards cardsState = Cards::kUnknown;
    std::vector<Card> cards;  // the current cars of both characters, as the game knows them
    Entity car;               // the car the player stands behind, or else the one last there
    Guid carId;
    Entity lastCar;           // the car the player is in or last sat in
    std::vector<Entity> used;  // cars used since the start, newest first
    std::map<uint32_t, Guid> learned;  // car model -> its trunk (an empty Guid: two cars of that model)
    std::vector<std::pair<Entity, Guid>> carTrunk;  // the same for the very cars used since the start
    int visit = 0;                                  // counts up whenever the player walks up to a car
    Entity doorsCar;
    bool doors = true;

    uint32_t prompt = 0;
    Guid promptPlace;
    const char* promptText = nullptr;
    bool promptBright = false;
    int promptTries = 0;
    double promptTimer = 0, behindFor = 0;
    bool atTrunk = false;
    std::string lastReason;

    bool gesture = false;
    Entity gesturePed;
    double gestureTime = 0, gestureFinish = 0;

    double tapLeft = 0;
    bool downWas = false;
};
State g;

// ==== calling the game ==============================================================================================
void hidePrompt();

void say(const std::string& text) {
    tlog("%s", text.c_str());
    // The game cuts a notice after two short lines, so a longer text gets several.
    std::vector<std::string> parts(1);
    for (size_t at = 0; at <= text.size();) {
        size_t end = text.find(' ', at);
        if (end == std::string::npos) end = text.size();
        const std::string word = text.substr(at, end - at);
        at = end + 1;
        if (word.empty()) continue;
        std::string& last = parts.back();
        int letters = 0;  // not bytes
        for (char c : last + word) letters += (static_cast<unsigned char>(c) & 0xC0) != 0x80 ? 1 : 0;
        if (last.empty())
            last = word;
        else if (letters > 50)
            parts.push_back(word);
        else
            last += " " + word;
    }
    vf::GameUi ui;
    if (!vf::gameUi(ui) || !VF_UI_HAS(ui, notice_show)) return;
    for (const std::string& part : parts)
        for (int32_t kind : {4, 1, vf::kNoticeTip}) {  // card, toast, tip
            uint32_t id = 0;
            if (ui.notice_show(ui.ctx, kind, kTitle, part.c_str(), 0, 6.0f, nullptr, 0, &id) == VISE_OK && id) break;
        }
}

void disable(const char* why) {
    if (g.fault) return;
    g.fault = true;
    g.searching = g.working = false;
    tlog("off until the game restarts: %s", why);
    hidePrompt();
    say(kSayFault);
}

// After the first failure nothing of that group is called again: a native that failed can leave the game's locks held.
bool call(Native& n, Nat which) {
    const Group grp = kNats[which].group;
    if (g.fault || (grp == kForPrompt && g.promptOff) || (grp == kForMovement && g.gestureOff)) return false;
    if (n.call(g_nat[which])) return true;
    char why[160];
    snprintf(why, sizeof(why), "%s failed", kNats[which].name);
    if (grp == kNeeded) {
        disable(why);
    } else if (grp == kForPrompt) {
        g.promptOff = true;
        tlog("prompt off: %s", why);
        hidePrompt();
    } else if (grp == kForMovement) {
        g.gestureOff = true;
        tlog("movement off: %s", why);
    }
    return false;
}

bool valid(const Entity& e) { return e.valid() && vf::exists(e); }

bool coords(const Entity& e, V3& out) {
    Native n;
    n.arg(e).arg(true);
    if (!call(n, kCoords)) return false;
    out = vecOf(n);
    return true;
}
bool offset(const Entity& e, const V3& local, V3& out) {
    Native n;
    withVec(n.arg(e), local);
    if (!call(n, kOffset)) return false;
    out = vecOf(n);
    return true;
}
uint32_t modelOf(const Entity& e) {
    Native n;
    n.arg(e);
    return call(n, kModel) ? uint32_t(n.ret()) : 0;
}

// ---- inventory records ---------------------------------------------------------------------------------------------
struct alignas(16) RecordBuf {
    uint8_t b[256] = {};
};
struct alignas(16) GuidBuf {
    Guid id;
    uint64_t rest[2] = {};
};
uint32_t u32At(const uint8_t* b, int at) {
    uint32_t v;
    memcpy(&v, b + at, 4);
    return v;
}
// A record: +0x00 GUID, +0x10 item, +0x14 parent GUID, +0x24 slot, +0x30 quantity (64-bit), +0x38 children.
Record parse(const RecordBuf& rb) {
    Record r;
    memcpy(r.guid.v, rb.b, 16);
    r.item = u32At(rb.b, 0x10);
    memcpy(r.parent.v, rb.b + 0x14, 16);
    r.slot = u32At(rb.b, 0x24);
    memcpy(&r.quantity, rb.b + 0x30, 8);
    r.kids = std::min(u32At(rb.b, 0x38), 8192u);
    return r;
}

bool readRecord(int inv, const Guid& id, Record& out) {
    GuidBuf gb;
    gb.id = id;
    RecordBuf rb;
    Native n;
    n.arg(inv).arg(ptr(&gb)).arg(ptr(&rb)).arg(false);
    if (!call(n, kInvItem) || !n.retBool()) return false;
    out = parse(rb);
    return true;
}

bool readChild(int inv, const Guid& id, uint32_t index, Record& out) {
    GuidBuf gb;
    gb.id = id;
    RecordBuf rb;
    Native n;
    n.arg(inv).arg(ptr(&gb)).arg(int(index)).arg(ptr(&rb));
    if (!call(n, kInvChild) || !n.retBool()) return false;
    out = parse(rb);
    return !out.guid.empty();
}

int currentInventory() {  // 0 if there's none
    const Entity ped = vf::playerPed();
    if (g.fault || !ped.valid()) return 0;
    Native n;
    n.arg(ped);
    if (!call(n, kInvId)) return 0;
    const int inv = n.retInt();
    return inv == -1 ? 0 : inv;
}

bool findRoot(int inv, Record& root) {
    bool found = false;
    for (uint32_t slot : kSlotsCharacter) {
        if (found) break;
        GuidBuf none, out;
        Native n;
        n.arg(inv).arg(ptr(&none)).arg(unsigned(kItemCharacter)).arg(unsigned(slot)).arg(ptr(&out));
        if (call(n, kInvGuid) && n.retBool() && !out.id.empty()) found = readRecord(inv, out.id, root);
        if (g.fault) return false;
    }
    for (int i = 0; found && i < 16 && !root.parent.empty(); ++i) {
        const Guid up = root.parent;
        found = readRecord(inv, up, root);
    }
    return found && !g.fault;
}

// ==== the search ====================================================================================================
// Starts at the cars found earlier, or empty when they aren't there any more.
std::vector<Level> carsStack(int inv) {
    std::vector<Level> stack;
    for (const Found& c : g.cars) {
        Level lv;
        if (!readRecord(inv, c.guid, lv.r) || lv.r.item != kItemCars) return {};
        lv.depth = c.depth;
        lv.cars = true;
        stack.push_back(lv);
    }
    return stack;
}

bool startSearch(Mode mode, bool allTrunks = false, const std::set<Guid>& places = {}) {
    if (g.fault) {
        if (mode != Mode::kWatch) say(kSayFault);
        return false;
    }
    const int inv = currentInventory();
    if (inv != g.lastInv) {  // a loading screen, another save or another character
        g.lastInv = inv;
        g.carsKnown = g.haveSnapshot = false;
        g.cars.clear();
        g.snapshot.clear();
        g.watcher.reset();
    }
    if (!inv) return false;
    Search s;
    s.mode = mode;
    s.allTrunks = allTrunks;
    s.places = places;
    s.inv = inv;
    if (mode == Mode::kWatch) s.stack = carsStack(inv);
    if (g.fault) return false;
    s.whole = s.stack.empty();
    if (s.whole) {
        Level root;
        if (!findRoot(inv, root.r)) {
            if (mode != Mode::kWatch && !g.fault) say(kSayFailed);
            return false;
        }
        s.stack.push_back(root);
    }
    g.search = std::move(s);
    g.searching = true;
    return true;
}

bool readBag(int inv, const Record& r, bool trunk, Bag& bag) {
    bag.id = r.guid;
    bag.place = r.parent;
    bag.item = r.item;
    bag.trunk = trunk;
    bag.partial = r.kids > kMaxStacks;
    for (uint32_t i = 0; i < std::min(r.kids, kMaxStacks); ++i) {
        Record loot;
        const bool got = readChild(inv, r.guid, i, loot);
        if (g.fault) return false;
        if (!got || loot.slot != kSlotLoot) continue;
        // Loot that doesn't name its own bag as parent: the records aren't laid out as in 1.0.2.1, so nothing in them
        // can be trusted.
        if (loot.parent != r.guid) {
            disable("the inventory isn't laid out as in game version 1.0.2.1");
            return false;
        }
        bag.stacks.push_back({loot.guid, loot.item, loot.quantity});
    }
    return true;
}

void check(const std::vector<Bag>& found) {
    Work& w = g.work;
    const Totals now = totalsOf(found);
    if (now != w.totals && !w.checkedTwice) {  // the game may still be working off the last transfer
        w.checkedTwice = true;
        w.wait = kWaitBeforeCheck;
        return;
    }
    g.working = false;
    g.watcher.accept(found);
    if (now != w.totals) {
        for (const auto& kv : w.totals) {
            const auto at = now.find(kv.first);
            const long long left = at == now.end() ? 0 : (long long)at->second;
            if (left != kv.second) tlog("%s: %lld before, %lld now", nameOf(kv.first).c_str(), (long long)kv.second, left);
        }
        say(kSayChanged);
        return;
    }
    const int freed = int(w.bags.size()) - int(found.size());
    char text[256];
    if (w.stopped)
        snprintf(text, sizeof(text), "%s", kSayStopped);
    else if (!w.moves.unknown.empty())
        snprintf(text, sizeof(text), kSayPartial, freed, w.moves.unknown.c_str());
    else
        snprintf(text, sizeof(text), kSayMerged, freed);
    say(text);
}

void makePlan(Search& done) {
    if (done.allTrunks)
        for (const Bag& b : done.found)
            if (b.trunk) done.places.insert(b.place);
    Plan p = plan(done.found, &done.places, !cfg().tidyMix);
    if (p.moves.empty()) {
        g.watcher.accept(done.found);
        tlog("trunk checked, nothing to move%s%s", p.unknown.empty() ? "" : ", size unknown: ", p.unknown.c_str());
        return;
    }
    tlog("moving loot: %d move(s)", int(p.moves.size()));
    Work w;
    w.inv = done.inv;
    w.totals = totalsOf(done.found);
    w.bags = done.found;
    w.moves = std::move(p);
    g.work = std::move(w);
    g.working = true;
}

void setAuto(bool on, bool store) {
    g.automatic = on;
    g.watcher.reset();
    g.tidyAllTrunks = on;  // also what was put in while it was off
    if (store) vf::iniWrite(MVS_ID, "TidyAuto", on ? "1" : "0");
    tlog("automatic %s", on ? "on" : "off");
}

void learn(const Search& done);

void finish() {
    Search done = std::move(g.search);
    g.searching = false;
    if (done.read >= kMaxRecords) {
        g.working = false;
        if (done.mode == Mode::kWatch && g.automatic) setAuto(false, true);  // it would fail every time
        say(kSayFailed);
        return;
    }
    if (done.whole) {
        g.cars = done.cars;
        g.carsKnown = true;
    }
    if (done.mode == Mode::kWatch) learn(done);
    g.snapshot = done.found;
    g.haveSnapshot = true;
    g.snapshotVisit = g.atTrunk ? g.visit : -1;
    g.trunks = done.trunks;
    g.untidy.clear();
    if (done.mode == Mode::kWatch) {
        const std::set<Guid> places = g.watcher.observe(done.found);
        if (!places.empty() && g.automatic) startSearch(Mode::kAuto, false, places);
    } else if (done.mode == Mode::kCheck) {
        check(done.found);
    } else {
        makePlan(done);
    }
}

void step() {
    Search& s = g.search;
    for (int i = s.mode == Mode::kWatch ? kReadsPerTickWatch : kReadsPerTick; i > 0; --i) {
        if (s.stack.empty() || s.read >= kMaxRecords) {
            finish();
            return;
        }
        Level& top = s.stack.back();
        if (top.next >= top.r.kids) {
            s.stack.pop_back();
            continue;
        }
        Record child;
        const bool got = readChild(s.inv, top.r.guid, top.next, child);
        if (g.fault) return;
        ++top.next;
        ++s.read;
        if (!got) continue;
        if (child.slot == kSlotLoot && top.bag) {
            Bag bag;
            if (!readBag(s.inv, top.r, top.cars, bag)) return;
            s.found.push_back(std::move(bag));
            s.stack.pop_back();
            continue;
        }
        if (top.cars && child.slot == kSlotTrunk) s.trunks[child.guid] = top.r.guid;
        if (child.item == kItemCars && !top.cars) s.cars.push_back({child.guid, top.depth + 1});
        if (child.kids > 0 && top.depth < kMaxDepth && child.item != kItemWardrobe) {
            Level below;
            below.r = child;
            below.depth = top.depth + 1;
            below.cars = top.cars || child.item == kItemCars;
            below.bag = top.cars || top.r.item == kItemCarried;
            s.stack.push_back(below);  // `top` is gone after this
        }
    }
}

// ==== moving ========================================================================================================
bool send(const Work& w, const Move& m) {
    const Bag& from = w.bags[m.from];
    const Bag& to = w.bags[m.to];
    const Stack& loot = from.stacks[m.stack];
    // Look again right before the call: both records must still be what the search saw.
    if (currentInventory() != w.inv) {
        tlog("another character or save, the rest is skipped");
        return false;
    }
    Record now, target;
    const bool readOk = readRecord(w.inv, loot.guid, now) && readRecord(w.inv, to.id, target);
    if (g.fault) return false;
    if (!readOk || now.item != loot.item || now.slot != kSlotLoot || now.quantity < m.n || now.parent != from.id ||
        target.item != to.item || target.parent != to.place) {
        tlog("the bags changed in between, the rest is skipped");
        return false;
    }
    // (from inventory, to inventory, loot GUID, quantity, target bag GUID, slot, 16-byte result)
    GuidBuf what, where, out;
    what.id = loot.guid;
    where.id = to.id;
    Native n;
    n.arg(w.inv).arg(w.inv).arg(ptr(&what)).arg(uint64_t(m.n)).arg(ptr(&where)).arg(unsigned(kSlotLoot)).arg(ptr(&out));
    const bool ok = call(n, kInvMove) && n.retBool();
    tlog("move %lldx %s from %s to %s: %s", (long long)m.n, nameOf(loot.item).c_str(), hex(from.id).c_str(),
         hex(to.id).c_str(), ok ? "done" : "refused");
    return ok;
}

// One transfer at a time, then a new search that compares the loot with what was there before.
void workOff(double dt) {
    Work& w = g.work;
    w.wait -= dt;
    if (w.wait > 0) return;
    if (w.next < w.moves.moves.size() && !w.stopped) {
        w.stopped = !send(w, w.moves.moves[w.next]);
        if (g.fault) return;
        ++w.next;
        w.wait = w.stopped || w.next >= w.moves.moves.size() ? kWaitBeforeCheck : kWaitAfterMove;
        return;
    }
    if (!startSearch(Mode::kCheck)) {
        g.working = false;
        if (!g.lastInv && !g.fault) say(kSayFailed);  // else startSearch() has said why
    }
}

bool busy() { return g.working || (g.searching && g.search.mode != Mode::kWatch); }

// ==== the movement at the trunk =====================================================================================
bool movementOn() { return cfg().tidyMovement && !g.gestureOff; }

bool gestureLoaded() {
    Native n;
    n.arg(unsigned(joaat(kGestureDict)));
    return call(n, kAnimLoaded) && n.retBool();
}

// Has to be asked for a while before it's needed.
void gestureLoad() {
    if (!movementOn() || gestureLoaded() || g.gestureOff) return;
    Native n;
    n.arg(unsigned(joaat(kGestureDict)));
    call(n, kAnimRequest);
}

void gestureStop() {
    if (!g.gesture) return;
    g.gesture = false;
    if (!valid(g.gesturePed)) return;
    Native n;
    n.arg(g.gesturePed).arg(unsigned(joaat(kGestureDict))).arg(unsigned(kGestureClip)).arg(0.3f);
    call(n, kAnimStop);
}

// Only at an open trunk and facing the car: nobody rummages through a shut lid or the air.
void gestureStart() {
    if (!movementOn() || g.gesture) return;
    const Entity ped = vf::playerPed();
    if (!valid(ped) || !valid(g.car)) return;
    Native lid;
    lid.arg(g.car).arg(5);
    if (!call(lid, kDoorAngle)) return;
    const float open = lid.retFloat();
    tlog("trunk open: %.2f", open);
    if (!(open >= kLidOpen)) {
        tlog("no movement: the trunk is shut");
        return;
    }
    V3 p, f, c;
    if (!coords(ped, p) || !offset(ped, V3{0, 1, 0}, f) || !offset(g.car, V3{}, c)) return;
    const float dx = c.x - p.x, dy = c.y - p.y;
    if ((f.x - p.x) * dx + (f.y - p.y) * dy < 0.6f * std::sqrt(dx * dx + dy * dy)) {  // more than about 50 degrees off
        tlog("no movement: not facing the car");
        return;
    }
    if (!gestureLoaded()) {
        tlog("no movement: not loaded");
        return;
    }
    // What PLAY_ENTITY_SCRIPTED_ANIM reads, filled the way VISE's anim runtime does: only the arms move.
    alignas(16) uint8_t b[0x90] = {};
    const auto put = [&](int at, const auto& v) { memcpy(b + at, &v, sizeof(v)); };
    put(0x08, joaat(kGestureDict));
    put(0x0C, kGestureClip);
    put(0x14, 1.0f);         // speed
    put(0x18, 1.0f);         // weight
    put(0x20, 0.25f);        // seconds to blend in
    put(0x24, 0.3f);         // and out
    put(0x28, int32_t(-1));  // no time limit
    put(0x38, uint64_t(1));  // repeat
    put(0x50, -1.0f);
    Native n;
    n.arg(ped).arg(ptr(b));
    if (!call(n, kAnimPlay)) return;
    g.gesture = true;
    g.gesturePed = ped;
    g.gestureTime = g.gestureFinish = 0;
    tlog("movement started");
}

// Ends with the work, but not in the middle of a movement. Walking away or an error ends it at once.
void gestureUpdate(double dt) {
    if (!g.gesture) return;
    g.gestureTime += dt;
    if (!busy() && !g.gestureFinish)
        g.gestureFinish = std::max(std::ceil(g.gestureTime / kGestureLength), 1.0) * kGestureLength;
    if (g.fault || !g.atTrunk || g.gestureTime >= std::min(g.gestureFinish ? g.gestureFinish : kGestureMax, kGestureMax)) {
        tlog("movement over after %.1f s", g.gestureTime);
        gestureStop();
    }
}

// ==== the current cars: the game's own cards of them ================================================================
// Each card names the car in the world and its record in the inventory. Only read, with checked reads, from the game
// image vf::gameBase() gives (build 1.0.2.1: timestamp and image size checked there). Everything read is checked again.
struct Reader {
    bool dead = false;
    double wait = 0;
    int broken = 0;
    std::vector<uint64_t> todo;
    std::vector<Card> found;
    bool listing = false;
    std::string said;
} g_reader;

bool readAt(uint64_t address, void* out, size_t n) {
    return address >= 0x10000 && address < (1ull << 47) && vf::readMem(reinterpret_cast<const void*>(address), out, n);
}

void cardsFailed(const char* why) {
    g.cardsState = Cards::kFailed;
    tlog("the current cars can't be read (%s): going by the cars used", why);
}

void readCards(double dt) {
    Reader& r = g_reader;
    if (r.dead || g.fault) return;
    r.wait -= dt;
    if (r.wait > 0) return;
    const uint64_t base = vf::gameBase();
    if (!base) {
        r.dead = true;
        cardsFailed("another game version");
        return;
    }
    if (!r.listing) {
        uint64_t p = 0;
        bool ok = readAt(base + kCardsAt, &p, 8);
        for (uint64_t way : kCardsWay) ok = ok && p && readAt(p + way, &p, 8);
        uint64_t list[0x100];
        if (!ok || !p || !readAt(p, list, sizeof(list))) {  // also while a save loads
            if (g.cardsState == Cards::kList) g.cards.clear();
            r.wait = 1;
            if (++r.broken == kCardsGiveUp) cardsFailed("not where they were");  // tried again all the same
            return;
        }
        r.todo.clear();
        for (uint64_t c : list)
            if (c >= 0x10000 && c < (1ull << 47) && c % 8 == 0 && std::find(r.todo.begin(), r.todo.end(), c) == r.todo.end())
                r.todo.push_back(c);
        r.found.clear();
        r.listing = true;
    }
    for (int i = 0; i < kCardsPerTick && !r.todo.empty(); ++i) {
        const uint64_t at = r.todo.back();
        r.todo.pop_back();
        uint8_t b[kCardHandle + 16];
        if (!readAt(at, b, sizeof(b))) continue;
        Card c;
        memcpy(c.id.v, b + kCardCar, 16);
        memcpy(&c.car, b + kCardHandle, 16);
        if (c.id.v[0] == 0x80000000u && c.id.v[1] == 0 && valid(c.car)) r.found.push_back(c);
    }
    if (!r.todo.empty()) return;
    r.listing = false;
    std::set<std::string> names;
    for (const Card& c : r.found) names.insert(hex(c.id).substr(18));
    std::string all;
    for (const std::string& n : names) all += (all.empty() ? "" : ", ") + n;
    if (all.empty()) all = "none";
    if (all != r.said) tlog("current cars: %s", all.c_str());
    r.said = all;
    g.cards = r.found;
    g.cardsState = Cards::kList;
    r.broken = 0;
    r.wait = 1;
}

// ==== the learned car-to-trunk map (when the cards can't be read) ==================================================
// A small text file next to the plugin: one "<model hash>=<trunk GUID>" line per car model ("=two" when there are two
// cars of that model).
std::wstring mapPath() {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&mapPath), &self))
        return {};
    wchar_t path[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(self, path, DWORD(sizeof(path) / sizeof(path[0])));
    if (!n || n >= sizeof(path) / sizeof(path[0])) return {};
    std::wstring p(path, n);
    const size_t slash = p.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? std::wstring() : p.substr(0, slash + 1)) + L"MoreVehicleStorage.trunks.txt";
}

void loadMap() {
    g.learned.clear();
    const std::wstring path = mapPath();
    FILE* f = path.empty() ? nullptr : _wfopen(path.c_str(), L"rb");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        unsigned model = 0;
        char rest[80] = {};
        if (sscanf(line, "%8X=%79s", &model, rest) != 2 || !model) continue;
        Guid place;
        if (!strcmp(rest, "two"))
            g.learned[model] = Guid{};
        else if (parseGuid(rest, place))
            g.learned[model] = place;
    }
    fclose(f);
    tlog("%d car model(s) with a known trunk", int(g.learned.size()));
}

void saveMap() {
    const std::wstring path = mapPath();
    FILE* f = path.empty() ? nullptr : _wfopen(path.c_str(), L"wb");
    if (!f) {
        tlog("the car-to-trunk file can't be written");
        return;
    }
    fprintf(f, "; More Vehicle Storage: which trunk in the inventory belongs to which car model (learned in game).\r\n");
    for (const auto& kv : g.learned)
        fprintf(f, "%08X=%s\r\n", kv.first, kv.second.empty() ? "two" : hex(kv.second).c_str());
    fclose(f);
}

const Guid* carTrunkOf(const Entity& car) {
    for (const auto& kv : g.carTrunk)
        if (kv.first == car) return &kv.second;
    return nullptr;
}

// A bag was put in or taken out while the player stood at the car all along: that's the trunk of this car.
void learn(const Search& done) {
    if (g.cardsState != Cards::kFailed || !g.atTrunk || !g.haveSnapshot || g.snapshotVisit != g.visit || !valid(g.car))
        return;
    std::map<Guid, Guid> change;  // bag -> the trunk it was in
    for (const Bag& b : g.snapshot)
        if (b.trunk) change[b.id] = b.place;
    std::set<Guid> places;
    for (const Bag& b : done.found) {
        if (!b.trunk) continue;
        const auto was = change.find(b.id);
        if (was != change.end() && was->second == b.place)
            change.erase(was);
        else
            places.insert(b.place);
    }
    for (const auto& kv : change) places.insert(kv.second);
    if (places.size() != 1) return;  // nothing, or two trunks at once
    const Guid place = *places.begin();
    if (!g.trunks.count(place) || !done.trunks.count(place)) return;  // a car that just came out of the garage
    const uint32_t model = modelOf(g.car);
    if (!model) return;
    const Guid* mine = carTrunkOf(g.car);
    if (mine && *mine == place && g.learned.count(model)) return;
    g.carTrunk.erase(std::remove_if(g.carTrunk.begin(), g.carTrunk.end(),
                                    [&](const std::pair<Entity, Guid>& kv) { return kv.second == place || kv.first == g.car; }),
                     g.carTrunk.end());
    g.carTrunk.push_back({g.car, place});
    const auto known = g.learned.find(model);
    if (known == g.learned.end())
        g.learned[model] = place;
    else if (known->second != place)
        known->second = Guid{};  // two cars of this model
    saveMap();
    tlog("trunk %s belongs to car model %08X%s", hex(place).c_str(), model,
         g.learned[model].empty() ? ", which there are two of" : "");
}

// ==== the prompt at the trunk =======================================================================================
void hidePrompt() {
    if (g.prompt) {
        vf::GameUi ui;
        if (vf::gameUi(ui) && VF_UI_HAS(ui, prompt_hide)) ui.prompt_hide(ui.ctx, g.prompt);
    }
    g.prompt = 0;
    g.promptPlace = Guid{};
    g.promptText = nullptr;
    g.promptBright = false;
}

// Why there is a prompt or not, in the log whenever it changes.
void reason(const std::string& why) {
    if (why != g.lastReason) tlog("prompt: %s", why.c_str());
    g.lastReason = why;
}

void setBright(bool bright) {
    if (!g.prompt || g.promptBright == bright) return;
    g.promptBright = bright;
    Native n;
    n.arg(int(g.prompt)).arg(bright);
    call(n, kPromptEnabled);
}

void darken() {
    if (cfg().tidyShowNothing)
        setBright(false);
    else
        hidePrompt();
}

// Is the player on foot right behind the car?
bool behind(const Entity& ped, const Entity& car) {
    V3 p, c, b;
    if (!coords(ped, p) || !offset(car, V3{}, c) || !offset(car, V3{0, -1, 0}, b)) return false;
    const float dx = p.x - c.x, dy = p.y - c.y, bx = b.x - c.x, by = b.y - c.y;
    const float back = dx * bx + dy * by, side = std::fabs(dx * by - dy * bx);
    return back > 1.5f && back < 4.5f && side < 1.3f && std::fabs(p.z - c.z) < 2;
}

// The car the player stands behind on foot, or none. Without the cards only cars used before: there's no safe way to
// look for others (VEHICLE::GET_CLOSEST_VEHICLE can crash the game while a car is loading).
bool carAhead(const Entity& ped, Entity& car, Guid& id) {
    if (g.lastCar.valid() && (g.used.empty() || g.used.front() != g.lastCar) && valid(g.lastCar)) {
        g.used.erase(std::remove(g.used.begin(), g.used.end(), g.lastCar), g.used.end());
        g.used.insert(g.used.begin(), g.lastCar);
        if (g.used.size() > kMaxUsed) g.used.resize(kMaxUsed);
    }
    Native foot;
    foot.arg(ped);
    if (!call(foot, kOnFoot) || !foot.retBool()) return false;
    if (g.cardsState != Cards::kFailed) {
        for (const Card& c : g.cards)
            if (valid(c.car) && behind(ped, c.car)) {
                car = c.car;
                id = c.id;
                return true;
            }
        return false;
    }
    for (const Entity& known : g.used)
        if (valid(known) && behind(ped, known)) {
            car = known;
            id = Guid{};
            return true;
        }
    return false;
}

// Which inventory trunk belongs to the car? Its card says. Without the cards only what has been seen counts.
bool trunkOfCar(Guid& out) {
    if (g.cardsState != Cards::kFailed) {
        for (const auto& kv : g.trunks)
            if (kv.second == g.carId) {
                out = kv.first;
                return true;
            }
        return false;
    }
    Guid place;
    if (const Guid* mine = carTrunkOf(g.car)) {
        place = *mine;
    } else {
        const auto known = g.learned.find(modelOf(g.car));
        if (known != g.learned.end()) place = known->second;
        for (const auto& kv : g.carTrunk)
            if (!place.empty() && kv.second == place && valid(kv.first)) return false;  // that car is still around
        if (!place.empty() && g.trunks.count(place) && g.car == g.lastCar) g.carTrunk.push_back({g.car, place});
    }
    if (place.empty() || !g.trunks.count(place)) return false;
    out = place;
    return true;
}

// Asked several times a second, but worked out again only after a new look at the bags.
bool untidy(const Guid& place) {
    const auto known = g.untidy.find(place);
    if (known != g.untidy.end()) return known->second;
    const std::set<Guid> one = {place};
    return g.untidy[place] = !plan(g.snapshot, &one, !cfg().tidyMix).moves.empty();
}

// For a car whose trunk isn't known: nothing to tidy whichever trunk it is?
bool allTidy() {
    const uint32_t model = modelOf(g.car);
    std::set<Guid> others;
    for (const auto& kv : g.learned)
        if (!kv.second.empty() && kv.first != model) others.insert(kv.second);
    for (const Bag& b : g.snapshot)
        if (b.trunk && !others.count(b.place) && untidy(b.place)) return false;
    return true;
}

// Motorcycles and the like have no doors; when the game doesn't say, it counts as a car.
bool hasDoors() {
    if (g.doorsCar != g.car) {
        g.doorsCar = g.car;
        Native n;
        n.arg(g.car);
        g.doors = !call(n, kDoorCount) || n.retInt() > 0;
        tlog("vehicle doors: %d", g.doors ? n.retInt() : 0);
    }
    return g.doors;
}

void describe(const Guid& place) {
    for (const Bag& b : g.snapshot) {
        if (b.place != place) continue;
        std::string loot;
        for (const Stack& s : b.stacks)
            loot += (loot.empty() ? "" : ", ") + std::to_string(s.quantity) + "x " + nameOf(s.item);
        const double fill = fillOf(b);
        char pct[16];
        snprintf(pct, sizeof(pct), fill < 0 ? "?" : "%.0f %%", fill * 100);
        tlog("  %s: %s", pct, loot.c_str());
    }
}

void updatePrompt(double dt) {
    if (g.promptOff || g.fault) return;
    vf::GameUi ui;
    if (!vf::gameUi(ui) || !VF_UI_HAS(ui, prompt_show) || !VF_UI_HAS(ui, prompt_pressed) || !VF_UI_HAS(ui, prompt_hide))
        return;  // VISE's Game UI isn't up (yet)
    if (g.prompt) {
        int32_t pressed = 0;
        if (ui.prompt_pressed(ui.ctx, g.prompt, &pressed) != VISE_OK) {  // the game drops prompts, after loading say
            g.prompt = 0;
            hidePrompt();
        } else if (pressed && g.promptBright) {
            const Guid place = g.promptPlace;
            darken();
            if (!busy()) {
                g.searching = false;
                if (startSearch(Mode::kAuto, false, {place})) gestureStart();
            }
            return;
        }
    }
    g.promptTimer += dt;
    if (g.promptTimer < kTrunkCheckEvery) return;
    const double passed = g.promptTimer;
    g.promptTimer = 0;
    const Entity ped = vf::playerPed();
    if (!valid(ped)) {
        g.atTrunk = false;
        g.behindFor = 0;
        hidePrompt();
        return;
    }
    {
        Native last;
        g.lastCar = call(last, kLastVeh) ? last.retEntity() : Entity{};
    }
    Entity ahead;
    Guid aheadId;
    const bool found = carAhead(ped, ahead, aheadId);
    if (g.promptOff) return;
    bool was = g.atTrunk;
    if (found && (ahead != g.car || aheadId != g.carId)) {
        g.car = ahead;
        g.carId = aheadId;
        was = false;
        g.behindFor = 0;
        hidePrompt();
    }
    g.atTrunk = found;
    if (g.atTrunk && !was) {
        ++g.visit;
        if (!(g.carsKnown && g.cars.empty())) g.watchTimer = kWatchEvery;  // look at once: a car may just be out of the garage
    }
    g.behindFor = g.atTrunk ? g.behindFor + passed : 0;
    if (g.behindFor < kBehindFor) {
        if (!g.atTrunk) reason("not behind the car");
        hidePrompt();
        return;
    }
    // The back seat prompt (at a back door) goes first: one prompt at a time.
    if (backSeatPromptShown()) {
        reason("the back seat prompt is up");
        hidePrompt();
        return;
    }
    if (busy()) {
        darken();
        return;
    }
    if (!g.haveSnapshot) {
        reason("bags not read yet");
        hidePrompt();
        return;
    }
    if (!hasDoors()) {
        reason("no doors, no trunk");
        hidePrompt();
        return;
    }
    Guid place;
    const bool knownPlace = trunkOfCar(place);
    // Never claim what isn't certain.
    if (!knownPlace && (g.cardsState != Cards::kFailed || g.car != g.lastCar || !allTidy())) {
        char why[160];
        snprintf(why, sizeof(why), "hidden, the trunk of this car isn't known (model %08X)", modelOf(g.car));
        reason(why);
        hidePrompt();
        return;
    }
    const bool bright = knownPlace && untidy(place);
    if (bright) {
        gestureLoad();
    } else if (!cfg().tidyShowNothing) {
        reason("nothing to tidy, not shown");
        hidePrompt();
        return;
    }
    const char* text = bright ? kPromptBright : kPromptDark;
    if (g.prompt && g.promptPlace == place && g.promptText == text) {
        setBright(bright);
        return;
    }
    hidePrompt();
    uint32_t id = 0;
    if (ui.prompt_show(ui.ctx, text, &id) != VISE_OK || !id) {  // on A; its words can't be changed later
        reason("the game made no prompt");
        if (++g.promptTries >= 50) {
            g.promptOff = true;
            tlog("prompt off: the game doesn't show it");
        }
        return;
    }
    g.prompt = id;
    g.promptPlace = place;
    g.promptText = text;
    g.promptTries = 0;
    g.promptBright = true;
    setBright(bright);
    const std::string why = std::string(bright ? "shown bright" : "shown dark, nothing to tidy") +
                            (knownPlace ? ", trunk " + hex(place) : ", whichever trunk it is");
    if (why != g.lastReason && knownPlace) describe(place);
    reason(why);
}

// ==== the shortcut: hold RB and tap D-pad down twice =================================================================
// Pads come from the host's own SDL3 (VODKA, Tequila: what the game reads), XInput when SDL3 has none.
struct XPad {
    DWORD packet;
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XPad*);
using SdlGamepadsFn = uint32_t* (*)(int*);
using SdlFromIdFn = void* (*)(uint32_t);
using SdlButtonFn = bool (*)(void*, int);
using SdlFreeFn = void (*)(void*);
constexpr WORD kPadDown = 0x0002, kPadRb = 0x0200;  // XInput bits
constexpr int kSdlRb = 10, kSdlDown = 12;           // SDL gamepad buttons

struct Pads {
    bool loaded = false;
    XInputGetStateFn xinput = nullptr;
    SdlGamepadsFn list = nullptr;
    SdlFromIdFn byId = nullptr;
    SdlButtonFn button = nullptr;
    SdlFreeFn release = nullptr;
    uint32_t ids[4] = {};
    int count = 0;
    ULONGLONG listedAt = 0;
    ULONGLONG emptyUntil[4] = {};
} g_pads;

template <typename F>
F sdl(const char* name) {
    HMODULE m = GetModuleHandleA("SDL3.dll");
    return m ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name))) : nullptr;
}

// Tequila's native version loads SDL3.dll itself, on its own thread, and that can be after our first look: until SDL3 is
// found it is looked for again every 5 s.
void findSdl() {
    g_pads.list = sdl<SdlGamepadsFn>("SDL_GetGamepads");
    g_pads.byId = sdl<SdlFromIdFn>("SDL_GetGamepadFromID");
    g_pads.button = sdl<SdlButtonFn>("SDL_GetGamepadButton");
    g_pads.release = sdl<SdlFreeFn>("SDL_free");
    if (!g_pads.byId || !g_pads.button || !g_pads.release) g_pads.list = nullptr;
}

void loadPads() {
    static ULONGLONG nextSdlLook = 0;
    if (g_pads.loaded) {
        if (g_pads.list) return;
        const ULONGLONG now = GetTickCount64();
        if (now < nextSdlLook) return;
        nextSdlLook = now + 5000;
        findSdl();
        if (g_pads.list) tlog("pads: SDL3 found");
        return;
    }
    g_pads.loaded = true;
    nextSdlLook = GetTickCount64() + 5000;
    findSdl();
    HMODULE x = LoadLibraryA("xinput1_4.dll");
    if (!x) x = LoadLibraryA("xinput1_3.dll");
    if (x) g_pads.xinput = reinterpret_cast<XInputGetStateFn>(reinterpret_cast<void*>(GetProcAddress(x, "XInputGetState")));
    tlog("pads: SDL3 %s, XInput %s", g_pads.list ? "found" : "not found", g_pads.xinput ? "found" : "not found");
}

// RB and D-pad down over every pad, in XInput bits.
WORD padButtons() {
    loadPads();
    const ULONGLONG now = GetTickCount64();
    WORD out = 0;
    if (g_pads.list) {
        if (!g_pads.listedAt || now - g_pads.listedAt >= 1000) {
            g_pads.listedAt = now;
            int n = 0;
            uint32_t* ids = g_pads.list(&n);
            g_pads.count = 0;
            for (int i = 0; ids && i < n && g_pads.count < 4; ++i) g_pads.ids[g_pads.count++] = ids[i];
            if (ids) g_pads.release(ids);
        }
        for (int i = 0; i < g_pads.count; ++i) {
            void* pad = g_pads.byId(g_pads.ids[i]);
            if (!pad) continue;
            if (g_pads.button(pad, kSdlRb)) out |= kPadRb;
            if (g_pads.button(pad, kSdlDown)) out |= kPadDown;
        }
        if (g_pads.count > 0) return out;
    }
    // XInput on an empty slot is slow (milliseconds), so a slot that had no pad is asked again only once a second.
    if (!g_pads.xinput) return 0;
    for (DWORD i = 0; i < 4; ++i) {
        if (g_pads.emptyUntil[i] && now < g_pads.emptyUntil[i]) continue;
        XPad st{};
        if (g_pads.xinput(i, &st) == 0) {
            g_pads.emptyUntil[i] = 0;
            out |= st.buttons & (kPadRb | kPadDown);
        } else {
            g_pads.emptyUntil[i] = now + 1000;
        }
    }
    return out;
}

// True once, on the second tap.
bool shortcutUsed(double dt) {
    const WORD b = padButtons();
    const bool down = (b & kPadDown) != 0;
    const bool tapped = down && !g.downWas;
    g.downWas = down;
    g.tapLeft = std::max(g.tapLeft - dt, 0.0);
    if (!(b & kPadRb)) {
        g.tapLeft = 0;
        return false;
    }
    if (!tapped) return false;
    const bool second = g.tapLeft > 0;
    g.tapLeft = second ? 0 : kTapTime;
    return second;
}

// ==== every tick ====================================================================================================
void run(double dt) {
    if (cfg().tidyShortcut && shortcutUsed(dt)) {
        if (g.fault) {
            say(kSayFault);
        } else {
            setAuto(!g.automatic, true);
            say(g.automatic ? kSayAutoOn : kSayAutoOff);
        }
    }
    readCards(dt);
    updatePrompt(dt);
    gestureUpdate(dt);
    if (g.fault) return;
    if (g.searching) {
        step();
    } else if (g.working) {
        workOff(dt);
    } else if (g.tidyAllTrunks) {
        g.tidyAllTrunks = false;
        startSearch(Mode::kAuto, true);
    } else if (g.automatic || g.atTrunk) {
        g.watchTimer += dt;
        const double every = !g.haveSnapshot ? kFirstLookAfter : (g.carsKnown && g.cars.empty()) ? kFindCarsEvery : kWatchEvery;
        if (g.watchTimer >= every) {
            g.watchTimer = 0;
            startSearch(Mode::kWatch);
        }
    }
}

}  // namespace

bool tidyStart() {
    if (!cfg().tidy) return false;
    g = State{};
    g_reader = Reader{};
    resolveNatives();
    if (!vf::gameBase()) tlog("not game version 1.0.2.1: no prompt at the trunk, only the automatic works");
    vf::GameUi ui;
    if (!vf::gameUi(ui) || !VF_UI_HAS(ui, prompt_show))
        tlog("VISE's Game UI isn't up yet: the prompt at the trunk shows once it is");
    loadMap();
    g.automatic = cfg().tidyAuto;
    g.running = true;
    tlog("ready: stand behind your car for the prompt%s", g.automatic ? "; the automatic is on" : "");
    return true;
}

void tidyTick(double dtIn) {
    if (!g.running) return;
    const double dt = dtIn > 0 && dtIn < 1 ? dtIn : 0.033;
    // A crash inside our last tick (VISE catches it and goes on): nothing is called after that, as a failed native can
    // leave the game's locks held.
    if (g.inTick && !g.fault) disable("the last frame didn't finish");
    g.inTick = true;
    run(dt);
    g.inTick = false;
}

void tidyStop() {
    if (!g.running) return;
    g.running = false;
    hidePrompt();
    gestureStop();
    if (!g.gestureOff && !g.fault) {
        Native n;
        n.arg(unsigned(joaat(kGestureDict)));
        call(n, kAnimRemove);
    }
    g.searching = g.working = false;
}

}  // namespace mvs
