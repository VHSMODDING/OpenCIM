// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Metro.h"
#include "sim/RoadNetwork.h"
#include "formats/Bmp.h"
#include "game/TramRoads.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <bit>
#include <cmath>

namespace ocim {
namespace {

// Directions as the engine numbers them (FUN_100f1610, FUN_100f1720).
constexpr int kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
constexpr int kDz[8] = {-1, -1, 0, 1, 1, 1, 0, -1};

int direction(int dx, int dz) {
    for (int k = 0; k < 8; ++k)
        if (kDx[k] == dx && kDz[k] == dz) return k;
    return -1;
}

int sign(int v) { return (v > 0) - (v < 0); }

int typeNumber(MetroLayout::Kind kind) { return static_cast<int>(kind); }

/// Does the item's onPlace lay track pieces of its own? Metro stations, and
/// Tokyo's monorail station and passing place (GRID_ITEM_SMALL_TRAM, with
/// GRID_ITEM_ELEVATED_METRO | (1 << 16) children).
bool laysTracks(const ObjectDef& def) {
    if (def.type == "GRID_ITEM_METRO_STATION") return true;
    return std::any_of(def.children.begin(), def.children.end(), [](const ObjectDef::Child& c) { return c.track && metroKind(c.name, c.variation); });
}

/// Rotated size of an item's footprint.
std::pair<int, int> extent(const ObjectDef& def, int rotation) {
    return rotation & 1 ? std::pair{def.length, def.width} : std::pair{def.width, def.length};
}

/// Rotated size of the cells the grid gives an item (ObjectDef::gridWidth).
std::pair<int, int> gridExtent(const ObjectDef& def, int rotation) {
    return rotation & 1 ? std::pair{def.gridLength, def.gridWidth} : std::pair{def.gridWidth, def.gridLength};
}

/// Where a rectangle of an item's own cells lands once the item is turned
/// (checked on the stations of the saved games, in all four turns).
std::pair<int, int> turnRect(int u, int v, int sizeU, int sizeV, int width, int length, int rotation) {
    switch (rotation & 3) {
    case 1: return {v, width - u - sizeU};
    case 2: return {width - u - sizeU, length - v - sizeV};
    case 3: return {length - v - sizeV, u};
    default: return {u, v};
    }
}

// hoverinfo.script, $priceClasses: straight and diagonal.
struct PriceClass {
    const char* type;
    Money straight, diagonal;
};
constexpr PriceClass kPrices[] = {
    {"0", 2000, 2000}, {"GRID_ITEM_NONE", 2000, 2000}, {"GRID_ITEM_ALLEY", 200, 200},
    {"GRID_ITEM_SMALL_ROAD", 2000, 2800}, {"GRID_ITEM_GROUND_RAMP", 2000, 2800}, {"GRID_ITEM_ELEVATED_RAMP", 4000, 5700},
    {"GRID_ITEM_LARGE_ROAD", 8000, 5700}, {"GRID_ITEM_AVENUE_ROAD", 12000, 8500}, {"GRID_ITEM_EXPRESS_ROAD", 20000, 14100},
    {"GRID_ITEM_SINGLE_TRACK", 3000, 4200}, {"GRID_ITEM_DOUBLE_TRACK", 6000, 8500}, {"GRID_ITEM_SMALL_TRAM", 2000, 2800},
    {"GRID_ITEM_LARGE_TRAM", 4000, 2800}, {"GRID_ITEM_AVENUE_TRAM", 4000, 2800}, {"GRID_ITEM_GROUND_METRO", 4000, 5700},
    {"GRID_ITEM_SUBWAY_METRO", 16000, 22600}, {"GRID_ITEM_ELEVATED_METRO", 8000, 11300}, {"GRID_ITEM_METRO_STATION", 0, 0},
    {"GRID_ITEM_DOCK", 0, 0}, {"GRID_ITEM_HELIPORT", 0, 0}, {"GRID_ITEM_TREE", 1000, 1000},
    {"GRID_ITEM_MARKER", 2000000000, 2000000000}, {"GRID_ITEM_SPAWNPOINT", 2000000000, 2000000000},
    {"GRID_ITEM_TIMER", 2000000000, 2000000000},
};

} // namespace

std::uint32_t turnDiagonals(std::uint32_t d, int rotation) {
    // The place tool turns both halves, a nibble per quarter turn (FUN_100ef4e0).
    const unsigned r = static_cast<unsigned>(rotation & 3) * 4;
    const auto half = [r](std::uint32_t h) { return r ? ((h >> r) | (h << (16 - r))) & 0xFFFF : h; };
    return half(d & 0xFFFF) | half(d >> 16) << 16;
}

namespace {

/// FUN_100e8130: is the corner point (x, z) of the item's cells inside its
/// shape? A nibble per corner says how far it is cut (+x-z, +x+z, -x+z, -x-z);
/// the high nibbles trim the cuts along the sides.
bool insideShape(std::uint32_t d, int w, int l, int x, int z) {
    const int n0 = d & 15, n1 = d >> 4 & 15, n2 = d >> 8 & 15, n3 = d >> 12 & 15;
    const int e4 = d >> 16 & 15, e5 = d >> 20 & 15, e6 = d >> 24 & 15, e7 = static_cast<int>(d >> 28);
    const int fromRight = w - x, fromFar = l - z;
    return (n0 <= fromRight + z || n0 - e5 <= z || n0 - e4 <= fromRight) && (n1 <= fromRight + fromFar || n1 - e5 <= fromFar || n1 - e6 <= fromRight) &&
           (n2 <= fromFar + x || n2 - e7 <= fromFar || n2 - e6 <= x) && (n3 <= x + z || n3 - e7 <= z || n3 - e4 <= x);
}

} // namespace

std::uint32_t cellShape(std::uint32_t d, bool concave, int w, int l, int x, int z) {
    if (!d) return 0xF00;
    const int n0 = d & 15, n1 = d >> 4 & 15, n2 = d >> 8 & 15, n3 = d >> 12 & 15;
    if (concave) {
        // GRID_ITEM_CONCAVE: a square of n cells is left out at each corner.
        const int a = w - x - 1, b = l - z - 1;
        if (std::max(a, z) < n0 || std::max(a, b) < n1 || std::max(b, x) < n2 || std::max(x, z) < n3) return 0;
        return 0xF00;
    }
    std::uint32_t m = 0xF00;
    if (!insideShape(d, w, l, x, z)) m = 0x600;
    if (!insideShape(d, w, l, x + 1, z)) m &= ~0x300u;
    if (!insideShape(d, w, l, x + 1, z + 1)) m &= ~0x600u;
    if (!insideShape(d, w, l, x, z + 1)) m &= ~0xC00u;
    // A single quarter is kept only on the cut itself.
    bool keep;
    switch (m) {
    case 0x100:
        if (x != n2 - 1) return 0;
        keep = x == w - n1;
        break;
    case 0x200:
        if (z != n3 - 1) return 0;
        keep = z == l - n2;
        break;
    case 0x400:
        if (x != n3 - 1) return 0;
        keep = x == w - n0;
        break;
    case 0x800:
        if (z != n0 - 1) return 0;
        keep = z == l - n1;
        break;
    default: return m;
    }
    return keep ? m : 0;
}

std::optional<MetroLayout::Kind> metroKind(const std::string& type, int variation) {
    if (type == "GRID_ITEM_GROUND_METRO") return MetroLayout::Kind::Ground;
    if (type == "GRID_ITEM_SUBWAY_METRO") return MetroLayout::Kind::Subway;
    if (type == "GRID_ITEM_ELEVATED_METRO") return variation == 1 ? MetroLayout::Kind::Mono : MetroLayout::Kind::Elevated;
    return std::nullopt;
}

std::uint8_t MetroLayout::turn(std::uint8_t c, int quarters) {
    // FUN_100e7be0: each byte turned right by two bits per quarter turn.
    const int n = (2 * quarters) & 7;
    return static_cast<std::uint8_t>(((c >> n) | (c << (8 - n))) & 0xFF);
}

std::pair<int, int> MetroLayout::nodeOf(const ObjectDef& def, int rotation, int x, int z) {
    const auto [w, l] = extent(def, rotation);
    const int ox = def.offsetX, oz = def.offsetZ;
    switch (rotation & 3) {
    case 1: return {x - oz, z + ox - kStep + l};
    case 2: return {x + ox - kStep + w, z + oz - kStep + l};
    case 3: return {x + oz - kStep + w, z - ox};
    default: return {x - ox, z - oz};
    }
}

std::pair<int, int> MetroLayout::cornerOf(const ObjectDef& def, int rotation, int nx, int nz) {
    const auto [w, l] = extent(def, rotation);
    const int ox = def.offsetX, oz = def.offsetZ;
    switch (rotation & 3) {
    case 1: return {nx + oz, nz + kStep - ox - l};
    case 2: return {nx + kStep - ox - w, nz + kStep - oz - l};
    case 3: return {nx + kStep - oz - w, nz + ox};
    default: return {nx + ox, nz + oz};
    }
}

Money MetroLayout::price(const ObjectDef& def) {
    if (def.priced) return def.price;
    if (def.type == "GRID_ITEM_BUILDING") return static_cast<Money>(def.width) * def.length * 12000;
    const bool diagonal = (def.connections & 0xAAAAAAAAu) != 0 && (def.connections & 0x55555555u) == 0;
    for (const PriceClass& c : kPrices)
        if (def.type == c.type) return diagonal ? c.diagonal : c.straight;
    return 2000; // an unknown type counts as GRID_ITEM_NONE
}

MetroLayout::MetroLayout(const City& city, const Vfs* vfs) : vfs_(vfs), city_(city) {
    // Models by connections, as FUN_100ba260 finds them. Where two turns of a
    // model give the same connections, the saved games always have turn 0 or
    // 3: the engine keeps the first of the turns 0, 3, 2, 1.
    for (const char* type : {"GRID_ITEM_GROUND_METRO", "GRID_ITEM_SUBWAY_METRO", "GRID_ITEM_ELEVATED_METRO"})
        for (const ObjectDef* def : city.catalog.ofType(type)) {
            if (def->generatedDiagonal || def->stop || !def->connections) continue;
            const int t = typeNumber(*metroKind(def->type, def->variation));
            for (const int r : {0, 3, 2, 1})
                models_.try_emplace({t, turn(static_cast<std::uint8_t>(def->connections >> 24), r), def->slope != 0}, def, r);
        }

    const auto& items = city.map.items;
    for (std::uint32_t i = 0; i < items.size(); ++i) {
        const GridMap::Item& item = items[i];
        const ObjectDef* def = city.catalog.find(city.map.names[item.name]);
        if (!def) continue;
        defs_[i] = def;
        if (item.parent) {
            parents_[i] = item.parent - 1;
            children_[item.parent - 1].push_back(i);
        }
        // A marker is in nobody's way, but goes with what it hangs on.
        if (def->type == "GRID_ITEM_MARKER") continue;
        addBlocks(i, *def, item.rotation, item.x, item.z, item.height, item.flags);
        const auto kind = metroKind(def->type, def->variation);
        if (!kind || def->stop || !def->connections) continue;
        const auto [nx, nz] = nodeOf(*def, item.rotation, item.x, item.z);
        const bool subway = *kind == Kind::Subway;
        Node n{i, turn(static_cast<std::uint8_t>(def->connections >> 24), item.rotation), item.height, *kind, def->slope != 0, climb(*def, item.rotation)};
        const std::uint64_t k = key(nx, nz, subway, item.height);
        nodes_[k] = n;
        nodeOfId_[i] = k;
    }
    initRoads();
}

std::uint64_t MetroLayout::key(int nx, int nz, bool subway, int height) {
    return static_cast<std::uint64_t>(static_cast<std::uint16_t>(nx)) | static_cast<std::uint64_t>(static_cast<std::uint16_t>(nz)) << 16 |
           static_cast<std::uint64_t>(subway) << 32 | static_cast<std::uint64_t>(static_cast<std::uint16_t>(subway ? height : 0)) << 40;
}

std::int8_t MetroLayout::climb(const ObjectDef& def, int rotation) {
    if (!def.slope) return -1;
    // Towards its first connection, see model().
    return static_cast<std::int8_t>(std::countr_zero(turn((def.connections >> 24) & 0x55 ? 0x04 : 0x02, rotation)));
}

const MetroLayout::Node* MetroLayout::node(int nx, int nz, bool subway, int height) const {
    const auto it = nodes_.find(key(nx, nz, subway, height));
    return it == nodes_.end() ? nullptr : &it->second;
}

void MetroLayout::addBlocks(std::uint32_t id, const ObjectDef& def, int rotation, int x, int z, int height, std::uint32_t itemFlags) {
    standing_[id] = {rotation & 3, height, itemFlags};
    // The cells the grid gives it: a variant turned by 45 degrees has its
    // source's script, so its cells (loadGridObject with a fallback).
    const auto [w, l] = gridExtent(def, rotation);
    Block b;
    b.id = id;
    b.low = height - def.negHeight * 256;
    b.high = std::max(height + def.height * 256, b.low + 1);
    b.optional = def.optional;
    b.track = metroKind(def.type, def.variation).has_value() && !def.stop;
    b.subway = def.tunnel;
    if (wayType(def.type) && !def.stop) {
        const auto [nx, nz] = wayNodeOf(def, rotation, x, z);
        b.way = nodeKey(nx, nz);
    }
    cellsOfId_[id] = {x, z, w, l};
    // An item cut along its corners (this.diagonals) covers some quarters of
    // its cells only, as the engine tests them (FUN_100e8f50).
    const std::uint32_t shape = turnDiagonals(def.diagonals, rotation);
    for (int j = z; j < z + l; ++j)
        for (int i = x; i < x + w; ++i)
            if (i >= 0 && j >= 0 && i < static_cast<int>(city_.map.width) && j < static_cast<int>(city_.map.depth)) {
                const auto cj = static_cast<std::uint32_t>(j);
                b.quarters = cellShape(shape, def.concave, w, l, i - x, j - z);
                if (!b.quarters) continue;
                blocks_[cj * city_.map.width + static_cast<std::uint32_t>(i)].push_back(b);
            }
}

float MetroLayout::ground(int x, int z, int w, int l) const {
    float sum = 0;
    int n = 0;
    for (int j = z; j < z + l; ++j)
        for (int i = x; i < x + w; ++i) {
            const auto ci = static_cast<std::uint32_t>(std::clamp(i, 0, static_cast<int>(city_.map.width) - 1));
            const auto cj = static_cast<std::uint32_t>(std::clamp(j, 0, static_cast<int>(city_.map.depth) - 1));
            sum += city_.map.cell(ci, cj).height;
            ++n;
        }
    return n ? sum / static_cast<float>(n) : static_cast<float>(GridMap::kGroundLevel);
}

int MetroLayout::elevation(const ObjectDef& def, int rotation, int x, int z) const {
    // FUN_100f93d0: an elevated piece stands 0x240 above the highest ground it
    // covers, rounded down to 0x80, and at least 0x200 over water.
    const auto [w, l] = extent(def, rotation);
    int h = -32768;
    for (int j = z; j <= z + l; ++j)
        for (int i = x; i <= x + w; ++i) {
            const auto ci = static_cast<std::uint32_t>(std::clamp(i, 0, static_cast<int>(city_.map.width) - 1));
            const auto cj = static_cast<std::uint32_t>(std::clamp(j, 0, static_cast<int>(city_.map.depth) - 1));
            const GridMap::Cell& c = city_.map.cell(ci, cj);
            h = std::max(h, (c.height + 0x240) & ~0x7F);
            if (c.water()) h = std::max(h, 0x200);
        }
    return h;
}

int MetroLayout::above(const ObjectDef& def, int rotation, int x, int z, int height) const {
    // FUN_100f93d0: a viaduct goes 0x100 over what it crosses (all but optional
    // items and markers), rounded to 0x80.
    const auto [w, l] = extent(def, rotation);
    for (bool raised = true; raised;) {
        raised = false;
        for (int j = z; j < z + l; ++j)
            for (int i = x; i < x + w; ++i) {
                const auto it = blocks_.find(static_cast<std::uint32_t>(j) * city_.map.width + static_cast<std::uint32_t>(i));
                if (it == blocks_.end()) continue;
                for (const Block& b : it->second) {
                    if (b.optional || (b.track && !b.subway) || b.low - 0x100 >= height + def.height * 256) continue;
                    const int over = (b.high + 0x100 + 0x40) & ~0x7F;
                    if (over > height) {
                        height = over;
                        raised = true;
                    }
                }
            }
    }
    return height;
}

std::optional<MetroLayout::Model> MetroLayout::model(Kind kind, std::uint8_t connections, bool slope, int up) const {
    const auto it = models_.find({typeNumber(kind), connections, slope});
    if (it == models_.end()) return std::nullopt;
    if (!slope) return Model{it->second.first, it->second.second};
    // A slope climbs towards its first connection, +x for a straight piece and
    // +x-z for a diagonal one, turned with it (checked on the 51 saved slopes).
    const ObjectDef* def = it->second.first;
    const std::uint8_t base = static_cast<std::uint8_t>(def->connections >> 24);
    const std::uint8_t first = base & 0x55 ? 0x04 : 0x02;
    for (int r = 0; r < 4; ++r)
        if (turn(base, r) == connections && turn(first, r) == (1u << up)) return Model{def, r};
    return std::nullopt;
}

Placement MetroLayout::place(const Piece& piece) const {
    GridMap::Item item;
    item.x = static_cast<std::uint16_t>(piece.x);
    item.z = static_cast<std::uint16_t>(piece.z);
    item.height = static_cast<std::int16_t>(piece.height);
    item.rotation = static_cast<std::uint8_t>(piece.rotation & 3);
    item.flags = static_cast<std::uint32_t>(piece.texture & 3);
    return placeItem(item, *piece.def, city_.map.cellSize);
}

std::string MetroLayout::blocked(const Piece& p, const std::vector<Piece>& pieces, const std::unordered_set<std::uint32_t>& replaced, std::vector<std::uint32_t>& removed) const {
    const ObjectDef& def = *p.def;
    const auto [w, l] = extent(def, p.rotation);
    // FUN_100ba2e0, the terrain part.
    if (p.x < 0 || p.z < 0 || p.x + w > static_cast<int>(city_.map.width) || p.z + l > static_cast<int>(city_.map.depth)) return "Too close to the edge of the map.";
    const auto kind = metroKind(def.type, def.variation);
    int dry = 0;
    for (int j = p.z; j < p.z + l; ++j)
        for (int i = p.x; i < p.x + w; ++i) dry += !city_.map.cell(static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(j)).water();
    // FUN_100ba2e0: a metro station, or a dock, heliport, tree or building
    // that covers the ground (types 0x11 to 0x14), stands with at least half
    // its cells dry; the platform of a dock (GRID_ITEM_STOP) with at most a
    // quarter.
    const bool coverOnLand = def.covers && def.typeCode >= 0x11 && def.typeCode <= 0x14;
    if ((def.type == "GRID_ITEM_METRO_STATION" || coverOnLand) && dry < w * l / 2) return "On water.";
    if (def.type == "GRID_ITEM_DOCK" && !def.covers && def.stop && dry > w * l / 4) return "The platform must stand on water.";
    // Rails on a road hang on it (FUN_100f5520 makes it their parent).
    bool hangs = p.parent != kNone || p.parentId != kNone;
    if (!hangs && isTramTrack(def)) {
        Held h;
        h.def = &def;
        h.x = p.x;
        h.z = p.z;
        h.rotation = p.rotation & 3;
        h.height = p.height;
        hangs = tramRoad(h) != kNone;
    }
    if (!hangs) {
        // FUN_100ba2e0: item types 10 to 13, the tram rails and the ground metro,
        // when they hang on nothing.
        const bool groundTrack = kind == Kind::Ground || isTramTrack(def);
        if (groundTrack && dry < w * l / 2) return "On water.";
        if (groundTrack && std::abs(static_cast<int>(ground(p.x, p.z, w, l)) / 128 - p.height / 128) > 5) return "The ground is too steep.";
    }
    if (def.tunnel && !def.covers)
        for (int j = p.z; j < p.z + l; ++j)
            for (int i = p.x; i < p.x + w; ++i)
                if (city_.map.cell(static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(j)).height < p.height + def.height * 256) return "Too close to the surface.";
    if (def.bridge && !def.covers)
        for (int j = p.z; j < p.z + l; ++j)
            for (int i = p.x; i < p.x + w; ++i) {
                const int g = city_.map.cell(static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(j)).height;
                if (g > p.height) return "The ground is too high.";
                if (g < p.height - 0xA00) return "Too high above the ground.";
            }
    // What stands there already: every item around, as gsGridPlayer's
    // checkConflict asks gsGridItem::checkConflict of each (FUN_100ba2e0).
    Held mine;
    mine.def = &def;
    mine.x = p.x;
    mine.z = p.z;
    mine.rotation = p.rotation & 3;
    mine.height = p.height;
    mine.flags = def.flags | 0x100000; // GRID_ITEM_TEMP
    mine.temp = true;
    mine.parent = p.parentId;
    if (p.parent != kNone && p.parent < pieces.size()) mine.grand = pieces[p.parent].parentId;
    const auto [gw, gl] = gridExtent(def, p.rotation);
    std::unordered_set<std::uint32_t> seen;
    for (int j = p.z - 1; j <= p.z + gl; ++j)
        for (int i = p.x - 1; i <= p.x + gw; ++i) {
            if (i < 0 || j < 0 || i >= static_cast<int>(city_.map.width) || j >= static_cast<int>(city_.map.depth)) continue;
            const auto it = blocks_.find(static_cast<std::uint32_t>(j) * city_.map.width + static_cast<std::uint32_t>(i));
            if (it == blocks_.end()) continue;
            for (const Block& b : it->second) {
                if (!seen.insert(b.id).second) continue;
                // What the plan replaces, and what hangs on it, is not there any more.
                bool gone = false;
                for (std::uint32_t up = b.id; up != kNone && !gone;) {
                    gone = replaced.contains(up) || std::find(removed.begin(), removed.end(), up) != removed.end();
                    const auto pa = parents_.find(up);
                    up = pa == parents_.end() ? kNone : pa->second;
                }
                if (gone) continue;
                const Held other = held(b.id);
                if (other.flags & 0x400000) continue; // hidden (GRID_ITEM_HIDDEN)
                if (!clash(other, mine)) continue;
                // An optional item gives way to a required one (gsGridPlayer's checkConflict).
                if (!def.optional && b.optional) {
                    removed.push_back(b.id);
                    continue;
                }
                const ObjectDef* const o = defs_.at(b.id);
                return "In the way: " + (o->displayName.empty() ? o->name : o->displayName) + ".";
            }
        }
    return {};
}

namespace {

/// gsGridItem::getY at the corner (px, pz) of an item's cells: its height,
/// raised along a slope (GRID_ITEM_SLOPE_* 16 to 128 a cell), from its low
/// end for a bridge ramp, and on the plane of a diagonal piece. `w` and `l`
/// are its turned size, `d` its turned diagonals.
int cornerHeight(int y, int w, int l, int rotation, std::uint32_t flags, std::uint32_t d, int px, int pz) {
    const int shift = flags & 0x10 ? 4 : flags & 0x20 ? 5 : flags & 0x40 ? 6 : flags & 0x80 ? 7 : 0;
    if (!shift) return y;
    if (flags & 0x4000) y -= (rotation & 1 ? l : w) << shift;
    const int step = 1 << shift;
    if (!d) {
        switch (rotation & 3) {
        case 0: return y + px * step;
        case 1: return y + (l - pz) * step;
        case 2: return y + (w - px) * step;
        default: return y + pz * step;
        }
    }
    const int a = d & 15, b = d >> 4 & 15, c = d >> 8 & 15, half = step / 2;
    // The three sizes of diagonal slope the game has: its pieces of 3, 12 and other cells.
    const int n = w == 3 && l == 3 ? 3 : w == 12 && l == 12 ? 12 : 0;
    if (n) {
        switch (rotation & 3) {
        case 0: return y + (px - a - pz + n) * half;
        case 1: return y + (2 * n - b - px - pz) * half;
        case 2: return y + (pz - c - px + n) * half;
        default: return y + (c + px - n - 1 + pz) * half;
        }
    }
    switch (rotation & 3) {
    case 0: return y + (l - a - pz + px) * half;
    case 1: return y + (l - b - px - pz + w) * half;
    case 2: return y + (w - c - px + pz) * half;
    default: return y + (c - w + px + pz) * half;
    }
}

/// Is the corner (px, pz) of an item's cells inside its shape (gsGridItem::getY's test)?
bool cornerInside(std::uint32_t d, bool concave, int w, int l, int px, int pz) {
    if (!d) return true;
    const int n0 = d & 15, n1 = d >> 4 & 15, n2 = d >> 8 & 15, n3 = d >> 12 & 15;
    if (concave) return std::max(w - px, pz) >= n0 && std::max(w - px, l - pz) >= n1 && std::max(px, l - pz) >= n2 && std::max(px, pz) >= n3;
    const int e4 = d >> 16 & 15, e5 = d >> 20 & 15, e6 = d >> 24 & 15, e7 = static_cast<int>(d >> 28);
    const int r = w - px, f = l - pz;
    return (n0 <= r + pz || n0 - e5 <= pz || n0 - e4 <= r) && (n1 <= r + f || n1 - e5 <= f || n1 - e6 <= r) && (n2 <= px + f || n2 - e7 <= f || n2 - e6 <= px) &&
           (n3 <= px + pz || n3 - e7 <= pz || n3 - e4 <= px);
}

/// The 16 walk codes of a cell (cx, cz from the item's corner, as placed): the
/// template's turned with the item. The maps lie half a turn off the mesh.
std::uint32_t walkWord(const std::vector<std::uint32_t>& map, int width, int rotation, int w, int l, int cx, int cz) {
    std::uint32_t out = 0;
    const int W = w * 4, L = l * 4;
    for (int qz = 0; qz < 4; ++qz)
        for (int qx = 0; qx < 4; ++qx) {
            const int wx = cx * 4 + qx, wz = cz * 4 + qz;
            int tx, tz;
            switch (rotation & 3) {
            case 0: tx = wx, tz = wz; break;
            case 1: tx = L - 1 - wz, tz = wx; break;
            case 2: tx = W - 1 - wx, tz = L - 1 - wz; break;
            default: tx = wz, tz = W - 1 - wx; break;
            }
            const std::size_t at = static_cast<std::size_t>(tz >> 2) * static_cast<std::size_t>(width) + static_cast<std::size_t>(tx >> 2);
            if (tx < 0 || tz < 0 || at >= map.size()) continue;
            out |= (map[at] >> (2 * ((tx & 3) + (tz & 3) * 4)) & 3) << (2 * (qx + qz * 4));
        }
    return out;
}

} // namespace

const std::vector<std::uint32_t>* MetroLayout::walkOf(const ObjectDef& def, const Vfs* vfs) {
    // gsGridObject::loadFromFile reads name.bmp: 4 by 4 pixels a cell, red 255
    // pavement (2), green 255 open ground (3), blue 255 a crossing (1).
    if (!def.walk.read) {
        def.walk.read = true;
        const std::string& bmp = def.walkPath;
        if (vfs && vfs->exists(bmp)) try {
                const BmpImage image = BmpImage::parse(vfs->read(bmp));
                const int w = def.gridWidth, l = def.gridLength;
                if (static_cast<int>(image.width) >= w * 4 && static_cast<int>(image.height) >= l * 4) {
                    def.walk.words.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(l), 0);
                    for (int cz = 0; cz < l; ++cz)
                        for (int cx = 0; cx < w; ++cx) {
                            std::uint32_t word = 0;
                            for (int qz = 0; qz < 4; ++qz)
                                for (int qx = 0; qx < 4; ++qx) {
                                    const std::size_t px = (static_cast<std::size_t>(cz * 4 + qz) * image.width + static_cast<std::size_t>(cx * 4 + qx)) * 4;
                                    const std::uint32_t code = image.rgba[px] == 255 ? 2 : image.rgba[px + 1] == 255 ? 3 : image.rgba[px + 2] == 255 ? 1 : 0;
                                    word |= code << (2 * (qx + qz * 4));
                                }
                            def.walk.words[static_cast<std::size_t>(cz * w + cx)] = word;
                        }
                }
            } catch (const std::exception&) {
            }
    }
    return def.walk.words.empty() ? nullptr : &def.walk.words;
}

MetroLayout::Held MetroLayout::held(std::uint32_t id) const {
    Held h;
    h.id = id;
    h.def = defs_.at(id);
    const auto c = cellsOfId_.at(id);
    h.x = c[0];
    h.z = c[1];
    if (const auto s = standing_.find(id); s != standing_.end()) {
        h.rotation = s->second.rotation;
        h.height = s->second.height;
        h.flags = s->second.flags;
    }
    h.flags |= h.def->flags;
    if (const auto p = parents_.find(id); p != parents_.end()) {
        h.parent = p->second;
        if (const auto g = parents_.find(p->second); g != parents_.end()) h.grand = g->second;
    }
    return h;
}

Timeline::ItemRef MetroLayout::refOf(std::uint32_t id) const {
    const Held h = held(id);
    return {h.def->name, static_cast<std::int16_t>(h.x), static_cast<std::int16_t>(h.height), static_cast<std::int16_t>(h.z), static_cast<std::int16_t>(h.rotation), 0};
}

std::uint32_t MetroLayout::tramRoad(const Held& h) const {
    if (h.parent != kNone && h.parent < kPlanned) return h.parent;
    // The rails tool makes the road under a piece its parent (FUN_100f5520).
    // A bridge or tunnel piece does not cover the ground: its second connections tell it.
    const auto carries = [&](const RoadNode& r) { return r.type >= 2 && r.type <= 6 && r.height == h.height && ((defs_.at(r.id)->flags & 4) || r.connections2); };
    const auto [nx, nz] = wayNodeOf(*h.def, h.rotation, h.x, h.z);
    if (const auto it = roadNodes_.find(nodeKey(nx, nz)); it != roadNodes_.end())
        for (const RoadNode& r : it->second)
            if (carries(r)) return r.id;
    // A long span stands for several nodes: the one over the middle of this node.
    if (nx < 0 || nz < 0 || nx + 2 >= static_cast<int>(city_.map.width) || nz + 2 >= static_cast<int>(city_.map.depth)) return kNone;
    const auto it = blocks_.find(static_cast<std::uint32_t>(nz + 2) * city_.map.width + static_cast<std::uint32_t>(nx + 2));
    if (it == blocks_.end()) return kNone;
    for (const Block& block : it->second) {
        const auto k = roadNodeOfId_.find(block.id);
        if (k == roadNodeOfId_.end()) continue;
        for (const RoadNode& r : roadNodes_.at(k->second))
            if (r.id == block.id && r.connections2 && carries(r)) return r.id;
    }
    return kNone;
}

bool MetroLayout::clash(const Held& a, const Held& b) const {
    return clash(a, b, vfs_, [this](const Held& h) -> std::optional<std::uint32_t> {
        const std::uint32_t road = tramRoad(h);
        if (road == kNone) return std::nullopt;
        return held(road).flags;
    });
}

int MetroLayout::clearReach(const Held& added) {
    // (flags & PAVEMENT | PILLAR) >> 23: 3 cells with pavement, else 1.
    return (added.flags & 0x1000000) ? 3 : 1;
}

std::optional<int> MetroLayout::settledHeight(const Held& h, const GridMap& map) {
    // Base (1), bridge, tunnel, lock to the ground (8) or a raised item (0x40000000): other rules.
    if (!h.def || (h.flags & 0x4000c009) || (h.flags & 0x40000000) || h.parent != kNone) return std::nullopt;
    const auto [w, l] = gridExtent(*h.def, h.rotation);
    if (h.x < 0 || h.z < 0 || h.x + w > static_cast<int>(map.width) || h.z + l > static_cast<int>(map.depth)) return std::nullopt;
    const int cw = std::min(w, static_cast<int>(map.width) - h.x - 1), cl = std::min(l, static_cast<int>(map.depth) - h.z - 1);
    int sum = 0;
    for (int j = 0; j <= cl; ++j)
        for (int i = 0; i <= cw; ++i) sum += map.cells[static_cast<std::size_t>(h.z + j) * map.width + static_cast<std::size_t>(h.x + i)].height;
    return sum / ((cl + 1) * (cw + 1));
}

void MetroLayout::fitGround(const Held& h, std::uint32_t lock, bool onBridge, GridMap& map,
                            const std::function<void(std::uint32_t x, std::uint32_t z)>& changed) {
    if (!h.def || (h.flags & 0x500000) || h.def->typeCode == 21 || !(lock & 8)) return;
    const auto [w, l] = gridExtent(*h.def, h.rotation);
    if (h.x < 0 || h.z < 0 || h.x + w > static_cast<int>(map.width) || h.z + l > static_cast<int>(map.depth)) return;
    const std::uint32_t d = turnDiagonals(h.def->diagonals, h.rotation);
    const bool concave = (h.flags & 0x400) != 0;
    const bool shape = (h.flags & 5) == 4 || ((h.flags & 0x10000) && !onBridge);
    const int cw = std::min(w, static_cast<int>(map.width) - h.x - 1), cl = std::min(l, static_cast<int>(map.depth) - h.z - 1);
    for (int j = 0; j <= cl; ++j)
        for (int i = 0; i <= cw; ++i) {
            if (!cornerInside(d, concave, w, l, i, j)) continue; // FUN_100e90e0 gives 0x7fffffff
            GridMap::Cell& cell = map.cells[static_cast<std::size_t>(h.z + j) * map.width + static_cast<std::size_t>(h.x + i)];
            if (shape) {
                const auto y = static_cast<std::int16_t>(cornerHeight(h.height, w, l, h.rotation, h.flags, d, i, j));
                if (cell.height != y && changed) changed(static_cast<std::uint32_t>(h.x + i), static_cast<std::uint32_t>(h.z + j));
                cell.height = y;
            }
            cell.attributes |= 0x1000;
        }
}

bool MetroLayout::inClearRange(const Held& added, const Held& other) {
    if (!added.def || !other.def) return false;
    const int m = clearReach(added);
    const auto [w, l] = gridExtent(*added.def, added.rotation);
    const auto [wo, lo] = gridExtent(*other.def, other.rotation);
    const int bx = (other.x + (wo >> 1)) >> 4, bz = (other.z + (lo >> 1)) >> 4;
    return bx >= ((added.x - m) >> 4) - 1 && bx <= ((added.x + w + m) >> 4) + 1 && bz >= ((added.z - m) >> 4) - 1 && bz <= ((added.z + l + m) >> 4) + 1;
}

bool MetroLayout::clears(const Held& added, const Held& other) {
    constexpr std::uint32_t kCover = 0x4, kOptional = 0x200000, kTemp = 0x100000, kPavement = 0x1000000;
    if (!added.def || !other.def) return false;
    // FUN_100c4190: only for an item that covers, not optional nor temporary, not a marker.
    if ((added.flags & (kOptional | kCover)) != kCover || (added.flags & kTemp) || added.def->typeCode == 21) return false;
    if (added.id != kNone && added.id == other.id) return false;
    // Optional items that are not a part, a pillar or temporary (0x2b00000).
    if ((other.flags & 0x2b00000) != kOptional) return false;
    const auto [wa, la] = gridExtent(*added.def, added.rotation);
    const auto [wo, lo] = gridExtent(*other.def, other.rotation);
    if ((added.flags & kPavement) && other.def->typeCode == 19) {
        const int m = clearReach(added);
        return added.x - m < other.x + wo && added.z - m < other.z + lo && other.x < added.x + wa + m && other.z < added.z + la + m;
    }
    // FUN_100ea260(added, other).
    if (!(other.x < added.x + wa && other.z < added.z + la && added.x < other.x + wo && added.z < other.z + lo)) return false;
    const int topA = added.height + added.def->height * 256, topO = other.height + other.def->height * 256;
    const int lowA = added.height - added.def->negHeight * 256, lowO = other.height - other.def->negHeight * 256;
    if (!(lowO < topA && lowA < topO)) return false;
    const std::uint32_t da = turnDiagonals(added.def->diagonals, added.rotation), dO = turnDiagonals(other.def->diagonals, other.rotation);
    const bool ca = (added.flags & 0x400) != 0, co = (other.flags & 0x400) != 0;
    for (int z = std::max(added.z, other.z); z < std::min(added.z + la, other.z + lo); ++z)
        for (int x = std::max(added.x, other.x); x < std::min(added.x + wa, other.x + wo); ++x)
            if (cellShape(da, ca, wa, la, x - added.x, z - added.z) & cellShape(dO, co, wo, lo, x - other.x, z - other.z)) return true;
    return false;
}

Timeline::Meeting MetroLayout::meet(const Held& there, const Held& added, const Vfs* vfs, const RoadFlags& roadFlags) {
    using enum Timeline::Meeting;
    const int type = added.def->typeCode;
    // Item types 1 to 18 (roads, rails, stations, docks) and 20 (buildings).
    const bool takes = (type >= 1 && type <= 0x12) || type == 0x14;
    const auto conflict = [&] { return !(there.flags & 0x400000) && clash(there, added, vfs, roadFlags); };
    if (takes) {
        const bool same = there.def == added.def && there.x == added.x && there.z == added.z && there.height == added.height && there.rotation == added.rotation;
        return same || conflict() ? TakesPlace : Clear;
    }
    // FUN_100ba2e0, as for the tools: of the two, the optional item gives way.
    if (!conflict()) return Clear;
    return !added.def->optional && there.def->optional ? Hides : LeftOut;
}

MetroLayout::Arrival MetroLayout::arrival(const Piece& p, std::uint32_t itemFlags, const std::vector<Piece>& pieces,
                                          const std::unordered_set<std::uint32_t>& gone) const {
    Arrival found;
    const auto piece = [&](const Piece& q, std::uint32_t id) {
        Held h;
        h.def = q.def;
        h.id = id;
        h.x = q.x;
        h.z = q.z;
        h.rotation = q.rotation & 3;
        h.height = q.height;
        h.flags = q.def->flags | (q.flags & ~3u);
        if (q.parent != kNone) {
            h.parent = kPlanned + q.parent;
            const Piece& up = pieces[q.parent];
            h.grand = up.parent != kNone ? kPlanned + up.parent : up.parentId;
        } else if (q.parentId != kNone) {
            h.parent = q.parentId;
            if (const auto g = parents_.find(q.parentId); g != parents_.end()) h.grand = g->second;
        }
        return h;
    };
    const RoadFlags roadFlags = [&](const Held& h) -> std::optional<std::uint32_t> {
        if (h.parent != kNone && h.parent >= kPlanned) return pieces[h.parent - kPlanned].def->flags;
        const std::uint32_t road = tramRoad(h);
        if (road == kNone) return std::nullopt;
        return held(road).flags;
    };
    Held mine = piece(p, kNone);
    mine.flags |= itemFlags;
    const std::uint32_t whole = (itemFlags & 0x2000000) && p.parentId != kNone ? rootOf(p.parentId) : kNone;
    const auto [w, l] = gridExtent(*p.def, p.rotation);
    std::unordered_set<std::uint32_t> seen;
    for (int j = std::max(0, p.z - 1); j <= std::min(p.z + l, static_cast<int>(city_.map.depth) - 1); ++j)
        for (int i = std::max(0, p.x - 1); i <= std::min(p.x + w, static_cast<int>(city_.map.width) - 1); ++i) {
            const auto it = blocks_.find(static_cast<std::uint32_t>(j) * city_.map.width + static_cast<std::uint32_t>(i));
            if (it == blocks_.end()) continue;
            for (const Block& b : it->second) {
                if (!seen.insert(b.id).second || gone.contains(b.id)) continue;
                const std::uint32_t root = rootOf(b.id);
                if (root == whole) continue;
                const Timeline::Meeting m = meet(held(b.id), mine, vfs_, roadFlags);
                if (m == Timeline::Meeting::TakesPlace) found.taken.push_back(root);
                if (m == Timeline::Meeting::Hides) found.taken.push_back(b.id);
                found.leftOut |= m == Timeline::Meeting::LeftOut;
            }
        }
    for (std::size_t k = 0; k < pieces.size(); ++k) {
        const Piece& q = pieces[k];
        const auto [qw, ql] = gridExtent(*q.def, q.rotation);
        Held planned = piece(q, kPlanned + static_cast<std::uint32_t>(k));
        // An optional piece of the plan the new item settles or deletes as it is created.
        if ((mine.flags & 0x200004) == 0x4 && (planned.flags & 0x2b00000) == 0x200000) {
            if (inClearRange(mine, planned))
                if (const auto settled = settledHeight(planned, city_.map); settled && *settled != planned.height) {
                    planned.height = *settled;
                    found.settled.emplace_back(planned.id, *settled);
                }
            if (clears(mine, planned)) found.planned = true;
        }
        if (q.x > p.x + w || p.x > q.x + qw || q.z > p.z + l || p.z > q.z + ql) continue;
        const Timeline::Meeting m = meet(planned, mine, vfs_, roadFlags);
        found.planned |= m == Timeline::Meeting::TakesPlace || m == Timeline::Meeting::Hides;
        found.leftOut |= m == Timeline::Meeting::LeftOut;
    }
    if (found.leftOut) return found;
    // FUN_100c1570: the optional items the new item deletes as it is created,
    // settled on the ground first (FUN_100ed530). The blocks of 16 cells round
    // its extent, one more on each side.
    const int reach = clearReach(mine);
    const int bx0 = std::max(0, ((p.x - reach) >> 4) - 1), bz0 = std::max(0, ((p.z - reach) >> 4) - 1);
    const int bx1 = ((p.x + w + reach) >> 4) + 1, bz1 = ((p.z + l + reach) >> 4) + 1;
    std::unordered_set<std::uint32_t> cleared, tested;
    if ((mine.flags & 0x200004) == 0x4)
        for (int bz = bz0; bz <= bz1; ++bz)
            for (int bx = bx0; bx <= bx1; ++bx)
                for (int j = bz * 16; j < bz * 16 + 16 && j < static_cast<int>(city_.map.depth); ++j)
                    for (int i = bx * 16; i < bx * 16 + 16 && i < static_cast<int>(city_.map.width); ++i) {
                        const auto it = blocks_.find(static_cast<std::uint32_t>(j) * city_.map.width + static_cast<std::uint32_t>(i));
                        if (it == blocks_.end()) continue;
                        for (const Block& b : it->second) {
                            // An item is indexed at each cell it covers: test it once.
                            if (!b.optional || gone.contains(b.id) || !tested.insert(b.id).second) continue;
                            Held other = held(b.id);
                            if ((other.flags & 0x2b00000) != 0x200000 || !inClearRange(mine, other)) continue;
                            if (const auto settled = settledHeight(other, city_.map); settled && *settled != other.height) {
                                other.height = *settled;
                                found.settled.emplace_back(b.id, *settled);
                            }
                            if (clears(mine, other) && cleared.insert(b.id).second) found.taken.push_back(b.id);
                        }
                    }
    return found;
}

bool MetroLayout::clash(const Held& a, const Held& b, const Vfs* vfs, const RoadFlags& roadFlags) {
    // gsGridItem::checkConflict (Linux build L:0x08183aa0, read in Pfahli's
    // OpenCiM, port/src/engine/grid_edit.cpp), in its order.
    constexpr std::uint32_t kStop = 0x2000, kBridge = 0x4000, kTunnel = 0x8000, kTemp = 0x100000, kOptional = 0x200000, kHidden = 0x400000,
                            kPillar = 0x800000, kLock = 0x8, kBase = 0x1, kLayers = 0x1c004;
    if (a.id != kNone && a.id == b.id) return false;
    // Related: parent and child, grandparent (not for stops), brothers alike.
    if (b.parent != kNone && b.parent == a.id) return false;
    if (a.parent != kNone && a.parent == b.id) return false;
    if (b.grand != kNone && b.grand == a.id && !(b.flags & kStop)) return false;
    if (a.grand != kNone && a.grand == b.id && !(a.flags & kStop)) return false;
    if (a.parent != kNone && a.parent == b.parent && a.temp == b.temp) return false;
    const int ta = a.def->typeCode, tb = b.def->typeCode;
    if (ta == 21 || tb == 21) return false; // markers
    if ((a.flags & 0x500000) == 0x500000 && (b.flags & kOptional) && tb != 19) return false;
    if ((b.flags & 0x500000) == 0x500000 && (a.flags & kOptional) && ta != 19) return false;
    if ((a.flags & 0x500000) == kHidden || (b.flags & 0x500000) == kHidden) return false;
    const auto tram = [](int t) { return t >= 10 && t <= 12; };
    // The layer of each: covering, block, bridge, tunnel; rails on a road are on its road's.
    std::uint32_t la = a.flags & kLayers, lb = b.flags & kLayers;
    std::optional<std::uint32_t> roadA, roadB;
    if (tram(ta) && !(a.flags & kStop) && (roadA = roadFlags(a))) la = *roadA & kLayers;
    if (tram(tb) && !(b.flags & kStop) && (roadB = roadFlags(b))) lb = *roadB & kLayers;
    const auto [wa, za] = gridExtent(*a.def, a.rotation);
    const auto [wb, zb] = gridExtent(*b.def, b.rotation);
    const int topA = a.height + a.def->height * 256, topB = b.height + b.def->height * 256;
    const int lowA = a.height - a.def->negHeight * 256, lowB = b.height - b.def->negHeight * 256;
    const std::uint32_t da = turnDiagonals(a.def->diagonals, a.rotation), db = turnDiagonals(b.def->diagonals, b.rotation);
    const bool concaveA = (a.flags & 0x400) != 0, concaveB = (b.flags & 0x400) != 0;
    const int x0 = std::max(a.x, b.x), z0 = std::max(a.z, b.z), x1 = std::min(a.x + wa, b.x + wb), z1 = std::min(a.z + za, b.z + zb);
    const auto covers = [&] {
        for (int z = z0; z < z1; ++z)
            for (int x = x0; x < x1; ++x)
                if (cellShape(da, concaveA, wa, za, x - a.x, z - a.z) & cellShape(db, concaveB, wb, zb, x - b.x, z - b.z)) return true;
        return false;
    };
    const auto overlap = [&] { return lowB < topA && lowA < topB && covers(); };
    const auto connections = [](const Held& h) { return turn32(h.def->connections, h.rotation); };
    const bool stopA = a.flags & kStop, stopB = b.flags & kStop;
    if (!stopA && !stopB) {
        if ((tram(ta) && tb >= 2 && tb <= 6) || (tram(tb) && ta >= 2 && ta <= 6)) {
            if (((la | lb) & 0xc000) && a.height == b.height && (a.parent != kNone || b.parent != kNone || roadA || roadB)) return false;
            // Rails on their road's node.
            if (wayNodeOf(*a.def, a.rotation, a.x, a.z) == wayNodeOf(*b.def, b.rotation, b.x, b.z) && a.height == b.height) return false;
        }
    } else {
        // A stop on its road or track: across it, of the same kind.
        const auto samePair = [&] {
            const auto kind = [](int t) { return t == 2 || t == 10 ? 2 : t == 5 || t == 11 ? 5 : t == 6 || t == 12 ? 6 : -1 - t; };
            return kind(ta) == kind(tb) && kind(ta) > 0;
        };
        const std::uint32_t ca = connections(a), cb = connections(b);
        if (!stopA) {
            if (tb >= 13 && tb <= 15) return false;
            if (ca == (turn32(cb, 1) | turn32(cb, 3)) && samePair()) return false;
        } else if (!stopB) {
            if (ta >= 13 && ta <= 15) return false;
            if (cb == (turn32(ca, 1) | turn32(ca, 3)) && samePair()) return false;
        } else {
            if (ca != cb) return false;
            if (ta == tb && a.x == b.x && a.z == b.z && a.height == b.height && a.def != b.def) return false;
        }
    }
    const bool pillarA = a.flags & kPillar, pillarB = b.flags & kPillar;
    if ((la == kBridge && !pillarB) || (lb == kBridge && !pillarA)) {
        // A bridge: clear of what is under it.
        if (!overlap()) return false;
        if (topB <= a.height - 0x80 - a.def->negHeight * 256) return false;
        return lowB - 0x7f <= topA;
    }
    const auto tunnel = [&] { return overlap() && topB > lowA && lowB < topA; };
    if (la == kTunnel && !pillarB) return tunnel();
    if (lb == kTunnel && !pillarA) return tunnel();
    if (pillarA || lb == kTunnel) {
        if (topA <= b.height) return false;
        if (pillarB && topB <= a.height) return false;
    } else if (pillarB) {
        if (topB <= a.height) return false;
    } else if (((la & 0x10004) || (lb & 0xc000)) && ((lb & 0x10004) || (la & 0xc000))) {
        // Covering and block items: overlapping is a conflict; ground pieces
        // side by side meet at their corners.
        if (!((tram(ta) && tb == 1) || (tram(tb) && ta == 1)) && overlap()) return true;
        if (!(a.flags & kLock) || !(b.flags & kLock)) return false;
        // Rails on a bridge's end: the end is a ramp down to the ground, which meets
        // the road passing beside it; the rails, flat on its deck, are no more in
        // the way than the bridge itself. OpenCiM's choice: the engine compares
        // their corners at the rails' height (FUN_100e90e0) and refuses them.
        if ((roadA && (*roadA & kBridge)) || (roadB && (*roadB & kBridge))) return false;
        if ((a.flags & kBase) && (b.flags & kBase)) return false;
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                if (!cornerInside(da, concaveA, wa, za, x - a.x, z - a.z) || !cornerInside(db, concaveB, wb, zb, x - b.x, z - b.z)) continue;
                const int ha = cornerHeight(a.height, wa, za, a.rotation, a.flags, da, x - a.x, z - a.z);
                const int hb = cornerHeight(b.height, wb, zb, b.rotation, b.flags, db, x - b.x, z - b.z);
                if (!(a.flags & kBase) && !(b.flags & kBase)) {
                    if (ha != hb) return true;
                    if (ta == 1 ? ((ha & 0x3f) || (tb != 1 && (ha & 0x7f))) : ((ha & 0x7f) || (tb == 1 && (ha & 0x3f)))) return true;
                } else if (!(a.flags & kBase) ? hb < ha : ha < hb) {
                    return true;
                }
            }
        return false;
    }
    // The rest: overlapping heights, then cell by cell where both cover it,
    // the walk maps: they may share a cell where every quarter of a quarter is
    // pavement or open ground in one of them; without a walk map, nothing.
    if (!(lowB < topA && lowA < topB)) return false;
    const std::vector<std::uint32_t>* const mapA = walkOf(*a.def, vfs);
    const std::vector<std::uint32_t>* const mapB = walkOf(*b.def, vfs);
    (void)kTemp;
    for (int z = z0; z < z1; ++z)
        for (int x = x0; x < x1; ++x) {
            if (!(cellShape(da, concaveA, wa, za, x - a.x, z - a.z) & cellShape(db, concaveB, wb, zb, x - b.x, z - b.z))) continue;
            if (!mapA && !mapB) return true;
            const std::uint32_t m = (mapA ? walkWord(*mapA, a.def->gridWidth, a.rotation, wa, za, x - a.x, z - a.z) : 0) |
                                    (mapB ? walkWord(*mapB, b.def->gridWidth, b.rotation, wb, zb, x - b.x, z - b.z) : 0);
            if ((m & 0xAAAAAAAAu) != 0xAAAAAAAAu) return true;
        }
    return false;
}

std::vector<std::pair<std::uint32_t, std::uint32_t>> MetroLayout::mapConflicts() const {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> found;
    std::unordered_set<std::uint64_t> asked;
    for (const auto& [cell, list] : blocks_) {
        const int cx = static_cast<int>(cell % city_.map.width), cz = static_cast<int>(cell / city_.map.width);
        // Each item against those of its cells and the ring round it.
        for (const Block& one : list) {
            if (one.id & kLaid) continue;
            for (int j = cz - 1; j <= cz + 1; ++j)
                for (int i = cx - 1; i <= cx + 1; ++i) {
                    if (i < 0 || j < 0 || i >= static_cast<int>(city_.map.width) || j >= static_cast<int>(city_.map.depth)) continue;
                    const auto it = blocks_.find(static_cast<std::uint32_t>(j) * city_.map.width + static_cast<std::uint32_t>(i));
                    if (it == blocks_.end()) continue;
                    for (const Block& two : it->second) {
                        if (two.id <= one.id || (two.id & kLaid)) continue;
                        if (!asked.insert(static_cast<std::uint64_t>(one.id) << 32 | two.id).second) continue;
                        const Held a = held(one.id), b = held(two.id);
                        if ((a.flags | b.flags) & 0x400000) continue;
                        if (clash(a, b)) found.emplace_back(one.id, two.id);
                    }
                }
        }
    }
    return found;
}

bool MetroLayout::addTrack(Plan& plan, Kind kind, int nx, int nz, int height, std::uint8_t connections, std::uint32_t parent,
                           std::unordered_map<std::uint64_t, std::size_t>& atNode) const {
    const bool subway = kind == Kind::Subway;
    const std::uint64_t k = key(nx, nz, subway, height);
    if (const auto it = atNode.find(k); it != atNode.end()) {
        Piece& p = plan.pieces[it->second];
        const std::uint8_t merged = connections | turn(static_cast<std::uint8_t>(p.def->connections >> 24), p.rotation);
        const auto m = model(kind, merged);
        if (!m) return false;
        const auto [x, z] = cornerOf(*m->def, m->rotation, nx, nz);
        p = Piece{m->def, x, z, height, m->rotation, p.parent};
        return true;
    }
    std::uint8_t all = connections;
    Kind k2 = kind;
    if (const Node* n = node(nx, nz, subway, height); n && (n->kind == Kind::Mono) != (kind == Kind::Mono)) {
        return false; // the monorail and the metro never join
    } else if (n && !n->slope && (!subway || n->height == height)) {
        // FUN_100f4790: a new track on a node that has one joins it.
        all |= n->connections;
        k2 = n->kind;
        height = n->height;
        plan.removed.push_back(n->id);
    }
    const auto m = model(k2, all);
    if (!m) return false;
    const auto [x, z] = cornerOf(*m->def, m->rotation, nx, nz);
    atNode[k] = plan.pieces.size();
    plan.pieces.push_back({m->def, x, z, height, m->rotation, parent});
    return true;
}

MetroLayout::Plan MetroLayout::plan(Vec3 from, Vec3 to, Kind kind, int level) const {
    Plan result;
    const float cs = city_.map.cellSize;
    const auto snap = [&](float v) { return static_cast<int>(std::floor(v / cs)) & ~(kStep - 1); };
    const int sx = snap(from.x), sz = snap(from.z), tx = snap(to.x), tz = snap(to.z);
    if (sx == tx && sz == tz) {
        result.refusal = "Drag to lay tracks.";
        return result;
    }

    // The nodes, as FUN_100f93d0 walks from the start to the end: diagonally
    // while the remaining distances along x and z are equal, otherwise along
    // the longer one, never turning by more than 45 degrees at a node.
    struct Step {
        int x, z, back, forward;
    };
    // The track that the start node already has, as the heights below take it:
    // underground at whatever depth it lies.
    const auto startNode = [&](int nx, int nz) -> const Node* {
        if (kind != Kind::Subway) {
            const Node* n = node(nx, nz, false, 0);
            return n && !n->slope && (n->kind == Kind::Mono) == (kind == Kind::Mono) ? n : nullptr;
        }
        for (const auto& [k, other] : nodes_)
            if ((k & 0xFFFFFFFFu) == (key(nx, nz, true, 0) & 0xFFFFFFFFu) && (k >> 32 & 1) && !other.slope) return &other;
        return nullptr;
    };
    std::vector<Step> steps;
    int x = sx, z = sz, dx = 0, dz = 0;
    for (int guard = 0;; ++guard) {
        if (guard > 4000) {
            result.refusal = "This track would be too long.";
            return result;
        }
        const int back = dx || dz ? direction(-dx, -dz) : -1;
        x += dx * kStep;
        z += dz * kStep;
        if (dx && sign(tx - x) != dx) dx = 0;
        if (dz && sign(tz - z) != dz) dz = 0;
        const int ax = std::abs(x - tx), az = std::abs(z - tz);
        if (ax == az) {
            dx = sign(tx - x);
            dz = sign(tz - z);
        } else if (!dx || !dz) {
            if (ax < az) dz = sign(tz - z);
            else dx = sign(tx - x);
        }
        int forward = direction(dx, dz);
        if (steps.empty() && forward >= 0) {
            // FUN_100f4790, at the start: on a dead end (a single connection
            // e, such as the end of a station), a first step 45 or 90 degrees
            // off it on one side becomes e - 3 and on the other e + 3, so that
            // the track goes on from the dead end turning by 45 degrees at most.
            if (const Node* at = startNode(sx, sz); at && std::popcount(at->connections) == 1) {
                const int e = std::countr_zero(at->connections);
                const int d = (forward - e) & 7;
                if (d == 6 || d == 7) forward = (e - 3) & 7;
                else if (d == 1 || d == 2) forward = (e + 3) & 7;
                dx = kDx[forward];
                dz = kDz[forward];
            }
        }
        if (back >= 0 && forward >= 0) {
            const int d = (back - forward) & 7;
            if (d == 1 || d == 2) forward = (back - 3) & 7;
            else if (d == 6 || d == 7) forward = (back - 5) & 7;
            dx = kDx[forward];
            dz = kDz[forward];
        }
        const bool end = x == tx && z == tz;
        steps.push_back({x, z, back, end ? -1 : forward});
        if (end) break;
    }

    // Heights. Underground: the level; elevated: above the ground; at ground
    // level: on it. A node that has a track of the same kind keeps its height.
    const bool subway = kind == Kind::Subway;
    const std::size_t n = steps.size();
    std::vector<int> h(n);
    std::vector<std::uint8_t> conn(n);
    std::vector<const Node*> joined(n, nullptr);
    // FUN_100f93d0, elevated: the height picked under the pointer at the start
    // and at the end, that of a track there, else 0x100 over what stands
    // there, else 0x200 over the ground. The nodes between keep the lower of
    // the two, raised only to clear the ground and what they cross.
    const auto picked = [&](int nx, int nz) {
        for (const auto& [k, other] : nodes_)
            if ((k & 0xFFFFFFFFu) == (key(nx, nz, false, 0) & 0xFFFFFFFFu) && !(k >> 32 & 1)) return other.height;
        const auto cx = static_cast<std::uint32_t>(std::clamp(nx + kStep / 2, 0, static_cast<int>(city_.map.width) - 1));
        const auto cz = static_cast<std::uint32_t>(std::clamp(nz + kStep / 2, 0, static_cast<int>(city_.map.depth) - 1));
        int clearanceHeight = city_.map.cell(cx, cz).height + 0x200;
        if (const auto it = blocks_.find(cz * city_.map.width + cx); it != blocks_.end())
            for (const Block& b : it->second)
                if (!b.optional && !b.subway) clearanceHeight = std::max(clearanceHeight, (b.high + 0x100 + 0x40) & ~0x7F);
        return clearanceHeight;
    };
    const bool raised = kind == Kind::Elevated || kind == Kind::Mono;
    const int startHeight = raised ? picked(steps.front().x, steps.front().z) : 0;
    const int endHeight = raised ? picked(steps.back().x, steps.back().z) : 0;
    for (std::size_t i = 0; i < n; ++i) {
        const Step& s = steps[i];
        conn[i] = static_cast<std::uint8_t>((s.back >= 0 ? 1u << s.back : 0u) | (s.forward >= 0 ? 1u << s.forward : 0u));
        int height = subway ? level * kLevel : 0;
        if (subway) {
            // Ends may join a track at another depth, as the ramp's (FUN_100f93d0 keeps the height under the cursor there).
            if (i == 0 || i + 1 == n)
                for (const auto& [k, other] : nodes_)
                    if ((k & 0xFFFFFFFFu) == (key(s.x, s.z, true, 0) & 0xFFFFFFFFu) && (k >> 32 & 1) && !other.slope) {
                        height = other.height;
                        break;
                    }
        }
        const Node* existing = node(s.x, s.z, subway, height);
        if (existing && (existing->kind == Kind::Mono) != (kind == Kind::Mono)) {
            result.refusal = "These tracks cannot join there.";
            return result;
        }
        if (existing && !existing->slope) joined[i] = existing;
        const std::uint8_t all = conn[i] | (joined[i] ? joined[i]->connections : 0);
        const auto flat = model(joined[i] ? joined[i]->kind : kind, all);
        if (!flat) {
            result.refusal = joined[i] ? "These tracks cannot join there." : "No track piece fits there.";
            return result;
        }
        const auto [cx, cz] = cornerOf(*flat->def, flat->rotation, s.x, s.z);
        if (joined[i]) height = joined[i]->height;
        else if (raised) {
            const int base = i == 0 ? startHeight : i + 1 == n ? endHeight : std::min(startHeight, endHeight);
            height = above(*flat->def, flat->rotation, cx, cz, std::max(base, elevation(*flat->def, flat->rotation, cx, cz)));
        }
        else if (kind == Kind::Ground) {
            const auto [w, l] = extent(*flat->def, flat->rotation);
            height = static_cast<int>(std::lround(ground(cx, cz, w, l) / kRise)) * kRise;
        }
        h[i] = height;
    }
    // FUN_100f93d0: tracks laid in the air or underground come down by at most
    // 0x80 a piece, looking forwards then backwards.
    if (kind != Kind::Ground) {
        for (std::size_t i = 1; i < n; ++i)
            if (!joined[i] && !joined[i - 1]) {
                h[i] = std::max(h[i], h[i - 1] - kRise);
                h[i - 1] = std::max(h[i - 1], h[i]);
            }
        for (std::size_t i = n - 1; i-- > 0;)
            if (!joined[i] && !joined[i + 1]) h[i] = std::max(h[i], h[i + 1] - kRise);
    }
    // FUN_100f2550: slopes. Forwards, no piece above or below both neighbours
    // and no more than 0x80 from the one before; backwards, a piece becomes a
    // slope where its two ends differ.
    const auto capable = [&](std::size_t i) { return !joined[i] && hasSlope(kind, conn[i]); };
    int run = h[0];
    for (std::size_t i = 0; i < n; ++i) {
        if (!capable(i)) {
            // FUN_100f2550: a piece joined to a track there (flag 2) gives its
            // height; one that has no slope model takes the height reached.
            if (joined[i]) run = h[i];
            else h[i] = run;
            continue;
        }
        const int before = i ? h[i - 1] : h[i], after = i + 1 < n ? h[i + 1] : h[i];
        if (before < h[i] && after < h[i]) h[i] = std::max(before, after);
        else if (h[i] < before && h[i] < after) h[i] = std::min(before, after);
        if (h[i] >= run + kRise) h[i] = run + kRise;
        else h[i] = std::max(h[i], run - kRise);
        run = h[i];
    }
    std::vector<int> slopeUp(n, -1);
    run = h[n - 1];
    for (std::size_t i = n; i-- > 0;) {
        if (joined[i]) {
            if (run != h[i]) {
                result.refusal = "The track cannot reach the height of the one it joins.";
                return result;
            }
            continue;
        }
        if (capable(i)) {
            int t = i ? h[i - 1] : h[i];
            t = t < run + kRise ? std::max(run - kRise, t) : run + kRise;
            if (i > 1) {
                const int m2 = h[i - 2];
                if (run < t && m2 < t) t = std::max(m2, run);
                if (t < run && t < m2) t = std::min(m2, run);
            }
            if (t != run) {
                slopeUp[i] = run > t ? steps[i].forward : steps[i].back;
                h[i] = std::min(t, run);
                run = t;
                continue;
            }
        }
        h[i] = run;
    }

    // The pieces.
    std::unordered_set<std::uint32_t> replaced;
    for (std::size_t i = 0; i < n; ++i) {
        const Step& s = steps[i];
        result.way.push_back({(static_cast<float>(s.x) + 2) * cs, static_cast<float>(h[i]) * GridMap::kHeightUnit, (static_cast<float>(s.z) + 2) * cs});
        if (joined[i]) {
            replaced.insert(joined[i]->id);
            result.removed.push_back(joined[i]->id);
        }
        const std::uint8_t all = conn[i] | (joined[i] ? joined[i]->connections : 0);
        const Kind k = joined[i] ? joined[i]->kind : kind;
        const auto m = slopeUp[i] >= 0 ? model(k, all, true, slopeUp[i]) : model(k, all);
        if (!m) {
            result.refusal = "No track piece fits there.";
            return result;
        }
        const auto [cx, cz] = cornerOf(*m->def, m->rotation, s.x, s.z);
        result.pieces.push_back({m->def, cx, cz, h[i], m->rotation, kNone});
        if (i == 0 || i + 1 == n) joinNeighbours(result, k, s.x, s.z, h[i], all, slopeUp[i], replaced);
    }
    finish(result, replaced);
    return result;
}

void MetroLayout::joinNeighbours(Plan& plan, Kind kind, int nx, int nz, int height, std::uint8_t connections, int up,
                                 std::unordered_set<std::uint32_t>& replaced) const {
    // createTrackBlock (Linux build L:0x08195400, read in Pfahli's OpenCiM,
    // port/src/engine/tool_tracks.cpp), at the ends of a drag: the tracks of
    // the same kind on the nodes around (ground and elevated join each other,
    // a tunnel at its own depth) get a connection towards this node and this
    // node one towards them, along the axes first, then on the diagonals,
    // unless a turn sharper than 45 degrees would come of it on either side.
    const bool subway = kind == Kind::Subway;
    const auto rot = [](std::uint32_t v, int n) { return static_cast<std::uint8_t>((v << n | v >> (8 - n)) & 0xFF); };
    const auto sharp = [&](std::uint32_t v) { return rot(v, 2) | rot(v, 6); };
    const auto beside = [&](std::uint32_t v) { return rot(v, 1) | rot(v, 7); };
    const auto wide = [&](std::uint32_t v) { return rot(v, 3) | rot(v, 5); };
    std::uint8_t ours = connections, extra = 0;
    const std::size_t at = plan.pieces.size() - 1;
    for (int pass = 0; pass < 2; ++pass)
        for (int dir = pass; dir < 8; dir += 2) {
            const Node* o = node(nx + kDx[dir] * kStep, nz + kDz[dir] * kStep, subway, height);
            if (!o || o->slope || replaced.contains(o->id)) continue;
            const bool raisedPair = (o->kind == Kind::Ground || o->kind == Kind::Elevated) && (kind == Kind::Ground || kind == Kind::Elevated);
            if (o->kind != kind && !raisedPair) continue;
            if (subway && o->height != height) continue;
            const ObjectDef* const odef = defs_.at(o->id);
            // The middle of a viaduct or of a tunnel joins only its own kind.
            if ((odef->flags & 0x4004) == 0x4000 && o->kind != Kind::Elevated) continue;
            if ((odef->flags & 0x8004) == 0x8000 && o->kind != Kind::Subway) continue;
            const std::uint8_t r4 = static_cast<std::uint8_t>(1u << dir), d = rot(r4, 4), oc = o->connections;
            const std::uint8_t have = pass ? ours | extra : ours;
            if ((oc & d) || (have & r4) == r4 || (oc & sharp(d)) || (ours & sharp(r4))) continue;
            if ((oc & beside(d)) && !(oc & (wide(d) | r4))) continue;
            if ((ours & beside(r4)) && !(ours & (wide(r4) | r4))) continue;
            const auto theirs = model(o->kind, oc | d);
            const auto mine = up >= 0 ? model(kind, ours | r4, true, up) : model(kind, ours | r4);
            if (!theirs || !mine) continue;
            const auto [ox, oz] = cornerOf(*theirs->def, theirs->rotation, nx + kDx[dir] * kStep, nz + kDz[dir] * kStep);
            plan.pieces.push_back({theirs->def, ox, oz, o->height, theirs->rotation, kNone});
            replaced.insert(o->id);
            plan.removed.push_back(o->id);
            if (!pass) {
                if (rot(d, 1) & oc) extra |= rot(d, 3) | rot(d, 1);
                if (rot(d, 7) & oc) extra |= rot(d, 5) | rot(d, 7);
            }
            ours |= r4;
            const auto [cx, cz] = cornerOf(*mine->def, mine->rotation, nx, nz);
            plan.pieces[at] = {mine->def, cx, cz, height, mine->rotation, kNone};
        }
}

std::pair<int, int> MetroLayout::stationCorner(const ObjectDef& station, Vec3 centre, int rotation, float cellSize) {
    // FUN_100f7030 (GRIDMODE_PLACE): the cell under the pointer less half the
    // extent; a metro station (item type 0x10) or an item flagged
    // GRID_ITEM_ALIGN_4 goes on the grid of 4 cells, shifted by its offsets
    // turned with it, so that its tracks end on nodes.
    const int r = rotation & 3;
    int w = station.width, l = station.length, ox = station.offsetX, oz = station.offsetZ;
    if (r == 1 || r == 2) ox = -(ox + w) & 3;
    if (r == 2 || r == 3) oz = -(oz + l) & 3;
    if (r & 1) {
        std::swap(w, l);
        std::swap(ox, oz);
    }
    const int x = static_cast<int>(std::floor(centre.x / cellSize)) - (w >> 1);
    const int z = static_cast<int>(std::floor(centre.z / cellSize)) - (l >> 1);
    if (station.type == "GRID_ITEM_METRO_STATION" || station.align4) return {(x & ~3) + ox, (z & ~3) + oz};
    return {x, z};
}

void MetroLayout::stationChildren(Plan& plan, std::uint32_t parent, int level, std::unordered_map<std::uint64_t, std::size_t>& atNode) const {
    (void)level;
    const Piece station = plan.pieces[parent];
    const ObjectDef& def = *station.def;
    const auto named = [&](const std::string& name, float cx, float cy, float cz, int quarters) {
        const ObjectDef* child = city_.catalog.find(name);
        if (!child) return;
        const int r = (station.rotation + quarters) & 3;
        const auto [sw, sl] = extent(*child, quarters);
        const auto [u, v] = turnRect(static_cast<int>(std::floor(cx)), static_cast<int>(std::floor(cz)), sw, sl, def.width, def.length, station.rotation);
        plan.pieces.push_back({child, station.x + u, station.z + v, station.height + static_cast<int>(std::lround(cy * 256)), r, parent});
    };
    for (const ObjectDef::Child& c : def.children) {
        if (!c.track) {
            named(c.name, c.x, c.y, c.z, static_cast<int>(c.value));
            continue;
        }
        const auto kind = metroKind(c.name, c.variation);
        if (!kind) continue;
        const auto [u, v] = turnRect(static_cast<int>(c.x), static_cast<int>(c.z), kStep, kStep, def.width, def.length, station.rotation);
        const std::uint8_t connections = turn(static_cast<std::uint8_t>(c.value >> 24), station.rotation);
        // The station's own tracks are pieces of the line (parent 0 in the saved games).
        if (!addTrack(plan, *kind, station.x + u, station.z + v, station.height + static_cast<int>(c.y) * 256, connections, kNone, atNode))
            plan.refusal = "The tracks of the station cannot join the ones there.";
    }
    // The stairs, placed in loops by the stations' onPlace: down to the
    // platforms underground, up to them on a viaduct. The script reads the
    // ground in cells through getAverageY.
    const float y = static_cast<float>(station.height) / 256;
    const int W = def.width, a = station.rotation & 3, x = station.x, z = station.z;
    const auto avg = [&](int gx, int gz, int w, int l) { return ground(gx, gz, w, l) / 256; };
    if (def.name == "station_metrou0") {
        int xo = 21;
        float yo = 0.5f;
        for (int guard = 0; guard < 64; ++guard) {
            const float g = a == 0 ? avg(x + xo - 7, z + 1, 2, 2) : a == 1 ? avg(x + 1, z + W - xo + 5, 2, 2) : a == 2 ? avg(x + W - xo + 5, z + 1, 2, 2) : avg(x + 1, z + xo - 7, 2, 2);
            if (g > y + yo + 3.4f) {
                named("stairs_metrou0a05", static_cast<float>(xo), yo, 1, 0);
                ++xo;
                yo += 0.5f;
            } else {
                named("service_metrou0", static_cast<float>(xo - 5), yo + 1, -2, 0);
                named("stairs_metrou0b", static_cast<float>(xo - 8), yo + 3, 1, 0);
                break;
            }
        }
    } else if (def.name == "station_metroe0") {
        int xo = 22;
        float yo = -0.5f;
        for (int guard = 0; guard < 64; ++guard) {
            const float g = a == 0 ? avg(x + xo - 2, z + 5, 2, 1) : a == 1 ? avg(x, z + W - xo, 1, 2) : a == 2 ? avg(x + W - xo, z, 2, 1) : avg(x + 5, z + xo - 2, 1, 2);
            if (g < y + yo - 0.9f) {
                named("stairs_metroe0a05", static_cast<float>(xo), yo, 5, 0);
                --xo;
                yo -= 0.5f;
            } else {
                named("stairs_metroe0b", static_cast<float>(xo - 2), yo - 0.5f, 5, 0);
                break;
            }
        }
        xo = 17;
        yo = -0.5f;
        for (int guard = 0; guard < 64; ++guard) {
            const float g = a == 0 ? avg(x + xo + 1, z, 2, 1) : a == 1 ? avg(x + 5, z + W - xo - 3, 1, 2) : a == 2 ? avg(x + W - xo - 3, z + 5, 2, 1) : avg(x, z + xo + 1, 1, 2);
            if (g < y + yo - 0.9f) {
                named("stairs_metroe0a05", static_cast<float>(xo), yo, 0, 2);
                ++xo;
                yo -= 0.5f;
            } else {
                named("stairs_metroe0b", static_cast<float>(xo), yo - 0.5f, 0, 2);
                break;
            }
        }
    }
}

MetroLayout::Plan MetroLayout::planStation(const ObjectDef& station, int x, int z, int rotation, int level, bool check) const {
    Plan result;
    int height;
    const auto [w, l] = extent(station, rotation);
    if (station.tunnel && station.type == "GRID_ITEM_METRO_STATION" && station.name.starts_with("station_")) height = level * kLevel;
    else if (station.bridge || station.name == "station_metroe0") height = elevation(station, rotation, x, z);
    else height = static_cast<int>(std::lround(ground(x, z, w, l) / kRise)) * kRise;
    result.pieces.push_back({&station, x, z, height, rotation & 3, kNone});
    std::unordered_map<std::uint64_t, std::size_t> atNode;
    // Docks and heliports get their children in finish(), as track pieces do.
    if (laysTracks(station)) stationChildren(result, 0, level, atNode);
    const float cs = city_.map.cellSize;
    result.way.push_back({(static_cast<float>(x) + static_cast<float>(w) / 2) * cs, static_cast<float>(height) * GridMap::kHeightUnit,
                          (static_cast<float>(z) + static_cast<float>(l) / 2) * cs});
    std::unordered_set<std::uint32_t> replaced(result.removed.begin(), result.removed.end());
    if (result.refusal.empty() || !check) finish(result, replaced, check);
    return result;
}

// Both the reserved surface and the displaced car lane live on the road,
// not on the track. Recover its native template without cutting road links.
static const ObjectDef* streetWithoutRails(const City& city, const ObjectDef& road) {
    const auto marker = road.name.find("_road_");
    if (marker == std::string::npos || !isTramRoad(road.variation)) return nullptr;
    auto stem = tramRoadWithoutAdapter(road.name.substr(marker+1));
    if (tramRoadReversed(stem)) stem.resize(stem.size()-8);
    const auto* native = city.catalog.find(stem);
    if (!native || native->type != road.type || native->connections != road.connections ||
        native->connections2 != road.connections2) return nullptr;
    return native;
}

std::vector<std::pair<std::uint32_t, MetroLayout::Piece>> MetroLayout::tramRefresh() const {
    Plan plan;
    std::vector<std::uint32_t> ids;
    std::unordered_set<std::uint32_t> replaced;
    std::unordered_map<std::uint32_t, std::uint32_t> parents;
    for (std::uint32_t id = 0; id < city_.map.items.size(); ++id) {
        const auto* def = defOf(id);
        if (!def || !isCarRoad(*def) || !isTramRoad(def->variation)) continue;
        const Held h = held(id);
        parents[id] = static_cast<std::uint32_t>(plan.pieces.size());
        plan.pieces.push_back({def, h.x, h.z, h.height, h.rotation});
        ids.push_back(id); replaced.insert(id);
    }
    if (ids.empty()) return {};
    std::unordered_set<std::uint32_t> occupied;
    for (std::uint32_t id = 0; id < city_.map.items.size(); ++id) {
        const auto* def = defOf(id);
        if (!def || !isTramTrack(*def) || def->stop) continue;
        const Held h = held(id);
        const auto parent = parents.find(tramRoad(h));
        if (parent == parents.end()) continue;
        occupied.insert(parent->first);
        if (!isTramRoad(def->variation)) continue;
        plan.pieces.push_back({def, h.x, h.z, h.height, h.rotation, parent->second});
        ids.push_back(id); replaced.insert(id);
    }
    // Older saves can have the concrete bed left behind by demolition.
    for (auto [id, index] : parents) {
        Piece& road = plan.pieces[index];
        if (!occupied.contains(id) && !road.def->bridge)
            if (const auto* native = streetWithoutRails(city_, *road.def)) road.def = native;
    }
    finish(plan, replaced, false);
    std::vector<std::pair<std::uint32_t, Piece>> result;
    for (std::size_t i = 0; i < ids.size(); ++i) result.emplace_back(ids[i], plan.pieces[i]);
    for (std::size_t i = ids.size(); i < plan.pieces.size(); ++i) {
        const Piece& p = plan.pieces[i];
        if (p.def->type != "GRID_ITEM_AVENUE_TRAM" || p.def->variation != kGrassTramRoad) continue;
        const auto [x,z] = wayNodeOf(*p.def, p.rotation, p.x, p.z);
        for (const auto id : roadsAt(x,z))
            if (defOf(id)->type == p.def->type && held(id).height == p.height && !defOf(id)->variation)
                result.emplace_back(id, p);
    }
    return result;
}

void MetroLayout::finish(Plan& plan, const std::unordered_set<std::uint32_t>& originalReplaced, bool check) const {
    std::unordered_set<std::uint32_t> replaced = originalReplaced;
    // A bend or junction changes the transition of the straight tile beside
    // it, even when that tile wasn't part of this drag. Rebuild that neighbour
    // together with its rails, rather than leaving half of a switch behind.
    const std::size_t changed = plan.pieces.size();
    for (std::size_t i = 0; i < changed; ++i) {
        const Piece centre = plan.pieces[i];
        // Adding a conventional branch to an existing tram street can
        // change only the rail junction, leaving the road itself intact.
        const bool changedRails = isTramTrack(*centre.def) && isTramRoad(centre.def->variation);
        if (!isCarRoad(*centre.def) && !changedRails) continue;
        const auto [nx, nz] = wayNodeOf(*centre.def, centre.rotation, centre.x, centre.z);
        for (int dz = -8; dz <= 8; dz += 4) for (int dx = -8; dx <= 8; dx += 4) {
            // Extending a stub off the street also changes the bed on
            // the very same tile, even when only the rail was replanned.
            if (!dx && !dz && (!changedRails || centre.parent != kNone)) continue;
            const auto found = roadNodes_.find(nodeKey(nx+dx, nz+dz));
            if (found == roadNodes_.end()) continue;
            for (const RoadNode& road : found->second) {
                const ObjectDef* def = defOf(road.id);
                if (!def || !isCarRoad(*def) || !isTramRoad(def->variation) || replaced.contains(road.id)) continue;
                const auto c = (road.connections | road.connections >> 8 | road.connections >> 16) & 255;
                if (def->variation == kGrassTramRoad && c != 0x44 && c != 0x11 && c != 0x22 && c != 0x88) continue;
                replaced.insert(road.id); plan.removed.push_back(road.id);
                const auto parent = static_cast<std::uint32_t>(plan.pieces.size());
                plan.pieces.push_back({def, road.x, road.z, road.height, road.rotation, kNone, kNone, road.texture});
                bool plannedRails = false;
                for (Piece& rail : plan.pieces)
                    if (isTramTrack(*rail.def) && rail.height == road.height &&
                        wayNodeOf(*rail.def, rail.rotation, rail.x, rail.z) == std::pair{nx+dx, nz+dz}) {
                        rail.parent = parent;
                        plannedRails = true;
                    }
                for (const RoadNode& rail : found->second)
                    if (!plannedRails && rail.type >= 10 && rail.type <= 12 && rail.height == road.height && replaced.insert(rail.id).second) {
                        plan.removed.push_back(rail.id);
                        plan.pieces.push_back({defOf(rail.id), rail.x, rail.z, rail.height, rail.rotation, parent});
                    }
                if (const auto children = children_.find(road.id); children != children_.end())
                    for (auto child : children->second)
                        if (part(child) && replaced.insert(child).second) plan.removed.push_back(child);
            }
        }
    }
    // Integrated tram streets use the ordinary rail templates on the same
    // node. Parenting keeps demolition, saved maps and rebuilding atomic.
    std::unordered_map<const ObjectDef*, std::vector<RoadNetwork::TileLane>> directed;
    const auto pathsOf = [&](const ObjectDef* def) -> const std::vector<RoadNetwork::TileLane>& {
        const auto [it, added] = directed.try_emplace(def);
        if (added && vfs_) it->second = RoadNetwork::tileLanes(ObjectMesh::parse(vfs_->read(def->meshPath)).nodes, "");
        return it->second;
    };
    // An avenue junction can carry the continuation of a large road.
    // Keep the avenue itself intact and centre only the connecting rail model.
    const std::size_t suppliedCount = plan.pieces.size();
    for (std::size_t i = 0; i < suppliedCount; ++i) {
        const Piece centre = plan.pieces[i];
        if (centre.def->variation != kGrassTramRoad || !isTramTrack(*centre.def)) continue;
        const auto [nx,nz] = wayNodeOf(*centre.def, centre.rotation, centre.x, centre.z);
        const auto arms = turn32(centre.def->connections, centre.rotation) >> 8;
        for (int d = 0; d < 8; ++d) {
            if (!(arms & (1u << d))) continue;
            const int step = (d & 1) ? 4 : 8;
            const int x = nx + kDx[d]*step, z = nz + kDz[d]*step;
            const auto back = 1u << (8 + ((d+4)&7));
            const auto centred = [&](const ObjectDef* def, int rotation) -> const ObjectDef* {
                if (!def || def->type != "GRID_ITEM_AVENUE_TRAM" || def->variation ||
                    !(turn32(def->connections, rotation) & back)) return nullptr;
                const auto stem = def->meshPath.substr(def->meshPath.find_last_of('/')+1);
                const auto* model = city_.catalog.find("ocim20_rail_" + stem.substr(0, stem.rfind('.')));
                return model && !pathsOf(model).empty() ? model : nullptr;
            };
            bool planned = false;
            for (Piece& other : plan.pieces) {
                if (other.height != centre.height || !isTramTrack(*other.def) ||
                    wayNodeOf(*other.def, other.rotation, other.x, other.z) != std::pair{x,z}) continue;
                if (const auto* model = centred(other.def, other.rotation)) other.def = model;
                planned = true;
            }
            if (planned) continue;
            const auto found = roadNodes_.find(nodeKey(x,z));
            if (found == roadNodes_.end()) continue;
            for (const auto& other : found->second) {
                if (other.type != 12 || other.height != centre.height || replaced.contains(other.id)) continue;
                const auto* model = centred(defOf(other.id), other.rotation);
                if (!model) continue;
                replaced.insert(other.id);
                plan.removed.push_back(other.id);
                plan.pieces.push_back({model, other.x, other.z, other.height, other.rotation, kNone, parentOf(other.id)});
            }
        }
    }
    const std::size_t roadCount = plan.pieces.size();
    const auto worldPoint = [&](const Piece& piece, const PathNode& node) {
        const Placement p = place(piece);
        const auto turn = [&](Vec3 v) { return Vec3{v.x * std::cos(p.yaw) + v.z * std::sin(p.yaw), v.y, v.z * std::cos(p.yaw) - v.x * std::sin(p.yaw)}; };
        return PathNode{"", p.position + turn(node.position), turn(node.forward)};
    };
    // When an old end becomes a bend, its template's canonical direction
    // can change. Choose the orientation that continues the adjoining lanes.
    for (std::size_t i = 0; plan.integratedRails && i < roadCount; ++i) {
        Piece& piece = plan.pieces[i];
        if (!isCarRoad(*piece.def) || !isOneWayTramRoad(piece.def->variation) || pathsOf(piece.def).size() != 1) continue;
        std::string name = tramRoadWithoutAdapter(piece.def->name);
        const bool reversed = tramRoadReversed(name);
        if (reversed) name.resize(name.size() - 8);
        const auto* alternative = city_.catalog.find(name + (reversed ? "" : "_reverse"));
        if (!alternative || pathsOf(alternative).size() != 1) continue;
        const auto [nx, nz] = wayNodeOf(*piece.def, piece.rotation, piece.x, piece.z);
        const auto score = [&](const ObjectDef* def) {
            Piece candidate = piece; candidate.def = def;
            const auto& lane = pathsOf(def)[0];
            const PathNode from = worldPoint(candidate, lane.points.front()), to = worldPoint(candidate, lane.points.back());
            bool incoming = false, outgoing = false;
            const auto compare = [&](const Piece& other) {
                if (!isCarRoad(*other.def) || other.def->variation != def->variation) return;
                for (const auto& path : pathsOf(other.def)) {
                    const PathNode a = worldPoint(other, path.points.front()), b = worldPoint(other, path.points.back());
                    incoming = incoming || (length(from.position - b.position) < 0.5f && dot(from.forward, b.forward) > 0.5f);
                    outgoing = outgoing || (length(to.position - a.position) < 0.5f && dot(to.forward, a.forward) > 0.5f);
                }
            };
            for (std::size_t j = 0; j < roadCount; ++j) if (j != i) compare(plan.pieces[j]);
            for (int dz = -8; dz <= 8; dz += 4)
                for (int dx = -8; dx <= 8; dx += 4)
                    if ((dx || dz))
                        if (const auto found = roadNodes_.find(nodeKey(nx + dx, nz + dz)); found != roadNodes_.end())
                            for (const auto& other : found->second)
                                if (!replaced.contains(other.id) && std::find(plan.removed.begin(), plan.removed.end(), other.id) == plan.removed.end())
                                    compare({defOf(other.id), other.x, other.z, other.height, other.rotation});
            return static_cast<int>(incoming) + static_cast<int>(outgoing);
        };
        if (score(alternative) > score(piece.def)) piece.def = alternative;
    }
    // A rail end and a bend can have a different local axis from
    // the road underneath. Their own orientation follows the stroke.
    const auto followsRoad = [&](const Piece& rails, const Piece& road) {
        // The only car path on a cul-de-sac is a U-turn. Its endpoints
        // point across the street and cannot orient the tram stub.
        if (std::has_single_bit(rails.def->connections)) return false;
        return road.def->bridge || turn32(rails.def->connections, rails.rotation) == turn32(road.def->connections, road.rotation);
    };
    // Resolve the side of every unambiguous road first, including neighbours
    // later in the plan, before choosing a side through a road junction.
    for (Piece& rails : plan.pieces) {
        if (!isTramTrack(*rails.def) || !isOneWayTramRoad(rails.def->variation) || rails.parent >= roadCount) continue;
        const Piece& road = plan.pieces[rails.parent];
        if (!isCarRoad(*road.def) || pathsOf(road.def).size() != 1 || !followsRoad(rails, road)) continue;
        std::string name = tramRoadWithoutAdapter(rails.def->name);
        if (tramRoadReversed(name)) name.resize(name.size()-8);
        if (tramRoadReversed(road.def->name)) name += "_reverse";
        if (const auto* def = city_.catalog.find(name)) {
            const auto node = wayNodeOf(*rails.def, rails.rotation, rails.x, rails.z);
            if (turn32(def->connections, road.rotation) == turn32(rails.def->connections, rails.rotation)) rails.rotation = road.rotation;
            rails.def = def;
            std::tie(rails.x, rails.z) = wayCornerOf(*def, rails.rotation, node.first, node.second);
        }
    }
    std::unordered_map<std::size_t, std::pair<int, int>> railAdapters;
    for (std::size_t i = 0; i < roadCount; ++i) {
        Piece& piece = plan.pieces[i];
        const bool grass = piece.def->variation == kGrassTramRoad && piece.def->type == "GRID_ITEM_LARGE_ROAD";
        if (!vfs_ || !isCarRoad(*piece.def) || (!isOneWayTramRoad(piece.def->variation) && !grass)) continue;
        const auto* base = city_.catalog.find(tramRoadWithoutAdapter(piece.def->name));
        if (!base) continue;
        const auto paths = RoadNetwork::tileLanes(ObjectMesh::parse(vfs_->read(base->meshPath)).nodes, "");
        if (paths.size() != (grass ? 2u : 1u)) continue; // junctions already accept either side
        const auto [nx, nz] = wayNodeOf(*base, piece.rotation, piece.x, piece.z);
        const float yaw = kPi + static_cast<float>(piece.rotation) * kPi / 2;
        const auto needsAdapter = [&](Vec3 outward) {
            const auto mode = [&](const ObjectDef* other) {
                if (!other) return 0;
                if (grass) return other->variation == kGrassTramRoad ? 0 : 1;
                if (!grass && isOneWayTramRoad(other->variation))
                    return other->variation != base->variation || pathsOf(other).size() != 1 ? 2 : 0;
                return other->variation != base->variation || pathsOf(other).size() != (grass ? 2u : 1u) ? 1 : 0;
            };
            const Vec3 world{outward.x * std::cos(yaw) + outward.z * std::sin(yaw), 0,
                             outward.z * std::cos(yaw) - outward.x * std::sin(yaw)};
            const auto connections = turn32(base->connections, piece.rotation);
            int gx = nx, gz = nz;
            float best = -2;
            for (int byte = 0; byte < 3; ++byte)
                for (int d = 0; d < 8; ++d) {
                    if (!(connections & (1u << (8 * byte + d)))) continue;
                    const float agreement = dot(normalize(Vec3{static_cast<float>(kDx[d]), 0, static_cast<float>(kDz[d])}), world);
                    if (agreement <= best) continue;
                    best = agreement;
                    const int step = byte == 0 || (d & 1) ? 4 : 8;
                    gx = nx + kDx[d] * step; gz = nz + kDz[d] * step;
                }
            const auto& endpoint = dot(outward, paths[0].points.front().forward * -1) > 0.9f ? paths[0].points.front() : paths[0].points.back();
            const auto port = worldPoint(piece, endpoint);
            const auto trackMode = [&](Piece other) {
                const auto* def = other.def;
                const auto c = def->connections | def->connections >> 8 | def->connections >> 16 | def->connections >> 24;
                const unsigned directions = c & 255;
                if (!grass && isOneWayTramRoad(def->variation)) {
                    // A long bridge's rail tiles share one road parent; its
                    // road endpoints do not describe each internal rail tile.
                    if (piece.def->bridge || def->bridge) return def->variation != base->variation ? 2 : 0;
                    if (std::popcount(directions) > 2) return 2;
                    std::string name = tramRoadWithoutAdapter(def->name);
                    if (const auto* model = city_.catalog.find(name)) other.def = model;
                    const float offset = base->variation == kLeftTramStreet ? -3.0f : 3.0f;
                    const Vec3 reserved = port.position + Vec3{-port.forward.z,0,port.forward.x}*offset;
                    for (const auto& lane : pathsOf(other.def))
                        for (const auto* end : {&lane.points.front(), &lane.points.back()}) {
                            const Vec3 delta = worldPoint(other, *end).position-reserved;
                            if (delta.x*delta.x + delta.z*delta.z < 0.25f) return 0;
                        }
                    if (other.parent < roadCount && pathsOf(plan.pieces[other.parent].def).size() != 1) {
                        if (tramRoadReversed(name)) name.resize(name.size()-8);
                        else name += "_reverse";
                        if (const auto* model = city_.catalog.find(name)) {
                            other.def = model;
                            for (const auto& lane : pathsOf(model))
                                for (const auto* end : {&lane.points.front(), &lane.points.back()}) {
                                    const Vec3 delta = worldPoint(other, *end).position-reserved;
                                    if (delta.x*delta.x + delta.z*delta.z < 0.25f) return 0;
                                }
                        }
                    }
                    return 2;
                }
                return grass && def->variation == kGrassTramRoad ? 0 : 1;
            };
            if (plan.integratedRails || (grass && piece.def->bridge))
                for (std::size_t j = 0; j < roadCount; ++j) {
                    const Piece& other = plan.pieces[j];
                    if (isCarRoad(*other.def) && other.height == piece.height &&
                        wayNodeOf(*other.def, other.rotation, other.x, other.z) == std::pair{gx, gz}) return mode(other.def);
                }
            for (const Piece& other : plan.pieces)
                if (isTramTrack(*other.def) && other.height == piece.height &&
                    wayNodeOf(*other.def, other.rotation, other.x, other.z) == std::pair{gx, gz}) return trackMode(other);
            if (const auto found = roadNodes_.find(nodeKey(gx, gz)); found != roadNodes_.end())
                for (const RoadNode& other : found->second)
                    if (other.type >= 10 && other.type <= 12 && other.height == piece.height && !replaced.contains(other.id)) return trackMode({defOf(other.id), other.x, other.z, other.height, other.rotation});
            // Mixed-width junctions span more than one small-road node.
            // Their outer rail port can touch this tile even though their
            // grid node is two cells farther than the nominal neighbour.
            float closest = 3.1f;
            int nearMode = -1;
            const auto inspect = [&](const Piece& other) {
                if (!isTramTrack(*other.def) || other.height != piece.height ||
                    wayNodeOf(*other.def, other.rotation, other.x, other.z) == std::pair{nx,nz}) return;
                for (const auto& lane : pathsOf(other.def))
                    for (const auto* end : {&lane.points.front(), &lane.points.back()}) {
                        const auto p = worldPoint(other, *end);
                        const float distance = length(p.position-port.position);
                        if (distance < closest && std::abs(dot(p.forward, world)) > 0.5f) {
                            closest = distance;
                            nearMode = trackMode(other);
                        }
                    }
            };
            for (const Piece& other : plan.pieces) inspect(other);
            for (const RoadNode* other : roadsNear(nx, nz, 12))
                if (!replaced.contains(other->id)) inspect({defOf(other->id), other->x, other->z, other->height, other->rotation});
            if (nearMode >= 0) return nearMode;
            if (!plan.integratedRails && !grass) return 0;
            for (std::size_t j = 0; j < roadCount; ++j) {
                const Piece& other = plan.pieces[j];
                if (!isCarRoad(*other.def) || other.height != piece.height || wayNodeOf(*other.def, other.rotation, other.x, other.z) != std::pair{gx, gz}) continue;
                return mode(other.def);
            }
            if (const auto found = roadNodes_.find(nodeKey(gx, gz)); found != roadNodes_.end())
                for (const RoadNode& other : found->second)
                    if (other.type >= 2 && other.type <= 6 && other.height == piece.height && !replaced.contains(other.id) &&
                        std::find(plan.removed.begin(), plan.removed.end(), other.id) == plan.removed.end()) return mode(defOf(other.id));
            return 0;
        };
        const int entry = needsAdapter(paths[0].points.front().forward * -1);
        const int exit = needsAdapter(paths[0].points.back().forward);
        railAdapters[i] = {entry, exit};
        const std::string suffix = entry && exit ? "_both" : entry ? "_entry" : exit ? "_exit" : "";
        if (const auto* def = city_.catalog.find(base->name + suffix)) piece.def = def;
    }
    for (std::size_t i = 0; i < roadCount; ++i) {
        const Piece road = plan.pieces[i];
        if (!isCarRoad(*road.def) || !isTramRoad(road.def->variation) || !road.def->connections) continue;
        bool supplied = false;
        for (Piece& rails : plan.pieces) {
            if (rails.parent != i || !isTramTrack(*rails.def) || !isTramRoad(rails.def->variation)) continue;
            // Keep the original rail tool's pieces, heights and subdivision
            // on a bridge. A long bridge carries several independent tiles.
            std::string name = tramRoadWithoutAdapter(rails.def->name);
            const bool align = followsRoad(rails, road) && pathsOf(road.def).size() == (road.def->variation == kGrassTramRoad ? 2u : 1u);
            if (align) {
                if (tramRoadReversed(name)) name.resize(name.size()-8);
                if (tramRoadReversed(road.def->name)) name += "_reverse";
            }
            const auto* base = city_.catalog.find(name);
            if (!base) continue;
            if (!align && isOneWayTramRoad(base->variation) && pathsOf(base).size() == 2) {
                std::string otherName = name;
                if (tramRoadReversed(otherName)) otherName.resize(otherName.size()-8);
                else otherName += "_reverse";
                const auto* alternative = city_.catalog.find(otherName);
                const auto score = [&](const ObjectDef* def) {
                    if (!def || pathsOf(def).empty()) return -1;
                    // A short end on a straight street must stay on the
                    // reserved side, even if the previous drag was reversed.
                    if (std::has_single_bit(base->connections) && std::popcount(road.def->connections) == 2 && pathsOf(road.def).size() == 1) {
                        const auto heading = worldPoint(road, pathsOf(road.def).front().points.front()).forward;
                        const float alignment = dot(heading, worldPoint(rails, pathsOf(def).front().points.front()).forward);
                        if (std::abs(alignment) > 0.95f) return alignment > 0 ? 1 : 0;
                    }
                    Piece candidate = rails; candidate.def = def;
                    const auto& path = pathsOf(def)[0];
                    const auto a = worldPoint(candidate, path.points.front()), b = worldPoint(candidate, path.points.back());
                    bool entry = false, exit = false;
                    const auto compare = [&](Piece other) {
                        if (!isTramTrack(*other.def) || !isOneWayTramRoad(other.def->variation) || other.height != rails.height) return;
                        // Match the physical lane rather than a previous
                        // transition to the centre of the intersection.
                        if (const auto* plain = city_.catalog.find(tramRoadWithoutAdapter(other.def->name))) other.def = plain;
                        if (wayNodeOf(*other.def, other.rotation, other.x, other.z) == wayNodeOf(*rails.def, rails.rotation, rails.x, rails.z)) return;
                        for (const auto& lane : pathsOf(other.def)) {
                            const auto c = worldPoint(other, lane.points.front()), d = worldPoint(other, lane.points.back());
                            entry = entry || length(a.position-d.position) < 0.5f || length(a.position-c.position) < 0.5f;
                            exit = exit || length(b.position-c.position) < 0.5f || length(b.position-d.position) < 0.5f;
                        }
                    };
                    for (const Piece& other : plan.pieces) compare(other);
                    const auto [nx, nz] = wayNodeOf(*rails.def, rails.rotation, rails.x, rails.z);
                    for (const RoadNode* other : roadsNear(nx, nz, 8))
                        if (!replaced.contains(other->id)) compare({defOf(other->id), other->x, other->z, other->height, other->rotation});
                    return static_cast<int>(entry) + static_cast<int>(exit);
                };
                if (score(alternative) > score(base)) { base = alternative; name = otherName; }
            }
            const auto node = wayNodeOf(*rails.def, rails.rotation, rails.x, rails.z);
            const auto connections = turn32(rails.def->connections, rails.rotation);
            if (align && turn32(base->connections, road.rotation) == connections) rails.rotation = road.rotation;
            rails.def = base;
            std::tie(rails.x, rails.z) = wayCornerOf(*base, rails.rotation, node.first, node.second);
            // Do not paint a reserved lane around a bend the rails bypass.
            if (!align && std::popcount(connections) == 2 && isOneWayTramRoad(road.def->variation))
                if (const auto* bare = city_.catalog.find(tramRoadWithoutAdapter(road.def->name) + "_ports1"))
                    plan.pieces[i].def = bare;
            auto [entry, exit] = align ? railAdapters[i] : std::pair{0,0};
            const auto& roadPaths = pathsOf(road.def);
            const auto& railPaths = pathsOf(base);
            if (road.def->bridge && !roadPaths.empty() && !railPaths.empty()) {
                const auto a = worldPoint(road, roadPaths[0].points.front());
                const auto b = worldPoint(road, roadPaths[0].points.back());
                const auto c = worldPoint(rails, railPaths[0].points.front());
                const auto d = worldPoint(rails, railPaths[0].points.back());
                if (std::abs(dot(c.position-a.position, a.forward)) >= 1) entry = 0;
                if (std::abs(dot(d.position-b.position, b.forward)) >= 1) exit = 0;
            }
            const std::string adapter = tramRoadAdapterSuffix(entry, exit);
            if (const auto* def = city_.catalog.find(name + adapter)) rails.def = def;
            supplied = true;
        }
        if (supplied) continue;
        const int type = road.def->type == "GRID_ITEM_AVENUE_ROAD" ? 12 : road.def->type == "GRID_ITEM_LARGE_ROAD" ? 11 : 10;
        const auto [nx, nz] = wayNodeOf(*road.def, road.rotation, road.x, road.z);
        auto connections = turn32(road.def->connections, road.rotation);
        bool hasRails = plan.integratedRails;
        if (const auto found = roadNodes_.find(nodeKey(nx, nz)); found != roadNodes_.end())
            for (const RoadNode& rail : found->second)
                if (rail.type >= 10 && rail.type <= 12 && rail.height == road.height) {
                    if (!plan.integratedRails) connections = rail.connections;
                    hasRails = true;
                    if (replaced.insert(rail.id).second) plan.removed.push_back(rail.id);
                    break;
                }
        for (const Piece& rails : plan.pieces)
            if (isTramTrack(*rails.def) && rails.height == road.height && wayNodeOf(*rails.def, rails.rotation, rails.x, rails.z) == std::pair{nx, nz}) {
                connections = turn32(rails.def->connections, rails.rotation);
                hasRails = true;
                break;
            }
        if (!hasRails) continue;
        const auto rails = roadModel(type, road.def->variation, connections, 0, road.def->keyFlags & 0xf0);
        if (!rails) {
            plan.refusal = "No tram connection fits this street.";
            continue;
        }
        const ObjectDef* def = rails->def;
        int rotation = rails->rotation;
        if (turn32(def->connections, road.rotation) == connections) rotation = road.rotation;
        if (tramRoadReversed(road.def->name))
            if (const auto* reverse = city_.catalog.find(def->name + "_reverse")) def = reverse;
        const auto [entry, exit] = railAdapters[i];
        if (const auto* adapter = city_.catalog.find(def->name + tramRoadAdapterSuffix(entry, exit))) def = adapter;
        const auto [x, z] = wayCornerOf(*def, rotation, nx, nz);
        bool already = false;
        for (std::size_t j = 0; j < plan.pieces.size(); ++j) {
            Piece& piece = plan.pieces[j];
            if (!isTramTrack(*piece.def) || wayNodeOf(*piece.def, piece.rotation, piece.x, piece.z) != std::pair{nx, nz} || piece.height != road.height) continue;
            piece = {def, x, z, road.height, rotation, static_cast<std::uint32_t>(i)};
            already = true;
            break;
        }
        if (!already) plan.pieces.push_back({def, x, z, road.height, rotation, static_cast<std::uint32_t>(i)});
    }
    // Match each junction arm to the actual neighbouring
    // rails, including standard tracks outside the current construction.
    // The road underneath may be a straight tile even at a rail junction.
    for (Piece& rail : plan.pieces) {
        if (!isTramTrack(*rail.def) || !isTramRoad(rail.def->variation)) continue;
        const bool grass = rail.def->variation == kGrassTramRoad;
        const auto name = tramRoadWithoutAdapter(rail.def->name);
        const auto* base = city_.catalog.find(name);
        const auto* centred = city_.catalog.find(name + "_ports1");
        if (!base || !centred) continue;
        rail.def = base;
        const bool stub = std::has_single_bit(base->connections);
        const auto& lanes = pathsOf(stub ? centred : base);
        std::vector<PathNode> ports;
        // tramJunction emits all destinations for each origin in port order.
        for (const auto& lane : lanes) {
            const auto p = worldPoint(rail, lane.points.front());
            if (ports.empty() || length(ports.back().position - p.position) > 0.01f) ports.push_back(p);
        }
        unsigned mask = 0;
        const auto inspect = [&](const Piece& other) {
            if (!isTramTrack(*other.def) || other.height != rail.height) return;
            const bool single = isOneWayTramRoad(other.def->variation);
            if (single != stub || (grass && other.def->variation == kGrassTramRoad)) return;
            if (stub && pathsOf(other.def).size() <= 2) return;
            for (const auto& lane : pathsOf(other.def)) {
                const auto end = worldPoint(other, lane.points.back());
                for (std::size_t k = 0; k < ports.size(); ++k) {
                    const auto& p = ports[k];
                    const Vec3 right{-p.forward.z, 0, p.forward.x};
                    if (dot(p.forward, end.forward) < 0.99f) continue;
                    // A grass junction already has 1.5 m offsets. Match
                    // the 4.5 m outer lanes independently on each arm.
                    const float shift = grass ? 3.0f : stub ? 0.0f : 1.5f;
                    if (length(end.position - p.position - right * shift) < 0.3f)
                        mask |= stub ? 1u : 1u << k;
                }
            }
        };
        for (const Piece& other : plan.pieces) inspect(other);
        const auto [nx,nz] = wayNodeOf(*base, rail.rotation, rail.x, rail.z);
        for (const RoadNode* other : roadsNear(nx, nz, 12))
            if (!replaced.contains(other->id)) inspect({defOf(other->id), other->x, other->z, other->height, other->rotation});
        if (mask)
            if (const auto* model = city_.catalog.find(name + "_ports" + std::to_string(mask))) rail.def = model;
    }
    // Keep a straight single track on its reserved side when both
    // neighbours can meet the turnout there. Change only the facing ends.
    for (Piece& rail : plan.pieces) {
        if (!isTramTrack(*rail.def) || !isOneWayTramRoad(rail.def->variation) || pathsOf(rail.def).size() != 6) continue;
        const auto name = tramRoadWithoutAdapter(rail.def->name);
        const auto& current = pathsOf(rail.def);
        // The first two variants serve a double-track siding. For a T
        // made of three single tracks, match all three unshifted ends.
        const bool single = rail.def->name == name;
        for (int variant = single ? 10 : 8; variant < (single ? 18 : 10); ++variant) {
            const auto* side = city_.catalog.find(name + "_ports" + std::to_string(variant));
            if (!side || pathsOf(side).size() != 6) continue;
            const auto& candidate = pathsOf(side);
            std::vector<std::pair<Piece*, const ObjectDef*>> changes;
            int fixed = 0;
            for (std::size_t arm = 0; arm < 3; ++arm) {
                const auto& origin = candidate[2*arm].points.front();
                const bool shared = std::any_of(candidate.begin(), candidate.end(), [&](const auto& lane) {
                    return length(origin.position - lane.points.back().position) < 0.1f;
                });
                if (!shared) {
                    if (length(origin.position - current[2*arm].points.front().position) < 0.1f) ++fixed;
                    continue;
                }
                const auto port = worldPoint(rail, origin);
                for (Piece& link : plan.pieces) {
                    if (link.height != rail.height || !isTramTrack(*link.def) || !isOneWayTramRoad(link.def->variation)) continue;
                    const auto base = tramRoadWithoutAdapter(link.def->name);
                    const auto* plain = city_.catalog.find(base);
                    if (!plain || pathsOf(plain).size() != 2) continue;
                    const auto& path = pathsOf(plain).front().points;
                    auto [entry, exit] = tramRoadAdapter(link.def->name);
                    if (length(worldPoint(link, path.front()).position - port.position) < 0.1f) entry = 0;
                    else if (length(worldPoint(link, path.back()).position - port.position) < 0.1f) exit = 0;
                    else continue;
                    if (const auto* model = city_.catalog.find(base + tramRoadAdapterSuffix(entry, exit)))
                        changes.emplace_back(&link, model);
                    break;
                }
            }
            if (fixed != (single ? 0 : 1) || changes.size() != (single ? 3 : 2)) continue;
            rail.def = side;
            for (auto [link, model] : changes) link->def = model;
            break;
        }
    }
    // A tram bend on a road junction has its own orientation. Match the
    // two physical rail ends, independently of the underlying car lanes.
    // In particular a pair of consecutive bends may have no straight
    // street between them to carry a transition.
    struct TrackEnd {
        Piece* piece;
        bool entry, stub;
        Vec3 position, outward;
    };
    std::map<std::array<long, 3>, std::vector<TrackEnd>> seams;
    for (Piece& piece : plan.pieces) {
        if (!isTramTrack(*piece.def) || !isOneWayTramRoad(piece.def->variation) || piece.def->bridge) continue;
        if (!piece.def->connections && piece.parent < roadCount) {
            const Piece& road = plan.pieces[piece.parent];
            const auto street = tramRoadWithoutAdapter(road.def->name);
            std::string name = tramRoadWithoutAdapter(piece.def->name);
            if (tramRoadReversed(name)) name.resize(name.size()-8);
            if (tramRoadReversed(street)) name += "_reverse";
            if (street.ends_with("_turn") || street.ends_with("_turn_reverse")) name += "_ports1";
            if (const auto* model = city_.catalog.find(name)) {
                const auto [nx, nz] = wayNodeOf(*piece.def, piece.rotation, piece.x, piece.z);
                piece.def = model;
                piece.rotation = road.rotation;
                std::tie(piece.x, piece.z) = wayCornerOf(*model, piece.rotation, nx, nz);
            }
            continue;
        }
        const auto name = tramRoadWithoutAdapter(piece.def->name);
        const auto* base = city_.catalog.find(name);
        const bool stub = std::has_single_bit(piece.def->connections);
        const auto* middle = city_.catalog.find(name + (stub ? "_ports1" : "_adapt8"));
        if (!base || !middle || pathsOf(base).size() != 2 || pathsOf(middle).size() != 2) continue;
        const auto& plain = pathsOf(base).front().points;
        const auto& centred = pathsOf(middle).front().points;
        for (bool entry : {true, false}) {
            const auto p = worldPoint(piece, entry ? plain.front() : plain.back());
            const auto c = worldPoint(piece, entry ? centred.front() : centred.back()).position;
            const auto key = std::array{std::lround(c.x*10), std::lround(c.y*10), std::lround(c.z*10)};
            seams[key].push_back({&piece, entry, stub, p.position, p.forward * (entry ? -1.0f : 1.0f)});
        }
    }
    for (const auto& [key, ends] : seams) {
        (void)key;
        // A single track can leave a curving street and continue onto
        // ordinary double track. Test both directions of the proposed
        // turnout against the actual rail ports, including existing tiles.
        if (ends.size() == 1 && !ends.front().stub) {
            const auto& end = ends.front();
            Piece& rail = *end.piece;
            auto [entry, exit] = tramRoadAdapter(rail.def->name);
            (end.entry ? entry : exit) = 1;
            const auto* turnout = city_.catalog.find(tramRoadWithoutAdapter(rail.def->name) + tramRoadAdapterSuffix(entry, exit));
            if (!turnout || turnout == rail.def || pathsOf(turnout).size() != 2) continue;
            const auto& lanes = pathsOf(turnout);
            const auto in = worldPoint(rail, lanes[end.entry ? 0 : 1].points.front());
            const auto out = worldPoint(rail, lanes[end.entry ? 1 : 0].points.back());
            const auto matches = [](const PathNode& a, const PathNode& b) {
                return length(a.position-b.position) < 0.1f && dot(a.forward,b.forward) > 0.95f;
            };
            const auto connects = [&](const Piece& other) {
                if (!isTramTrack(*other.def) || isTramRoad(other.def->variation)) return false;
                bool incoming = false, outgoing = false;
                for (const auto& lane : pathsOf(other.def)) {
                    incoming |= matches(in, worldPoint(other, lane.points.back()));
                    outgoing |= matches(out, worldPoint(other, lane.points.front()));
                }
                return incoming && outgoing;
            };
            if (std::any_of(plan.pieces.begin(), plan.pieces.end(), connects)) rail.def = turnout;
            else {
                const auto [nx,nz] = wayNodeOf(*rail.def, rail.rotation, rail.x, rail.z);
                for (const RoadNode* other : roadsNear(nx, nz, 12))
                    if (!replaced.contains(other->id) && connects({defOf(other->id), other->x, other->z, other->height, other->rotation})) {
                        rail.def = turnout;
                        break;
                    }
            }
            continue;
        }
        if (ends.size() != 2 || dot(ends[0].outward, ends[1].outward) > -0.95f) continue;
        // Two single tracks never need a double-track turnout. If the
        // reserved side changes, bring both ends to the same centre.
        const bool shift = length(ends[0].position - ends[1].position) > 0.1f;
        for (const auto& end : ends) {
            auto& def = end.piece->def;
            auto [entry, exit] = tramRoadAdapter(def->name);
            (end.entry ? entry : exit) = shift ? 2 : 0;
            const auto suffix = end.stub ? std::string(shift ? "_ports1" : "") : tramRoadAdapterSuffix(entry, exit);
            if (const auto* model = city_.catalog.find(tramRoadWithoutAdapter(def->name) + suffix)) def = model;
        }
    }
    // After matching the connected end, bend the free end with its street.
    for (Piece& rail : plan.pieces) {
        if (!isTramTrack(*rail.def) || !isOneWayTramRoad(rail.def->variation) || rail.parent >= roadCount ||
            rail.def->connections != 0x40) continue;
        const Piece& road = plan.pieces[rail.parent];
        const auto local = turn32(road.def->connections, road.rotation-rail.rotation);
        if (local != 0x41 && local != 0x50) continue;
        const int shape = (local == 0x41 ? 2 : 4) + rail.def->name.ends_with("_ports1");
        const auto name = tramRoadWithoutAdapter(rail.def->name) + "_ports" + std::to_string(shape);
        if (const auto* model = city_.catalog.find(name)) rail.def = model;
    }
    // Pillars and other children of track pieces (metroe_* onPlace).
    const std::size_t mains = plan.pieces.size();
    for (std::size_t i = 0; i < mains; ++i) {
        const Piece p = plan.pieces[i];
        if (laysTracks(*p.def)) continue; // done by stationChildren
        // dock.script's onPlace: deep stairs and the platform 3 cells down when
        // the dock stands higher than 1.5 cells, else the short ones, 2 down.
        const bool dock = p.def->type == "GRID_ITEM_DOCK" && p.def->children.size() == 4;
        const std::size_t from = dock && p.height <= 384 ? 2 : 0, to = dock && p.height > 384 ? 2 : p.def->children.size();
        for (std::size_t ci = from; ci < to; ++ci) {
            const ObjectDef::Child& c = p.def->children[ci];
            if (c.track) continue;
            const ObjectDef* child = city_.catalog.find(c.name);
            if (!child) continue;
            const auto [sw, sl] = extent(*child, static_cast<int>(c.value));
            const auto [u, v] = turnRect(static_cast<int>(c.x), static_cast<int>(c.z), sw, sl, p.def->width, p.def->length, p.rotation);
            plan.pieces.push_back({child, p.x + u, p.z + v, p.height + static_cast<int>(std::lround(c.y * 256)), (p.rotation + static_cast<int>(c.value)) & 3,
                                   static_cast<std::uint32_t>(i)});
        }
    }
    // What stands in the way. Optional children (the pillars) are left out.
    // The new pieces are in each other's way too: gsGridPlayer's checkConflict
    // meets them among the items around, as they are laid as previews
    // (GRID_ITEM_TEMP) before the check.
    const auto planned = [&](std::size_t k) {
        const Piece& q = plan.pieces[k];
        Held h;
        h.def = q.def;
        h.id = kPlanned + static_cast<std::uint32_t>(k);
        h.x = q.x;
        h.z = q.z;
        h.rotation = q.rotation & 3;
        h.height = q.height;
        h.flags = q.def->flags | 0x100000;
        h.temp = true;
        if (q.parent != kNone) {
            h.parent = kPlanned + q.parent;
            const Piece& up = plan.pieces[q.parent];
            h.grand = up.parent != kNone ? kPlanned + up.parent : up.parentId;
        } else {
            h.parent = q.parentId;
            if (const auto g = parents_.find(q.parentId); q.parentId != kNone && g != parents_.end()) h.grand = g->second;
        }
        return h;
    };
    std::vector<char> dropped(plan.pieces.size(), 0);
    for (std::size_t i = 0; i < plan.pieces.size(); ++i) {
        const Piece& p = plan.pieces[i];
        std::string why = check ? blocked(p, plan.pieces, replaced, plan.removed) : std::string();
        if (check && why.empty()) {
            const Held mine = planned(i);
            const auto [w, l] = gridExtent(*p.def, p.rotation);
            for (std::size_t k = 0; k < i && why.empty(); ++k) {
                if (dropped[k]) continue;
                const Piece& q = plan.pieces[k];
                const auto [qw, ql] = gridExtent(*q.def, q.rotation);
                if (q.x > p.x + w || p.x > q.x + qw || q.z > p.z + l || p.z > q.z + ql) continue;
                if (!clash(planned(k), mine)) continue;
                if (p.def->optional) why = "In the way.";
                else if (q.def->optional) dropped[k] = 1;
                else why = "In the way: " + (q.def->displayName.empty() ? q.def->name : q.def->displayName) + ".";
            }
        }
        if (!why.empty()) {
            if (p.def->optional) {
                dropped[i] = 1;
                continue;
            }
            if (plan.refusal.empty()) plan.refusal = why;
        }
    }
    std::vector<Piece> kept;
    std::vector<std::uint32_t> at(plan.pieces.size(), kNone); // where each goes in `kept`
    for (std::size_t i = 0; i < plan.pieces.size(); ++i) {
        if (dropped[i]) continue;
        at[i] = static_cast<std::uint32_t>(kept.size());
        kept.push_back(plan.pieces[i]);
    }
    for (Piece& p : kept)
        if (p.parent != kNone) p.parent = at[p.parent];
    plan.pieces = std::move(kept);
    plan.prices.clear();
    for (const Piece& p : plan.pieces) plan.prices.push_back(price(*p.def));
    for (const std::uint32_t id : plan.removed) {
        const ObjectDef* def = defs_.at(id);
        // hoverinfo.script, onHoverConstruct: replaced items take their price
        // off. Optional items in the way are not replaced: FUN_100ba2e0 only
        // marks them (0x400000) and hides them, so they cost nothing.
        plan.prices.push_back(def->optional ? 0 : -price(*def));
    }
}

std::uint32_t MetroLayout::rootOf(std::uint32_t id, bool bulldozer) const {
    for (auto it = parents_.find(id); it != parents_.end() && part(id) && defOf(it->second); it = parents_.find(id)) {
        // Remove integrated rails first, restoring the street underneath.
        const auto* def = defOf(id);
        if (bulldozer && def && isTramTrack(*def) && isCarRoad(*defOf(it->second)) && isTramRoad(defOf(it->second)->variation)) break;
        id = it->second;
    }
    return id;
}

std::vector<std::uint32_t> MetroLayout::familyOf(std::uint32_t id, bool all) const {
    std::vector<std::uint32_t> found{id};
    for (std::size_t i = 0; i < found.size(); ++i)
        if (const auto c = children_.find(found[i]); c != children_.end())
            std::copy_if(c->second.begin(), c->second.end(), std::back_inserter(found), [&](std::uint32_t child) { return all || part(child); });
    return found;
}

MetroLayout::Plan MetroLayout::planRemoval(std::uint32_t id) const {
    Plan plan;
    if (!defOf(rootOf(id))) {
        plan.refusal = "Nothing there.";
        return plan;
    }
    std::unordered_set<std::uint32_t> gone;
    std::map<std::uint64_t, std::uint8_t> left; // nodes that lose connections, and those they keep
    std::map<std::uint32_t, std::uint32_t> roadsLeft; // the same for roads, by id
    std::vector<std::uint32_t> open{rootOf(id, true)};
    while (!open.empty()) {
        const std::uint32_t item = open.back();
        open.pop_back();
        if (!defOf(item) || !gone.insert(item).second) continue;
        plan.removed.push_back(item);
        if (const auto c = children_.find(item); c != children_.end()) open.insert(open.end(), c->second.begin(), c->second.end());
        roadsLeft.erase(item);
        roadRemoval(item, gone, roadsLeft, open);
        const auto at = nodeOfId_.find(item);
        if (at == nodeOfId_.end()) continue;
        // A native map can contain overlapping tracks on one node. The
        // indexed track owns the node's connections; demolishing an extra
        // piece must leave those connections and adjacent tracks intact.
        const auto indexed = nodes_.find(at->second);
        if (indexed == nodes_.end() || indexed->second.id != item) continue;
        left.erase(at->second);
        const Node& node = indexed->second;
        const int nx = static_cast<std::int16_t>(at->second & 0xFFFF), nz = static_cast<std::int16_t>(at->second >> 16 & 0xFFFF);
        for (int k = 0; k < 8; ++k) {
            if (!(node.connections >> k & 1)) continue;
            const int ox = nx + kDx[k] * kStep, oz = nz + kDz[k] * kStep, back = (k + 4) & 7;
            // The closest track there that comes this way; slopes may be half a step lower or higher.
            const Node* other = nullptr;
            std::uint64_t key = 0;
            for (const auto& [otherKey, n] : nodes_)
                if ((otherKey & 0xFFFFFFFFu) == (MetroLayout::key(ox, oz, false, 0) & 0xFFFFFFFFu) && (n.connections >> back & 1) && !gone.contains(n.id) &&
                    std::abs(n.height - node.height) <= kRise && (!other || std::abs(n.height - node.height) < std::abs(other->height - node.height))) {
                    other = &n;
                    key = otherKey;
                }
            if (!other) continue;
            const auto known = left.find(key);
            const auto rest = static_cast<std::uint8_t>((known == left.end() ? other->connections : known->second) & ~(1u << back));
            if (rest && model(other->kind, rest)) left[key] = rest;
            else open.push_back(other->id);
        }
    }
    for (const auto& [k, connections] : left) {
        const Node& n = nodes_.at(k);
        const auto m = model(n.kind, connections);
        const auto [x, z] = cornerOf(*m->def, m->rotation, static_cast<std::int16_t>(k & 0xFFFF), static_cast<std::int16_t>(k >> 16 & 0xFFFF));
        plan.removed.push_back(n.id);
        if (const auto c = children_.find(n.id); c != children_.end()) plan.removed.insert(plan.removed.end(), c->second.begin(), c->second.end());
        // What is left of a slope is flat, at the height of the end it keeps.
        const int height = n.up >= 0 && (connections >> n.up & 1) ? n.height + kRise : n.height;
        plan.pieces.push_back({m->def, x, z, height, m->rotation, kNone});
    }
    for (auto it = roadsLeft.begin(); it != roadsLeft.end();)
        it = gone.contains(it->first) ? roadsLeft.erase(it) : std::next(it);
    // Replace the pavement in the same operation as removing the last
    // track. Do not send the road through cutWays: its neighbours stay put.
    const auto removedTracks = plan.removed;
    for (auto item : removedTracks) {
        if (!isTramTrack(*defOf(item)) || defOf(item)->stop) continue;
        const auto parent = tramRoad(held(item));
        if (parent == kNone || gone.contains(parent) || !defOf(parent)) continue;
        const auto* native = streetWithoutRails(city_, *defOf(parent));
        if (!native) continue;
        const auto children = children_.find(parent);
        if (children != children_.end() && std::any_of(children->second.begin(), children->second.end(), [&](auto child) {
            return !gone.contains(child) && defOf(child) && isTramTrack(*defOf(child)) && !defOf(child)->stop;
        })) continue;
        const auto road = held(parent);
        const int texture = parent & kLaid ? (textures_.contains(parent) ? textures_.at(parent) : 0)
                                         : static_cast<int>(city_.map.items[parent].textureVariation());
        gone.insert(parent);
        plan.removed.push_back(parent);
        if (children != children_.end())
            for (auto child : children->second)
                if (part(child) && !defOf(child)->stop && gone.insert(child).second) plan.removed.push_back(child);
        plan.pieces.push_back({native, road.x, road.z, road.height, road.rotation, kNone, kNone, texture});
    }
    roadLeftovers(plan, roadsLeft);
    // The pillars of the pieces put back.
    const std::vector<std::uint32_t> removed = plan.removed;
    finish(plan, {removed.begin(), removed.end()});
    plan.refusal.clear(); // what stood there may stay
    return plan;
}

std::vector<std::uint32_t> MetroLayout::apply(const Plan& plan) {
    for (const std::uint32_t id : plan.removed) {
        defs_.erase(id);
        standing_.erase(id);
        loose_.erase(id);
        children_.erase(id);
        removeRoadNode(id);
        textures_.erase(id);
        if (const auto p = parents_.find(id); p != parents_.end()) {
            if (const auto c = children_.find(p->second); c != children_.end()) std::erase(c->second, id);
            parents_.erase(p);
        }
        if (const auto it = nodeOfId_.find(id); it != nodeOfId_.end()) {
            if (const auto n = nodes_.find(it->second); n != nodes_.end() && n->second.id == id) nodes_.erase(n);
            nodeOfId_.erase(it);
        }
        if (const auto c = cellsOfId_.find(id); c != cellsOfId_.end()) {
            const auto [x, z, w, l] = c->second;
            for (int j = z; j < z + l; ++j)
                for (int i = x; i < x + w; ++i)
                    if (const auto it = blocks_.find(static_cast<std::uint32_t>(j) * city_.map.width + static_cast<std::uint32_t>(i)); it != blocks_.end())
                        std::erase_if(it->second, [&](const Block& b) { return b.id == id; });
            cellsOfId_.erase(c);
        }
    }
    std::vector<std::uint32_t> ids;
    for (const Piece& p : plan.pieces) {
        const std::uint32_t id = kLaid | laid_++;
        ids.push_back(id);
        defs_[id] = p.def;
        if (p.parent != kNone && p.parent < ids.size()) {
            parents_[id] = ids[p.parent];
            children_[ids[p.parent]].push_back(id);
        } else if (p.parentId != kNone) {
            parents_[id] = p.parentId;
            children_[p.parentId].push_back(id);
        }
        if (p.loose && parents_.contains(id)) loose_.insert(id);
        if (p.def->type == "GRID_ITEM_MARKER") continue; // as the map's markers: nothing in the way
        addBlocks(id, *p.def, p.rotation, p.x, p.z, p.height, (p.flags & ~3u) | static_cast<std::uint32_t>(p.texture & 3));
        if (p.texture) textures_[id] = p.texture;
        addRoadNode(id, *p.def, p.x, p.z, p.height, p.rotation, p.texture);
        const auto kind = metroKind(p.def->type, p.def->variation);
        if (!kind || p.def->stop || !p.def->connections) continue;
        const auto [nx, nz] = nodeOf(*p.def, p.rotation, p.x, p.z);
        const std::uint64_t k = key(nx, nz, *kind == Kind::Subway, p.height);
        nodes_[k] = Node{id, turn(static_cast<std::uint8_t>(p.def->connections >> 24), p.rotation), p.height, *kind, p.def->slope != 0, climb(*p.def, p.rotation)};
        nodeOfId_[id] = k;
    }
    return ids;
}

} // namespace ocim
