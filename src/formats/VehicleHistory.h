// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
namespace ocim {
// Persistent vehicle history, independent of network and citizen identifiers.
struct VehicleHistory {
    float condition = 1;
    double metres = 0;
    std::size_t carried = 0;
    std::int64_t earned = 0, earnedLastMonth = 0;
    int breakdowns = 0;
    float upkeep = -1;
    double monthStart = 0, worn = -1;
};
}
