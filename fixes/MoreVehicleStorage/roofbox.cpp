// More Vehicle Storage: a roof box adds trunk space.
//
// The game has five trunk sizes (2, 3, 4, 6 and 10 bags) and every vehicle's trunk is one of them. This mod makes each of
// those big enough for the largest size the settings ask for, then hooks the functions that read a trunk's slots so
// that each trunk only gets what it should: its normal size, or the bigger size while its vehicle has a roof box fitted.
// Nothing in an inventory is changed or moved, so nothing can be lost. A trunk never shows fewer slots than the items
// already in it: take the box off with a full trunk and the items stay, you just can't add more until there's room.
//
// The method (the patched trunk definitions and the five hooks) is ported from Realistic Trunks by Tokochev23 (MIT,
// https://github.com/Tokochev23/realistic-trunks, commit d7aa453): its addresses, function bytes and slot names for
// build 1.0.2.1. What's different here: the size depends on a fitted roof box instead of the vehicle model, and it runs
// as a VISE plugin (VISE's register_hook) instead of a ViceHook one.
//
// Bags on the back seats live in backseat.cpp and tidying a trunk's loot bags in tidytrunk.cpp; start/tick/stop here
// run all three.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "mvs.h"

namespace mvs {
namespace {
using vf::Entity;
using vf::gameBase;
using vf::readMem;
using vf::writeMem;

constexpr int kMaxSlots = kMaxBags + 1;  // every trunk also has one slot that isn't for bags

// ---- the game's trunks (Realistic Trunks) -------------------------------------------------------------------------
struct TrunkTier {
    uint32_t item;          // vehicle_trunk_storage_<n>
    uint32_t category;      // its slot layout
    int bags;               // how many bags it takes
    uint32_t vehicleClass;  // the vehicle class that gets it before the trunk exists (0 if unknown)
};
constexpr TrunkTier kTrunkTiers[] = {
    {0x37055C7Cu, 0x57BD8300u, 2, 0x5A35C197u},
    {0x7A2BBA25u, 0x48958D06u, 3, 0},
    {0x53511513u, 0x7A36C7FAu, 4, 0xEFFB6D24u},
    {0xD9F82267u, 0x5DB00EEDu, 6, 0xA53B57A1u},
    {0xC6986959u, 0x402E7771u, 10, 0xF8C87D86u},
};
constexpr size_t kTierCount = sizeof(kTrunkTiers) / sizeof(kTrunkTiers[0]);
constexpr uint32_t kDefaultCategory = 0x7A36C7FAu;  // vehicles with no trunk class
constexpr uint32_t kNonBagSlot = 0x1D2757A5u;
constexpr uint32_t kBagSlots[] = {
    0x334BDC73u, 0x4161789Eu, 0x487186BEu, 0x56FC23D3u, 0x69D54985u, 0x7A26EA28u, 0x7B950A03u, 0x81BF8242u,
    0xA4F5BFC9u, 0xA62B4B19u, 0xA9B06639u, 0xB566E0ABu, 0xB899EFF6u, 0xC2B8984Du, 0xD5F03EBCu, 0xDEED3C7Cu,
    0xED23D8E9u, 0xF0E9F4AFu, 0xF2B8DB4Eu, 0xFC658BA6u, 0x2A0DE6F6u, 0x42ED18B0u, 0x43F4A28Fu, 0x5524BD1Fu,
    0x5AEDB49Fu, 0x613ADD1Bu, 0x0082F6E2u, 0x018917F9u, 0x0E372F49u};

struct HasSlotEntry {
    uint32_t slotHash;
    int16_t maxCount;
    uint16_t unknown06;
    uint32_t categoryHash;
};
static_assert(sizeof(HasSlotEntry) == 12, "slot entry");

constexpr uint64_t kItemDatabasePtrRva = 0x0ABB75A0;
constexpr uint64_t kLookupItemRva = 0x0138C5C0;

struct HookSpec {
    uint64_t rva;
    uint8_t bytes[16];
};
constexpr HookSpec kHasSlotCount = {0x05DC35B0, {0x48, 0x83, 0xEC, 0x28, 0x89, 0xCA, 0x48, 0x8B, 0x0D, 0xE3, 0x3F, 0xDF, 0x04, 0xE8, 0xFE, 0x8F}};
constexpr HookSpec kHasSlotInfo = {0x020A05D0, {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x89, 0xD7, 0x89, 0xCA, 0x48, 0x8B, 0x0D, 0xBF, 0x6F, 0xB1}};
constexpr HookSpec kCompatibleSlots = {0x020A04F0, {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x28, 0x89, 0xCF, 0x48}};
constexpr HookSpec kGetInventoryItem = {0x03EA7E90, {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x89, 0xD7, 0x89, 0xCA}};
constexpr HookSpec kTrunkCapacity = {0x03706F50, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x48}};
constexpr HookSpec kTrunkContainer = {0x016A4570, {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xD6, 0x48, 0x89, 0xCF, 0xC7, 0x02, 0xFF, 0xFF}};
constexpr HookSpec kScriptArraySet = {0x053C7F30, {0xF6, 0x41, 0x14, 0x01, 0x75, 0x24, 0x4C, 0x8B, 0x49, 0x20, 0x0F, 0xAF, 0x51, 0x10, 0x41, 0xF6}};

using LookupItemFn = uint8_t* (*)(void* database, uint32_t hash);
using HasSlotCountFn = uint32_t (*)(uint32_t categoryHash, uint32_t);
using HasSlotInfoFn = uint8_t (*)(uint32_t categoryHash, int32_t index, uint32_t* out, uint32_t);
using CompatibleSlotsFn = uint8_t (*)(uint32_t itemHash, uint8_t** outArray, uint32_t);
using GetInventoryItemFn = uint8_t (*)(int inventory, const uint64_t* guid, void* out);
using TrunkCapacityFn = int (*)(uint8_t* vehicle);
using TrunkContainerFn = uint8_t* (*)(uint8_t* vehicle, int* inventory);
using ScriptArraySetFn = void (*)(uint8_t* array, uint32_t index, const uint64_t* value);

HasSlotCountFn g_origHasSlotCount = nullptr;
HasSlotInfoFn g_origHasSlotInfo = nullptr;
CompatibleSlotsFn g_origCompatibleSlots = nullptr;
GetInventoryItemFn g_origGetInventoryItem = nullptr;
TrunkCapacityFn g_origTrunkCapacity = nullptr;
TrunkContainerFn g_trunkContainer = nullptr;
ScriptArraySetFn g_scriptArraySet = nullptr;

struct PatchedTier {
    uint8_t* category = nullptr;
    uint64_t vanillaSlots = 0;
    uint16_t vanillaCount = 0;
    uint16_t vanillaCapacity = 0;
    int slotCount = 0;
    HasSlotEntry slots[kMaxSlots] = {};
    // slots[] is sorted by hash (the game binary-searches it). This is the order trunks fill: the game's slots first.
    uint16_t fillOrder[kMaxSlots] = {};
    std::atomic<bool> active{false};
};
PatchedTier g_patched[kTierCount];

SRWLOCK g_limitLock = SRWLOCK_INIT;
std::unordered_map<uint64_t, int> g_trunkLimits;  // trunk GUID (low half) -> bags

// The slot functions only get a category, never the trunk. The game reads the trunk's item just before calling them on
// the same thread, so that one is remembered.
thread_local uint64_t t_trunkGuid = 0;
thread_local uint32_t t_trunkCategory = 0;
thread_local int t_trunkUsed = 0;

template <typename T>
bool read(const void* at, T& out) {
    return vf::readMem(at, &out, sizeof(out));
}

// ---- roof boxes ---------------------------------------------------------------------------------------------------
struct VehInfo {
    const char* name;
    const char* boxItemName;
    uint32_t boxItem;
    uint32_t vehicleItem;  // vehiclespec_<name>_base_spec_item
    uint32_t modelItem;    // <name>_base_spec: what _GET_CURRENT_VEHICLE_ITEM returns
    uint32_t roofSlot;     // slotid_vmod_<name>_base_roof_attachments
    int defaultSlots;
};
constexpr VehInfo kVehicles[] = {
#include "vehicles.inc"
};

bool isBox(uint32_t item) {
    if (!item) return false;
    for (const VehInfo& v : kVehicles)
        if (v.boxItem == item) return true;
    for (int i = 0; i < cfg().extraBoxCount; ++i)
        if (cfg().extraBoxes[i] == item) return true;
    return false;
}
const char* boxName(uint32_t item) {
    for (const VehInfo& v : kVehicles)
        if (v.boxItem == item) return v.boxItemName;
    return "an ExtraBoxItems item";
}
const VehInfo* byModel(uint32_t item) {
    for (const VehInfo& v : kVehicles)
        if (item && (v.modelItem == item || v.vehicleItem == item)) return &v;
    return nullptr;
}

// Has the vehicle a roof box fitted? -1: its parts can't be read.
int boxOn(uint64_t vehicle, uint32_t* which) {
    uint32_t parts[512];
    const int n = partsAt(vehicle, parts, 512);
    if (n < 0) return -1;
    for (int i = 0; i < n; ++i)
        if (isBox(parts[i])) {
            if (which) *which = parts[i];
            return 1;
        }
    return 0;
}

// ---- the rules ----------------------------------------------------------------------------------------------------
int bagsFor(uint8_t* vehicle, const TrunkTier& tier, int* box) {
    *box = boxOn(reinterpret_cast<uint64_t>(vehicle), nullptr);
    const int up = cfg().upgrade[tier.bags];
    return *box > 0 && up ? up : tier.bags;
}

int bagsForTrunk(const TrunkTier& tier, uint64_t guid, int used) {
    int bags = tier.bags;
    AcquireSRWLockShared(&g_limitLock);
    auto it = g_trunkLimits.find(guid);
    if (it != g_trunkLimits.end()) bags = it->second;
    ReleaseSRWLockShared(&g_limitLock);
    // Never hide items that are already in there (the box came off with a full trunk).
    return std::max(bags, std::min(used, kMaxBags));
}

void rememberTrunk(uint64_t guid, int bags) {
    AcquireSRWLockShared(&g_limitLock);
    auto it = g_trunkLimits.find(guid);
    const bool known = it != g_trunkLimits.end() && it->second == bags;
    ReleaseSRWLockShared(&g_limitLock);
    if (known) return;
    AcquireSRWLockExclusive(&g_limitLock);
    g_trunkLimits[guid] = bags;
    ReleaseSRWLockExclusive(&g_limitLock);
}

uint32_t limitSlotCount(const TrunkTier& tier, uint32_t count) {
    const int bags = t_trunkCategory == tier.category ? bagsForTrunk(tier, t_trunkGuid, t_trunkUsed) : tier.bags;
    return std::min(count, uint32_t(bags) + 1);
}

// ---- hooks --------------------------------------------------------------------------------------------------------
uint8_t hookGetInventoryItem(int inventory, const uint64_t* guid, void* out) {
    const uint8_t ok = g_origGetInventoryItem(inventory, guid, out);
    if (!ok || !guid || !out) return ok;
    uint32_t item = 0;
    memcpy(&item, static_cast<uint8_t*>(out) + 0x10, sizeof(item));
    for (const TrunkTier& tier : kTrunkTiers) {
        if (tier.item != item) continue;
        t_trunkGuid = guid[1];
        t_trunkCategory = tier.category;
        memcpy(&t_trunkUsed, static_cast<uint8_t*>(out) + 0x38, sizeof(t_trunkUsed));
        break;
    }
    return ok;
}

uint32_t hookHasSlotCount(uint32_t category, uint32_t arg1) {
    const uint32_t count = g_origHasSlotCount(category, arg1);
    for (const TrunkTier& tier : kTrunkTiers)
        if (tier.category == category) return limitSlotCount(tier, count);
    return count;
}

uint8_t hookHasSlotInfo(uint32_t category, int32_t index, uint32_t* out, uint32_t arg3) {
    for (size_t t = 0; t < kTierCount; ++t) {
        if (kTrunkTiers[t].category != category) continue;
        if (g_patched[t].active.load(std::memory_order_acquire) && index >= 0 && index < g_patched[t].slotCount)
            index = g_patched[t].fillOrder[index];
        break;
    }
    return g_origHasSlotInfo(category, index, out, arg3);
}

// This one fills a script array straight from the category and skips HasSlotCount, so the array is trimmed here.
uint8_t hookCompatibleSlots(uint32_t item, uint8_t** outArray, uint32_t arg2) {
    const uint8_t ok = g_origCompatibleSlots(item, outArray, arg2);
    if (!ok || !outArray || !*outArray) return ok;
    for (const TrunkTier& tier : kTrunkTiers) {
        if (tier.item != item) continue;
        uint8_t* array = *outArray;
        uint32_t count = 0;
        memcpy(&count, array + 0x08, sizeof(count));
        const uint32_t limit = limitSlotCount(tier, count);
        if (limit == count) break;
        for (uint32_t i = 0; i < limit; ++i) {
            uint32_t slot[3] = {};
            if (!hookHasSlotInfo(tier.category, int32_t(i), slot, 0)) break;
            const uint64_t value = slot[0];
            g_scriptArraySet(array, i, &value);
        }
        memcpy(array + 0x08, &limit, sizeof(limit));
        break;
    }
    return ok;
}

// What the trunk prompt shows, and the one place the vehicle and its trunk come together.
std::atomic<uint64_t> g_lastPrompt{0};

int hookTrunkCapacity(uint8_t* vehicle) {
    const int capacity = g_origTrunkCapacity(vehicle);
    if (!vehicle) return capacity;

    int inventory = 0;
    uint8_t* container = g_trunkContainer(vehicle, &inventory);
    uint64_t guid[2] = {};
    uint32_t category = 0, vehicleClass = 0;
    uint16_t used = 0, slots = 0;
    if (container) {
        uint8_t *item = nullptr, *cat = nullptr;
        if (!read(container + 0x10, used) || !read(container + 0x20, guid) || !read(container + 0x38, item) || !item ||
            !read(item, cat) || !cat || !read(cat, category) || !read(cat + 0x20, slots))
            return capacity;
        guid[1] = _rotl64(guid[1], 32);  // scripts see the two halves swapped
    } else {
        // A vehicle nobody has opened yet has no trunk container, only a class.
        uint8_t* model = nullptr;
        if (read(vehicle + 0x20, model) && model) read(model + 0x138, vehicleClass);
        if (!vehicleClass) category = kDefaultCategory;
    }

    for (const TrunkTier& tier : kTrunkTiers) {
        if (category ? tier.category != category : tier.vehicleClass != vehicleClass) continue;
        int box = 0;
        int bags = bagsFor(vehicle, tier, &box);
        if (container) {
            rememberTrunk(guid[1], bags);
            bags = bagsForTrunk(tier, guid[1], used);
        } else {
            slots = uint16_t(g_origHasSlotCount(tier.category, 0));
        }
        // Log each change of what a vehicle's trunk is given.
        const uint64_t key = (reinterpret_cast<uint64_t>(vehicle) << 8) ^ (uint64_t(bags) << 2) ^ uint64_t(box + 1);
        if (g_lastPrompt.exchange(key) != key)
            LOG("trunk of vehicle %p: normal %d bags, roof box %s: %d bags", static_cast<void*>(vehicle), tier.bags,
                box > 0 ? "fitted" : box == 0 ? "none" : "unreadable", bags);
        // The game already took off the space other things in the trunk use, so subtract instead of replacing.
        return capacity - std::max(0, int(slots) - 1 - bags);
    }
    return capacity;
}

// ---- setting it up ------------------------------------------------------------------------------------------------
bool patchTier(size_t t, uint8_t* category, int maxBags) {
    PatchedTier& patch = g_patched[t];
    if (!category || !read(category + 0x18, patch.vanillaSlots) || !read(category + 0x20, patch.vanillaCount) ||
        !read(category + 0x22, patch.vanillaCapacity))
        return false;
    const int want = std::max(maxBags, kTrunkTiers[t].bags) + 1;
    if (!patch.vanillaSlots || patch.vanillaCount == 0 || patch.vanillaCount > kMaxSlots) return false;
    if (patch.vanillaCount >= want) return true;  // already big enough: nothing to change

    HasSlotEntry slots[kMaxSlots] = {};
    if (!readMem(reinterpret_cast<void*>(patch.vanillaSlots), slots, patch.vanillaCount * sizeof(HasSlotEntry))) return false;
    int n = patch.vanillaCount;
    HasSlotEntry bag = slots[n - 1];
    if (bag.slotHash == kNonBagSlot) return false;
    for (uint32_t hash : kBagSlots) {
        if (n == want) break;
        bool have = false;
        for (int i = 0; i < n; ++i) have |= slots[i].slotHash == hash;
        if (have) continue;
        bag.slotHash = hash;
        slots[n++] = bag;
    }
    if (n != want) return false;

    // Sorted, or the game's binary search silently refuses bags.
    std::copy(slots, slots + n, patch.slots);
    std::sort(patch.slots, patch.slots + n, [](const HasSlotEntry& a, const HasSlotEntry& b) { return a.slotHash < b.slotHash; });
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < n; ++k)
            if (patch.slots[k].slotHash == slots[i].slotHash) patch.fillOrder[i] = uint16_t(k);
    patch.slotCount = n;

    patch.category = category;
    const uint64_t newSlots = reinterpret_cast<uint64_t>(patch.slots);
    const uint16_t newCount = uint16_t(n);
    // The array goes in before the count, or the game could read past the end of the old one.
    if (!writeMem(category + 0x18, &newSlots, sizeof(newSlots)) || !writeMem(category + 0x20, &newCount, sizeof(newCount)) ||
        !writeMem(category + 0x22, &newCount, sizeof(newCount)))
        return false;
    patch.active.store(true, std::memory_order_release);
    return true;
}

uint8_t* guardedLookup(uint64_t base, void* database, uint32_t hash) {
    __try {
        return reinterpret_cast<LookupItemFn>(base + kLookupItemRva)(database, hash);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

// 1 done, 0 not yet (the item database isn't loaded), -1 failed.
int applyPatches() {
    const uint64_t base = gameBase();
    void* database = nullptr;
    if (!base) return -1;
    if (!read(reinterpret_cast<void*>(base + kItemDatabasePtrRva), database) || !database) return 0;
    const int maxBags = largestUpgrade();
    bool ok = true;
    for (size_t t = 0; t < kTierCount; ++t) {
        if (patchTier(t, guardedLookup(base, database, kTrunkTiers[t].category), maxBags)) continue;
        LOG("couldn't change the %d-bag trunk", kTrunkTiers[t].bags);
        ok = false;
    }
    return ok ? 1 : -1;
}

vise_handle_t g_hooks[5] = {};

bool installHooks() {
    const uint64_t base = gameBase();
    if (!base) return false;
    if (!vf::bytesAre(kScriptArraySet.rva, kScriptArraySet.bytes, 16) || !vf::bytesAre(kTrunkContainer.rva, kTrunkContainer.bytes, 16)) {
        LOG("the game's trunk code isn't the expected one");
        return false;
    }
    g_scriptArraySet = reinterpret_cast<ScriptArraySetFn>(base + kScriptArraySet.rva);
    g_trunkContainer = reinterpret_cast<TrunkContainerFn>(base + kTrunkContainer.rva);
    struct One { const HookSpec& spec; void* detour; void** original; };
    const One all[5] = {
        {kHasSlotCount, reinterpret_cast<void*>(&hookHasSlotCount), reinterpret_cast<void**>(&g_origHasSlotCount)},
        {kHasSlotInfo, reinterpret_cast<void*>(&hookHasSlotInfo), reinterpret_cast<void**>(&g_origHasSlotInfo)},
        {kCompatibleSlots, reinterpret_cast<void*>(&hookCompatibleSlots), reinterpret_cast<void**>(&g_origCompatibleSlots)},
        {kGetInventoryItem, reinterpret_cast<void*>(&hookGetInventoryItem), reinterpret_cast<void**>(&g_origGetInventoryItem)},
        {kTrunkCapacity, reinterpret_cast<void*>(&hookTrunkCapacity), reinterpret_cast<void**>(&g_origTrunkCapacity)},
    };
    for (int i = 0; i < 5; ++i) {
        g_hooks[i] = vf::hook(MVS_ID, all[i].spec.rva, all[i].detour, all[i].original, all[i].spec.bytes, 16);
        if (!g_hooks[i].id) return false;
    }
    return true;
}

void removeHooks() {
    for (vise_handle_t& h : g_hooks) vf::unhook(h);
}

// ---- what the log says about the vehicle you're in ----------------------------------------------------------------
void reportVehicle(const Entity& veh) {
    const uint64_t p = vehiclePtr(veh);
    const VehInfo* v = byModel(vehicleItem(veh));
    uint32_t parts[512];
    const int n = partsAt(p, parts, 512);
    uint32_t which = 0;
    const int box = boxOn(p, &which);
    LOG("in vehicle %p (%s): %d parts fitted, roof box %s%s", reinterpret_cast<void*>(p),
        v ? v->name : "not one of the 40 with a roof box", n, box > 0 ? "fitted: " : box == 0 ? "none" : "unreadable",
        box > 0 ? boxName(which) : "");
    if (!vf::debugOn()) return;
    for (int i = 0; i < n; i += 16) {
        char line[200];
        int u = 0;
        for (int k = i; k < n && k < i + 16; ++k) u += snprintf(line + u, sizeof(line) - u, " %08X", parts[k]);
        LOG("  parts:%s", line);
    }
}

bool g_patchedAll = false;
ULONGLONG g_started = 0;

void restoreTiers() {
    for (PatchedTier& patch : g_patched) {
        patch.active.store(false, std::memory_order_release);
        if (!patch.category) continue;
        writeMem(patch.category + 0x20, &patch.vanillaCount, sizeof(patch.vanillaCount));
        writeMem(patch.category + 0x22, &patch.vanillaCapacity, sizeof(patch.vanillaCapacity));
        writeMem(patch.category + 0x18, &patch.vanillaSlots, sizeof(patch.vanillaSlots));
        patch.category = nullptr;
    }
}

bool g_roofBox = false;  // the trunk part is running
bool g_backSeats = false;
bool g_tidy = false;

bool startRoofBox() {
    if (!largestUpgrade()) {
        LOG("no trunk size is set to grow in the [" MVS_ID "] settings: roof boxes change nothing");
        return false;
    }
    // The hooks go in before the trunks are enlarged, or every trunk would take the largest size.
    if (!installHooks()) {
        removeHooks();
        return false;
    }
    g_patchedAll = false;
    g_started = GetTickCount64();
    return true;
}

bool start() {
    loadConfig();
    g_roofBox = startRoofBox();
    g_backSeats = backSeatStart();
    g_tidy = tidyStart();
    if (!g_roofBox && !g_backSeats && !g_tidy) {
        LOG("neither roof boxes, back seats nor trunk tidying can run: nothing to do");
        return false;
    }
    return true;
}

void stop() {
    if (g_tidy) tidyStop();
    g_tidy = false;
    if (g_backSeats) backSeatStop();
    g_backSeats = false;
    if (g_roofBox) {
        // Trunks first: with the hooks gone, enlarged trunks would all take the largest size.
        restoreTiers();
        removeHooks();
    }
    g_roofBox = false;
    g_patchedAll = false;
}

void roofBoxTick() {
    if (!g_patchedAll) {
        const int r = applyPatches();
        if (r == 0) {
            if (GetTickCount64() - g_started > 120000) {
                LOG("the game's item database never loaded: trunks stay as they are");
                g_patchedAll = true;  // stop retrying; the hooks alone change nothing
            }
            return;
        }
        g_patchedAll = true;
        if (r < 0) {
            LOG("the trunk sizes couldn't be changed; trunks stay as they are");
            restoreTiers();
            return;
        }
        LOG("a roof box grows a trunk 2->%d 3->%d 4->%d 6->%d 10->%d bags", cfg().upgrade[2] ? cfg().upgrade[2] : 2,
            cfg().upgrade[3] ? cfg().upgrade[3] : 3, cfg().upgrade[4] ? cfg().upgrade[4] : 4,
            cfg().upgrade[6] ? cfg().upgrade[6] : 6, cfg().upgrade[10] ? cfg().upgrade[10] : 10);
    }
    // Only for the log: what the mod sees on the vehicle you're in, when that changes.
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 1000;
    static Entity lastVeh;
    static uint32_t lastPrint = 0;
    const Entity veh = vf::vehicleOf(vf::playerPed());
    uint32_t print = 0;
    if (veh.valid()) {
        uint32_t parts[512];
        const int n = partsAt(vehiclePtr(veh), parts, 512);
        print = uint32_t(n) * 2654435761u;
        for (int i = 0; i < n; ++i) print = (print ^ parts[i]) * 16777619u;
    }
    if (veh != lastVeh || (veh.valid() && print != lastPrint)) {
        lastVeh = veh;
        lastPrint = print;
        if (veh.valid()) reportVehicle(veh);
    }
}

// A part that takes over 50 ms in one frame is named in the log (once every 10 s at most), so a long frame can be
// traced to the roof box, the back seats or tidying.
template <class F>
void timed(const char* part, F&& f) {
    static LARGE_INTEGER freq{};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    f();
    QueryPerformanceCounter(&b);
    const double ms = 1000.0 * double(b.QuadPart - a.QuadPart) / double(freq.QuadPart);
    static ULONGLONG lastLog = 0;
    if (ms > 50.0 && GetTickCount64() - lastLog >= 10000) {
        lastLog = GetTickCount64();
        LOG("long frame: %s took %.1f ms", part, ms);
    }
}

void tick(double dt) {
    if (g_roofBox) timed("roof box", [] { roofBoxTick(); });
    if (g_backSeats) timed("back seats", [dt] { backSeatTick(dt); });
    if (g_tidy) timed("tidy", [dt] { tidyTick(dt); });
}

}  // namespace
}  // namespace mvs

VF_FIX(MoreVehicleStorage) = {
    MVS_ID,
    "More Vehicle Storage",
    "A roof box adds trunk space, bags you carry go on the back seats, and a trunk's loot packs into fewer bags.",
    "0.4.0",
    true,
    "; More items that count as a roof box, as hex hashes separated by commas (e.g. ExtraBoxItems=6F81E772,DB1AE10B).\r\n"
    "; The roof boxes of the 40 vehicles that have one are built in.\r\n"
    "ExtraBoxItems=\r\n"
    "; Bags a trunk takes with a roof box fitted, by its normal size (the game's trunks take 2, 3, 4, 6 or 10).\r\n"
    "; Up to 25. The same number leaves that size alone.\r\n"
    "Trunk2=4\r\nTrunk3=4\r\nTrunk4=6\r\nTrunk6=10\r\nTrunk10=16\r\n"
    "; Back seats: carry a bag to a back door of a parked car (4+ seats) and use the prompt. One bag per seat.\r\n"
    "BackSeatBags=1\r\n"
    "; The prompt's words.\r\n"
    "PutText=Put Bag on Back Seat\r\nTakeText=Take Bag\r\n"
    "; Where a bag sits from the seat: right, forward, up (meters), and its turn (radians).\r\n"
    "SeatOffsetX=0.0\r\nSeatOffsetY=0.08\r\nSeatOffsetZ=-0.135\r\nSeatTurn=1.5708\r\n"
    "; Carried things shorter or longer than these (longest side, meters) aren't bags for a seat.\r\n"
    "MinBagSize=0.18\r\nMaxBagSize=1.30\r\n"
    "; The prompt starts FrontGap meters behind the back door's front edge (so the front door stays free), covers\r\n"
    "; Reach meters of the car from there, and works up to SideReach meters from the car's side.\r\n"
    "FrontGap=0.25\r\nReach=0.85\r\nSideReach=0.90\r\n"
    "; 1: the character tries to open and shut the door by hand (doesn't play in game version 1.0.2.1 yet).\r\n"
    "DoorAnimation=0\r\n"
    "; 1: the game doesn't clear away a car with bags on its seats.\r\n"
    "KeepCar=1\r\n"
    "; Tidy bags: behind your car, A packs the trunk's loot into as few bags as possible (dark when nothing to tidy).\r\n"
    "TidyBags=1\r\n"
    "; 1: tidy by itself, when turned on, when the game starts, and when you put a bag into a trunk with another.\r\n"
    "; Hold RB and tap D-pad down twice to turn it on and off in game (TidyShortcut=1).\r\n"
    "TidyAuto=0\r\n"
    "; 0: the prompt only shows when something can be tidied (no dark \"Nothing to tidy\").\r\n"
    "TidyShowNothing=1\r\n"
    "; 0: money, narcotics and jewelry never go in one bag, even if that takes more bags.\r\n"
    "TidyMixKinds=1\r\n"
    "; 1: your character goes through the bags when you tidy an open trunk.\r\n"
    "TidyMovement=1\r\n"
    "TidyShortcut=1\r\n",
    mvs::start,
    mvs::tick,
    mvs::stop,
};
