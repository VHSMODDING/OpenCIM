// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"

#include <cstdint>
#include <vector>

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
    bool backwards = false; ///< a vehicle unit facing against its way (the engine's unit flag 0x7c & 2)
    float wake = 0; ///< strength of a moving boat's wake
    float speed = 0; ///< m/s, of a car in the traffic (the spray on a wet road)
    std::uint32_t effectId = 0; ///< stable visual seed, independent of position
    bool companyPaint = false;
    bool previewRail = false;
    std::uint32_t builtItem = 0; ///< laid infrastructure replaced during a construction preview
};

/// The way of a line between two of its stops, as linepanel.script shows it
/// (pathMaterial): a ribbon 2 m wide along the vehicles' way, a band of
/// path.dds every 4 m that moves on with the line (metro/shaders/path).
struct LinePath {
    std::vector<Vec3> left, right; ///< the edges, point by point
    std::vector<float> v;          ///< how far along, in repeats of the texture
    std::uint32_t color = 0;       ///< 0xAARRGGBB, the material's diffuse
    float pulse = 0;               ///< custom0.x: 1 flashes it towards white (the selected line)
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
    std::uint64_t state() const { return state_; }
    void restoreState(std::uint64_t state) { if(state) state_=state; }
    float unit() { return static_cast<float>(next() >> 8) / 16777216.0f; } ///< [0, 1)
    float range(float a, float b) { return a + (b - a) * unit(); }
    std::uint32_t below(std::uint32_t n) { return static_cast<std::uint32_t>((std::uint64_t(next()) * n) >> 32); }

private:
    std::uint64_t state_;
};

} // namespace ocim
