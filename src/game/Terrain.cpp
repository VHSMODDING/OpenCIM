// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/Terrain.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace ocim::terrain {

namespace {

constexpr float kPi = 3.14159265f;

/// d > 0 counts as d - 1: the brush is centred on the middle of a cell.
int folded(int d) { return d > 0 ? d - 1 : d; }

std::int16_t* heightAt(GridMap& map, int x, int z) {
    if (x < 0 || z < 0 || x >= static_cast<int>(map.width) || z >= static_cast<int>(map.depth)) return nullptr;
    return &map.cells[std::size_t(z) * map.width + x].height;
}

GridMap::Cell* cellAt(GridMap& map, int x, int z) {
    if (x < 0 || z < 0 || x >= static_cast<int>(map.width) || z >= static_cast<int>(map.depth)) return nullptr;
    return &map.cells[std::size_t(z) * map.width + x];
}

/// Calls `f` with each corner of the round brush, its weight's squared distance.
template <typename F>
void eachRound(GridMap& map, int x, int z, int r, F f) {
    for (int dz = -r; dz <= r + 1; ++dz)
        for (int dx = -r; dx <= r + 1; ++dx) {
            GridMap::Cell* c = cellAt(map, x + dx, z + dz);
            if (!c) continue;
            const int fx = folded(dx), fz = folded(dz), d2 = fx * fx + fz * fz;
            if (d2 > r * r || (c->attributes & kLocked)) continue;
            f(*c, d2);
        }
}

std::int16_t clampHeight(int h) { return static_cast<std::int16_t>(std::clamp(h, -32768, 32767)); }

} // namespace

void Area::add(const Area& other) {
    if (other.empty()) return;
    if (empty()) {
        *this = other;
        return;
    }
    x0 = std::min(x0, other.x0);
    z0 = std::min(z0, other.z0);
    x1 = std::max(x1, other.x1);
    z1 = std::max(z1, other.z1);
}

float weight(int d2, int r) {
    const int r2 = std::max(r * r, 1);
    return (std::sin((static_cast<float>(d2) / static_cast<float>(r2) + 0.5f) * kPi) + 1.0f) * 0.5f;
}

int dragStrength(float pressY, float y) {
    // ftol truncates towards zero, then the low bits go (towards minus infinity).
    return static_cast<int>((pressY - y) * 16.384f + 64.0f) & ~0x7f;
}

Area brushArea(const GridMap& map, int x, int z, int r) {
    Area a{std::max(x - r, 0), std::max(z - r, 0), std::min(x + r + 2, static_cast<int>(map.width)), std::min(z + r + 2, static_cast<int>(map.depth))};
    if (a.empty()) return {};
    return a;
}

Area shift(GridMap& map, int x, int z, int r, int strength) {
    eachRound(map, x, z, r, [&](GridMap::Cell& c, int d2) {
        const int by = static_cast<int>(static_cast<float>(strength) * weight(d2, r));
        c.height = clampHeight(std::max(c.height + by, kLowest));
    });
    const Area a = brushArea(map, x, z, r);
    drain(map, a);
    return a;
}

Area ruin(GridMap& map, int x, int z, int r, int strength, const std::function<std::uint32_t()>& random) {
    eachRound(map, x, z, r, [&](GridMap::Cell& c, int d2) {
        if (c.attributes & (kYard | kField)) return;
        const float amount = static_cast<float>((random() & 31) + 0x44) * static_cast<float>(strength) * weight(d2, r) * -0.0001f;
        const int wear = std::clamp(static_cast<int>(c.attributes & 7) - static_cast<int>(amount), 0, 7);
        c.attributes = static_cast<std::uint16_t>((c.attributes & ~7u) | static_cast<unsigned>(wear));
    });
    return brushArea(map, x, z, r);
}

int levelOf(const GridMap& map, int x, int z) {
    if (x < 0 || z < 0 || x >= static_cast<int>(map.width) || z >= static_cast<int>(map.depth)) return GridMap::kGroundLevel;
    return (map.cell(x, z).height + 0x40) & ~0x7f;
}

Area level(GridMap& map, int x, int z, int r, int target) {
    eachRound(map, x, z, r, [&](GridMap::Cell& c, int d2) {
        c.height = clampHeight(c.height + static_cast<int>(static_cast<float>(target - c.height) * weight(d2, r)));
    });
    const Area a = brushArea(map, x, z, r);
    drain(map, a);
    return a;
}

Area soften(GridMap& map, int x, int z, int r, int passes) {
    constexpr int kNone = -0x8000;
    const int side = 2 * r + 4; // corners -r - 1 to r + 2
    std::vector<int> before(std::size_t(side) * side);
    const auto at = [&](int dx, int dz) -> int& { return before[std::size_t(dz + r + 1) * side + (dx + r + 1)]; };
    for (int dz = -r - 1; dz <= r + 2; ++dz)
        for (int dx = -r - 1; dx <= r + 2; ++dx) {
            const std::int16_t* h = heightAt(map, x + dx, z + dz);
            at(dx, dz) = h ? *h : kNone;
        }
    for (int pass = 0; pass < passes; ++pass)
        eachRound(map, x, z, r, [&](GridMap::Cell& c, int) {
            const auto i = static_cast<std::size_t>(&c - map.cells.data());
            const int dx = static_cast<int>(i % map.width) - x, dz = static_cast<int>(i / map.width) - z;
            int sum = 0, count = 0;
            for (const auto& [ox, oz] : {std::pair{0, 0}, {0, -1}, {-1, 0}, {0, 1}, {1, 0}})
                if (const int h = at(dx + ox, dz + oz); h != kNone) {
                    sum += h;
                    ++count;
                }
            if (count) c.height = static_cast<std::int16_t>(sum / count);
        });
    const Area a = brushArea(map, x, z, r);
    drain(map, a);
    return a;
}

Area paint(GridMap& map, int x, int z, int r, const std::function<void(std::uint16_t&)>& paint) {
    for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx)
            if (dx * dx + dz * dz <= (r + 1) * (r + 1))
                if (GridMap::Cell* c = cellAt(map, x + dx, z + dz)) paint(c->attributes);
    return brushArea(map, x, z, r);
}

Area pave(GridMap& map, int x, int z, int r, int kind) {
    return paint(map, x, z, r, [kind](std::uint16_t& a) {
        if (kind < 0) a = static_cast<std::uint16_t>(a & ~0x0fu);
        else a = static_cast<std::uint16_t>((a & ~0x27u) | static_cast<unsigned>(kind & 7) | kYard);
    });
}

Area sow(GridMap& map, int x, int z, int r, int kind) {
    return paint(map, x, z, r, [kind](std::uint16_t& a) {
        if (kind < 0) a = static_cast<std::uint16_t>(a & ~0x27u);
        else a = static_cast<std::uint16_t>((a & ~0x0fu) | static_cast<unsigned>(kind & 7) | kField);
    });
}

Area showBrush(GridMap& map, int x, int z, int r, bool shown) {
    if (shown) return paint(map, x, z, r, [](std::uint16_t& a) { a |= kBrush; });
    const Area area = brushArea(map, x, z, r);
    for (int j = area.z0; j < area.z1; ++j)
        for (int i = area.x0; i < area.x1; ++i) map.cells[std::size_t(j) * map.width + i].attributes &= static_cast<std::uint16_t>(~kBrush);
    return area;
}

bool toggleWater(GridMap& map, int x, int z) {
    const std::int16_t* corners[] = {heightAt(map, x, z), heightAt(map, x + 1, z), heightAt(map, x, z + 1), heightAt(map, x + 1, z + 1)};
    if (std::any_of(std::begin(corners), std::end(corners), [](const std::int16_t* h) { return !h; })) return false;
    if (std::none_of(std::begin(corners), std::end(corners), [](const std::int16_t* h) { return *h < kWaterDepth; })) return false;
    GridMap::Cell& c = map.cells[std::size_t(z) * map.width + x];
    c.attributes ^= kWater;
    return true;
}

void drain(GridMap& map, const Area& area) {
    const int w = static_cast<int>(map.width), d = static_cast<int>(map.depth);
    const auto deep = [&](int x, int z) { return map.cells[std::size_t(z) * map.width + x].height <= kWaterDepth - 1; };
    for (int z = area.z0; z < area.z1; ++z)
        for (int x = area.x0; x < area.x1; ++x) {
            GridMap::Cell& c = map.cells[std::size_t(z) * map.width + x];
            if (!(c.attributes & kWater) || deep(x, z)) continue;
            const int nx = x < w - 1 ? x + 1 : x, nz = z < d - 1 ? z + 1 : z;
            if (!deep(nx, z) && !deep(x, nz) && !deep(nx, nz)) c.attributes &= static_cast<std::uint16_t>(~kWater);
        }
}

} // namespace ocim::terrain
