// Gas Can: refuel a car by hand with the jerry can.
//
// Hold the jerry can and walk to the fuel cap of the car you last drove. The game's own walk-up prompt offers to
// refuel it and shows how full the tank and the can are. Press it to start pouring and again to stop (or hold it, with
// HoldToRefuel=1). While pouring, the character faces the cap and can't switch weapons, fire or get into a car; the
// camera, map and pause menu stay free. Walking away, a full tank or an empty can ends it. An empty can is dropped.
// Electric cars are left alone.
//
// See NOTES.md for where every native, hash and value comes from.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "vf.h"

#define GC_ID "GasCan"
#define LOG(...) vf::log(GC_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(GC_ID, __VA_ARGS__)

namespace gascan {
namespace {
using vf::Entity;
using vf::Native;

// ---- game ids (1.0.2.1) --------------------------------------------------------------------------------------------
constexpr uint32_t kJerryCan = 0xA2FB1CAEu;          // WEAPON_PETROLCAN
constexpr uint32_t kJerryCanAmmo = 0x7E2CAA45u;      // its ammo item, when the game won't say
constexpr int kFullCan = 1000;                       // ammo of a full can
constexpr uint32_t kCapBone = 0xFA2741C9u;           // fuel cap bone
constexpr uint32_t kTankBone = 0x278DD8A3u;          // fuel tank bone, when there's no cap bone
constexpr uint32_t kElectricTag = 0xFA032743u;       // vehicle tag of electric cars
constexpr int32_t kPlainPrompt = int32_t(0x86466347u);   // prompt on the usual interact button
constexpr int32_t kOtherPrompt = int32_t(0xC0B37A4Cu);   // prompt on the other button (no clash with getting in)
constexpr uint32_t kAmmoReason = 0xE5191663u;        // reason hash for SET_PED_AMMO_BY_TYPE
constexpr int kKeepCamera = 256;                     // SET_PLAYER_CONTROL flag: the camera still turns
constexpr uint64_t kActionTable = 0x06191240;        // RVA: the input action hashes, by index
constexpr int kActionCount = 858;
constexpr uint64_t kPromptTextFallback = 0x5649534549505431ull;  // VISE's own id for its prompt text native

// ---- natives, by name through VISE (with their 1.0.2.1 hash if the lookup isn't there) ----------------------------
enum Nat {
    kCoords, kModel, kBoneByName, kBonePos, kToLocal, kToWorld, kLastVehicle, kInAnyVehicle, kHeldWeapon, kAmmoType,
    kGetAmmo, kSetAmmo, kDropWeapon, kVehicleTags, kFuelRead, kFuelSet, kRegisterPrompt, kPromptText, kGrantPrompt,
    kPromptDone, kUnregisterPrompt, kPromptAlive, kHoldTiming, kPromptRange, kFaceCoords, kClearFacing, kTurnToCoord,
    kClearTasks, kDisableAction, kControlPressed, kNoWeaponSwitch, kWeaponSwitch, kNoFiring, kPlayerControl, kPlayerId,
    kPauseFlags, kWalking, kRunning, kSprinting, kJumping, kFalling, kRagdoll, kClimbing, kVaulting, kNatCount
};
struct NatDef {
    const char* name;
    uint64_t hash;
};
const NatDef kNats[kNatCount] = {
    {"ENTITY::GET_ENTITY_COORDS", 0x6C660BB25792A0F9ull},
    {"ENTITY::GET_ENTITY_MODEL", 0x6DEF2C9A2589560Cull},
    {"ENTITY::GET_ENTITY_BONE_INDEX_BY_NAME", 0x3893EDB145357016ull},
    {"ENTITY::GET_WORLD_POSITION_OF_ENTITY_BONE", 0xCB97E35A7D305AF1ull},
    {"ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS", 0xD3651963B68394E5ull},
    {"ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS", 0x4F1ED7B7E7660CD7ull},
    {"PLAYER::GET_PLAYERS_LAST_VEHICLE", 0xF4F4E615D069188Dull},
    {"PED::IS_PED_IN_ANY_VEHICLE", 0xE2DA35F466854298ull},
    {"WEAPON::GET_SELECTED_PED_WEAPON", 0xA8FED2547BDA3A0Full},
    {"WEAPON::GET_PED_AMMO_TYPE_FROM_WEAPON", 0xCD94608B80152C74ull},
    {"WEAPON::GET_PED_AMMO_BY_TYPE", 0xAA86B93EC62DDFCEull},
    {"WEAPON::SET_PED_AMMO_BY_TYPE", 0xEE189281A02E1E0Full},
    {"WEAPON::MAKE_PED_DROP_WEAPON", 0x1AFD2C98310B39A2ull},
    {"VEHICLE::_GET_ALL_VEHICLE_TAGS", 0x6701043B76F92249ull},
    {"VEHICLE::_GET_VEHICLE_PETROL_CAPACITY_AND_LEVEL", 0x9D3825FF88C2ACF0ull},
    {"VEHICLE::_SET_PETROL_LEVEL_FRACTION", 0x27AF2B2CB362AC7Bull},
    {"PLAYER::_REGISTER_STANDALONE_INTERACTION", 0x80354D9FD1E3C19Full},
    {"VISE::_SET_INTERACTION_PROMPT_TEXT", kPromptTextFallback},
    {"PLAYER::_GRANT_INTERACTION", 0x1E2183CFA8476A5Bull},
    {"PLAYER::_GET_HAS_INTERACTION_BEEN_COMPLETED", 0xBBCAC00C33D6CC3Cull},
    {"PLAYER::_UNREGISTER_STANDALONE_INTERACTION", 0x00F6E2618E1D85F7ull},
    {"PLAYER::IS_PLAYER_CONTROL_ON", 0xBF3072E0CFFAE89Eull},  // on an interaction id: "is it still live"
    {"PLAYER::_SET_PLAYER_ACTION_PROMPT_HOLD_TIMING", 0x500B1E24F3ADC6D1ull},
    {"PLAYER::_SET_PLAYER_ACTION_PROMPT_INTERACT_DISTANCE", 0xFFF1E79D2F051FFCull},
    {"PED::_SET_FORCED_FACING_COORDS", 0x6A27F4C73C40C1A5ull},
    {"PED::_CLEAR_FORCED_FACING", 0x1C20467F01ED5D89ull},
    {"TASK::TASK_TURN_PED_TO_FACE_COORD", 0xF53C7A8EE2256CF5ull},
    {"TASK::CLEAR_PED_TASKS", 0xE9500D321E10C3EDull},
    {"PAD::DISABLE_CONTROL_ACTION", 0xF863094301664992ull},
    {"PAD::IS_CONTROL_PRESSED", 0x6A8DA5B50C5DE432ull},
    {"WEAPON::_DISABLE_WEAPON_SELECTION_FOR_PED", 0x91C88489A4B3C205ull},
    {"WEAPON::_ENABLE_WEAPON_SELECTION_FOR_PED", 0xF3EC1BE581569450ull},
    {"PLAYER::DISABLE_PLAYER_FIRING", 0x2A060376D68F6D60ull},
    {"PLAYER::SET_PLAYER_CONTROL", 0xD9EE36D7A7D55161ull},
    {"PLAYER::PLAYER_ID", 0xBE0F39BFDF49C015ull},
    {"MISC::_GET_PAUSE_STATE_FLAGS", 0x720E1FEEB8C2F549ull},
    {"TASK::IS_PED_WALKING", 0xD464F8E521B3E7B4ull},
    {"TASK::IS_PED_RUNNING", 0xE890D75D3AD79003ull},
    {"TASK::IS_PED_SPRINTING", 0xD3F03E97A81BA832ull},
    {"PED::IS_PED_JUMPING", 0xFF5F4068312543A6ull},
    {"PED::IS_PED_FALLING", 0x0E3B205C046D5EFDull},
    {"PED::IS_PED_RAGDOLL", 0xA7E3A4AAB81B1688ull},
    {"PED::IS_PED_CLIMBING", 0xB74019DCAC1734B0ull},
    {"PED::IS_PED_VAULTING", 0x0A8CF4A1EE838F2Eull},
};
uint64_t g_nat[kNatCount] = {};

void resolveNatives() {
    const vise_host_api_v1* h = vf::host();
    const bool canLookUp = h && h->size >= offsetof(vise_host_api_v1, resolve_native_name) + sizeof(h->resolve_native_name) &&
                           h->resolve_native_name;
    int byHash = 0;
    for (int i = 0; i < kNatCount; ++i) {
        uint64_t id = 0;
        if (canLookUp) {
            vise_str_view_t name{kNats[i].name, strlen(kNats[i].name)};
            if (h->resolve_native_name(h->ctx, name, &id) != VISE_OK) id = 0;
        }
        if (!id) {
            id = kNats[i].hash;
            if (i != kPromptText) ++byHash;
        }
        g_nat[i] = id;
    }
    if (byHash) LOG("%d native(s) not found by name; using their 1.0.2.1 hashes", byHash);
}

bool run(Native& n, Nat which) { return g_nat[which] && n.call(g_nat[which]); }

// ---- small helpers -------------------------------------------------------------------------------------------------
struct V3 {
    float x = 0, y = 0, z = 0;
};
uint64_t bits(float f) {
    uint32_t b;
    memcpy(&b, &f, 4);
    return b;
}
float fromBits(uint64_t v) {
    const uint32_t b = uint32_t(v);
    float f;
    memcpy(&f, &b, 4);
    return f;
}
// A vector takes two cells: x and y in the first, z in the second.
Native& vec(Native& n, const V3& v) { return n.arg(bits(v.x) | (bits(v.y) << 32)).arg(bits(v.z)); }
bool retVec(const Native& n, V3& out) {
    if (n.c.return_count < 2) return false;
    out = {fromBits(n.ret(0)), fromBits(n.ret(0) >> 32), fromBits(n.ret(1))};
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}
uint64_t ptrArg(const void* p) { return uint64_t(reinterpret_cast<uintptr_t>(p)); }

bool alive(const Entity& e) { return e.valid() && vf::exists(e); }
bool coords(const Entity& e, V3& out) {
    Native n;
    n.arg(e).arg(true);
    return run(n, kCoords) && retVec(n, out);
}
bool askPed(Nat which, const Entity& ped) {
    Native n;
    n.arg(ped);
    return run(n, which) && n.retBool();
}
int playerId() {
    Native n;
    return run(n, kPlayerId) ? n.retInt() : 0;
}
bool paused() {
    Native n;
    return run(n, kPauseFlags) && n.retInt() != 0;
}

// MurmurHash3 x64-128 (the public-domain reference algorithm), folded to 64 bits as h1 + h2, over the lower-case name.
// This is how 1.0.2.1 hashes model names: GET_ENTITY_MODEL returns it.
uint64_t rotl(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
uint64_t mix(uint64_t k) {
    k ^= k >> 33;
    k *= 0xFF51AFD7ED558CCDull;
    k ^= k >> 33;
    k *= 0xC4CEB9FE1A85EC53ull;
    k ^= k >> 33;
    return k;
}
uint64_t modelHash(const char* name) {
    char s[128] = {};
    size_t len = 0;
    for (; name[len] && len < sizeof(s) - 1; ++len) {
        char c = name[len];
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
        if (c == '\\') c = '/';
        s[len] = c;
    }
    const uint64_t c1 = 0x87C37B91114253D5ull, c2 = 0x4CF5AD432745937Full;
    uint64_t h1 = 0, h2 = 0;
    const size_t blocks = len / 16;
    for (size_t i = 0; i < blocks; ++i) {
        uint64_t a, b;
        memcpy(&a, s + i * 16, 8);
        memcpy(&b, s + i * 16 + 8, 8);
        a *= c1, a = rotl(a, 31), a *= c2, h1 ^= a;
        h1 = rotl(h1, 27) + h2, h1 = h1 * 5 + 0x52DCE729;
        b *= c2, b = rotl(b, 33), b *= c1, h2 ^= b;
        h2 = rotl(h2, 31) + h1, h2 = h2 * 5 + 0x38495AB5;
    }
    const unsigned char* tail = reinterpret_cast<const unsigned char*>(s + blocks * 16);
    const size_t rest = len & 15;
    uint64_t a = 0, b = 0;
    for (size_t i = rest; i > 8; --i) b ^= uint64_t(tail[i - 1]) << ((i - 9) * 8);
    if (rest > 8) b *= c2, b = rotl(b, 33), b *= c1, h2 ^= b;
    for (size_t i = std::min<size_t>(rest, 8); i > 0; --i) a ^= uint64_t(tail[i - 1]) << ((i - 1) * 8);
    if (rest > 0) a *= c1, a = rotl(a, 31), a *= c2, h1 ^= a;
    h1 ^= len, h2 ^= len;
    h1 += h2, h2 += h1;
    h1 = mix(h1), h2 = mix(h2);
    return h1 + h2;  // the reference's first output word
}

// ---- settings ------------------------------------------------------------------------------------------------------
struct CapNudge {
    uint64_t model = 0;
    float out = 0, dx = 0, dy = 0, dz = 0;  // outward along the car's side, then right, forward, up (m)
};
struct Settings {
    float canLiters = 15.0f;
    float pourRate = 0.5f;       // liters per second
    float promptRadius = 3.5f;   // the prompt shows this close to the cap (m)
    float interactRadius = 1.0f; // and can be used this close (m)
    float textRefresh = 0.25f;   // seconds between readout updates
    bool lockPlayer = true;
    bool holdMode = false;
    int holdMs = 550;
    bool otherButton = true;
    std::vector<CapNudge> nudges;
};
Settings g_set;

// CapOverrides= entries split by '|': <model name or 0x hash>:<outward>[,<right>,<forward>,<up>]
void readNudges(const char* text) {
    g_set.nudges.clear();
    const char* p = text;
    while (*p) {
        const char* end = strchr(p, '|');
        const size_t n = end ? size_t(end - p) : strlen(p);
        char item[160] = {};
        memcpy(item, p, std::min(n, sizeof(item) - 1));
        p += n + (end ? 1 : 0);
        char* colon = strchr(item, ':');
        if (!colon) continue;
        *colon = 0;
        char* key = item;
        while (*key == ' ' || *key == '\t') ++key;
        for (char* t = colon - 1; t >= key && (*t == ' ' || *t == '\t'); --t) *t = 0;
        if (!*key) continue;
        for (char* c = colon + 1; *c; ++c)
            if (*c == ',') *c = ' ';
        CapNudge nd;
        float v[4] = {};
        const int got = sscanf(colon + 1, "%f %f %f %f", &v[0], &v[1], &v[2], &v[3]);
        if (got < 1) continue;
        nd.out = v[0], nd.dx = v[1], nd.dy = v[2], nd.dz = v[3];
        if (key[0] == '0' && (key[1] == 'x' || key[1] == 'X'))
            nd.model = strtoull(key, nullptr, 16);
        else
            nd.model = modelHash(key);
        if (nd.model) g_set.nudges.push_back(nd);
    }
}

void loadSettings() {
    Settings s;
    s.canLiters = std::clamp(vf::iniFloat(GC_ID, "CanLiters", 15.0f), 1.0f, 200.0f);
    s.pourRate = std::clamp(vf::iniFloat(GC_ID, "PourRate", 0.5f), 0.05f, 25.0f);
    s.promptRadius = std::clamp(vf::iniFloat(GC_ID, "PromptRadius", 3.5f), 1.0f, 15.0f);
    s.interactRadius = std::clamp(vf::iniFloat(GC_ID, "InteractRadius", 1.0f), 0.5f, 5.0f);
    s.promptRadius = std::max(s.promptRadius, s.interactRadius);
    s.textRefresh = std::clamp(vf::iniFloat(GC_ID, "TextRefresh", 0.25f), 0.05f, 2.0f);
    s.lockPlayer = vf::iniBool(GC_ID, "LockPlayer", true);
    s.holdMode = vf::iniBool(GC_ID, "HoldToRefuel", false);
    s.holdMs = std::clamp(vf::iniInt(GC_ID, "HoldMs", 550), 100, 10000);
    s.otherButton = vf::iniBool(GC_ID, "AlternateKey", true);
    g_set = s;
    char list[512] = {};
    vf::iniString(GC_ID, "CapOverrides", "", list, sizeof(list));
    readNudges(list);
}

// ---- input actions -------------------------------------------------------------------------------------------------
// The game's input actions by index (a table of hashes in the image). Pouring uses two groups of them: the interact
// buttons (held, for HoldToRefuel) and the ones left free while the player is locked.
struct Span {
    int lo, hi;
};
constexpr int kEnterVehicle = 50;
constexpr Span kInteractSpans[] = {{19, 22},   {77, 77},   {101, 102}, {147, 153}, {425, 425}, {427, 428},
                                   {528, 548}, {677, 683}, {701, 704}};
constexpr Span kFreeSpans[] = {
    {0, 12},    {55, 55},   {112, 112}, {138, 138}, {140, 145}, {675, 675},  // camera look and zoom
    {48, 48},   {65, 70},                                                    // walk and sprint
    {394, 395},                                                              // pause
    {132, 134}, {362, 362}, {380, 393}, {396, 406}, {412, 424}, {429, 436},  // map and radar
    {517, 517}, {519, 519}, {524, 524}, {526, 526}, {563, 581},
};
template <size_t N>
bool inSpans(const Span (&spans)[N], int i) {
    for (const Span& s : spans)
        if (i >= s.lo && i <= s.hi) return true;
    return false;
}
std::vector<uint32_t> g_interactKeys, g_blockedKeys;

void readActions() {
    g_interactKeys.clear();
    g_blockedKeys.clear();
    static uint32_t table[kActionCount];
    if (!vf::gameBase() || !vf::readMem(vf::rva(kActionTable), table, sizeof(table))) {
        LOG("the input action table can't be read (not 1.0.2.1?): no hold mode, the player isn't locked while pouring");
        return;
    }
    for (int i = 1; i < kActionCount; ++i) {
        if (!table[i]) continue;
        const bool interact = inSpans(kInteractSpans, i);
        if (interact || (i == kEnterVehicle && !g_set.otherButton)) g_interactKeys.push_back(table[i]);
        if (!interact && !inSpans(kFreeSpans, i)) g_blockedKeys.push_back(table[i]);
    }
}

bool interactHeld() {
    for (uint32_t key : g_interactKeys) {
        Native n;
        n.arg(0).arg(key);
        if (run(n, kControlPressed) && n.retBool()) return true;
    }
    return false;
}

// ---- the can -------------------------------------------------------------------------------------------------------
uint32_t canAmmoType(const Entity& ped) {
    Native n;
    n.arg(ped).arg(kJerryCan);
    const uint32_t t = run(n, kAmmoType) ? uint32_t(n.ret()) : 0;
    return t ? t : kJerryCanAmmo;
}
int canAmmo(const Entity& ped) {
    Native n;
    n.arg(ped).arg(canAmmoType(ped));
    return run(n, kGetAmmo) ? std::clamp(n.retInt(), 0, kFullCan) : 0;
}
int litersToAmmo(double liters) { return int(std::lround(liters / g_set.canLiters * kFullCan)); }
// SET_PED_AMMO_BY_TYPE takes the new total; the game works out the difference and adds or removes that much.
void setCanAmmo(const Entity& ped, int ammo) {
    ammo = std::clamp(ammo, 0, kFullCan);
    Native n;
    n.arg(ped).arg(canAmmoType(ped)).arg(ammo).arg(kAmmoReason);
    run(n, kSetAmmo);
}
uint32_t heldWeapon(const Entity& ped) {
    Native n;
    n.arg(ped);
    return run(n, kHeldWeapon) ? uint32_t(n.ret()) : 0;
}

// ---- the car -------------------------------------------------------------------------------------------------------
bool fuel(const Entity& car, float& level, float& capacity) {
    alignas(16) float cap[4] = {}, lvl[4] = {};
    Native n;
    n.arg(car).arg(ptrArg(cap)).arg(ptrArg(lvl));
    if (!run(n, kFuelRead)) return false;
    capacity = cap[0];
    level = lvl[0];
    return std::isfinite(capacity) && std::isfinite(level);
}

// The car's tags come back as a pointer to the game's own array: count at +0x08, capacity +0x0C, stride +0x10, the
// hashes from +0x28. Every read is checked.
bool electric(const Entity& car) {
    static Entity known;
    static bool knownElectric = false;
    if (car == known) return knownElectric;
    alignas(16) uint64_t out[8] = {};
    Native n;
    n.arg(car).arg(ptrArg(out));
    bool yes = false;
    uint32_t head[3] = {};
    if (run(n, kVehicleTags) && out[0] >= 0x10000 &&
        vf::readMem(reinterpret_cast<const void*>(out[0] + 0x08), head, sizeof(head)) && head[0] && head[0] <= head[1] &&
        head[0] <= 256 && head[2] == 4) {
        uint32_t tags[256];
        if (vf::readMem(reinterpret_cast<const void*>(out[0] + 0x28), tags, head[0] * 4u))
            for (uint32_t i = 0; i < head[0] && !yes; ++i) yes = tags[i] == kElectricTag;
    }
    known = car;
    knownElectric = yes;
    return yes;
}

uint64_t modelOf(const Entity& e) {
    Native n;
    n.arg(e);
    return run(n, kModel) ? n.ret() : 0;
}

bool fuelCap(const Entity& car, V3& out) {
    int bone = -1;
    for (uint32_t name : {kCapBone, kTankBone}) {
        Native b;
        b.arg(car).arg(name);
        bone = run(b, kBoneByName) ? b.retInt() : -1;
        if (bone != -1) break;
    }
    if (bone == -1) return false;
    Native p;
    p.arg(car).arg(bone);
    if (!run(p, kBonePos) || !retVec(p, out)) return false;
    const uint64_t model = modelOf(car);
    static uint64_t told = 0;
    if (model && model != told) {
        told = model;
        DEBUG("car model 0x%016llX", (unsigned long long)model);
    }
    for (const CapNudge& nd : g_set.nudges) {
        if (nd.model != model) continue;
        Native l;
        vec(l.arg(car), out);
        V3 local;
        if (!run(l, kToLocal) || !retVec(l, local)) break;
        const float side = std::hypot(local.x, local.y);
        if (side > 0.05f && std::fabs(nd.out) > 0.0001f) {
            const float k = (side + nd.out) / side;
            local.x *= k;
            local.y *= k;
        }
        local.x += nd.dx;
        local.y += nd.dy;
        local.z += nd.dz;
        Native w;
        vec(w.arg(car), local);
        V3 moved;
        if (run(w, kToWorld) && retVec(w, moved)) out = moved;
        break;
    }
    return true;
}

// ---- the prompt ----------------------------------------------------------------------------------------------------
struct Prompt {
    int32_t id = 0;
    Entity car;
    bool holdUi = false;
    bool wasDone = false;
};
Prompt g_prompt;
alignas(16) char g_text[256];

bool promptAlive() {
    if (!g_prompt.id) return false;
    Native n;
    n.arg(g_prompt.id);
    return run(n, kPromptAlive) && n.retBool();
}
void setText(const char* text) {
    if (!g_prompt.id) return;
    snprintf(g_text, sizeof(g_text), "%s", text);
    Native n;
    n.arg(g_prompt.id).arg(ptrArg(g_text));
    run(n, kPromptText);
}
void hidePrompt() {
    if (promptAlive()) {
        Native n;
        n.arg(g_prompt.id);
        run(n, kUnregisterPrompt);
    }
    g_prompt = Prompt{};
}
bool showPrompt(const Entity& car, const V3& at, const char* text) {
    if (g_prompt.id && g_prompt.car == car && g_prompt.holdUi == g_set.holdMode && promptAlive()) return true;
    hidePrompt();
    Native reg;
    reg.arg(g_set.otherButton ? kOtherPrompt : kPlainPrompt);
    vec(reg, at).arg(Entity{});
    vec(reg, V3{}).arg(false).arg(false).arg(0).arg(false);
    if (!run(reg, kRegisterPrompt) || !reg.retInt()) {
        static bool told = false;
        if (!told) LOG("the game made no prompt");
        told = true;
        return false;
    }
    g_prompt.id = reg.retInt();
    g_prompt.car = car;
    g_prompt.holdUi = g_set.holdMode;
    setText(text);
    Native grant;
    grant.arg(g_prompt.id);
    if (!run(grant, kGrantPrompt)) {
        hidePrompt();
        return false;
    }
    if (g_set.holdMode) {
        Native h;
        h.arg(g_prompt.id).arg(g_set.holdMs).arg(0);
        run(h, kHoldTiming);
    }
    return true;
}
void setPromptRange(bool usable) {
    Native n;
    n.arg(g_prompt.id).arg(usable ? 2.5f : 0.01f);
    run(n, kPromptRange);
}
// Once per press.
bool promptPressed() {
    Native n;
    n.arg(g_prompt.id);
    const bool done = run(n, kPromptDone) && n.retBool();
    const bool fresh = done && !g_prompt.wasDone;
    g_prompt.wasDone = done;
    return fresh;
}

// ---- pouring -------------------------------------------------------------------------------------------------------
constexpr float kFullMargin = 0.05f;   // a tank this close to full (L) counts as full
constexpr int kEmptyAmmo = 10;         // a can with this much ammo or less counts as empty
constexpr double kSettle = 0.35;       // moving in the first moments of pouring doesn't stop it (s)
constexpr double kNoteTime = 2.0;      // "Tank full" and the like stay this long before the readout returns (s)

struct Pour {
    bool on = false;
    double time = 0;
    double canLiters = 0;   // what's left in the can, counted here and written back when pouring ends
    bool locked = false;
};
Pour g_pour;
float g_hold = 0;           // HoldToRefuel: how far the button has been held (0..1)
double g_textTimer = 0;
double g_noteTimer = 0;
double g_dropTimer = 0;     // the empty can is dropped when this runs out
bool g_running = false;

void lockPlayer(const Entity& ped) {
    if (!g_set.lockPlayer) return;
    g_pour.locked = true;
    const int player = playerId();
    Native c;
    c.arg(player).arg(false).arg(kKeepCamera);
    run(c, kPlayerControl);
    Native w;
    w.arg(ped).arg(true).arg(0);
    run(w, kNoWeaponSwitch);
    Native f;
    f.arg(player).arg(true);
    run(f, kNoFiring);
    for (uint32_t key : g_blockedKeys) {
        Native d;
        d.arg(0).arg(key).arg(true);
        run(d, kDisableAction);
    }
}
void unlockPlayer(const Entity& ped) {
    if (!g_pour.locked) return;
    g_pour.locked = false;
    Native c;
    c.arg(playerId()).arg(true).arg(0);
    run(c, kPlayerControl);
    if (!alive(ped)) return;
    Native w;
    w.arg(ped).arg(false);
    run(w, kWeaponSwitch);
}

void note(const char* text) {
    setText(text);
    g_noteTimer = kNoteTime;
}

// Ends pouring: the character is let go and the can's new contents are written back (or `ammo`, when given).
void endPour(const Entity& ped, int ammo = -1) {
    if (!g_pour.on) return;
    const double left = g_pour.canLiters;
    g_pour.on = false;
    g_hold = 0;
    if (alive(ped)) {
        Native f;
        f.arg(ped).arg(false).arg(false);
        run(f, kClearFacing);
    }
    unlockPlayer(ped);
    if (alive(ped)) {
        if (ammo < 0) ammo = litersToAmmo(left);
        setCanAmmo(ped, ammo);
        DEBUG("pouring ended: %.2f L left in the can, ammo set to %d", left, ammo);
    }
}

void startPour(const Entity& ped, const V3& cap, float level, float capacity) {
    if (level >= capacity - kFullMargin) {
        note("Tank full");
        return;
    }
    const int ammo = canAmmo(ped);
    if (ammo <= kEmptyAmmo) {
        note("Gas can empty");
        return;
    }
    g_pour = Pour{};
    g_pour.on = true;
    g_pour.canLiters = double(ammo) / kFullCan * g_set.canLiters;
    g_hold = 0;
    g_textTimer = g_set.textRefresh;  // the readout updates at once
    g_noteTimer = 0;
    Native t;
    vec(t.arg(ped), cap).arg(250);
    run(t, kTurnToCoord);
    Native f;
    vec(f.arg(ped), cap);
    run(f, kFaceCoords);
    lockPlayer(ped);
    DEBUG("pouring: tank %.2f/%.2f L, can %.2f L", level, capacity, g_pour.canLiters);
}

bool interrupted(const Entity& ped) {
    for (Nat q : {kWalking, kRunning, kSprinting, kJumping, kFalling, kRagdoll, kClimbing, kVaulting})
        if (askPed(q, ped)) return true;
    return false;
}

void readout(float level, float capacity, double canLiters) {
    char text[160];
    const double pct = canLiters / g_set.canLiters * 100.0;
    snprintf(text, sizeof(text), "%s  Tank %.1f/%.1f L  |  Can %.1f L (%.0f%%)", g_pour.on ? "Stop" : "Refuel", level,
             capacity, canLiters, pct);
    setText(text);
}

// The prompt is gone and nothing's being poured.
void clearAll(const Entity& ped) {
    endPour(ped);
    hidePrompt();
    g_hold = 0;
}

// ---- every tick ----------------------------------------------------------------------------------------------------
void tick(double dtIn) {
    if (!g_running) return;
    const double dt = dtIn > 0 && dtIn < 1 ? dtIn : 0.033;
    const Entity ped = vf::playerPed();

    // The empty can: dropped a moment after its contents are set, so the game has taken the change.
    if (g_dropTimer > 0) {
        g_dropTimer -= dt;
        if (g_dropTimer <= 0 && alive(ped)) {
            Native d;
            d.arg(ped).arg(true).arg(0).arg(false).arg(false);
            run(d, kDropWeapon);
            DEBUG("empty can dropped");
        }
        return;
    }
    if (paused()) return;
    if (!alive(ped)) {
        clearAll(ped);
        return;
    }

    Native inCar;
    inCar.arg(ped).arg(false).arg(false).arg(false);
    if ((run(inCar, kInAnyVehicle) && inCar.retBool()) || (!g_pour.on && heldWeapon(ped) != kJerryCan)) {
        clearAll(ped);
        return;
    }
    Native lastN;
    const Entity car = run(lastN, kLastVehicle) ? lastN.retEntity() : Entity{};
    float level = 0, capacity = 0;
    V3 cap, me;
    if (!alive(car) || !fuel(car, level, capacity) || capacity <= 0.1f || electric(car) || !fuelCap(car, cap) ||
        !coords(ped, me)) {
        clearAll(ped);
        return;
    }

    // A cap above the character's waist is harder to reach: both radii grow with the height difference.
    const float reach = std::min(1.2f, std::max(0.0f, cap.z - me.z) * 0.5f);
    const float flat = std::hypot(me.x - cap.x, me.y - cap.y);
    if (flat > g_set.promptRadius + reach) {
        clearAll(ped);
        return;
    }
    const bool usable = flat <= g_set.interactRadius + reach;
    if (g_pour.on && !usable) endPour(ped);

    const int32_t before = g_prompt.id;
    if (!showPrompt(car, cap, g_pour.on ? "Stop" : "Refuel")) return;
    if (g_prompt.id != before) g_textTimer = g_set.textRefresh;  // a new prompt gets the readout at once
    setPromptRange(usable);

    // The button.
    if (!g_pour.on && g_set.holdMode) {
        if (usable && interactHeld()) {
            g_hold = std::min(1.0f, g_hold + float(dt) / (float(g_set.holdMs) / 1000.0f));
            if (g_hold >= 1.0f) {
                g_hold = 0;
                // On the usual button the game also starts getting into the car: cancel that.
                if (!g_set.otherButton) {
                    Native c;
                    c.arg(ped).arg(false).arg(false);
                    run(c, kClearTasks);
                }
                startPour(ped, cap, level, capacity);
            }
        } else {
            g_hold = 0;
        }
    } else if (promptPressed() && usable) {
        if (!g_pour.on)
            startPour(ped, cap, level, capacity);
        else if (!g_set.holdMode)
            endPour(ped);
    }

    if (!g_pour.on) {
        g_noteTimer = std::max(0.0, g_noteTimer - dt);
        g_textTimer += dt;
        if (g_noteTimer <= 0 && g_textTimer >= g_set.textRefresh) {
            g_textTimer = 0;
            readout(level, capacity, double(canAmmo(ped)) / kFullCan * g_set.canLiters);
        }
        return;
    }

    // Pouring.
    lockPlayer(ped);
    g_pour.time += dt;
    if ((g_set.holdMode && !interactHeld()) || (g_pour.time > kSettle && interrupted(ped))) {
        endPour(ped);
        return;
    }
    if (g_pour.canLiters <= 0.01) {
        g_pour.canLiters = 0;
        endPour(ped, 1);  // a can with a drop left is what gets dropped
        note("Gas can empty");
        g_dropTimer = 0.15;
        return;
    }
    if (level >= capacity - kFullMargin) {
        endPour(ped);
        note("Tank full");
        return;
    }
    const double poured = std::min({double(g_set.pourRate) * dt, double(capacity - level), g_pour.canLiters});
    const float newLevel = float(level + poured);
    Native s;
    s.arg(car).arg(std::clamp(newLevel / capacity, 0.0f, 1.0f));
    run(s, kFuelSet);
    g_pour.canLiters = std::max(0.0, g_pour.canLiters - poured);
    g_textTimer += dt;
    if (g_textTimer >= g_set.textRefresh) {
        g_textTimer = 0;
        readout(newLevel, capacity, g_pour.canLiters);
    }
}

bool start() {
    loadSettings();
    resolveNatives();
    readActions();
    g_prompt = Prompt{};
    g_pour = Pour{};
    g_hold = 0;
    g_textTimer = g_noteTimer = g_dropTimer = 0;
    g_running = true;
    LOG("ready: hold the jerry can at a car's fuel cap (%.0f L can, %.2f L/s, %s, %d cap override(s))",
        g_set.canLiters, g_set.pourRate, g_set.holdMode ? "hold to pour" : "press to pour",
        int(g_set.nudges.size()));
    return true;
}

void stop() {
    if (!g_running) return;
    g_running = false;
    clearAll(vf::playerPed());
    g_dropTimer = 0;
}

}  // namespace
}  // namespace gascan

VF_FIX(GasCan) = {
    GC_ID,
    "Gas can refueling",
    "Refuel a car by hand with the jerry can: hold it at the fuel cap and use the prompt.",
    "0.1.0",
    true,
    "; Liters in a full jerry can.\r\n"
    "CanLiters=15\r\n"
    "; Liters poured per second.\r\n"
    "PourRate=0.5\r\n"
    "; The prompt shows this close to the fuel cap (m).\r\n"
    "PromptRadius=3.5\r\n"
    "; And can be used this close (m).\r\n"
    "InteractRadius=1.0\r\n"
    "; Seconds between updates of the tank and can readout.\r\n"
    "TextRefresh=0.25\r\n"
    "; While pouring, no weapon switching, firing or getting into cars (1), or no lock (0).\r\n"
    "LockPlayer=1\r\n"
    "; Hold the button to pour and let go to stop (1), or press to start and press again to stop (0).\r\n"
    "HoldToRefuel=0\r\n"
    "; With HoldToRefuel=1: how long to hold before pouring starts (ms).\r\n"
    "HoldMs=550\r\n"
    "; Use the other interact button, so the prompt doesn't clash with getting in (1), or the usual one (0).\r\n"
    "AlternateKey=1\r\n"
    "; Fuel cap nudges for cars whose cap is off: <model name or 0x hash>:<out>[,<right>,<forward>,<up>] in meters,\r\n"
    "; entries split by |. DebugLog=1 logs each car's model hash. Example: CapOverrides=digger:0.25\r\n"
    "CapOverrides=\r\n",
    gascan::start,
    gascan::tick,
    gascan::stop,
};
