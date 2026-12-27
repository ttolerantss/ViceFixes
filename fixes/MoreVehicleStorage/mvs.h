// More Vehicle Storage: what its files share.
#pragma once
#include <cstdint>

#include "vf.h"

#define MVS_ID "MoreVehicleStorage"
#define LOG(...) vf::log(MVS_ID, __VA_ARGS__)
#define DEBUG(...) vf::debug(MVS_ID, __VA_ARGS__)

namespace mvs {

// The trunk sizes the game has, in bags: every vehicle's trunk is one of these.
constexpr int kVanillaBags[] = {2, 3, 4, 6, 10};
constexpr int kMaxBags = 25;  // the most a trunk can be given (the game has slot names for this many)

struct Config {
    int upgrade[kMaxBags + 1] = {};  // upgrade[normal bags] = bags with a roof box fitted (0: keep the normal size)
    uint32_t extraBoxes[32] = {};    // more items that count as a roof box (ExtraBoxItems=)
    int extraBoxCount = 0;

    // Back seats (BackSeatBags=)
    bool backSeats = true;
    char textPut[128] = {};      // the walk-up button's words
    char textTake[128] = {};
    float seatX = 0.0f, seatY = 0.08f, seatZ = -0.135f;  // where a bag sits from the seat bone: right, forward, up (m)
    float seatTurn = 1.5708f;                            // and its turn (radians)
    float minSize = 0.18f;   // shorter carried things aren't bags (longest side, m)
    float maxSize = 1.30f;   // longer ones don't fit a seat
    float frontGap = 0.25f;  // the button starts this far behind the back door's front edge (m)
    float reach = 0.85f;     // and covers this length of the car (m)
    float sideReach = 0.90f; // how far from the car's side you can stand (m)
    bool animation = false;  // let the character open/shut the door by hand (doesn't play in 1.0.2.1)
    bool keepCar = true;     // the game doesn't clear away a car (or bag) with bags on its seats

    // Tidying the loot bags in a trunk (TidyBags=)
    bool tidy = true;
    bool tidyAuto = false;        // tidy by itself: when turned on, when the game starts, when a bag goes into a trunk
    bool tidyShowNothing = true;  // a dark "Nothing to tidy" prompt while nothing can be freed
    bool tidyMix = true;          // mix money, narcotics and jewelry when that frees a bag
    bool tidyMovement = true;     // the character goes through the bags at an open trunk
    bool tidyShortcut = true;     // hold RB and tap D-pad down twice: the automatic on/off
};
const Config& cfg();
void loadConfig();
int largestUpgrade();  // the biggest trunk any setting asks for (0: none)

// Back seats (backseat.cpp). start: false if they can't run (logged). tick/stop: script thread.
bool backSeatStart();
void backSeatTick(double dt);
void backSeatStop();
bool backSeatPromptShown();  // the walk-up prompt at a back door is up now

// Tidying a trunk's loot bags (tidytrunk.cpp). start: false if it can't run (logged). tick/stop: script thread.
bool tidyStart();
void tidyTick(double dt);
void tidyStop();

// The CVehicle of a script vehicle (the game's own resolver), 0 if none.
uint64_t vehiclePtr(const vf::Entity& veh);
// Every part fitted to a vehicle now, as item hashes, read from its mod component. The count, or negative if it can't be
// read. Any thread; reads only.
int partsAt(uint64_t vehicle, uint32_t* out, int max);
// _GET_CURRENT_VEHICLE_ITEM: joaat("<model>_base_spec"), 0 unknown.
uint32_t vehicleItem(const vf::Entity& veh);

}  // namespace mvs
