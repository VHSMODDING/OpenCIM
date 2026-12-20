// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/VehicleMotion.h"
#include <string>
namespace ocim {
struct SavedWorldVehicle {
    std::uint32_t id = 0;
    std::uint8_t kind = 0, phase = 0;
    std::vector<std::string> units;
    std::vector<VehicleMotion::Segment> route;
    std::vector<std::array<float,2>> dynamicRoute; ///< length and speed limit of private flight segments; zero for ordinary ways
    std::vector<float> stops;
    std::uint32_t nextStop = 0;
    float s = 0, speed = 0, wait = 0, end = 0, climbBefore = 0, climbAfter = 0;
    bool standAtEnd = false;
};
struct SavedWorld {
    bool enabled = false;
    std::uint32_t nextId = 1;
    std::uint64_t randomState = 1;
    std::vector<SavedWorldVehicle> vehicles;
    std::array<std::vector<std::vector<std::string>>,4> compositions;
};
}
