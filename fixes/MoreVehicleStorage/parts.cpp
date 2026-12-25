// More Vehicle Storage: a vehicle's fitted parts, read from its mod component.
//
// Ported (MIT) from Kerosene, https://github.com/ACDevkit/Kerosene (commit c5e0897): resolving a vehicle and reading its
// fitted parts, src/vehmods.cpp (vmods::inspect / vmods::parts; the addresses come from letilav0/VISE).
#include <windows.h>

#include "mvs.h"

namespace mvs {
using vf::Entity;
using vf::gameBase;
namespace {

uint64_t g_base = 0;

// ---- fitted parts (Kerosene vehmods.cpp) ---------------------------------------------------------------------------
constexpr uint64_t kEntityResolveRva = 0x007BA630;   // entity* (const guid16*)
constexpr uint64_t kVehicleResolveRva = 0x00D35050;  // CVehicle* (const guid16*)
constexpr uint64_t kModCompC1ERva = 0x04E68150;      // CVehicleModComponent* (uint32 ecs handle), the one holding the parts
int g_parts = 0;                                     // 0 not checked, 1 usable, -1 not

bool executable(uint64_t rva) {
    MEMORY_BASIC_INFORMATION mi;
    return VirtualQuery(reinterpret_cast<void*>(g_base + rva), &mi, sizeof(mi)) && mi.State == MEM_COMMIT &&
           (mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}
bool partsReady() {
    if (g_parts == 0) {
        g_base = gameBase();
        g_parts = g_base && executable(kEntityResolveRva) && executable(kVehicleResolveRva) && executable(kModCompC1ERva)
                      ? 1
                      : -1;
        if (g_parts < 0) LOG("the vehicle part reader isn't usable on this game build");
    }
    return g_parts > 0;
}
uint64_t guardedResolve(uint64_t rva, const Entity& e) {
    alignas(16) uint64_t guid[2] = {e.a, e.b};
    __try {
        return reinterpret_cast<uint64_t(__fastcall*)(const void*)>(g_base + rva)(guid);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
bool pointerLike(uint64_t p) { return p >= 0x10000ull && (p >> 47) == 0; }
// CVehicleModComponent +0x304 count, +0x308 array of item defs, each def's hash at +0x20 (the layout the game's
// apply-preset routine walks). The vehicle's ECS handle is at +0x9C.
int guardedParts(uint64_t vehicle, uint32_t* hashes, int cap) {
    __try {
        const uint32_t ecs = *reinterpret_cast<const uint32_t*>(vehicle + 0x9C);
        if (!ecs) return -2;
        const uint64_t comp = reinterpret_cast<uint64_t(__fastcall*)(uint32_t)>(g_base + kModCompC1ERva)(ecs);
        if (!pointerLike(comp)) return -3;
        const uint32_t n = *reinterpret_cast<const uint32_t*>(comp + 0x304);
        const uint64_t arr = *reinterpret_cast<const uint64_t*>(comp + 0x308);
        if (n > 4096 || (n && !pointerLike(arr))) return -4;
        int got = 0;
        for (uint32_t i = 0; i < n && got < cap; ++i) {
            const uint64_t d = reinterpret_cast<const uint64_t*>(arr)[i];
            if (!pointerLike(d)) return -4;
            hashes[got++] = *reinterpret_cast<const uint32_t*>(d + 0x20);
        }
        return got;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -5;
    }
}

}  // namespace

uint32_t vehicleItem(const Entity& veh) {
    vf::Native c;
    c.arg(veh);
    if (!c.call(0xDE8970004F3DF5DEull)) return 0;
    const int32_t v = int32_t(uint32_t(c.ret()));
    return v == -1 ? 0 : uint32_t(v);
}

// ---- fitted parts -------------------------------------------------------------------------------------------------
uint64_t vehiclePtr(const Entity& veh) {
    if (!partsReady() || !veh.valid()) return 0;
    const uint64_t v = guardedResolve(kVehicleResolveRva, veh);
    return v ? v : guardedResolve(kEntityResolveRva, veh);
}

int partsAt(uint64_t vehicle, uint32_t* out, int max) {
    if (!partsReady() || !pointerLike(vehicle)) return -1;
    return guardedParts(vehicle, out, max);
}

}  // namespace mvs
