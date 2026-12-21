// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "render/SteamLocomotive.h"
#include <array>
#include <string_view>

namespace ocim {

struct ClassicHeadlampProfile {
    std::string_view model;
    /// Mirrored lens centres: absolute x, y, front-facing z, outer radius.
    /// Measured on the actual lens faces, shared by both native detail levels.
    std::array<float, 4> lens;
};

inline constexpr std::array<ClassicHeadlampProfile, 10> kClassicHeadlamps{{
    {"sedan-01/sedan01.object",       {0.4910f, 1.1210f, -2.1010f, 0.1750f}},
    {"sedan-02/sedan02.object",       {0.4445f, 0.8765f, -2.1480f, 0.1565f}},
    {"sedan-03/sedan03.object",       {0.4875f, 1.2160f, -2.0440f, 0.1755f}},
    {"taxi/taxi.object",             {0.5970f, 1.1205f, -2.3810f, 0.1460f}},
    {"limousine/limousine.object",   {0.7825f, 1.1205f, -2.3860f, 0.1705f}},
    {"van/van.object",               {0.5350f, 1.1205f, -2.3930f, 0.1670f}},
    {"lorry/lorry.object",           {0.4905f, 1.2485f, -2.9330f, 0.1755f}},
    {"ambulance/ambulance.object",   {0.4305f, 1.1205f, -2.3870f, 0.1875f}},
    {"police-car/police-car.object", {0.5970f, 1.1205f, -2.3810f, 0.1460f}},
    {"fire-engine/fire-engine.object", {0.5470f, 1.2485f, -3.8180f, 0.1750f}},
}};

inline std::array<float, 4> classicHeadlampProfile(std::string_view meshPath) {
    constexpr std::string_view prefix = "metro/objects/vehicles/era1/";
    if (!meshPath.starts_with(prefix)) return {};
    // Two five-sided lantern faces above the buffers. The buffers extend
    // farther forward, so a generic front-of-bounds mask misses these lenses.
    if (meshPath == kSteamLocomotiveMesh)
        return {0.77621f, 1.21453f, -7.22873f, 0.12473f};
    for (const auto& profile : kClassicHeadlamps)
        if (meshPath.substr(prefix.size()) == profile.model) return profile.lens;
    return {};
}

} // namespace ocim
