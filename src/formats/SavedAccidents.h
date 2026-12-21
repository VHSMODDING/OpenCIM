// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "formats/VehicleMotion.h"
#include <cstdint>
#include <vector>
namespace ocim {
/// Accidents under way: the wrecks are saved with their driver, line or
/// service, and named here by it.
struct SavedAccidents {
    static constexpr std::uint32_t kNone = 0xffffffffu;
    struct Vehicle {
        enum Kind : std::uint32_t { Driver, Line, Service };
        std::uint32_t kind = Driver;
        std::uint32_t index = 0;   ///< citizen, line, or SavedServices::Car::id
        std::uint32_t vehicle = 0; ///< of the line
    };
    struct Unit {
        std::uint32_t duty = 0, car = kNone, base = 0; ///< car: SavedServices::Car::id; base: an item
        std::uint32_t phase = 0;
        float after = 0, work = 0;
    };
    struct Accident {
        std::uint32_t id = 0;
        Vec3 position;
        VehicleMotion::Segment segment{};
        float halt = 0, age = 0;
        bool cleared = false;
        std::vector<Vehicle> wrecks;
        std::vector<Unit> units;
    };
    struct Debris {
        Vec3 position;
        float left = 0;
        std::uint32_t police = kNone, accident = 0;
    };
    /// What the traffic had not told yet: a crash, a wreck come to rest.
    struct Crash {
        Vehicle car;
        float speed = 0;
        std::vector<Vehicle> wrecks;
    };
    struct Rest {
        Vehicle car;
        Vec3 position;
    };
    std::uint32_t next = 1;
    std::uint64_t random = 1, trafficRandom = 1;
    std::vector<Accident> accidents;
    std::vector<Debris> debris;
    std::vector<Crash> crashes;
    std::vector<Rest> rests;
};
}
