// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/VehicleMotion.h"
#include "core/Math.h"
#include <string>
#include <optional>
namespace ocim {
struct SavedServices {
    struct Car {
        std::uint32_t id=0;
        std::string model;
        VehicleMotion motion;
        Vec3 tint{1,1,1};
        bool emergency=false;
    };
    struct Call {
        std::uint32_t car=0, base=0, target=0, duty=0;
        float age=0, stopTime=0;
        bool returning=false;
    };
    struct Fire {
        std::uint32_t id=0, building=0;
        Vec3 position;
        float left=0, age=0, fighting=-1;
        bool dispatched=false;
        VehicleMotion::Segment station{};
        std::vector<std::pair<VehicleMotion::Segment,float>> waiting;
        std::vector<std::uint32_t> engines;
    };
    struct Runtime {
        float hour=8.5f;
        std::uint64_t citizensRandom=1, trafficRandom=1, transitRandom=1;
        bool realisticTime=false;
        std::uint32_t citizenDate=0;
        float dayLength=8.64f;
    };
    std::optional<Runtime> runtime;
    double clock=0;
    float fireClock=0, nextCall=0;
    std::uint32_t nextFire=1;
    std::uint64_t fireRandom=1, serviceRandom=1;
    bool forced=false;
    std::vector<Car> cars;
    std::vector<Call> calls;
    std::vector<Fire> fires;
    std::vector<std::uint32_t> returning;
};
}
