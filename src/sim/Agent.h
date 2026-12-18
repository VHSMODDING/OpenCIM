// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"

#include <cstdint>

namespace ocim {

/// Something that moves, as the renderer needs to know it.
struct Agent {
    std::uint16_t kind = 0;  ///< index into Simulation::kinds()
    std::uint16_t frame = 0; ///< walking pose, 0 for vehicles
    Vec3 position;
    float yaw = 0, pitch = 0; ///< radians; the model's front is its -z side
    Vec3 tint{1, 1, 1};
    bool marked = false; ///< shown in red: it would go, or cannot be built
    /// A vehicle on its way: 1 its headlights, 2 its rear lights, 4 an active
    /// unit (including the intermediate units of a passenger vehicle),
    /// 8 emergency warning lights, 16 a dedicated emergency service vehicle.
    std::uint8_t lights = 0;
    float front = 0, rear = 0;
};

/// Small deterministic generator, so that a seed always gives the same city.
class Random {
public:
    explicit Random(std::uint64_t seed) : state_(seed * 0x9E3779B97F4A7C15ull + 1) {}
    std::uint32_t next() {
        state_ ^= state_ >> 12;
        state_ ^= state_ << 25;
        state_ ^= state_ >> 27;
        return static_cast<std::uint32_t>((state_ * 0x2545F4914F6CDD1Dull) >> 32);
    }
    float unit() { return static_cast<float>(next() >> 8) / 16777216.0f; } ///< [0, 1)
    float range(float a, float b) { return a + (b - a) * unit(); }
    std::uint32_t below(std::uint32_t n) { return static_cast<std::uint32_t>((std::uint64_t(next()) * n) >> 32); }

private:
    std::uint64_t state_;
};

} // namespace ocim
