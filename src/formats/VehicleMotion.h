// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <vector>
namespace ocim {
struct VehicleMotion {
    // Endpoints, endpoint tangents, way type. Graph indices may change on reload.
    using Segment = std::array<float, 13>;
    std::vector<Segment> path, route;
    std::uint32_t at = 0, planned = 0;
    float s = 0, speed = 0, halt = 0, waiting = 0, stalled = 0, age = 0, load = 0;
    bool halted = false, reversed = false, throughTurn = false;
    bool standing = false, finishingService = false, failing = false;
    float timer = 0, exchange = 0, stood = 0, broken = 0;
    // An accident: a driver who no longer brakes, or a wreck and where it slid.
    bool reckless = false, crashed = false;
    float aside = 0, asideRear = 0;
    std::array<float, 3> slide{}, slideWay{};
};
}
