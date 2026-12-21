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
    next_.resize(cells_.size());
    pixels_.resize(cells_.size());
    terrain(map);
}

void WaterSurface::terrain(const GridMap& map) {
    if (!width_ || !map.width || !map.depth) return;
    wet_.clear();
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
    pack();
}

bool WaterSurface::advance(float time, std::span<const Boat> boats) {
    if (cells_.empty() || !std::isfinite(time)) return false;
    if (previousTime_ < 0 || time < previousTime_) {
        if (previousTime_ >= 0) {
            for (auto& c : cells_) c.h = c.velocity = c.foam = 0;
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
        step(boats);
        accumulator_ -= kStep;
        changed = true;
    }
    if (changed) pack();
    return changed;
}

void WaterSurface::step(std::span<const Boat> boats) {
    // A moving hull adds a small displacement dipole. Propagation and the
    // trail's subsequent lifetime belong to the wave field, not the boat.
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
            const float weight = std::exp(-(along * along + across * across) * 1.8f) * std::clamp(b[3], 0.0f, 1.0f);
            c.velocity += kStep * 2.8f * along * weight;
            c.foam = std::min(1.0f, c.foam + kStep * weight * 0.45f);
        }
    }
    const float invDx2 = 1 / (spacing_ * spacing_);
    for (const auto i : wet_) {
        const auto& c = cells_[i];
        auto out = c;
        const float left = c.edges & 1 ? cells_[i - 1].h : c.h, right = c.edges & 2 ? cells_[i + 1].h : c.h;
        const float back = c.edges & 4 ? cells_[i - width_].h : c.h, front = c.edges & 8 ? cells_[i + width_].h : c.h;
        const float lap = (left + right + back + front - 4 * c.h) * invDx2;
        const float damping = c.kind == GridMap::WaterKind::Lake ? 0.42f : c.kind == GridMap::WaterKind::Sea ? 0.20f : 0.30f;
        out.velocity = (c.velocity + kStep * c.speed2 * lap) / (1 + damping * kStep);
        out.h = std::clamp(c.h + kStep * out.velocity, -0.28f, 0.28f);
        out.foam = std::max(0.0f, c.foam - kStep * 0.055f);
        next_[i] = out;
    }
    // Dry cells stay zero in both buffers after an edit.
    for (const auto i : wet_) cells_[i] = next_[i];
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
