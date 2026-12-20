// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedPassenger.h"
#include <string>
namespace ocim {
struct CitizenSchedule {
    CitizenRide trip;
    std::string ownedModel, vehicleModel;
    float eagerness = 0;
    std::uint8_t state = 0;
    std::optional<std::array<float,4>> parking;
};
}
