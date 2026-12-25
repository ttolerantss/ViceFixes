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
};
const Config& cfg();
void loadConfig();
int largestUpgrade();  // the biggest trunk any setting asks for (0: none)

// The CVehicle of a script vehicle (the game's own resolver), 0 if none.
uint64_t vehiclePtr(const vf::Entity& veh);
// Every part fitted to a vehicle now, as item hashes, read from its mod component. The count, or negative if it can't be
// read. Any thread; reads only.
int partsAt(uint64_t vehicle, uint32_t* out, int max);
// _GET_CURRENT_VEHICLE_ITEM: joaat("<model>_base_spec"), 0 unknown.
uint32_t vehicleItem(const vf::Entity& veh);

}  // namespace mvs
