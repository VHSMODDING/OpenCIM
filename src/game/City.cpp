// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/City.h"

#include "core/Log.h"
#include "game/Palettes.h"

#include <set>

namespace ocim {
namespace {

/// Marks the covered triangles under a paved building.
void pave(const GridMap& map, std::vector<std::uint8_t>& mask, const Placement& p) {
    const ObjectDef& def = *p.def;
    const float step = def.generatedDiagonal ? 1.41421356f : 1.0f;
    const float halfW = static_cast<float>(def.width) * step / 2, halfL = static_cast<float>(def.length) * step / 2;
    const float cx = p.position.x / map.cellSize, cz = p.position.z / map.cellSize;
    const float radius = std::sqrt(halfW * halfW + halfL * halfL);
    const float c = std::cos(p.yaw), s = std::sin(p.yaw);
    const auto clampTo = [](float v, std::uint32_t n) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, static_cast<float>(n))); };
    constexpr float kCentroid[4][2] = {{0.5f, 0.17f}, {0.83f, 0.5f}, {0.5f, 0.83f}, {0.17f, 0.5f}};

    for (std::uint32_t z = clampTo(cz - radius, map.depth); z < clampTo(cz + radius + 1, map.depth); ++z)
        for (std::uint32_t x = clampTo(cx - radius, map.width); x < clampTo(cx + radius + 1, map.width); ++x)
            for (unsigned q = 0; q < 4; ++q) {
                const float dx = static_cast<float>(x) + kCentroid[q][0] - cx, dz = static_cast<float>(z) + kCentroid[q][1] - cz;
                const float u = std::abs(dx * c - dz * s), v = std::abs(dx * s + dz * c);
                const bool inside = u < halfW && v < halfL && (!def.hasDiagonalShape || def.generatedDiagonal || u + v < std::max(halfW, halfL));
                if (inside && (map.cell(x, z).coverMask() >> q & 1))
                    mask[std::size_t(z) * map.width + x] |= static_cast<std::uint8_t>(1u << q);
            }
}

} // namespace

Placement placeItem(const GridMap::Item& item, const ObjectDef& def, float cellSize) {
    Placement p;
    p.def = &def;
    float cx, cz;
    if (def.generatedDiagonal) {
        // A w x l block on the diagonal fits in a square of w + l cells.
        cx = cz = static_cast<float>(def.width + def.length) / 2;
    } else {
        // The scripts' offsetx/offsetz only concern the editor's cursor: the
        // stored cell is already the corner of the rotated footprint.
        const bool swap = item.rotation & 1;
        cx = static_cast<float>(swap ? def.length : def.width) / 2;
        cz = static_cast<float>(swap ? def.width : def.length) / 2;
    }
    p.position = {(static_cast<float>(item.x) + cx) * cellSize, static_cast<float>(item.height) * GridMap::kHeightUnit,
                  (static_cast<float>(item.z) + cz) * cellSize};
    p.yaw = kPi + static_cast<float>(item.rotation) * kPi / 2 + (def.generatedDiagonal ? kPi / 4 : 0);
    p.variation = item.textureVariation();
    return p;
}

City City::load(const Vfs& vfs, std::string_view mapPath) {
    City city(GridMap::parse(vfs.read(mapPath)), ObjectCatalog::forMap(vfs, mapPath));
    city.path = mapPath;
    city.pavedMask.assign(city.map.cells.size(), 0);

    city.location = Location::load(vfs, mapPath, city.catalog.location());

    std::vector<const ObjectDef*> defs;
    for (const std::string& name : city.map.names) defs.push_back(city.catalog.find(name));

    Palettes palettes(vfs);
    std::set<std::string> missing;
    city.placements.reserve(city.map.items.size());
    for (const GridMap::Item& item : city.map.items) {
        const auto itemIndex = static_cast<std::uint32_t>(&item - city.map.items.data());
        const ObjectDef* def = defs[item.name];
        if (!def) {
            ++city.unresolved;
            missing.insert(city.map.names[item.name]);
            continue;
        }
        if (def->type == "GRID_ITEM_MARKER") continue; // editor aid
        Placement p = placeItem(item, *def, city.map.cellSize);
        if (!def->colorMap.empty()) p.tint = palettes.pick(def->colorMap, item.x, item.z);
        if (def->paved) pave(city.map, city.pavedMask, p);
        p.item = itemIndex;
        city.placements.push_back(p);
    }
    if (city.unresolved) {
        std::string list;
        for (const std::string& name : missing) list += " " + name;
        log::warning(std::to_string(city.unresolved) + " map items have no known object:" + list);
    }
    log::info("map " + std::string(mapPath) + ": " + std::to_string(city.map.width) + "x" + std::to_string(city.map.depth) +
              " cells, " + std::to_string(city.placements.size()) + " objects placed");
    return city;
}

float City::groundHeight(float x, float z) const {
    const float gx = std::clamp(x / map.cellSize, 0.0f, static_cast<float>(map.width) - 1.001f);
    const float gz = std::clamp(z / map.cellSize, 0.0f, static_cast<float>(map.depth) - 1.001f);
    const auto ix = static_cast<std::uint32_t>(gx), iz = static_cast<std::uint32_t>(gz);
    const float fx = gx - static_cast<float>(ix), fz = gz - static_cast<float>(iz);
    const auto h = [&](std::uint32_t dx, std::uint32_t dz) {
        return static_cast<float>(map.cell(std::min(ix + dx, map.width - 1), std::min(iz + dz, map.depth - 1)).height);
    };
    const float top = h(0, 0) * (1 - fx) + h(1, 0) * fx, bottom = h(0, 1) * (1 - fx) + h(1, 1) * fx;
    return (top * (1 - fz) + bottom * fz) * GridMap::kHeightUnit;
}

Vec3 City::center() const {
    const float x = static_cast<float>(map.width) * map.cellSize / 2, z = static_cast<float>(map.depth) * map.cellSize / 2;
    return {x, groundHeight(x, z), z};
}

} // namespace ocim
