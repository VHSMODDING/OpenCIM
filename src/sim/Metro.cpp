// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Metro.h"
#include "sim/RoadNetwork.h"

#include <algorithm>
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

MetroLayout::MetroLayout(const City& city) : city_(city) {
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
        if (!def || def->type == "GRID_ITEM_MARKER") continue;
        defs_[i] = def;
        if (item.parent) {
            parents_[i] = item.parent - 1;
            children_[item.parent - 1].push_back(i);
        }
        addBlocks(i, *def, item.rotation, item.x, item.z, item.height);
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

void MetroLayout::addBlocks(std::uint32_t id, const ObjectDef& def, int rotation, int x, int z, int height) {
    int w, l;
    if (def.generatedDiagonal) w = l = def.width + def.length;
    else std::tie(w, l) = extent(def, rotation);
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
    // its cells only, as the engine tests them (FUN_100e8f50). A building
    // turned 45 degrees has no such value: the cells the map marks as covered.
    const bool turned = def.generatedDiagonal && def.hasDiagonalShape && !(id & kLaid);
    const std::uint32_t shape = def.generatedDiagonal ? 0 : turnDiagonals(def.diagonals, rotation);
    for (int j = z; j < z + l; ++j)
        for (int i = x; i < x + w; ++i)
            if (i >= 0 && j >= 0 && i < static_cast<int>(city_.map.width) && j < static_cast<int>(city_.map.depth)) {
                const auto ci = static_cast<std::uint32_t>(i), cj = static_cast<std::uint32_t>(j);
                if (turned && !city_.map.cell(ci, cj).coverMask()) continue;
                b.quarters = cellShape(shape, def.concave, w, l, i - x, j - z);
                if (!b.quarters) continue;
                blocks_[cj * city_.map.width + ci].push_back(b);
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

std::string MetroLayout::blocked(const Piece& p, const std::unordered_set<std::uint32_t>& replaced, std::vector<std::uint32_t>& removed) const {
    const ObjectDef& def = *p.def;
    const auto [w, l] = extent(def, p.rotation);
    // FUN_100ba2e0, the terrain part.
    if (p.x < 0 || p.z < 0 || p.x + w > static_cast<int>(city_.map.width) || p.z + l > static_cast<int>(city_.map.depth)) return "Too close to the edge of the map.";
    const auto kind = metroKind(def.type, def.variation);
    int dry = 0;
    for (int j = p.z; j < p.z + l; ++j)
        for (int i = p.x; i < p.x + w; ++i) dry += !city_.map.cell(static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(j)).water();
    const bool dockOrHeliport = def.type == "GRID_ITEM_DOCK" || def.type == "GRID_ITEM_HELIPORT";
    // FUN_100ba2e0: a metro station, or a dock or heliport building that covers
    // the ground, stands with at least half its cells dry; the platform of a
    // dock (GRID_ITEM_STOP) with at most a quarter.
    if ((def.type == "GRID_ITEM_METRO_STATION" || (dockOrHeliport && def.covers)) && dry < w * l / 2) return "On water.";
    if (def.type == "GRID_ITEM_DOCK" && !def.covers && def.stop && dry > w * l / 4) return "The platform must stand on water.";
    if (p.parent == kNone) {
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
    // What stands there already.
    const int low = p.height - def.negHeight * 256, high = std::max(p.height + def.height * 256, low + 1);
    const bool track = kind.has_value() && !def.stop;
    const bool tramPiece = isTramTrack(def);
    std::uint32_t way = kNone;
    if (wayType(def.type) && !def.stop) {
        const auto [nx, nz] = wayNodeOf(def, p.rotation, p.x, p.z);
        way = nodeKey(nx, nz);
    }
    // Two items meet in a cell when the quarters they cover there share one
    // (FUN_100ea260): the cut corners of roads and junctions are free.
    const std::uint32_t shape = turnDiagonals(def.diagonals, p.rotation);
    for (int j = p.z; j < p.z + l; ++j)
        for (int i = p.x; i < p.x + w; ++i) {
            const auto it = blocks_.find(static_cast<std::uint32_t>(j) * city_.map.width + static_cast<std::uint32_t>(i));
            if (it == blocks_.end()) continue;
            const std::uint32_t mine = cellShape(shape, def.concave, w, l, i - p.x, j - p.z);
            if (!mine) continue;
            for (const Block& b : it->second) {
                if (b.low >= high || low >= b.high || replaced.contains(b.id) || !(b.quarters & mine)) continue;
                if (track && b.track && b.subway == def.tunnel) continue; // pieces of neighbouring nodes
                if (tramPiece) {
                    // The rails tool (FUN_100f83e0): GRID_ITEM_DISABLE_TRAM refuses the
                    // rails; on a road the rails lie on it, at its own node.
                    const ObjectDef* other = defs_.at(b.id);
                    if (other->disableTram) return "Trams cannot go there.";
                    if (const int t = wayType(other->type); b.way == way && t >= 2 && t <= 6 && b.low == low) continue; // FUN_100ea530
                }
                if (way != kNone && b.way != kNone && b.way != way) {
                    // FUN_100ea530: two roads or alleys on the ground (GRID_ITEM_COVER) meet
                    // when they share a quarter of a cell, whatever their nodes; so a
                    // large road cannot be laid over a small one. Other ways of
                    // neighbouring nodes are left to their own rules.
                    const ObjectDef* other = defs_.at(b.id);
                    const int mineType = wayType(def.type), theirType = wayType(other->type);
                    if (!(mineType >= 1 && mineType <= 7 && theirType >= 1 && theirType <= 7 && def.covers && other->covers && !def.bridge && !other->bridge)) continue;
                    // Pavements that touch at a join are left alone: one way stands on
                    // the other only when it covers the middle of the other's node.
                    const auto middleOf = [](std::uint32_t node, int type) {
                        const int half = type == 1 ? 0 : 2;
                        return std::pair{static_cast<std::int16_t>(node & 0xFFFF) + half, static_cast<std::int16_t>(node >> 16) + half};
                    };
                    const auto [tx, tz] = middleOf(b.way, theirType);
                    const bool overTheirs = tx >= p.x && tx < p.x + w && tz >= p.z && tz < p.z + l;
                    bool overMine = false;
                    if (const auto [mx, mz] = middleOf(way, mineType); mx >= 0 && mz >= 0 && mx < static_cast<int>(city_.map.width) && mz < static_cast<int>(city_.map.depth))
                        if (const auto c = blocks_.find(static_cast<std::uint32_t>(mz) * city_.map.width + static_cast<std::uint32_t>(mx)); c != blocks_.end())
                            overMine = std::any_of(c->second.begin(), c->second.end(), [&](const Block& o) { return o.id == b.id; });
                    if (!overTheirs && !overMine) continue;
                }
                // FUN_100ba2e0: an optional item in the way is taken away.
                if (b.optional) {
                    if (std::find(removed.begin(), removed.end(), b.id) == removed.end()) removed.push_back(b.id);
                    continue;
                }
                const ObjectDef* other = defs_.at(b.id);
                return "In the way: " + (other->displayName.empty() ? other->name : other->displayName) + ".";
            }
        }
    return {};
}

bool MetroLayout::addTrack(Plan& plan, Kind kind, int nx, int nz, int height, std::uint8_t connections, std::uint32_t parent,
                           std::unordered_map<std::uint64_t, std::size_t>& atNode, std::unordered_set<std::uint32_t>& replaced) const {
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
        replaced.insert(n->id);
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
        int h = city_.map.cell(cx, cz).height + 0x200;
        if (const auto it = blocks_.find(cz * city_.map.width + cx); it != blocks_.end())
            for (const Block& b : it->second)
                if (!b.optional && !b.subway) h = std::max(h, (b.high + 0x100 + 0x40) & ~0x7F);
        return h;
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
    }
    finish(result, replaced);
    return result;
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
    std::unordered_set<std::uint32_t> replaced;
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
        if (!addTrack(plan, *kind, station.x + u, station.z + v, station.height + static_cast<int>(c.y) * 256, connections, kNone, atNode, replaced))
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
    for (const std::uint32_t id : replaced) plan.removed.push_back(id);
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

void MetroLayout::finish(Plan& plan, const std::unordered_set<std::uint32_t>& replaced, bool check) const {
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
    std::vector<Piece> kept;
    std::vector<std::uint32_t> at(plan.pieces.size(), kNone); // where each goes in `kept`
    for (std::size_t i = 0; i < plan.pieces.size(); ++i) {
        const Piece& p = plan.pieces[i];
        const std::string why = check ? blocked(p, replaced, plan.removed) : std::string();
        if (!why.empty()) {
            if (p.def->optional) continue;
            if (plan.refusal.empty()) plan.refusal = why;
        }
        at[i] = static_cast<std::uint32_t>(kept.size());
        kept.push_back(p);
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

std::uint32_t MetroLayout::rootOf(std::uint32_t id) const {
    for (auto it = parents_.find(id); it != parents_.end() && part(id) && defOf(it->second); it = parents_.find(id)) id = it->second;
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
    std::vector<std::uint32_t> open{rootOf(id)};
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
        left.erase(at->second);
        const Node& node = nodes_.at(at->second);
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
        if (p.def->type == "GRID_ITEM_MARKER") continue; // as the map's markers: nothing in the way
        addBlocks(id, *p.def, p.rotation, p.x, p.z, p.height);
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
