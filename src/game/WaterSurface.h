// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/GridMap.h"
#include <array>
#include <span>

namespace ocim {

/// Linear shallow-water equations, in metres and seconds. Visual only:
/// navigation, shoreline and the map's reference water level are unchanged.
class WaterSurface {
public:
    using Boat = std::array<float, 4>; ///< stern x,z, yaw, motion strength
    using Pixel = std::array<float, 4>; ///< displacement, x/z slope, foam
    void reset(const GridMap& map);
    /// Rebuild the wet cells and profiles after editing, retaining existing waves.
    void terrain(const GridMap& map);
    /// Fixed 30 Hz; repeated views at the same time never step it twice.
    bool advance(float time, std::span<const Boat> boats, float wind = 0);
    int width() const { return width_; }
    int depth() const { return depth_; }
    float spacing() const { return spacing_; }
    const std::vector<float>& exposure() const { return exposure_; }
    const std::vector<float>& openWater() const { return openWater_; }
    const std::vector<Pixel>& pixels() const { return pixels_; }

private:
    void step(std::span<const Boat> boats, float wind);
    void pack();
    int width_ = 0, depth_ = 0;
    float spacing_ = 3, previousTime_ = -1, accumulator_ = 0;
    struct Cell {
        float h = 0, foam = 0, speed2 = 0;
        float qx = 0, qz = 0; ///< depth-integrated flux through positive faces (m²/s)
        float pressure = 0, gust = 0;
        std::uint32_t random = 0;
        GridMap::WaterKind kind = GridMap::WaterKind::River;
        std::uint8_t edges = 0; ///< wet connections: left, right, back, front
    };
    std::vector<Cell> cells_;
    std::vector<float> exposure_, openWater_;
    std::vector<std::size_t> wet_;
    std::vector<Pixel> pixels_;
};

} // namespace ocim
