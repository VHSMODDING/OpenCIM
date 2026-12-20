// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedPassenger.h"
#include "formats/VehicleMotion.h"
#include "core/Math.h"
#include <string>
namespace ocim {
struct SavedDriver {
    CitizenRide trip;
    std::string model, ownedModel;
    Vec3 tint{1,1,1};
    std::optional<VehicleMotion> motion; // absent: arrival awaiting consumption
    std::vector<std::string> units; // optional complete composition for articulated vehicles
};
}
