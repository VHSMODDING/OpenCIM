// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/City.h"

#include "core/Log.h"
#include "core/Text.h"
#include "game/Palettes.h"

#include <set>

namespace ocim {
namespace {

/// Visits the triangles of the cells under an object: cell x, z, triangle.
/// Returns the cells looked at: first x and z, then those after the last.
std::array<std::uint32_t, 4> under(const GridMap& map, const Placement& p, auto&& visit) {
    const ObjectDef& def = *p.def;
    const float step = def.generatedDiagonal ? 1.41421356f : 1.0f;
    const float halfW = static_cast<float>(def.width) * step / 2, halfL = static_cast<float>(def.length) * step / 2;
    const float cx = p.position.x / map.cellSize, cz = p.position.z / map.cellSize;
    const float radius = std::sqrt(halfW * halfW + halfL * halfL);
    const float c = std::cos(p.yaw), s = std::sin(p.yaw);
    const auto clampTo = [](float v, std::uint32_t n) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, static_cast<float>(n))); };
    constexpr float kCentroid[4][2] = {{0.5f, 0.17f}, {0.83f, 0.5f}, {0.5f, 0.83f}, {0.17f, 0.5f}};

    const std::array<std::uint32_t, 4> cells{clampTo(cx - radius, map.width), clampTo(cz - radius, map.depth), clampTo(cx + radius + 1, map.width),
                                             clampTo(cz + radius + 1, map.depth)};
    for (std::uint32_t z = cells[1]; z < cells[3]; ++z)
        for (std::uint32_t x = cells[0]; x < cells[2]; ++x)
            for (unsigned q = 0; q < 4; ++q) {
                const float dx = static_cast<float>(x) + kCentroid[q][0] - cx, dz = static_cast<float>(z) + kCentroid[q][1] - cz;
                const float u = std::abs(dx * c - dz * s), v = std::abs(dx * s + dz * c);
                if (u < halfW && v < halfL && (!def.hasDiagonalShape || def.generatedDiagonal || u + v < std::max(halfW, halfL))) visit(x, z, q);
            }
    return cells;
}

/// Marks the covered triangles under a paved building.
void pave(const GridMap& map, std::vector<std::uint8_t>& mask, const Placement& p) {
    const ObjectDef& def = *p.def;
    const bool masked = !def.groundMask.empty() && !def.generatedDiagonal;
    const float c = std::cos(p.yaw), s = std::sin(p.yaw);
    constexpr float kCentroid[4][2] = {{0.5f, 0.17f}, {0.83f, 0.5f}, {0.5f, 0.83f}, {0.17f, 0.5f}};
    under(map, p, [&](std::uint32_t x, std::uint32_t z, unsigned q) {
        if (!(map.cell(x, z).coverMask() >> q & 1)) return;
        if (masked) {
            // Where the item's mask leaves the ground open, no pavement: the
            // stairs' well shows (the mesh's own steps).
            const float dx = static_cast<float>(x) + kCentroid[q][0] - p.position.x / map.cellSize;
            const float dz = static_cast<float>(z) + kCentroid[q][1] - p.position.z / map.cellSize;
            const float u = dx * c - dz * s, v = dx * s + dz * c; // the model's x and z, in cells
            const int px = static_cast<int>((static_cast<float>(def.width) / 2 - u) / static_cast<float>(def.width) * static_cast<float>(def.groundMaskWidth));
            const int pz = static_cast<int>((v + static_cast<float>(def.length) / 2) / static_cast<float>(def.length) * static_cast<float>(def.groundMaskHeight));
            if (px >= 0 && pz >= 0 && px < def.groundMaskWidth && pz < def.groundMaskHeight &&
                def.groundMask[static_cast<std::size_t>(pz * def.groundMaskWidth + px)] == 0)
                return;
        }
        mask[std::size_t(z) * map.width + x] |= static_cast<std::uint8_t>(1u << q);
    });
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

GridMap::Item itemOf(const Placement& p, float cellSize) {
    const ObjectDef& def = *p.def;
    const float turns = (p.yaw - kPi - (def.generatedDiagonal ? kPi / 4 : 0)) / (kPi / 2);
    GridMap::Item item;
    item.rotation = static_cast<std::uint8_t>((std::lround(turns) % 4 + 4) % 4);
    float cx, cz;
    if (def.generatedDiagonal) {
        cx = cz = static_cast<float>(def.width + def.length) / 2;
    } else {
        const bool swap = item.rotation & 1;
        cx = static_cast<float>(swap ? def.length : def.width) / 2;
        cz = static_cast<float>(swap ? def.width : def.length) / 2;
    }
    item.x = static_cast<std::uint16_t>(std::max(0L, std::lround(p.position.x / cellSize - cx)));
    item.z = static_cast<std::uint16_t>(std::max(0L, std::lround(p.position.z / cellSize - cz)));
    item.height = static_cast<std::int16_t>(std::lround(p.position.y / GridMap::kHeightUnit));
    item.flags = p.variation & 3;
    return item;
}

Timeline::Shapes timelineShapes(const ObjectCatalog& catalog) {
    return [&catalog](const std::string& name) -> std::optional<Timeline::Shape> {
        const ObjectDef* def = catalog.find(name);
        if (!def) return std::nullopt;
        Timeline::Shape s;
        s.width = def->width;
        s.length = def->length;
        s.diagonal = def->generatedDiagonal;
        if (def->type == "GRID_ITEM_TREE") s.kind = Timeline::Shape::Tree;
        else if (def->type == "GRID_ITEM_BUILDING") s.kind = Timeline::Shape::Building;
        else if (def->type != "GRID_ITEM_MARKER" && def->type != "GRID_ITEM_SPAWNPOINT" && def->type != "GRID_ITEM_TIMER" && def->type != "GRID_ITEM_NONE" &&
                 def->type != "GRID_ITEM_SUBWAY_METRO" && !def->type.empty())
            s.kind = Timeline::Shape::Way;
        return s;
    };
}

City City::load(const Vfs& vfs, std::string_view mapPath) {
    return build(GridMap::parse(vfs.read(mapPath)), ObjectCatalog::forMap(vfs, mapPath), vfs, mapPath);
}

City City::load(const Vfs& vfs, std::string_view mapPath, std::uint32_t day) {
    GridMap map = GridMap::parse(vfs.read(mapPath));
    ObjectCatalog catalog = ObjectCatalog::forMap(vfs, mapPath);
    const std::string timelinePath = stripExtension(mapPath) + ".timeline";
    std::uint32_t at = 0;
    if (vfs.exists(timelinePath)) {
        try {
            const Timeline timeline = Timeline::parse(vfs.read(timelinePath));
            at = std::max(day, timeline.savedDay);
            if (day > timeline.savedDay) {
                const Timeline::Report r = timeline.apply(map, timeline.savedDay + 1, day, timelineShapes(catalog));
                log::info("timeline " + timelinePath + ": days " + std::to_string(timeline.savedDay + 1) + " to " + std::to_string(day) + ", " +
                          std::to_string(r.added) + " objects added, " + std::to_string(r.removed) + " removed, " + std::to_string(r.missing) + " not found");
            }
        } catch (const std::exception& e) {
            log::warning("timeline " + timelinePath + ": " + e.what());
        }
    }
    City city = build(std::move(map), std::move(catalog), vfs, mapPath);
    city.day = at;
    // The timeline counts days from 1 January 1920 (day 701265 in the
    // game's civil calendar). Start the inhabitants in the requested year.
    city.location.year = yearOfDay(701265L + static_cast<long>(day));
    return city;
}

City City::empty(const Vfs& vfs, std::uint32_t width, std::uint32_t depth, const std::string& location) {
    GridMap map;
    map.width = width;
    map.depth = depth;
    map.cells.assign(std::size_t(width) * depth, GridMap::Cell{});
    return build(std::move(map), ObjectCatalog::forLocation(vfs, location), vfs, "");
}

City City::fromMap(const Vfs& vfs, GridMap map, ObjectCatalog catalog, std::string_view mapPath) {
    return build(std::move(map), std::move(catalog), vfs, mapPath);
}

City City::build(GridMap gridMap, ObjectCatalog objects, const Vfs& vfs, std::string_view mapPath) {
    City city(std::move(gridMap), std::move(objects));
    city.path = mapPath;
    static std::uint64_t loaded = 0;
    city.serial = ++loaded;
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

void City::cover(const Placement& p, bool covered) {
    if (!p.def->covers) return;
    changedCells.push_back(under(map, p, [&](std::uint32_t x, std::uint32_t z, unsigned q) {
        const std::size_t i = std::size_t(z) * map.width + x;
        const auto bit = static_cast<std::uint16_t>(0x100u << q);
        map.cells[i].attributes = static_cast<std::uint16_t>(covered ? map.cells[i].attributes | bit : map.cells[i].attributes & ~bit);
        pavedMask[i] &= static_cast<std::uint8_t>(~(1u << q));
    }));
    if (covered && p.def->paved) pave(map, pavedMask, p);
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
