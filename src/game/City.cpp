// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/City.h"

#include "core/Log.h"
#include "core/Text.h"
#include "game/Palettes.h"
#include "sim/Metro.h"

#include <set>
#include <algorithm>

namespace ocim {
namespace {

/// Visits the exact grid quarters covered by an object's placement. The same
/// rotated shape is used for the construction tool's collision checks.
std::array<std::uint32_t, 4> under(const GridMap& map, const Placement& p, auto&& visit) {
    const ObjectDef& def = *p.def;
    const GridMap::Item item = itemOf(p, map.cellSize);
    const bool swap = item.rotation & 1;
    const int w = swap ? def.gridLength : def.gridWidth;
    const int l = swap ? def.gridWidth : def.gridLength;
    const std::uint32_t shape = turnDiagonals(def.diagonals, item.rotation);
    const std::array<std::uint32_t, 4> cells{std::min<std::uint32_t>(item.x, map.width), std::min<std::uint32_t>(item.z, map.depth),
        std::min<std::uint32_t>(item.x + w, map.width), std::min<std::uint32_t>(item.z + l, map.depth)};
    for (std::uint32_t z = cells[1]; z < cells[3]; ++z)
        for (std::uint32_t x = cells[0]; x < cells[2]; ++x) {
            const unsigned mask = cellShape(shape, def.concave, w, l, static_cast<int>(x) - item.x, static_cast<int>(z) - item.z) >> 8;
            for (unsigned q = 0; q < 4; ++q)
                if (mask & (1u << q)) visit(x, z, q);
        }
    return cells;
}

/// A paved object can have holes in its mesh, notably the metro stairs.
bool pavesAt(const GridMap& map, const Placement& p, std::uint32_t x, std::uint32_t z, unsigned q) {
    const ObjectDef& def = *p.def;
    if (!def.paved) return false;
    if (def.groundMask.empty() || def.generatedDiagonal) return true;
    const float c = std::cos(p.yaw), s = std::sin(p.yaw);
    constexpr float kCentroid[4][2] = {{0.5f, 0.17f}, {0.83f, 0.5f}, {0.5f, 0.83f}, {0.17f, 0.5f}};
    const float dx = static_cast<float>(x) + kCentroid[q][0] - p.position.x / map.cellSize;
    const float dz = static_cast<float>(z) + kCentroid[q][1] - p.position.z / map.cellSize;
    const float u = dx * c - dz * s, v = dx * s + dz * c;
    const int px = static_cast<int>((static_cast<float>(def.width) / 2 - u) / static_cast<float>(def.width) * static_cast<float>(def.groundMaskWidth));
    const int pz = static_cast<int>((v + static_cast<float>(def.length) / 2) / static_cast<float>(def.length) * static_cast<float>(def.groundMaskHeight));
    return px < 0 || pz < 0 || px >= def.groundMaskWidth || pz >= def.groundMaskHeight ||
           def.groundMask[static_cast<std::size_t>(pz * def.groundMaskWidth + px)] != 0;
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

Timeline::Rules timelineRules(const ObjectCatalog& catalog, const Vfs& vfs) {
    using Held = MetroLayout::Held;
    const auto held = [&catalog](const GridMap& map, std::uint32_t i) {
        const GridMap::Item& item = map.items[i];
        Held h;
        h.def = catalog.find(map.names[item.name]);
        h.id = i;
        h.x = item.x;
        h.z = item.z;
        h.rotation = item.rotation & 3;
        h.height = item.height;
        h.flags = item.flags | (h.def ? h.def->flags : 0);
        if (item.parent) {
            h.parent = item.parent - 1;
            if (const std::uint32_t up = map.items[h.parent].parent) h.grand = up - 1;
        }
        return h;
    };
    Timeline::Rules rules;
    rules.extent = [&catalog](const std::string& name, int rotation) {
        const ObjectDef* def = catalog.find(name);
        if (!def) return std::pair{1, 1};
        return rotation & 1 ? std::pair{def->gridLength, def->gridWidth} : std::pair{def->gridWidth, def->gridLength};
    };
    rules.meet = [held, &vfs](const GridMap& map, std::uint32_t there, std::uint32_t added) {
        const Held a = held(map, there), b = held(map, added);
        if (!a.def || !b.def) return Timeline::Meeting::Clear;
        // The rails of the maps hang on their road.
        return MetroLayout::meet(a, b, &vfs, [&](const Held& rails) -> std::optional<std::uint32_t> {
            if (rails.parent == MetroLayout::kNone) return std::nullopt;
            return held(map, rails.parent).flags;
        });
    };
    rules.clears = [held](GridMap& map, std::uint32_t added, std::uint32_t other) {
        Held h = held(map, other);
        const Held mine = held(map, added);
        // FUN_100c4190 calls FUN_100c1570 only for an item that covers, not optional nor temporary, not a marker.
        if (!mine.def || (mine.flags & 0x300004) != 0x4 || mine.def->typeCode == 21) return false;
        if ((h.flags & 0x2b00000) != 0x200000 || !MetroLayout::inClearRange(mine, h)) return false;
        if (const auto settled = MetroLayout::settledHeight(h, map)) h.height = map.items[other].height = static_cast<std::int16_t>(*settled);
        return MetroLayout::clears(mine, h);
    };
    rules.fit = [held](GridMap& map, std::uint32_t added) {
        const Held h = held(map, added);
        std::uint32_t lock = h.flags;
        bool onBridge = false;
        if (h.parent != MetroLayout::kNone) {
            const Held up = held(map, h.parent);
            // Rails take the lock of their road (FUN_100e9730).
            if (h.def && h.def->typeCode >= 10 && h.def->typeCode <= 12) lock = (lock | 0xc000) & up.flags;
            onBridge = (up.flags & 0xc000) != 0;
        }
        MetroLayout::fitGround(h, lock, onBridge, map);
    };
    rules.reach = [held](const GridMap& map, std::uint32_t added) {
        const Held h = held(map, added);
        return h.def ? MetroLayout::clearReach(h) : 1;
    };
    return rules;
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
                const Timeline::Report r = timeline.apply(map, timeline.savedDay + 1, day, timelineRules(catalog, vfs));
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
    city.excavationMask.assign(city.map.cells.size(), 0);
    city.coverCounts_.resize(city.map.cells.size());
    city.pavementCounts_.resize(city.map.cells.size());
    city.excavationCounts_.resize(city.map.cells.size());
    // A timeline can change the items of a saved map without updating its
    // original cover bits. Rebuild those bits from the actual objects so
    // demolished buildings cannot leave sky-coloured holes in the ground.
    for (auto& cell : city.map.cells) cell.attributes &= static_cast<std::uint16_t>(~0xF00u);

    city.location = Location::load(vfs, mapPath, city.catalog.location());

    // Recompute adjoining single-track ports for maps made with older models.
    // Keep every item index and parent so saved stops and lines remain valid.
    if (std::any_of(city.map.names.begin(), city.map.names.end(), [](const std::string& n) { return n.starts_with("ocim2"); })) {
        MetroLayout layout(city, &vfs);
        for (const auto& [id, piece] : layout.tramRefresh()) {
            auto& item = city.map.items[id];
            if (city.map.names[item.name] != piece.def->name) {
                auto name = std::find(city.map.names.begin(), city.map.names.end(), piece.def->name);
                if (name == city.map.names.end()) {
                    city.map.names.push_back(piece.def->name);
                    name = city.map.names.end()-1;
                }
                item.name = static_cast<decltype(item.name)>(name-city.map.names.begin());
            }
            item.x = static_cast<decltype(item.x)>(piece.x);
            item.z = static_cast<decltype(item.z)>(piece.z);
            item.rotation = static_cast<decltype(item.rotation)>(piece.rotation);
        }
    }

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
        p.item = itemIndex;
        city.cover(p, true);
        city.placements.push_back(p);
    }
    // Optional foliage in the saved maps can overlap later construction.
    // Resolve it against the actual paved/covered footprints and height
    // ranges. Walk maps describe access, so even an entirely walkable apron
    // must keep its asphalt free of forest trees. Keep the saved
    // items (and their indices) intact for parents and timeline references.
    std::vector<std::vector<std::size_t>> occupied(city.map.cells.size());
    for (std::size_t i = 0; i < city.placements.size(); ++i) {
        const Placement& p = city.placements[i];
        if (p.def->optional || (!p.def->covers && !p.def->paved)) continue;
        under(city.map, p, [&](std::uint32_t x, std::uint32_t z, unsigned) {
            auto& at = occupied[std::size_t(z) * city.map.width + x];
            if (at.empty() || at.back() != i) at.push_back(i);
        });
    }
    const auto held = [&](const Placement& p) {
        const auto& item = city.map.items[p.item];
        MetroLayout::Held h;
        h.def = p.def;
        h.id = p.item;
        h.x = item.x;
        h.z = item.z;
        h.height = item.height;
        h.rotation = item.rotation;
        h.flags = item.flags | p.def->flags;
        if (item.parent) h.parent = item.parent - 1;
        return h;
    };
    std::vector<bool> hidden(city.placements.size(), false);
    for (std::size_t i = 0; i < city.placements.size(); ++i) {
        const Placement& p = city.placements[i];
        if (!p.def->optional || p.def->type != "GRID_ITEM_TREE") continue;
        const auto tree = held(p);
        under(city.map, p, [&](std::uint32_t x, std::uint32_t z, unsigned q) {
            if (hidden[i]) return;
            for (const auto other : occupied[std::size_t(z) * city.map.width + x]) {
                const auto structure = held(city.placements[other]);
                if ((structure.flags & 0x400000) || tree.parent == structure.id) continue;
                if (tree.height >= structure.height + structure.def->height * 256 ||
                    tree.height + tree.def->height * 256 <= structure.height - structure.def->negHeight * 256) continue;
                const int w = structure.rotation & 1 ? structure.def->gridLength : structure.def->gridWidth;
                const int l = structure.rotation & 1 ? structure.def->gridWidth : structure.def->gridLength;
                if (cellShape(turnDiagonals(structure.def->diagonals, structure.rotation), structure.def->concave,
                              w, l, static_cast<int>(x) - structure.x, static_cast<int>(z) - structure.z) & (0x100u << q)) {
                    hidden[i] = true;
                    break;
                }
            }
        });
    }
    std::size_t placementIndex = 0;
    std::erase_if(city.placements, [&](const Placement&) { return hidden[placementIndex++]; });
    city.changedCells.clear(); // the complete terrain is uploaded at load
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
    if (!p.def->covers && !p.def->paved) return;
    changedCells.push_back(under(map, p, [&](std::uint32_t x, std::uint32_t z, unsigned q) {
        const std::size_t i = std::size_t(z) * map.width + x;
        const auto adjust = [covered](std::uint16_t& count) {
            if (covered) ++count;
            else if (count) --count;
        };
        if (p.def->covers) adjust(coverCounts_[i][q]);
        if (pavesAt(map, p, x, z, q)) adjust(pavementCounts_[i][q]);
        if (p.def->covers && (p.def->tunnel || p.def->negHeight > 0)) adjust(excavationCounts_[i][q]);
        const auto bit = static_cast<std::uint16_t>(0x100u << q);
        const auto pavementBit = static_cast<std::uint8_t>(1u << q);
        if (excavationCounts_[i][q]) excavationMask[i] |= pavementBit;
        else excavationMask[i] &= static_cast<std::uint8_t>(~pavementBit);
        if (coverCounts_[i][q]) {
            map.cells[i].attributes |= bit;
            if (pavementCounts_[i][q]) pavedMask[i] |= pavementBit;
            else pavedMask[i] &= static_cast<std::uint8_t>(~pavementBit);
        } else {
            map.cells[i].attributes &= static_cast<std::uint16_t>(~bit);
            pavedMask[i] &= static_cast<std::uint8_t>(~pavementBit);
        }
    }));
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
