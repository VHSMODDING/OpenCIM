// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/WaterSurface.h"
#include <algorithm>
#include <cmath>

namespace ocim {
namespace { constexpr float kStep = 1.0f / 30; }

void WaterSurface::reset(const GridMap& map) {
    *this = WaterSurface{};
    if (!map.width || !map.depth || !std::isfinite(map.cellSize) || map.cellSize <= 0 || map.cells.size() != std::size_t(map.width) * map.depth) return;
    // At most 769 squared nodes. Work during stepping is proportional to water,
    // not to the buildings or the number of ships in the city.
    spacing_ = std::max(std::max(3.0f, map.cellSize), std::max(map.width, map.depth) * map.cellSize / 768.0f);
    width_ = static_cast<int>(std::ceil(map.width * map.cellSize / spacing_)) + 1;
    depth_ = static_cast<int>(std::ceil(map.depth * map.cellSize / spacing_)) + 1;
    cells_.resize(std::size_t(width_) * depth_);
    exposure_.resize(cells_.size());
    pixels_.resize(cells_.size());
    terrain(map);
}

void WaterSurface::terrain(const GridMap& map) {
    if (!width_ || !map.width || !map.depth) return;
    wet_.clear();
    std::fill(exposure_.begin(), exposure_.end(), 0.0f);
    for (int z = 0; z < depth_; ++z) for (int x = 0; x < width_; ++x) {
        const auto cx = std::min(map.width - 1, static_cast<std::uint32_t>(x * spacing_ / map.cellSize));
        const auto cz = std::min(map.depth - 1, static_cast<std::uint32_t>(z * spacing_ / map.cellSize));
        const auto at = std::size_t(cz) * map.width + cx, i = std::size_t(z) * width_ + x;
        auto& c = cells_[i];
        const float waterDepth = std::max(0.0f, (-320 - map.cells[at].height) * GridMap::kHeightUnit);
        if (!map.cells[at].water() || waterDepth <= 0) { c = {}; continue; }
        // Shallow water slows the wavefront. Capped for the fixed step's CFL
        // bound (c <= 8 m/s, dx >= one native 3 m cell).
        c.speed2 = std::min(64.0f, 9.81f * waterDepth);
        c.kind = map.waterKind(at);
        c.edges = 0;
        if (!c.random) c.random = static_cast<std::uint32_t>(i + 1) * 2654435761u;
        wet_.push_back(i);
    }
    // On large maps the solver is coarser than the terrain. Check the cells
    // between nodes too, so a narrow dry embankment cannot join two basins.
    const int samples = std::max(2, static_cast<int>(std::ceil(spacing_ / map.cellSize)) * 2);
    for (const auto i : wet_) {
        const int x = static_cast<int>(i % width_), z = static_cast<int>(i / width_);
        const auto connect = [&](int dx, int dz, std::size_t other, unsigned edge, unsigned reverse) {
            if (cells_[other].speed2 <= 0) return;
            for (int j = 1; j < samples; ++j) {
                const float f = static_cast<float>(j) / samples;
                const auto cx = std::min(map.width - 1, static_cast<std::uint32_t>((x + dx * f) * spacing_ / map.cellSize));
                const auto cz = std::min(map.depth - 1, static_cast<std::uint32_t>((z + dz * f) * spacing_ / map.cellSize));
                const auto& cell = map.cell(cx, cz);
                if (!cell.water() || cell.height >= -320) return;
            }
            cells_[i].edges |= edge;
            cells_[other].edges |= reverse;
        };
        if (x + 1 < width_) connect(1, 0, i + 1, 2, 1);
        if (z + 1 < depth_) connect(0, 1, i + width_, 8, 4);
    }
    // Wind travels towards +x,+z like the sky. Estimate uninterrupted
    // fetch from the west and north, then limit it by the narrower span.
    // These passes follow wet edges, including the native barrier tests.
    std::vector<float> west(cells_.size()), north(cells_.size());
    for (const auto i : wet_) {
        auto& c = cells_[i];
        west[i] = c.edges & 1 ? west[i - 1] + spacing_ : spacing_ * 0.5f;
        north[i] = c.edges & 4 ? north[i - width_] + spacing_ : spacing_ * 0.5f;
        if (!(c.edges & 2)) c.qx = 0;
        if (!(c.edges & 8)) c.qz = 0;
    }
    for (auto it = wet_.rbegin(); it != wet_.rend(); ++it) {
        const auto i = *it;
        const auto& c = cells_[i];
        const float east = c.edges & 2 ? west[i + 1] + spacing_ : spacing_ * 0.5f;
        const float south = c.edges & 8 ? north[i + width_] + spacing_ : spacing_ * 0.5f;
        const float span = std::min(west[i] + east, north[i] + south);
        const float fetch = 0.64f * west[i] + 0.36f * north[i];
        exposure_[i] = (1 - std::exp(-fetch / 110)) * (1 - std::exp(-span / 85));
        west[i] = east;
        north[i] = south;
    }
    // Estimate distance from land, including barriers between coarse nodes.
    // Wide, deep water can support longer waves even in untagged native maps.
    // The map boundary itself is not a coastline.
    openWater_.assign(cells_.size(), 0);
    for (const auto i : wet_) {
        const int x = static_cast<int>(i % width_), z = static_cast<int>(i / width_);
        const auto edges = cells_[i].edges;
        const bool bank = (x && !(edges & 1)) || (x + 1 < width_ && !(edges & 2)) ||
                          (z && !(edges & 4)) || (z + 1 < depth_ && !(edges & 8));
        float distance = bank ? 0 : 160;
        if (edges & 1) distance = std::min(distance, openWater_[i - 1] + spacing_);
        if (edges & 4) distance = std::min(distance, openWater_[i - width_] + spacing_);
        openWater_[i] = distance;
    }
    for (auto it = wet_.rbegin(); it != wet_.rend(); ++it) {
        const auto i = *it;
        float& distance = openWater_[i];
        if (cells_[i].edges & 2) distance = std::min(distance, openWater_[i + 1] + spacing_);
        if (cells_[i].edges & 8) distance = std::min(distance, openWater_[i + width_] + spacing_);
    }
    for (const auto i : wet_) {
        const auto& c = cells_[i];
        const float reach = c.kind == GridMap::WaterKind::Sea ? 65 : 145;
        const float t = std::clamp((openWater_[i] - 12) / reach, 0.0f, 1.0f);
        openWater_[i] = t * t * (3 - 2 * t) * std::min(1.0f, c.speed2 / 40);
    }
    pack();
}

bool WaterSurface::advance(float time, std::span<const Boat> boats, float wind) {
    if (cells_.empty() || !std::isfinite(time)) return false;
    if (previousTime_ < 0 || time < previousTime_) {
        if (previousTime_ >= 0) {
            for (const auto i : wet_) {
                auto& c = cells_[i];
                c.h = c.qx = c.qz = c.foam = c.gust = 0;
                c.random = static_cast<std::uint32_t>(i + 1) * 2654435761u;
            }
            pack();
        }
        previousTime_ = time;
        accumulator_ = 0;
        return true;
    }
    // A long pause or minimised window never causes an unbounded catch-up.
    accumulator_ += std::min(time - previousTime_, 0.2f);
    previousTime_ = time;
    bool changed = false;
    while (accumulator_ + 1e-6f >= kStep) {
        step(boats, std::isfinite(wind) ? std::clamp(wind, 0.0f, 3.5f) : 0.0f);
        accumulator_ -= kStep;
        changed = true;
    }
    if (changed) pack();
    return changed;
}

void WaterSurface::step(std::span<const Boat> boats, float wind) {
    // Moving pressure depresses the surface under the stern. The displaced
    // water leaves through wet faces only, including beside a quay.
    for (const auto i : wet_) cells_[i].pressure = 0;
    const float radius = std::max(4.5f, spacing_ * 1.35f);
    for (const auto& b : boats) {
        if (!std::isfinite(b[0]) || !std::isfinite(b[1]) || !std::isfinite(b[2]) || !std::isfinite(b[3]) || b[3] <= 0) continue;
        if (b[0] < -2 * radius || b[1] < -2 * radius || b[0] > width_ * spacing_ + 2 * radius || b[1] > depth_ * spacing_ + 2 * radius) continue;
        const int x0 = std::max(0, static_cast<int>((b[0] - radius * 2) / spacing_));
        const int z0 = std::max(0, static_cast<int>((b[1] - radius * 2) / spacing_));
        const int x1 = std::min(width_ - 1, static_cast<int>((b[0] + radius * 2) / spacing_));
        const int z1 = std::min(depth_ - 1, static_cast<int>((b[1] + radius * 2) / spacing_));
        const float sx = std::sin(b[2]), sz = std::cos(b[2]);
        for (int z = z0; z <= z1; ++z) for (int x = x0; x <= x1; ++x) {
            auto& c = cells_[std::size_t(z) * width_ + x];
            if (c.speed2 <= 0) continue;
            const float dx = x * spacing_ - b[0], dz = z * spacing_ - b[1];
            const float along = (dx * sx + dz * sz) / radius, across = (dx * sz - dz * sx) / radius;
            const float weight = std::exp(-(0.65f * along * along + 1.4f * across * across) * 1.8f) * std::clamp(b[3], 0.0f, 1.0f);
            c.pressure += 0.14f * weight;
            c.foam = std::min(1.0f, c.foam + kStep * weight * 0.45f);
        }
    }
    // Staggered linear shallow water. Each shared face has one flux,
    // driven by the head difference and locally varying surface stress.
    const float dtDx = kStep / spacing_;
    for (const auto i : wet_) {
        auto& c = cells_[i];
        // Correlated gusts with a ~0.6 s relaxation time. The weather input
        // is a relative breeze strength, not a velocity in metres/second.
        auto& r = c.random;
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        c.gust += 0.055f * (static_cast<float>(r >> 8) / 8388608.0f - 1 - c.gust);
        const bool sea = c.kind == GridMap::WaterKind::Sea;
        const bool lake = c.kind == GridMap::WaterKind::Lake;
        const float stress = wind * wind * exposure_[i] * (sea ? 0.12f : lake ? 0.02f : 0.04f) * (0.03f + c.gust);
        const float drag = (lake ? 0.42f : sea ? 0.20f : 0.30f) + 0.18f * (1 - exposure_[i]);
        const auto flux = [&](float q, const Cell& neighbour, float direction) {
            const float gradient = (c.h + c.pressure) - (neighbour.h + neighbour.pressure);
            const float speed2 = std::min(c.speed2, neighbour.speed2);
            // Fade external stress below one metre of water at either end.
            return (q + dtDx * speed2 * gradient +
                    kStep * direction * stress * std::min(1.0f, speed2 / 9.81f)) / (1 + drag * kStep);
        };
        if (c.edges & 2) c.qx = flux(c.qx, cells_[i + 1], 0.87f);
        if (c.edges & 8) c.qz = flux(c.qz, cells_[i + width_], 0.49f);
    }
    for (const auto i : wet_) {
        auto& c = cells_[i];
        const float inX = c.edges & 1 ? cells_[i - 1].qx : 0;
        const float inZ = c.edges & 4 ? cells_[i - width_].qz : 0;
        c.h += dtDx * (inX - c.qx + inZ - c.qz);
        c.foam = std::max(0.0f, c.foam - kStep * 0.055f);
    }
}

void WaterSurface::pack() {
    std::fill(pixels_.begin(), pixels_.end(), Pixel{});
    for (const auto i : wet_) {
        const auto& c = cells_[i];
        const float dx = ((c.edges & 2 ? cells_[i + 1].h : c.h) - (c.edges & 1 ? cells_[i - 1].h : c.h)) / (2 * spacing_);
        const float dz = ((c.edges & 8 ? cells_[i + width_].h : c.h) - (c.edges & 4 ? cells_[i - width_].h : c.h)) / (2 * spacing_);
        pixels_[i] = {c.h, dx, dz, c.foam};
    }
}

} // namespace ocim
