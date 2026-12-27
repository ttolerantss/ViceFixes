// More Vehicle Storage: bags on the back seats.
//
// Carry a bag to a back door of a parked car with four or more seats and the game's own walk-up prompt offers to put it
// on that back seat, one bag per seat. At the same door the prompt takes it back into your hands. The door opens, the
// bag goes on (or comes off) the seat and the door shuts. Whenever something goes wrong (somebody needs the seat and
// the other one is taken, the car burns or goes away, the fix is switched off) the bag is put on the ground beside the
// car. A bag is never deleted.
//
// Ported, with changes, from Back Seat Bags by ZBGC (MIT, https://github.com/ZBGC/Back-Seat-Bags, commit 36d3d29), a
// VISE Luau script: its natives and their arguments, the seat and door bones, the offsets, the carry flag and slots,
// the timings and the order of every step. Here the natives are called by the names VISE resolves, from the fix's tick.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "mvs.h"

namespace mvs {
namespace {
using vf::Entity;
using vf::Native;

// ---- natives, resolved by name through VISE -----------------------------------------------------------------------
enum Nat {
    kCoords, kIsDead, kModel, kIsCar, kSeatCount, kModelDims, kBoneByName, kBonePos, kToLocal, kToWorld, kPedInSeat,
    kDoorAngle, kDoorBroken, kDoorOpen, kDoorShut, kTaskOpenDoor, kTaskDoorInteract, kIsMission, kSetMission,
    kCarryFlag, kVisible, kDetach, kHeading, kSetCoords, kVelocity, kAttach, kAttachedTo, kIsCarrying, kFirstCarried,
    kIsObject, kAtSlot, kSpeed, kLastVehicle, kClosestVehicle, kLockStatus, kSeatFree, kClearTasks, kTaskCarriable,
    kInAnyVehicle, kRegisterPrompt, kPromptText, kGrantPrompt, kPromptDone, kUnregisterPrompt, kPromptAlive, kNatCount
};
const char* const kNatNames[kNatCount] = {
    "ENTITY::GET_ENTITY_COORDS",
    "ENTITY::IS_ENTITY_DEAD",
    "ENTITY::GET_ENTITY_MODEL",
    "VEHICLE::IS_THIS_MODEL_A_CAR",
    "VEHICLE::GET_VEHICLE_MODEL_NUMBER_OF_SEATS",
    "MISC::GET_MODEL_DIMENSIONS",
    "ENTITY::GET_ENTITY_BONE_INDEX_BY_NAME",
    "ENTITY::GET_WORLD_POSITION_OF_ENTITY_BONE",
    "ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS",
    "ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS",
    "VEHICLE::GET_PED_IN_VEHICLE_SEAT",
    "VEHICLE::GET_VEHICLE_DOOR_ANGLE_RATIO",
    "VEHICLE::_IS_VEHICLE_DOOR_BROKEN",
    "VEHICLE::SET_VEHICLE_DOOR_OPEN",
    "VEHICLE::SET_VEHICLE_DOOR_SHUT",
    "TASK::TASK_OPEN_VEHICLE_DOOR",
    "TASK::_TASK_VEHICLE_DOOR_INTERACT",
    "ENTITY::IS_ENTITY_A_MISSION_ENTITY",
    "ENTITY::SET_ENTITY_AS_MISSION_ENTITY",
    "ENTITY::_SET_ENTITY_CARRYING_FLAG",
    "ENTITY::SET_ENTITY_VISIBLE",
    "ENTITY::DETACH_ENTITY",
    "ENTITY::GET_ENTITY_HEADING",
    "ENTITY::SET_ENTITY_COORDS_NO_OFFSET",
    "ENTITY::SET_ENTITY_VELOCITY",
    "ENTITY::ATTACH_ENTITY_TO_ENTITY",
    "ENTITY::IS_ENTITY_ATTACHED_TO_ENTITY",
    "ENTITY::_GET_IS_CARRYING_SOMETHING",
    "PED::_GET_FIRST_ENTITY_PED_IS_CARRYING",
    "ENTITY::IS_ENTITY_AN_OBJECT",
    "ENTITY::_GET_ENTITY_ATTACHED_AT_SLOT",
    "ENTITY::GET_ENTITY_SPEED",
    "PED::_GET_LAST_VEHICLE_PED_WAS_USING",
    "VEHICLE::GET_CLOSEST_VEHICLE",
    "VEHICLE::GET_VEHICLE_DOOR_LOCK_STATUS",
    "VEHICLE::IS_VEHICLE_SEAT_FREE",
    "TASK::CLEAR_PED_TASKS",
    "TASK::TASK_CARRIABLE",
    "PED::IS_PED_IN_ANY_VEHICLE",
    "PLAYER::_REGISTER_STANDALONE_INTERACTION",
    "VISE::_SET_INTERACTION_PROMPT_TEXT",
    "PLAYER::_GRANT_INTERACTION",
    "PLAYER::_GET_HAS_INTERACTION_BEEN_COMPLETED",
    "PLAYER::_UNREGISTER_STANDALONE_INTERACTION",
    "PLAYER::IS_PLAYER_CONTROL_ON",  // on an interaction id: "is it still live"
};
uint64_t g_nat[kNatCount] = {};
constexpr uint64_t kPromptTextFallback = 0x5649534549505431ull;  // VISE's own id for its prompt text native

bool resolveNatives() {
    const vise_host_api_v1* h = vf::host();
    if (!h || h->size < offsetof(vise_host_api_v1, resolve_native_name) + sizeof(h->resolve_native_name) ||
        !h->resolve_native_name) {
        LOG("back seats: this VISE can't look natives up by name");
        return false;
    }
    bool ok = true;
    for (int i = 0; i < kNatCount; ++i) {
        vise_str_view_t name{kNatNames[i], strlen(kNatNames[i])};
        uint64_t id = 0;
        if (h->resolve_native_name(h->ctx, name, &id) != VISE_OK || !id) {
            if (i == kPromptText) {
                id = kPromptTextFallback;
            } else {
                LOG("back seats: VISE doesn't know %s", kNatNames[i]);
                ok = false;
            }
        }
        g_nat[i] = id;
    }
    return ok;
}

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
V3 retVec(const Native& n) {
    V3 v;
    v.x = fromBits(n.ret(0));
    v.y = fromBits(n.ret(0) >> 32);
    v.z = fromBits(n.ret(1));
    return v;
}
bool run(Native& n, Nat which) { return g_nat[which] && n.call(g_nat[which]); }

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

// ---- small game questions -----------------------------------------------------------------------------------------
bool alive(const Entity& e) { return e.valid() && vf::exists(e); }

bool coords(const Entity& e, V3& out) {
    Native n;
    n.arg(e).arg(false);
    if (!run(n, kCoords) || n.c.return_count < 2) return false;
    out = retVec(n);
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}
bool toLocal(const Entity& e, const V3& world, V3& out) {
    Native n;
    vec(n.arg(e), world);
    if (!run(n, kToLocal) || n.c.return_count < 2) return false;
    out = retVec(n);
    return std::isfinite(out.x) && std::isfinite(out.y);
}
bool toWorld(const Entity& e, const V3& local, V3& out) {
    Native n;
    vec(n.arg(e), local);
    if (!run(n, kToWorld) || n.c.return_count < 2) return false;
    out = retVec(n);
    return true;
}
bool askBool(Nat which, const Entity& e) {
    Native n;
    n.arg(e);
    return run(n, which) && n.retBool();
}
bool isDead(const Entity& e) { return askBool(kIsDead, e); }
float speedOf(const Entity& e) {
    Native n;
    n.arg(e);
    return run(n, kSpeed) ? n.retFloat() : 0.0f;
}
uint64_t modelOf(const Entity& e) {
    Native n;
    n.arg(e);
    return run(n, kModel) ? n.ret() : 0;
}
// A model's size along x, y and z (m), or false.
bool modelSize(uint64_t model, V3& out) {
    alignas(16) float lo[4] = {}, hi[4] = {};
    Native n;
    n.arg(model).arg(uint64_t(reinterpret_cast<uintptr_t>(lo))).arg(uint64_t(reinterpret_cast<uintptr_t>(hi)));
    if (!run(n, kModelDims)) return false;
    out = {std::fabs(hi[0] - lo[0]), std::fabs(hi[1] - lo[1]), std::fabs(hi[2] - lo[2])};
    return true;
}
float dist2(const V3& a, const V3& b) {
    return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z);
}

// ---- the car ------------------------------------------------------------------------------------------------------
// Doors: 0 front left, 1 back left, 2 front right, 3 back right. Seats 1 and 2 are the back ones.
struct SeatDef {
    const char* name;
    uint32_t seatBone;
    uint32_t doorBone;
    int door;
};
constexpr SeatDef kSeatDefs[2] = {
    {"left", joaat("seat_dside_r"), joaat("door_dside_r"), 1},
    {"right", joaat("seat_pside_r"), joaat("door_pside_r"), 3},
};

struct Seat {
    int id = 0;  // 1 left, 2 right (also the seat for TASK_OPEN_VEHICLE_DOOR)
    int door = 0;
    int bone = -1;
    V3 at;          // the seat bone, in the car's own space
    float hinge = 0;  // where the back door starts, forward along the car (m)
    int side = 1;   // -1 left, 1 right
    const char* name = "";
};

struct Car {
    Entity car;
    bool usable = false;
    uint64_t model = 0;
    float half = 1.0f;  // half the car's width
    Seat seats[2];
    int seatCount = 0;
};
std::vector<Car> g_cars;  // what a car offers, worked out once per car

struct Stored {
    Entity bag, car;
    Seat seat;
    uint64_t model = 0;
    int slot = 0;
    float age = 0, farthest = 0;
};
std::vector<Stored> g_stored;  // bags on seats
std::vector<Entity> g_pinned;  // things this fix asked the game to keep

const Car* carInfo(const Entity& car) {
    for (const Car& c : g_cars)
        if (c.car == car) return c.usable ? &c : nullptr;
    if (g_cars.size() > 150) {  // forget old cars now and then, but never one with bags in it
        std::vector<Car> keep;
        for (const Car& c : g_cars)
            for (const Stored& s : g_stored)
                if (s.car == c.car) {
                    keep.push_back(c);
                    break;
                }
        g_cars.swap(keep);
    }
    g_cars.push_back(Car{});
    Car c;
    c.car = car;
    c.model = modelOf(car);
    Native isCar;
    isCar.arg(c.model);
    Native seats;
    seats.arg(c.model);
    if (!c.model || !run(isCar, kIsCar) || !isCar.retBool() || !run(seats, kSeatCount) || seats.retInt() < 4) {
        g_cars.back() = c;
        return nullptr;
    }
    V3 size;
    if (modelSize(c.model, size) && size.x > 1.0f) c.half = size.x / 2;
    for (int i = 0; i < 2; ++i) {
        const SeatDef& d = kSeatDefs[i];
        Native sb, db;
        sb.arg(car).arg(unsigned(d.seatBone));
        db.arg(car).arg(unsigned(d.doorBone));
        const int seatBone = run(sb, kBoneByName) ? sb.retInt() : -1;
        const int doorBone = run(db, kBoneByName) ? db.retInt() : -1;
        if (seatBone < 0 || doorBone < 0) continue;
        Native wp;
        wp.arg(car).arg(seatBone);
        V3 local;
        if (!run(wp, kBonePos) || wp.c.return_count < 2 || !toLocal(car, retVec(wp), local)) continue;
        if (std::fabs(local.x) <= 0.1f || std::fabs(local.x) >= 2.0f) continue;
        Seat s;
        s.id = i + 1;
        s.door = d.door;
        s.bone = seatBone;
        s.at = local;
        s.side = local.x < 0 ? -1 : 1;
        s.name = d.name;
        // The back door starts at its hinge; without a usable door bone, a little ahead of the seat.
        s.hinge = local.y + 0.55f;
        Native dp;
        dp.arg(car).arg(doorBone);
        V3 door;
        if (run(dp, kBonePos) && dp.c.return_count >= 2 && toLocal(car, retVec(dp), door) && door.y > local.y - 0.1f &&
            door.y < local.y + 1.3f)
            s.hinge = door.y;
        c.seats[c.seatCount++] = s;
    }
    c.usable = c.seatCount > 0;
    g_cars.back() = c;
    if (!c.usable) return nullptr;
    LOG("car %016llX: %d back seat(s), half width %.2f", (unsigned long long)c.model, c.seatCount, c.half);
    return &g_cars.back();
}
const Car* knownCar(const Entity& car) {
    for (const Car& c : g_cars)
        if (c.car == car && c.usable) return &c;
    return nullptr;
}

// Somebody sitting on that side of the back?
bool sitter(const Entity& car, const Seat& seat) {
    for (int s = 1; s <= 2; ++s) {
        Native n;
        n.arg(car).arg(s);
        if (!run(n, kPedInSeat)) continue;
        const Entity ped = n.retEntity();
        V3 at, local;
        if (alive(ped) && coords(ped, at) && toLocal(car, at, local) && (local.x < 0 ? -1 : 1) == seat.side) return true;
    }
    return false;
}

float doorAngle(const Entity& car, const Seat& seat) {
    Native n;
    n.arg(car).arg(seat.door);
    return run(n, kDoorAngle) ? std::fabs(n.retFloat()) : 0.0f;
}
// A door that's broken off, or already open, is left as it is.
bool doorNeedsOpening(const Entity& car, const Seat& seat) {
    Native n;
    n.arg(car).arg(seat.door);
    const bool broken = run(n, kDoorBroken) && n.retBool();
    return !broken && doorAngle(car, seat) <= 0.4f;
}
void openDoor(const Entity& car, const Seat& seat) {
    Native n;
    n.arg(car).arg(seat.door).arg(false).arg(false);
    run(n, kDoorOpen);
}
void shutDoor(const Entity& car, const Seat& seat) {
    if (!alive(car)) return;
    Native n;
    n.arg(car).arg(seat.door).arg(false);
    run(n, kDoorShut);
}

// Ask the character to work the door by hand (DoorAnimation=1). A way that did nothing once isn't tried again.
bool g_handGaveUp[2] = {};  // [0] shutting, [1] opening
bool doorByHand(const Entity& ped, const Entity& car, const Seat& seat, bool open) {
    if (!cfg().animation || g_handGaveUp[open ? 1 : 0]) return false;
    Native n;
    bool ok;
    if (open) {
        n.arg(ped).arg(car).arg(-1).arg(seat.id).arg(1.0f);
        ok = run(n, kTaskOpenDoor);
    } else {
        // What to work on: the car (its handle at +16), which is a thing in the world (2 at +52).
        alignas(16) uint8_t target[96] = {};
        memcpy(target + 16, &car, sizeof(car));
        const uint32_t worldThing = 2;
        memcpy(target + 52, &worldThing, sizeof(worldThing));
        n.arg(ped).arg(uint64_t(reinterpret_cast<uintptr_t>(target))).arg(seat.door).arg(0);
        ok = run(n, kTaskDoorInteract);
    }
    if (!ok) {
        g_handGaveUp[open ? 1 : 0] = true;
        LOG("back seats: the door task didn't start; the door works by itself from now on");
    }
    return ok;
}

// ---- the bags -----------------------------------------------------------------------------------------------------
constexpr uint64_t kCarriedInCar = 0x0001000000000000ull;  // the carry flag the game sets while a bag rides in a car
constexpr int kCarryNow = 512;                             // straight into the hands, as when you step out of a car
constexpr int kHoldSlots[] = {-2095170587, -914080701, -458109080, -1040871746, -2010847512};  // where peds hold things

bool pinned(const Entity& e) {
    for (const Entity& p : g_pinned)
        if (p == e) return true;
    return false;
}
void pin(const Entity& e) {
    if (pinned(e)) return;
    Native q;
    q.arg(e);
    if (!run(q, kIsMission) || q.retBool()) return;  // already the game's (or a mission's): leave it
    Native n;
    n.arg(e).arg(true).arg(true);
    if (run(n, kSetMission)) g_pinned.push_back(e);
}
void unpin(const Entity& e) {
    for (size_t i = 0; i < g_pinned.size(); ++i) {
        if (g_pinned[i] != e) continue;
        g_pinned.erase(g_pinned.begin() + i);
        if (alive(e)) {
            Native n;
            n.arg(e).arg(false).arg(true);
            run(n, kSetMission);
        }
        return;
    }
}

Stored* bagOn(const Entity& car, int seatId) {
    for (Stored& s : g_stored)
        if (s.car == car && s.seat.id == seatId) return &s;
    return nullptr;
}

void forget(const Entity& bag) {
    Entity car;
    for (size_t i = 0; i < g_stored.size(); ++i)
        if (g_stored[i].bag == bag) {
            car = g_stored[i].car;
            g_stored.erase(g_stored.begin() + i);
            break;
        }
    unpin(bag);
    if (!car.valid()) return;
    for (const Stored& s : g_stored)
        if (s.car == car) return;
    unpin(car);
}

void loosen(const Entity& bag) {
    Native flag, show, off;
    flag.arg(bag).arg(kCarriedInCar).arg(false);
    run(flag, kCarryFlag);
    show.arg(bag).arg(true);
    run(show, kVisible);
    off.arg(bag).arg(true).arg(true);
    run(off, kDetach);
}

// On the ground beside the back door, whichever way the car has ended up.
void putBeside(const Entity& car, const Seat& seat, const Entity& bag, float gap) {
    V3 at;
    Native h;
    h.arg(car);
    if (!coords(car, at) || !run(h, kHeading)) return;
    const Car* info = knownCar(car);
    const float a = h.retFloat() * 3.14159265f / 180.0f;
    const float out = float(seat.side) * ((info ? info->half : 1.0f) + gap);
    V3 to{at.x + out * std::cos(a) - seat.at.y * std::sin(a), at.y + out * std::sin(a) + seat.at.y * std::cos(a),
          at.z + 0.35f};
    Native place;
    vec(place.arg(bag), to).arg(false).arg(false).arg(false).arg(-1.0f);
    run(place, kSetCoords);
    Native v;
    vec(v.arg(bag), V3{0.0f, 0.0f, -0.2f});
    run(v, kVelocity);
}

void dropBag(const Stored& s, const char* why, float gap = 0.6f) {
    const Stored copy = s;  // forget() removes the entry
    if (alive(copy.bag)) {
        loosen(copy.bag);
        if (alive(copy.car)) putBeside(copy.car, copy.seat, copy.bag, gap);
        LOG("bag %016llX put beside the car: %s", (unsigned long long)copy.model, why);
    } else {
        LOG("bag %016llX was already gone (%s)", (unsigned long long)copy.model, why);
    }
    forget(copy.bag);
}

void fixToSeat(const Entity& bag, const Entity& car, const Seat& seat) {
    const Config& c = cfg();
    Native flag, off, on;
    flag.arg(bag).arg(kCarriedInCar).arg(true);
    run(flag, kCarryFlag);
    off.arg(bag).arg(true).arg(true);
    run(off, kDetach);
    on.arg(bag).arg(car).arg(seat.bone);
    vec(on, V3{c.seatX, c.seatY, c.seatZ});
    vec(on, V3{0.0f, 0.0f, c.seatTurn});
    on.arg(false).arg(false).arg(false).arg(false).arg(2);
    run(on, kAttach);
}

bool attached(const Entity& bag, const Entity& to) {
    Native n;
    n.arg(bag).arg(to);
    return run(n, kAttachedTo) && n.retBool();
}

// The bag in the player's hands (not a person over the shoulder, nothing too small or too long), or none.
struct ModelFit {
    uint64_t model;
    bool fits;
};
std::vector<ModelFit> g_fits;
Entity carriedBag(const Entity& ped, uint64_t* modelOut = nullptr) {
    if (!askBool(kIsCarrying, ped)) return {};
    Native n;
    n.arg(ped);
    if (!run(n, kFirstCarried)) return {};
    const Entity bag = n.retEntity();
    if (!alive(bag) || !askBool(kIsObject, bag)) return {};
    const uint64_t model = modelOf(bag);
    bool fits = false, known = false;
    for (const ModelFit& f : g_fits)
        if (f.model == model) {
            fits = f.fits;
            known = true;
        }
    if (!known) {
        V3 s;
        const float longest = modelSize(model, s) ? std::fmax(s.x, std::fmax(s.y, s.z)) : 0.5f;
        fits = longest >= cfg().minSize && longest <= cfg().maxSize;
        g_fits.push_back({model, fits});
        LOG("you carry %016llX, %.2f m long: %s", (unsigned long long)model, longest,
            fits ? "fits a back seat" : "not a bag for a seat");
    }
    if (!fits) return {};
    if (modelOut) *modelOut = model;
    return bag;
}

int holdSlotOf(const Entity& ped, const Entity& bag) {
    for (int slot : kHoldSlots) {
        Native n;
        n.arg(ped).arg(slot);
        if (run(n, kAtSlot) && n.retEntity() == bag) return slot;
    }
    return 0;
}

// ---- where you stand ----------------------------------------------------------------------------------------------
bool goodCar(const Entity& car, const Entity& last, const V3& me) {
    if (!alive(car) || isDead(car) || !carInfo(car)) return false;
    V3 at;
    if (!coords(car, at) || dist2(at, me) > 36.0f) return false;
    if (speedOf(car) > 0.6f) return false;
    for (const Stored& s : g_stored)
        if (s.car == car) return true;
    if (car == last) return true;
    // Somebody else's car: only when it's unlocked and nobody's at the wheel.
    Native lock;
    lock.arg(car);
    const int status = run(lock, kLockStatus) ? lock.retInt() : 9;
    Native seatFree;
    seatFree.arg(car).arg(-1);
    return status <= 1 && run(seatFree, kSeatFree) && seatFree.retBool();
}

bool findSpot(const Entity& ped, Entity& carOut, Seat& seatOut) {
    V3 me;
    if (!coords(ped, me)) return false;
    Native lastN;
    lastN.arg(ped);
    const Entity last = run(lastN, kLastVehicle) ? lastN.retEntity() : Entity{};
    std::vector<Entity> list;
    for (const Stored& s : g_stored) list.push_back(s.car);
    if (last.valid()) list.push_back(last);
    Native closest;
    vec(closest, me).arg(5.0f).arg(uint64_t(0)).arg(70);
    if (run(closest, kClosestVehicle) && closest.retEntity().valid()) list.push_back(closest.retEntity());
    for (const Entity& car : list) {
        if (!goodCar(car, last, me)) continue;
        const Car* c = knownCar(car);
        V3 local;
        if (!c || !toLocal(car, me, local)) continue;
        const float side = std::fabs(local.x);
        if (side <= c->half - 0.35f || side >= c->half + cfg().sideReach) continue;
        for (int i = 0; i < c->seatCount; ++i) {
            const Seat& s = c->seats[i];
            const float behind = s.hinge - local.y;  // how far behind the back door's front edge you stand
            if ((local.x < 0 ? -1 : 1) == s.side && behind > cfg().frontGap && behind < cfg().frontGap + cfg().reach) {
                carOut = car;
                seatOut = s;
                return true;
            }
        }
    }
    return false;
}

// ---- the walk-up prompt (the game's own interaction prompt with our words) ----------------------------------------
constexpr int32_t kPlainPrompt = int32_t(0x86466347u);  // a plain press prompt in 1.0.2.1

enum Kind { kPut, kTake };
struct Button {
    int32_t id = 0;
    Kind kind = kPut;
    Entity car;
    Seat seat;
    bool wasDone = false;
};
Button g_button;

struct Press {
    bool any = false;
    Kind kind = kPut;
    Entity car;
    Seat seat;
};
Press g_pressed;

bool promptAlive(int32_t id) {
    Native n;
    n.arg(id);
    return id && run(n, kPromptAlive) && n.retBool();
}

void hideButton() {
    const int32_t id = g_button.id;
    g_button = Button{};
    if (!id || !promptAlive(id)) return;
    Native n;
    n.arg(id);
    run(n, kUnregisterPrompt);
}

void showButton(Kind kind, const Entity& car, const Seat& seat) {
    if (g_button.id && g_button.kind == kind && g_button.car == car && g_button.seat.id == seat.id &&
        promptAlive(g_button.id))
        return;
    hideButton();
    const Car* c = knownCar(car);
    V3 at;
    if (!c || !toWorld(car, V3{float(seat.side) * c->half, seat.at.y + 0.25f, seat.at.z + 0.25f}, at)) return;
    Native reg;
    reg.arg(kPlainPrompt);
    vec(reg, at).arg(Entity{});
    vec(reg, V3{}).arg(false).arg(false).arg(0).arg(false);
    if (!run(reg, kRegisterPrompt) || !reg.retInt()) {
        static bool told = false;
        if (!told) LOG("back seats: the game made no prompt");
        told = true;
        return;
    }
    const int32_t id = reg.retInt();
    const char* words = kind == kPut ? cfg().textPut : cfg().textTake;
    alignas(16) char text[256] = {};
    strncpy(text, words, sizeof(text) - 1);
    Native t;
    t.arg(id).arg(uint64_t(reinterpret_cast<uintptr_t>(text)));
    run(t, kPromptText);
    Native grant;
    grant.arg(id);
    if (!run(grant, kGrantPrompt)) {  // never granted, never shown: take it back
        Native un;
        un.arg(id);
        run(un, kUnregisterPrompt);
        return;
    }
    g_button.id = id;
    g_button.kind = kind;
    g_button.car = car;
    g_button.seat = seat;
    g_button.wasDone = false;
}

// Once per press.
void pollButton() {
    if (!g_button.id) return;
    Native n;
    n.arg(g_button.id);
    const bool done = run(n, kPromptDone) && n.retBool();
    const bool fresh = done && !g_button.wasDone;
    g_button.wasDone = done;
    if (fresh) g_pressed = {true, g_button.kind, g_button.car, g_button.seat};
}

// ---- putting in and taking out ------------------------------------------------------------------------------------
constexpr float kOpenTime = 0.55f, kShutTime = 0.75f, kCheckTime = 1.0f;
constexpr float kHandTime = 2.6f;  // how long the character gets to work the door by hand

// Steps: 0 the character opens the door, 1 the door is open, 2 the bag moved, 4 the character shuts the door, 3 checking.
struct Job {
    bool active = false;
    Kind kind = kPut;
    Entity car, bag;
    Seat seat;
    uint64_t model = 0;
    int slot = 0;
    int step = 1;
    float t = 0;
    bool opened = false, byHand = false, stored = false;
};
Job g_job;
float g_rest = 0;  // a short pause after each job

bool farFrom(const Entity& ped, const Entity& car) {
    V3 a, b;
    return !coords(ped, a) || !coords(car, b) || dist2(a, b) > 49.0f;
}

void startJob(const Entity& ped, const Press& p) {
    if (!alive(p.car) || !knownCar(p.car)) return;
    Job j;
    j.kind = p.kind;
    j.car = p.car;
    j.seat = p.seat;
    if (p.kind == kPut) {
        uint64_t model = 0;
        const Entity bag = carriedBag(ped, &model);
        if (!bag.valid() || bagOn(p.car, p.seat.id) || sitter(p.car, p.seat)) return;
        j.bag = bag;
        j.model = model;
        j.slot = holdSlotOf(ped, bag);
    } else {
        const Stored* s = bagOn(p.car, p.seat.id);
        if (!s) return;
        j.bag = s->bag;
        j.model = s->model;
        j.slot = s->slot;
        j.stored = true;
    }
    j.active = true;
    j.t = 0;
    j.step = 1;
    if (doorNeedsOpening(j.car, j.seat)) {
        j.opened = true;
        if (doorByHand(ped, j.car, j.seat, true))
            j.step = 0;
        else
            openDoor(j.car, j.seat);
    }
    g_job = j;
}

// Let go of a door task that hangs, but never with a bag in the hands: that could drop it.
void freeHands(const Entity& ped) {
    Native n;
    n.arg(ped);
    if (run(n, kIsCarrying) && !n.retBool()) {
        Native c;
        c.arg(ped).arg(true);
        run(c, kClearTasks);
    }
}

void endJob() {
    if (g_job.active && g_job.opened) shutDoor(g_job.car, g_job.seat);
    g_job = Job{};
    g_rest = 0.6f;
}

void runJob(const Entity& ped, float dt) {
    Job& j = g_job;
    j.t += dt;
    if (!alive(j.bag)) {
        LOG("the bag went away while the door was open");
        if (j.stored) forget(j.bag);
        endJob();
        return;
    }
    if (j.step == 0) {  // the character is opening the door
        const float angle = doorAngle(j.car, j.seat);
        if (angle > 0.35f) {
            j.byHand = true;
            j.step = 1;
            j.t = 0;
        } else if (farFrom(ped, j.car) || isDead(ped)) {
            endJob();
        } else if (j.t >= kHandTime) {
            g_handGaveUp[1] = true;
            LOG("the character didn't open the door in %.1f s: from now on it opens by itself", j.t);
            freeHands(ped);
            openDoor(j.car, j.seat);
            j.step = 1;
            j.t = 0;
        }
        return;
    }
    if (j.step == 1 && j.t >= kOpenTime) {
        j.t = 0;
        if (farFrom(ped, j.car) || isDead(ped)) {
            endJob();  // you walked away: nothing happens
            return;
        }
        if (j.kind == kPut) {
            if (carriedBag(ped) != j.bag || !alive(j.car) || isDead(j.car) || sitter(j.car, j.seat)) {
                endJob();  // you walked off with it, or the seat got taken: nothing happens
                return;
            }
            LOG("bag %016llX on the %s back seat of car %016llX", (unsigned long long)j.model, j.seat.name,
                (unsigned long long)modelOf(j.car));
            if (cfg().keepCar) {
                pin(j.car);
                pin(j.bag);
            }
            fixToSeat(j.bag, j.car, j.seat);
            Stored s;
            s.bag = j.bag;
            s.car = j.car;
            s.seat = j.seat;
            s.model = j.model;
            s.slot = j.slot;
            g_stored.push_back(s);
            j.stored = true;
        } else {
            loosen(j.bag);
            putBeside(j.car, j.seat, j.bag, 0.45f);
            Native take;
            take.arg(j.bag).arg(0).arg(ped).arg(j.slot).arg(kCarryNow);
            run(take, kTaskCarriable);
        }
        j.step = 2;
    } else if (j.step == 2 && j.t >= kShutTime) {
        j.step = 3;
        if (j.opened) {
            if (j.byHand && alive(j.car) && !farFrom(ped, j.car) && doorByHand(ped, j.car, j.seat, false)) {
                j.step = 4;
                j.t = 0;
            } else {
                shutDoor(j.car, j.seat);
                j.opened = false;
            }
        }
    } else if (j.step == 4) {  // the character is shutting the door
        if (!alive(j.car) || doorAngle(j.car, j.seat) < 0.05f) {
            j.opened = false;
            j.step = 3;
            j.t = kCheckTime * 0.6f;
        } else if (j.t >= kHandTime || farFrom(ped, j.car) || isDead(ped)) {
            g_handGaveUp[0] = true;
            LOG("the door wasn't shut by hand in %.1f s: from now on it shuts by itself", j.t);
            freeHands(ped);
            shutDoor(j.car, j.seat);
            j.opened = false;
            j.step = 3;
            j.t = kCheckTime * 0.6f;
        }
    } else if (j.step == 3 && j.t >= kCheckTime) {
        if (j.kind == kPut) {
            if (attached(j.bag, j.car)) {
                LOG("the bag is on the seat (%d on seats)", int(g_stored.size()));
            } else {
                for (const Stored& s : g_stored)
                    if (s.bag == j.bag) {
                        dropBag(s, "it didn't stay on the seat");
                        break;
                    }
            }
        } else {
            LOG(attached(j.bag, ped) ? "bag %016llX back in your hands"
                                     : "bag %016llX is on the ground by the door; pick it up with the game's own button",
                (unsigned long long)j.model);
            forget(j.bag);
        }
        endJob();
    }
}

// ---- looking after stored bags ------------------------------------------------------------------------------------
void watch(const Entity& ped, float dt) {
    V3 me;
    const bool haveMe = coords(ped, me);
    for (size_t i = g_stored.size(); i-- > 0;) {
        if (i >= g_stored.size()) continue;
        Stored& s = g_stored[i];
        s.age += dt;
        if (!alive(s.bag)) {
            LOG("bag %016llX is gone after %.0f s (farthest %.0f m from the car)", (unsigned long long)s.model, s.age, s.farthest);
            forget(s.bag);
        } else if (!alive(s.car)) {
            dropBag(s, "the car is gone");
        } else if (isDead(s.car)) {
            dropBag(s, "the car is wrecked", 1.6f);
        } else if (!attached(s.bag, s.car)) {
            LOG("bag %016llX left the seat another way: %s", (unsigned long long)s.model,
                attached(s.bag, ped) ? "you took it with the game's own button" : "it lies loose");
            const Entity bag = s.bag;
            loosen(bag);
            forget(bag);
        } else {
            V3 at;
            if (haveMe && coords(s.car, at)) s.farthest = std::fmax(s.farthest, std::sqrt(dist2(at, me)));
            if (!sitter(s.car, s.seat)) continue;
            const Car* c = knownCar(s.car);
            const Seat* other = nullptr;
            for (int k = 0; c && k < c->seatCount; ++k) {
                const Seat& o = c->seats[k];
                if (o.id != s.seat.id && !bagOn(s.car, o.id) && !sitter(s.car, o)) other = &o;
            }
            if (other) {
                s.seat = *other;
                fixToSeat(s.bag, s.car, *other);
                LOG("somebody needs the seat: bag %016llX moved to the %s seat", (unsigned long long)s.model, other->name);
            } else if (speedOf(s.car) < 1.0f) {
                dropBag(s, "somebody needs the seat and the other one is taken");
            }
        }
    }
}

// ---- every tick ---------------------------------------------------------------------------------------------------
bool g_running = false;
float g_scan = 0, g_look = 0;

}  // namespace

bool backSeatStart() {
    if (!cfg().backSeats) return false;
    if (!resolveNatives()) {
        LOG("back seats are off: not every native they need is there");
        return false;
    }
    g_cars.clear();
    g_stored.clear();
    g_pinned.clear();
    g_fits.clear();
    g_button = Button{};
    g_pressed = Press{};
    g_job = Job{};
    g_rest = g_scan = g_look = 0;
    g_handGaveUp[0] = g_handGaveUp[1] = false;
    g_running = true;
    LOG("back seats ready: carry a bag to a back door of a parked car");
    return true;
}

void backSeatTick(double dtIn) {
    if (!g_running) return;
    const float dt = dtIn > 0 && dtIn < 1 ? float(dtIn) : 0.033f;
    pollButton();
    const Entity ped = vf::playerPed();
    if (!alive(ped)) {
        hideButton();
        return;
    }
    g_look += dt;
    if (g_look >= 0.25f) {
        if (!g_job.active && !g_stored.empty()) watch(ped, g_look);
        g_look = 0;
    }
    if (g_job.active) {
        g_pressed = Press{};
        runJob(ped, dt);
        return;
    }
    g_rest = std::fmax(0.0f, g_rest - dt);
    if (g_pressed.any) {
        const Press p = g_pressed;
        g_pressed = Press{};
        hideButton();
        if (g_rest <= 0) startJob(ped, p);
        return;
    }
    g_scan += dt;
    if (g_scan < 0.15f) return;
    g_scan = 0;
    Native inCar;
    inCar.arg(ped).arg(true).arg(false).arg(true);
    if (g_rest > 0 || isDead(ped) || !run(inCar, kInAnyVehicle) || inCar.retBool()) {
        hideButton();
        return;
    }
    const Entity bag = carriedBag(ped);
    if (!bag.valid() && g_stored.empty()) {
        hideButton();
        return;
    }
    Entity car;
    Seat seat;
    if (!findSpot(ped, car, seat))
        hideButton();
    else if (bagOn(car, seat.id))
        showButton(kTake, car, seat);
    else if (bag.valid() && !sitter(car, seat))
        showButton(kPut, car, seat);
    else
        hideButton();
}

bool backSeatPromptShown() { return g_running && g_button.id != 0; }

void backSeatStop() {
    if (!g_running) return;
    g_running = false;
    hideButton();
    if (g_job.active && g_job.kind == kPut && g_job.opened) shutDoor(g_job.car, g_job.seat);
    g_job = Job{};
    while (!g_stored.empty()) dropBag(g_stored.back(), "the fix was switched off");
    for (const Entity& e : std::vector<Entity>(g_pinned)) unpin(e);
}

}  // namespace mvs
