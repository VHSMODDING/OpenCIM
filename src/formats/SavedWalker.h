// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedPassenger.h"
#include "core/Math.h"
#include <string>
namespace ocim {
struct PedestrianMotion {
    std::uint16_t model=0;
    int x=0,z=0,dx=0,dz=1;
    Vec3 position;
    float yaw=0,phase=0,side=0;
    std::uint32_t citizen=0xffffffffu;
    std::vector<std::uint32_t> path;
    float waited=0,age=0;
    std::uint32_t serial=0;
    float heading=0,aimX=1e30f,aimZ=1e30f;
    bool nativeRoute=false;
    std::vector<Vec3> nativePath = {}; ///< remaining original waypoints, next at the back
};
struct SavedWalker {
    CitizenRide trip;
    // Citizens::State: walking, stop access, car access. Phase: active, pending path, arrival.
    std::uint8_t state=1,kind=0,used=0,phase=0,journeyPaid=0;
    bool angry=false;
    std::vector<SavedPassenger::Leg> journey;
    std::optional<Vec3> stopPoint;
    PedestrianMotion person;
    std::string model;
};
}
