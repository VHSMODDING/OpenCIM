// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/MapPicture.h"

#include "sim/Simulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace ocim::mappicture {

namespace {

float flat2(Vec3 a, Vec3 b) { return (a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z); }

/// FUN_10074f70: from `a` towards `b` by t/256, channel by channel.
std::uint32_t mix(std::uint32_t a, std::uint32_t b, int t) {
    std::uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const int ca = static_cast<int>(a >> shift & 0xFF), cb = static_cast<int>(b >> shift & 0xFF);
        out |= static_cast<std::uint32_t>((ca + ((cb - ca) * t >> 8)) & 0xFF) << shift;
    }
    return out;
}

/// What each pixel covers, as FUN_100b6240 counts it.
struct Pixel {
    std::uint8_t lines = 0;                ///< ways of lines through it
    std::array<std::uint8_t, 5> kinds{};  ///< of them, by kind: bus, tram, metro, boat, helicopter
    std::uint8_t fields = 0, trees = 0, water = 0, sand = 0, built = 0, ways = 0, valued = 0;
    std::uint16_t value = 0;
};

/// Cars on each cell of the map, by where their front is.
std::vector<std::uint16_t> carsByCell(const City& city, const Simulation& sim) {
    const GridMap& m = city.map;
    std::vector<std::uint16_t> cars(std::size_t(m.width) * m.depth, 0);
    const auto& segments = sim.network().segments();
    for (const Traffic::Car& c : sim.traffic().cars()) {
        if (c.at >= c.path.size() || c.path[c.at] >= segments.size()) continue;
        const auto& s = segments[c.path[c.at]];
        const float t = s.length > 0 ? std::clamp(c.s / s.length, 0.0f, 1.0f) : 0;
        const Vec3 p = s.from + (s.to - s.from) * t;
        const auto x = static_cast<long>(p.x / m.cellSize), z = static_cast<long>(p.z / m.cellSize);
        if (x >= 0 && z >= 0 && x < static_cast<long>(m.width) && z < static_cast<long>(m.depth)) {
            auto& n = cars[std::size_t(z) * m.width + std::size_t(x)];
            if (n < 0xFFFF) ++n;
        }
    }
    return cars;
}

class Values {
public:
    Values(const City& city, const Simulation& sim, std::uint32_t mode, const std::vector<std::pair<int, Vec3>>& planned = {})
        : city_(city), sim_(sim), mode_(mode) {
        if ((mode & kModeMask) == kTraffic) cars_ = carsByCell(city, sim);
        if ((mode & kModeMask) == kCatchment) {
            // ui.script: (type of stop + 1) << 12. The stops of that kind and their reach.
            const int way = static_cast<int>(mode >> 12 & 7) - 1;
            const auto& sites = sim.transit().sites();
            const auto& stops = sim.transit().stops();
            for (std::size_t i = 0; i < stops.size() && i < sites.size(); ++i)
                if (stops[i].built && !sites[i].removed && static_cast<int>(sites[i].way) == way) stops_.push_back(sites[i].position);
            for (const auto& [kind, position] : planned)
                if (kind == way || kind < 0) stops_.push_back(position);
            reach_ = Transit::catchment(way);
        }
    }

    int operator()(const Placement& p, std::uint32_t placement, const Footprint& f) const {
        const int type = itemType(p.def->type);
        const unsigned group = mode_ >> 12 & 7; // 0: all citizens, else kind + 1
        const int area = std::max(1, f.width * f.length);
        const Places& places = p.def->places;
        const auto capped = [](long v) { return static_cast<int>(std::min(255L, v)); };
        const auto barred = [&] { return group != 0 && (places.barred >> (group - 1) & 1); };
        switch (mode_ & kModeMask) {
        case kHomes:
        case kWorkplaces: {
            if (type != 20) return -1;
            const auto& count = (mode_ & kModeMask) == kHomes ? places.homes : places.works;
            long n = 0;
            if (group == 0) {
                for (const std::uint16_t c : count) n += c;
            } else {
                n = count[group - 1];
            }
            return capped((n << 10) / area);
        }
        case kShopping:
        case kLeisure:
        case kGovernment: {
            if (type != 20 || barred()) return -1;
            const std::uint32_t m = mode_ & kModeMask;
            const Visit v = m == kShopping ? Visit::Shopping : m == kLeisure ? Visit::Leisure : Visit::Government;
            return capped((static_cast<long>(places.visitors(v)) << (m == kGovernment ? 10 : 11)) / area);
        }
        case kTraffic: {
            // Roads, rails and tracks. The engine keeps a count of the traffic in
            // each of them; here, the cars on its cells now (assumed).
            if (type < 2 || type >= 16) return -1;
            long cars = 0;
            for (int z = f.z; z < f.z + f.length; ++z)
                for (int x = f.x; x < f.x + f.width; ++x)
                    if (x >= 0 && z >= 0 && x < static_cast<int>(city_.map.width) && z < static_cast<int>(city_.map.depth))
                        cars += cars_[std::size_t(z) * city_.map.width + std::size_t(x)];
            const long u = std::min(255L, cars);
            const long size = std::max(4, f.width) * std::max(4, f.length);
            const long v = u < 0x20 ? (u << 10) / size : (((u >> 1) + 0x70) << 8) / size;
            return 255 - capped(v);
        }
        case kCatchment: {
            // The best of the stops of the kind: how far inside its reach the
            // building's middle is, against a quarter of the building's size.
            if (type != 20) return -1;
            const float cell = city_.map.cellSize;
            const Vec3 middle{(static_cast<float>(f.x) + static_cast<float>(f.width / 2)) * cell, 0,
                              (static_cast<float>(f.z) + static_cast<float>(f.length / 2)) * cell};
            float best = 0;
            for (const Vec3& s : stops_) {
                const float d2 = flat2(s, middle);
                if (d2 < reach_ * reach_) best = std::max(best, reach_ - std::sqrt(d2));
            }
            const float v = best * 255.0f / (static_cast<float>(f.width + f.length) * cell * 0.25f);
            return static_cast<int>(std::clamp(v, 0.0f, 255.0f));
        }
        case kPopularity:
            if (type != 20) return -1;
            return static_cast<int>(sim_.citizens().popularity(placement) << 4);
        default:
            return -1;
        }
    }

private:
    const City& city_;
    const Simulation& sim_;
    std::uint32_t mode_;
    std::vector<std::uint16_t> cars_;
    std::vector<Vec3> stops_;
    float reach_ = 100;
};

/// Is the map's object still there? Visits the city's placements that stand.
template <typename F>
void eachStanding(const City& city, const Simulation& sim, F f) {
    for (std::uint32_t i = 0; i < city.placements.size(); ++i) {
        const Placement& p = city.placements[i];
        if (!p.def) continue;
        const auto now = sim.standing(p.item);
        if (!now || now->def != p.def) continue;
        f(p, i);
    }
}

} // namespace

int itemType(const std::string& type) {
    static const std::unordered_map<std::string, int> types{
        {"GRID_ITEM_ALLEY", 1},          {"GRID_ITEM_SMALL_ROAD", 2},      {"GRID_ITEM_GROUND_RAMP", 3},  {"GRID_ITEM_ELEVATED_RAMP", 4},
        {"GRID_ITEM_LARGE_ROAD", 5},     {"GRID_ITEM_AVENUE_ROAD", 6},     {"GRID_ITEM_EXPRESS_ROAD", 7}, {"GRID_ITEM_SINGLE_TRACK", 8},
        {"GRID_ITEM_DOUBLE_TRACK", 9},   {"GRID_ITEM_SMALL_TRAM", 10},     {"GRID_ITEM_LARGE_TRAM", 11},  {"GRID_ITEM_AVENUE_TRAM", 12},
        {"GRID_ITEM_GROUND_METRO", 13},  {"GRID_ITEM_SUBWAY_METRO", 14},   {"GRID_ITEM_ELEVATED_METRO", 15}, {"GRID_ITEM_METRO_STATION", 16},
        {"GRID_ITEM_DOCK", 17},          {"GRID_ITEM_HELIPORT", 18},       {"GRID_ITEM_TREE", 19},        {"GRID_ITEM_BUILDING", 20},
        {"GRID_ITEM_MARKER", 21},        {"GRID_ITEM_SPAWNPOINT", 22},     {"GRID_ITEM_TIMER", 23},
    };
    const auto it = types.find(type);
    return it == types.end() ? 0 : it->second;
}

Footprint footprint(const Placement& p, float cellSize) {
    const GridMap::Item item = itemOf(p, cellSize);
    Footprint f;
    f.x = item.x;
    f.z = item.z;
    if (p.def->generatedDiagonal) {
        f.width = f.length = p.def->width + p.def->length;
    } else {
        const bool swap = item.rotation & 1;
        f.width = std::max(1, swap ? p.def->length : p.def->width);
        f.length = std::max(1, swap ? p.def->width : p.def->length);
    }
    return f;
}

std::uint32_t ramp(int value) {
    // Red to yellow below 128, yellow to green above.
    return value < 0x80 ? mix(0xFFFF0000, 0xFFFFFF00, value * 2) : mix(0xFFFFFF00, 0xFF00FF00, value * 2 - 0x100);
}

std::vector<int> dataValues(const City& city, const Simulation& sim, std::uint32_t mode) {
    std::vector<int> values(city.placements.size(), -1);
    if (!(mode & kModeMask)) return values;
    const Values value(city, sim, mode);
    eachStanding(city, sim, [&](const Placement& p, std::uint32_t i) { values[i] = value(p, i, footprint(p, city.map.cellSize)); });
    return values;
}

std::vector<std::pair<std::uint32_t, std::uint32_t>> overlay(const City& city, const Simulation& sim, std::uint32_t mode,
                                                             const std::vector<std::pair<int, Vec3>>& planned) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    std::vector<int> values(city.placements.size(), -1);
    if (mode & kModeMask) {
        const Values value(city, sim, mode, planned);
        eachStanding(city, sim, [&](const Placement& p, std::uint32_t i) { values[i] = value(p, i, footprint(p, city.map.cellSize)); });
    }
    for (std::uint32_t i = 0; i < values.size(); ++i)
        if (values[i] >= 0) out.emplace_back(city.placements[i].item, (ramp(values[i]) & 0x40FFFFFF));
    return out;
}

std::vector<std::uint32_t> draw(const City& city, const Simulation& sim, std::uint32_t mode) {
    const GridMap& m = city.map;
    std::vector<Pixel> pixels(std::size_t(kSize) * kSize);
    std::vector<std::uint32_t> out(pixels.size(), 0);
    if (m.width == 0 || m.depth == 0) return out;
    const auto px = [&](long x) { return static_cast<int>(x * kSize / static_cast<long>(m.width)); };
    const auto pz = [&](long z) { return static_cast<int>(z * kSize / static_cast<long>(m.depth)); };
    const auto at = [&](long x, long z) -> Pixel& { return pixels[std::size_t(pz(z)) * kSize + std::size_t(px(x))]; };
    const auto inside = [&](long x, long z) { return x >= 0 && z >= 0 && x < static_cast<long>(m.width) && z < static_cast<long>(m.depth); };

    // The ground: water first, then fields, the 0x40 surface, yards.
    for (std::uint32_t z = 0; z < m.depth; ++z)
        for (std::uint32_t x = 0; x < m.width; ++x) {
            const std::uint16_t a = m.cell(x, z).attributes;
            Pixel& p = at(x, z);
            if (a & 0x2000) ++p.water;
            else if (a & 0x20) ++p.fields;
            else if (a & 0x40) ++p.sand;
            else if (a & 0x08) ++p.built;
        }

    // The objects: trees over 5 x 5 cells around them, buildings, then roads,
    // rails and the other ways; and the value of each in a data mode.
    const Values value(city, sim, mode);
    const bool data = mode & kModeMask;
    const auto object = [&](const Placement& p, std::uint32_t placement) {
        const int type = itemType(p.def->type);
        const Footprint f = footprint(p, m.cellSize);
        const int v = data && placement != 0xFFFFFFFF ? value(p, placement, f) : -1;
        if (type == 19) {
            for (long z = std::max(0, f.z - 2); z <= std::min<long>(m.depth - 1, f.z + 2); ++z)
                for (long x = std::max(0, f.x - 2); x <= std::min<long>(m.width - 1, f.x + 2); ++x) ++at(x, z).trees;
            return;
        }
        if (type >= 19 && type != 20 && v < 0) return;
        for (long z = f.z; z < f.z + f.length; ++z)
            for (long x = f.x; x < f.x + f.width; ++x) {
                if (!inside(x, z)) continue;
                Pixel& q = at(x, z);
                if (type < 19) ++q.ways;
                if (type == 20) ++q.built;
                if (v >= 0) {
                    q.value = static_cast<std::uint16_t>(q.value + v);
                    ++q.valued;
                }
            }
    };
    eachStanding(city, sim, object);
    for (const Simulation::Thing t : sim.builtThings())
        if (const auto p = sim.standing(t); p && p->def) object(*p, 0xFFFFFFFF);

    // The ways of the lines, sampled a cell apart, counted by kind.
    const auto& segments = sim.network().segments();
    const auto& sites = sim.transit().sites();
    for (const Transit::Line& line : sim.transit().lines()) {
        const std::size_t kind = static_cast<std::size_t>(std::clamp(line.transport, 0, 4));
        std::vector<Vec3> points;
        for (std::size_t i = 0; i < line.stops.size(); ++i) {
            if (line.stops[i] < sites.size()) points.push_back(sites[line.stops[i]].position);
            if (i < line.hops.size())
                for (const std::uint32_t s : line.hops[i].route)
                    if (s < segments.size()) points.push_back(segments[s].to);
        }
        int lastX = -1, lastZ = -1;
        for (std::size_t i = 1; i < points.size(); ++i) {
            const Vec3 a = points[i - 1], b = points[i];
            const int steps = std::max(1, static_cast<int>(std::sqrt(flat2(a, b)) / m.cellSize));
            for (int s = 0; s <= steps; ++s) {
                const Vec3 q = a + (b - a) * (static_cast<float>(s) / static_cast<float>(steps));
                const long cx = static_cast<long>(q.x / m.cellSize), cz = static_cast<long>(q.z / m.cellSize);
                if (!inside(cx, cz) || (px(cx) == lastX && pz(cz) == lastZ)) continue;
                lastX = px(cx);
                lastZ = pz(cz);
                Pixel& p = at(cx, cz);
                ++p.lines;
                ++p.kinds[kind];
            }
        }
    }

    // FUN_100b71f0: the colours. Coverage counts are brought to 0..255 by the
    // number of cells in a pixel; the noise is the C library's generator from 0.
    const long perPixel = std::max(1L, (static_cast<long>(m.depth) / kSize) * (static_cast<long>(m.width) / kSize));
    const long k = 0x10000 / perPixel;
    const auto cover = [&](std::uint8_t n, int shift) { return static_cast<int>(std::min(255L, (n * k) >> shift)); };
    constexpr std::array<std::uint32_t, 5> kKinds{0xFF4040FF, 0xFFFF0000, 0xFF00FF00, 0xFFFFFF00, 0xFFFF00FF};
    std::int32_t seed = 0;
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            const Pixel& p = pixels[std::size_t(y) * kSize + std::size_t(x)];
            seed = static_cast<std::int32_t>(static_cast<std::uint32_t>(seed) * 0x343FDu + 0x269EC3u);
            const int noise = seed >> 16 & 0xFF;
            std::uint32_t c = mix(0xD0495226, 0xD0414C20, noise);
            if (p.fields) c = mix(c, mix(0xD070601A, 0xD0605010, noise), cover(p.fields, 8));
            if (p.trees) c = mix(c, 0xD0202C0A, cover(p.trees, 9));
            if (p.sand) c = mix(c, 0xFF92491C, cover(p.sand, 8));
            if (p.water) c = mix(c, 0xD0295383, cover(p.water, 8));
            if (p.built) c = mix(c, 0xFF42391C, cover(p.built, 8));
            if (p.ways) c = mix(c, 0xFF605D58, cover(p.ways, 8));
            if (p.valued) c = ramp(p.value / p.valued);
            const auto lineAt = [&](int dx, int dy) { return pixels[std::size_t(y + dy) * kSize + std::size_t(x + dx)].lines != 0; };
            if ((x > 0 && lineAt(-1, 0)) || (y > 0 && lineAt(0, -1)) || (x < kSize - 1 && lineAt(1, 0)) || (y < kSize - 1 && lineAt(0, 1))) c = 0xFF000000;
            if (p.lines)
                for (std::size_t i = 0; i < kKinds.size(); ++i)
                    if (p.kinds[i]) {
                        c = kKinds[i];
                        break;
                    }
            // ARGB to the bytes R, G, B, A.
            out[std::size_t(y) * kSize + std::size_t(x)] = (c & 0xFF00FF00) | (c >> 16 & 0xFF) | (c & 0xFF) << 16;
        }
    return out;
}

} // namespace ocim::mappicture
