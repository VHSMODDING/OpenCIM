// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <vector>
#include <optional>
namespace ocim {
struct CitizenRide {
    std::uint32_t citizen=0, start=0xffffffffu, target=0xffffffffu;
    float timer=0;
    std::uint8_t planned=0, going=0, tries=0;
    std::array<std::uint8_t,8> plan{};
};
struct SavedPassenger {
    // Runtime line/stop IDs in Transit; saved line indices/map items in GridMap.
    struct Leg { std::uint32_t line=0, from=0, to=0; };
    CitizenRide ride;
    std::uint32_t line=0, vehicle=0xffffffffu, stop=0xffffffffu, destination=0;
    std::uint8_t kind=0, paid=0, restPaid=0;
    float since=0;
    std::vector<Leg> rest;
    bool pendingArrival=false, arrivalHeld=false;
    float arrivalDelay=0;
    std::optional<std::array<float,3>> arrivalFrom;
    struct Walk {
        std::vector<std::array<float,3>> points;
        float walked=0, length=0, speed=1.4f, delay=0;
        bool stairs=false;
    };
    std::vector<Walk> walks;
};
}
