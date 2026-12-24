// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/GridMap.h"
#include "formats/AccidentsCodec.h"
#include "formats/ServicesCodec.h"
#include "formats/WorldCodec.h"
#include "formats/WalkerCodec.h"
#include "formats/PassengerCodec.h"
#include <unordered_set>
#include "formats/VehicleMotionCodec.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace ocim {
namespace {

std::vector<std::string> splitNames(ByteView data, std::uint32_t count) {
    std::vector<std::string> names;
    ByteReader r(data);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::string s;
        while (const char c = static_cast<char>(r.u8())) s += c;
        names.push_back(std::move(s));
    }
    return names;
}

/// Strings here are padded with NULs so that each starts on a 4-byte boundary.
std::vector<std::string> splitLabels(ByteView data) {
    std::vector<std::string> labels;
    ByteReader r(data);
    while (!r.atEnd()) {
        std::string s;
        while (const char c = static_cast<char>(r.u8())) s += c;
        r.skip((4 - r.pos() % 4) % 4);
        labels.push_back(std::move(s));
    }
    return labels;
}

void parseItems(GridMap& map, ByteReader r) {
    const std::uint32_t nameCount = r.u32();
    const std::uint32_t itemCount = r.u32();
    while (!r.atEnd()) {
        const std::uint32_t type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type == 0x07020100) {
            map.names = splitNames(c.view(c.remaining()), nameCount);
        } else if (type == 0x07020210) {
            if (c.remaining() != std::uint64_t(itemCount) * 16) throw FormatError("grid: item table size mismatch");
            map.items.resize(itemCount);
            for (std::size_t i = 0; i < map.items.size(); ++i) {
                GridMap::Item& item = map.items[i];
                const std::uint16_t packed = c.u16();
                item.name = packed & 0x3FFF;
                item.rotation = static_cast<std::uint8_t>(packed >> 14);
                item.x = c.u16();
                item.height = c.i16();
                item.z = c.u16();
                item.parent = c.u32();
                item.flags = c.u32();
                if (item.name >= nameCount) throw FormatError("grid: item refers to an unknown name");
                if (item.parent > i) throw FormatError("grid: item refers to a later parent");
            }
        } else if (type == 0x07020310) {
            map.labels = splitLabels(c.view(c.remaining()));
        } else if (type == 0x07020300) {
            // Older layout, on 7 scenario maps: one label per item, not padded.
            map.labels = splitNames(c.view(c.remaining()), itemCount);
        }
    }
    if (map.names.size() != nameCount || map.items.size() != itemCount) throw FormatError("grid: incomplete item section");
}

void parseNativeVehicles(GridMap& map, ByteReader r) {
    const auto nameCount = r.u32(), count = r.u32();
    if (!count) return;
    if (count > r.remaining() / 96) throw FormatError("grid: truncated native vehicle table");
    std::vector<std::string> names;
    map.nativeVehicles.reserve(count);
    while (!r.atEnd()) {
        const auto type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type == 0x07040100) names = splitNames(c.view(c.remaining()), nameCount);
        if (type != 0x07040200) continue;
        if (c.remaining() < 88) throw FormatError("grid: truncated native vehicle");
        const auto model = c.u16();
        if (model >= names.size()) throw FormatError("grid: unknown native vehicle model");
        GridMap::NativeVehicle vehicle;
        vehicle.model = names[model];
        c.skip(10); vehicle.distance = static_cast<float>(std::bit_cast<std::int32_t>(c.u32())) / 65536.0f;
        vehicle.nextUnit = c.u32(); vehicle.leader = c.u32(); vehicle.speed = c.f32();
        if (vehicle.nextUnit > count || vehicle.leader > count) throw FormatError("grid: invalid native vehicle composition");
        c.skip(40); vehicle.current = c.u32(); vehicle.next = c.u32();
        c.skip(12);
        if (!std::isfinite(vehicle.speed) || vehicle.speed < 0) throw FormatError("grid: invalid native vehicle speed");
        bool ended = false;
        while (c.remaining() >= 4) {
            const auto segment = c.u32();
            if (segment == 0x07030100) { ended = true; break; }
            if (segment == 0x07030200) {
                ByteReader flight(c.view(c.u32()));
                if (flight.remaining() != 84) throw FormatError("grid: invalid native flight segment");
                flight.skip(12);
                GridMap::NativeVehicle::FlightSegment leg;
                const auto position = [&]() {
                    const Vec3 p{flight.f32(), flight.f32(), flight.f32()};
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) throw FormatError("grid: invalid flight position");
                    return p;
                };
                const auto direction = [&]() {
                    const float x = -flight.f32(), y = -flight.f32(), z = -flight.f32(), w = flight.f32();
                    const Vec3 tangent{-2 * (x * z + y * w), -2 * (y * z - x * w), 2 * (x * x + y * y) - 1};
                    if (!std::isfinite(tangent.x) || !std::isfinite(tangent.y) || !std::isfinite(tangent.z)) throw FormatError("grid: invalid flight orientation");
                    return normalize(tangent);
                };
                leg.from = position(); leg.fromTangent = direction();
                leg.to = position(); leg.toTangent = direction();
                leg.length = flight.f32(); leg.speedLimit = flight.f32();
                if (!std::isfinite(leg.length) || leg.length <= 0 || !std::isfinite(leg.speedLimit) || leg.speedLimit <= 0)
                    throw FormatError("grid: invalid native flight segment speed or length");
                vehicle.flight.push_back(leg);
                continue;
            }
            vehicle.routeAhead.push_back(segment);
        }
        if (!ended) throw FormatError("grid: truncated native vehicle route");
        map.nativeVehicles.push_back(std::move(vehicle));
    }
    if (map.nativeVehicles.size() != count) throw FormatError("grid: native vehicle count mismatch");
}

void parseNativeWalkers(GridMap& map, ByteReader r) {
    const auto nameCount = r.u32(), count = r.u32();
    if (!count) return;
    if (count > r.remaining() / 84) throw FormatError("grid: truncated native walker table");
    std::vector<std::string> names;
    map.nativeWalkers.reserve(count);
    while (!r.atEnd()) {
        const auto type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type == 0x07050100) names = splitNames(c.view(c.remaining()), nameCount);
        if (type != 0x07050200) continue;
        if (c.remaining() < 76) throw FormatError("grid: truncated native walker");
        const auto model = c.u16();
        if (model >= names.size()) throw FormatError("grid: unknown native walker model");
        c.skip(34);
        const auto x = std::bit_cast<std::int32_t>(c.u32());
        const auto height = std::bit_cast<std::int32_t>(c.u32());
        const auto z = std::bit_cast<std::int32_t>(c.u32());
        GridMap::NativeWalker walker;
        walker.model = names[model];
        walker.position = {c.f32(), c.f32(), c.f32()};
        c.skip(12); walker.yaw = -c.f32();
        if (!std::isfinite(walker.position.x) || !std::isfinite(walker.position.y) ||
            !std::isfinite(walker.position.z) || !std::isfinite(walker.yaw))
            throw FormatError("grid: invalid native walker pose");
        walker.position.x += static_cast<float>(map.width) * map.cellSize * 0.5f;
        walker.position.z += static_cast<float>(map.depth) * map.cellSize * 0.5f;
        if (c.remaining() >= 12) {
            c.skip(4); // original motion flags
            while (c.remaining() >= 8) {
                const auto child = c.u32();
                ByteReader path(c.view(c.u32()));
                if (child != 0x07030100) continue;
                const auto steps = path.u32(), codes = path.u32();
                path.skip(4); // original path cost
                const auto cursor = path.u32();
                path.skip(4); // original path flags
                if (codes > path.remaining() * 2 || steps > std::uint64_t(codes) * 9 ||
                    cursor > std::uint64_t(codes) * 8)
                    throw FormatError("grid: invalid native walking route");
                const auto packed = path.view(path.remaining());
                std::vector<std::uint8_t> directions;
                std::uint32_t expanded = 0;
                std::uint8_t direction = 0;
                for (std::uint32_t i = 0; i < codes; ++i) {
                    const auto code = (packed[i / 2] >> ((i % 2) * 4)) & 15;
                    const unsigned repeat = code < 8 ? 1 : code - 7;
                    if (code < 8) direction = static_cast<std::uint8_t>(code);
                    else if (!i) throw FormatError("grid: native walking route starts with a repeat");
                    expanded += repeat;
                    if (i < cursor / 8) continue;
                    unsigned remaining = repeat;
                    if (i == cursor / 8 && cursor % 8) {
                        remaining = 8 - cursor % 8;
                        if (code < 8 || remaining > repeat)
                            throw FormatError("grid: invalid native walking repeat cursor");
                    }
                    directions.insert(directions.end(), remaining, direction);
                }
                if (expanded != steps) throw FormatError("grid: native walking route length mismatch");
                if (!codes || x < 0 || z < 0) continue;
                if (x > static_cast<std::int32_t>(map.width * 4 + 16) ||
                    z > static_cast<std::int32_t>(map.depth * 4 + 16) || height < -32768 || height > 32767)
                    throw FormatError("grid: native walking origin outside map");
                Vec3 point{(static_cast<float>(x) + 0.5f) * map.cellSize / 4,
                           static_cast<float>(height) * map.cellSize / 256,
                           (static_cast<float>(z) + 0.5f) * map.cellSize / 4};
                constexpr int dx[]{1,0,-1,0,1,1,-1,-1}, dz[]{0,1,0,-1,1,-1,1,-1};
                walker.route.push_back(point);
                for (const auto step : directions) {
                    point.x += static_cast<float>(dx[step]) * map.cellSize / 4;
                    point.z += static_cast<float>(dz[step]) * map.cellSize / 4;
                    if (point.x < -4 * map.cellSize || point.z < -4 * map.cellSize ||
                        point.x > static_cast<float>(map.width + 4) * map.cellSize ||
                        point.z > static_cast<float>(map.depth + 4) * map.cellSize)
                        throw FormatError("grid: native walking route outside map");
                    // The stream stores planar steps, not subsequent heights.
                    // Keep the recorded first target's height and use terrain
                    // interpolation for the rest until layered paths are known.
                    if (map.cells.size() == std::size_t(map.width) * map.depth) {
                        const float gx = std::clamp(point.x / map.cellSize, 0.0f, static_cast<float>(map.width - 1));
                        const float gz = std::clamp(point.z / map.cellSize, 0.0f, static_cast<float>(map.depth - 1));
                        const auto ix = static_cast<std::uint32_t>(gx), iz = static_cast<std::uint32_t>(gz);
                        const float fx = gx - static_cast<float>(ix), fz = gz - static_cast<float>(iz);
                        const auto h = [&](unsigned xx, unsigned zz) {
                            return static_cast<float>(map.cell(std::min(ix + xx, map.width - 1), std::min(iz + zz, map.depth - 1)).height);
                        };
                        point.y = ((h(0,0) * (1-fx) + h(1,0) * fx) * (1-fz) +
                                   (h(0,1) * (1-fx) + h(1,1) * fx) * fz) * map.cellSize / 256;
                    }
                    walker.route.push_back(point);
                }
                std::reverse(walker.route.begin(), walker.route.end());
            }
        }
        map.nativeWalkers.push_back(std::move(walker));
    }
    if (map.nativeWalkers.size() != count) throw FormatError("grid: native walker count mismatch");
}

void parseNativeCitizens(GridMap& map, ByteReader r) {
    map.citizens = r.u32();
    // Some older maps only provide a population count.
    if (!map.citizens || r.remaining() < 35 * 4) return;
    r.skip(35 * 4);
    if (map.citizens > r.remaining() / 72) throw FormatError("grid: truncated native citizen table");
    map.nativeCitizens.reserve(map.citizens);
    std::unordered_set<std::uint32_t> ids;
    const auto item = [](std::uint32_t reference) { return reference ? reference - 1 : 0xffffffffu; };
    while (!r.atEnd()) {
        const auto type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type != 0x07070100) continue;
        if (c.remaining() < 64) throw FormatError("grid: truncated native citizen");
        GridMap::NativeCitizen citizen;
        citizen.flags = c.u32(); citizen.id = c.u32();
        citizen.plan = c.u32(); c.skip(4); citizen.timer = c.u32(); citizen.waited = c.u32();
        citizen.walker = c.u32(); citizen.vehicle = c.u32();
        citizen.waitingStop = c.u32(); citizen.lineVehicle = c.u32();
        citizen.home = item(c.u32()); citizen.work = item(c.u32());
        citizen.start = item(c.u32()); citizen.target = item(c.u32());
        citizen.characterChoice = c.u32(); citizen.ownedChoice = c.u32();
        if (c.remaining() >= 8 && (citizen.flags & 0xf0) == 0x30) {
            const auto routeType = c.u32();
            ByteReader route(c.view(c.u32()));
            if (routeType == 0x07061000) {
                route.skip(4); // original route cost
                const auto count = route.u32();
                citizen.routeCursor = route.u32();
                if (count > route.remaining() / 4 || citizen.routeCursor > count) throw FormatError("grid: invalid native passenger route");
                for (std::uint32_t i = 0; i < count; ++i) citizen.routeStops.push_back(route.u32());
            }
        }
        if ((citizen.flags & 7) >= 7 || !ids.insert(citizen.id).second)
            throw FormatError("grid: invalid native citizen identity");
        map.nativeCitizens.push_back(citizen);
    }
    if (map.nativeCitizens.size() != map.citizens) throw FormatError("grid: native citizen count mismatch");
}

GridMap::SavedLine parseLine(ByteReader r, const std::vector<std::string>& names, std::size_t itemCount) {
    GridMap::SavedLine line;
    r.skip(4); // unknown
    line.type = r.u32();
    r.skip(16); // unknown, vehicles, stops, average wait
    line.ticket = r.f32();
    line.nativeHistory.carried = r.u32(); // verified sum of vehicle passenger counts
    line.active = r.u32() != 0;
    while (!r.atEnd()) {
        const std::uint32_t type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type == 0x4f435301) { // OpenCiM line service hours, version 1
            if (c.u32() != 1) continue;
            const auto start = c.u32(), end = c.u32();
            if (start >= 1440 || end >= 1440) throw FormatError("grid: invalid service hours");
            line.serviceStart = static_cast<int>(start);
            line.serviceEnd = static_cast<int>(end);
        } else if(type==0x4f435302) {
            if(c.u32()!=1) continue;
            GridMap::SavedLine::History history;
            const auto flags=c.u32();
            if(flags&~7u) throw FormatError("grid: invalid line history");
            history.closed=flags&1; history.serviceOpen=flags&2; history.customTicket=flags&4;
            if(history.customTicket && (!std::isfinite(line.ticket) || line.ticket<0)) throw FormatError("grid: invalid line ticket");
            const auto u64=[&]() { const auto low=c.u32(); return std::uint64_t(low)|(std::uint64_t(c.u32())<<32); };
            const auto f64=[&]() { const auto value=std::bit_cast<double>(u64()); if(!std::isfinite(value) || value<0) throw FormatError("grid: invalid line waiting time"); return value; };
            history.carried=u64(); history.changed=u64(); history.waited=f64();
            const auto n=c.u32();
            if(n>c.remaining()/20) throw FormatError("grid: invalid line history stops");
            for(std::uint32_t i=0;i<n;++i) {
                GridMap::SavedLine::History::Use use;
                use.item=c.u32(); use.carried=u64(); use.waited=f64();
                if(use.item>=itemCount) throw FormatError("grid: invalid line history stop");
                history.use.push_back(use);
            }
            line.history=std::move(history);
        } else if (type == 0x07060220) {
            const std::uint32_t item = c.u32(); // counted from 1
            if (!item || item > itemCount) throw FormatError("grid: a line stops at an unknown item");
            line.stops.push_back(item - 1);
            if (c.remaining() >= 16) {
                c.skip(8); // unknown, seconds since last visit
                const auto carried = c.u32(), waited = c.u32();
                line.nativeHistory.use.push_back({item - 1, carried, static_cast<double>(waited)});
                line.nativeHistory.waited += waited;
            }
        } else if (type == 0x07060210) {
            GridMap::SavedLine::Vehicle v;
            v.nativeVehicle = c.u32();
            if (const std::uint32_t last = c.u32()) v.lastStop = last - 1;
            v.nativeNextStop = c.u32(); v.nativeStandingStop = c.u32(); v.nativeTimer = c.f32();
            c.skip(20);
            v.attractiveness = c.f32();
            v.distance = c.f32();
            const std::uint32_t units = c.u32();
            c.skip(4); v.nativeCarried = c.u32();
            for (std::uint32_t i = 0; i < units; ++i) {
                const std::uint32_t name = c.u32() & 0xFFFF; // the last wagon of some trains is marked as turned round
                if (name >= names.size()) throw FormatError("grid: a line uses an unknown vehicle");
                v.units.push_back(names[name]);
            }
            // Optional OpenCiM vehicle history; original vehicle records may
            // contain unrelated trailing state and retain their old handling.
            while (c.remaining() >= 8) {
                const auto extension=c.u32();
                if(extension!=0x4f435602 && extension!=0x4f435603) break;
                ByteReader state(c.view(c.u32()));
                if(extension==0x4f435603) {
                    ByteReader version=state;
                    if(const auto known=version.u32(); known==1 || known==2) v.motion=readVehicleMotion(state);
                    continue;
                }
                if (state.u32() != 1) continue;
                {
                    const auto u64 = [&]() { const auto lo = state.u32(); return std::uint64_t(lo) | (std::uint64_t(state.u32()) << 32); };
                    const auto f64 = [&]() { return std::bit_cast<double>(u64()); };
                    VehicleHistory h;
                    h.condition = state.f32(); h.metres = f64(); h.carried = static_cast<std::size_t>(u64());
                    h.earned = std::bit_cast<std::int64_t>(u64()); h.earnedLastMonth = std::bit_cast<std::int64_t>(u64());
                    const auto failures = state.u32();
                    if (failures > 0x7fffffff) throw FormatError("grid: invalid vehicle breakdown count");
                    h.breakdowns = static_cast<int>(failures); h.upkeep = state.f32();
                    h.monthStart = f64(); h.worn = f64();
                    if (!std::isfinite(h.condition) || h.condition < 0 || h.condition > 1 ||
                        !std::isfinite(h.metres) || h.metres < 0 || !std::isfinite(h.upkeep) || h.upkeep < -1 || h.upkeep > 100 ||
                        !std::isfinite(h.monthStart) || h.monthStart < 0 || !std::isfinite(h.worn) || h.worn < -1)
                        throw FormatError("grid: invalid vehicle history");
                    v.history = h;
                }
            }
            line.vehicles.push_back(std::move(v));
        }
    }
    for (auto& v : line.vehicles)
        if (v.lastStop >= line.stops.size()) v.lastStop = 0;
    return line;
}

void parseLines(GridMap& map, ByteReader r) {
    const std::uint32_t nameCount = r.u32();
    r.skip(12); // number of lines, vehicles and stops
    std::vector<std::string> names;
    while (!r.atEnd()) {
        const std::uint32_t type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type == 0x07060100) names = splitNames(c.view(c.remaining()), nameCount);
        else if (type == 0x07060200) map.lines.push_back(parseLine(c, names, map.items.size()));
    }
}

class Writer {
public:
    Bytes out;
    void u8(std::uint8_t v) { out.push_back(v); }
    void u16(std::uint16_t v) { u8(static_cast<std::uint8_t>(v)), u8(static_cast<std::uint8_t>(v >> 8)); }
    void u32(std::uint32_t v) { u16(static_cast<std::uint16_t>(v)), u16(static_cast<std::uint16_t>(v >> 16)); }
    void f32(float v) {
        std::uint32_t bits;
        std::memcpy(&bits, &v, 4);
        u32(bits);
    }
    void text(const std::string& s) {
        out.insert(out.end(), s.begin(), s.end());
        u8(0);
    }
    /// Opens a chunk; close() writes its size.
    std::size_t open(std::uint32_t type) {
        u32(type);
        u32(0);
        return out.size();
    }
    void close(std::size_t body) {
        const auto size = static_cast<std::uint32_t>(out.size() - body);
        for (int i = 0; i < 4; ++i) out[body - 4 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(size >> (8 * i));
    }
};

} // namespace

std::vector<std::string> GridMap::nativeComposition(std::uint32_t head) const {
    std::vector<std::string> units;
    std::unordered_set<std::uint32_t> visited;
    while (head) {
        if (head > nativeVehicles.size() || !visited.insert(head).second) return {};
        const auto& vehicle = nativeVehicles[head - 1];
        units.push_back(vehicle.model);
        head = vehicle.nextUnit;
    }
    return units;
}

Bytes GridMap::write() const {
    Writer w;
    const std::size_t root = w.open(0x07000000);
    w.u32(width);
    w.u32(depth);
    w.f32(cellSize);
    w.u32(4);
    w.u32(kGroundLevel);
    w.u32(0);

    std::size_t c = w.open(0x07010000);
    for (const Cell& cell : cells) {
        w.u16(static_cast<std::uint16_t>(cell.height));
        w.u16(static_cast<std::uint16_t>(cell.attributes & ~0x4000u)); // the editor's brush is only shown
    }
    w.close(c);

    c = w.open(0x07020000);
    w.u32(static_cast<std::uint32_t>(names.size()));
    w.u32(static_cast<std::uint32_t>(items.size()));
    std::size_t part = w.open(0x07020100);
    for (const std::string& n : names) w.text(n);
    while (w.out.size() % 4) w.u8(0);
    w.close(part);
    part = w.open(0x07020210);
    for (const Item& item : items) {
        w.u16(static_cast<std::uint16_t>((item.name & 0x3FFF) | (item.rotation & 3) << 14));
        w.u16(item.x);
        w.u16(static_cast<std::uint16_t>(item.height));
        w.u16(item.z);
        w.u32(item.parent);
        w.u32(item.flags);
    }
    w.close(part);
    if (!labels.empty()) {
        part = w.open(0x07020310);
        for (const std::string& l : labels) {
            w.text(l);
            while (w.out.size() % 4) w.u8(0); // the chunks start on 4 bytes
        }
        w.close(part);
    }
    w.close(c);

    if (!lines.empty()) {
        // Vehicle names, then each line with its stops and vehicles (docs/formats/grid.md).
        std::vector<std::string> vehicleNames;
        const auto nameOf = [&](const std::string& n) {
            const auto it = std::find(vehicleNames.begin(), vehicleNames.end(), n);
            if (it != vehicleNames.end()) return static_cast<std::uint32_t>(it - vehicleNames.begin());
            vehicleNames.push_back(n);
            return static_cast<std::uint32_t>(vehicleNames.size() - 1);
        };
        std::size_t vehicles = 0, stops = 0;
        for (const SavedLine& l : lines) {
            vehicles += l.vehicles.size();
            stops += l.stops.size();
            for (const auto& v : l.vehicles)
                for (const std::string& u : v.units) nameOf(u);
        }
        c = w.open(0x07060000);
        w.u32(static_cast<std::uint32_t>(vehicleNames.size()));
        w.u32(static_cast<std::uint32_t>(lines.size()));
        w.u32(static_cast<std::uint32_t>(vehicles));
        w.u32(static_cast<std::uint32_t>(stops));
        part = w.open(0x07060100);
        for (const std::string& n : vehicleNames) w.text(n);
        while (w.out.size() % 4) w.u8(0);
        w.close(part);
        std::uint32_t vehicle = 0;
        for (const SavedLine& l : lines) {
            const std::size_t line = w.open(0x07060200);
            w.f32(0);
            w.u32(l.type);
            w.f32(0);
            w.u32(static_cast<std::uint32_t>(l.vehicles.size()));
            w.u32(static_cast<std::uint32_t>(l.stops.size()));
            w.f32(0);
            w.f32(l.ticket);
            w.u32(0);
            w.u32(l.active ? 1 : 0);
            if (l.serviceStart != l.serviceEnd) {
                const std::size_t hours = w.open(0x4f435301);
                w.u32(1);
                w.u32(static_cast<std::uint32_t>(l.serviceStart));
                w.u32(static_cast<std::uint32_t>(l.serviceEnd));
                w.close(hours);
            }
            if(l.history) {
                const auto chunk=w.open(0x4f435302); w.u32(1);
                const auto& h=*l.history;
                w.u32((h.closed?1u:0u)|(h.serviceOpen?2u:0u)|(h.customTicket?4u:0u));
                const auto u64=[&](std::uint64_t value) { w.u32(static_cast<std::uint32_t>(value)); w.u32(static_cast<std::uint32_t>(value>>32)); };
                u64(h.carried); u64(h.changed); u64(std::bit_cast<std::uint64_t>(h.waited));
                w.u32(static_cast<std::uint32_t>(h.use.size()));
                for(const auto& use:h.use) { w.u32(use.item); u64(use.carried); u64(std::bit_cast<std::uint64_t>(use.waited)); }
                w.close(chunk);
            }
            for (const std::uint32_t s : l.stops) {
                const std::size_t stop = w.open(0x07060220);
                w.u32(s + 1);
                for (int i = 0; i < 4; ++i) w.u32(0);
                w.close(stop);
            }
            for (const auto& v : l.vehicles) {
                const std::size_t at = w.open(0x07060210);
                w.u32(++vehicle);
                w.u32(l.stops.empty() ? 0 : v.lastStop + 1);
                for (int i = 0; i < 8; ++i) w.u32(0); // offsets 8 to 39: unknown or the running state
                w.f32(v.attractiveness);
                w.f32(v.distance);
                w.u32(static_cast<std::uint32_t>(v.units.size()));
                w.u32(0);
                w.u32(0);
                for (const std::string& u : v.units) w.u32(nameOf(u));
                if (v.history) {
                    const auto state = w.open(0x4f435602);
                    w.u32(1);
                    const auto u64 = [&](std::uint64_t bits) { w.u32(static_cast<std::uint32_t>(bits)); w.u32(static_cast<std::uint32_t>(bits >> 32)); };
                    const auto f64 = [&](double value) { u64(std::bit_cast<std::uint64_t>(value)); };
                    const auto& h = *v.history;
                    w.f32(h.condition); f64(h.metres); u64(h.carried);
                    u64(std::bit_cast<std::uint64_t>(h.earned)); u64(std::bit_cast<std::uint64_t>(h.earnedLastMonth));
                    w.u32(static_cast<std::uint32_t>(h.breakdowns)); w.f32(h.upkeep);
                    f64(h.monthStart); f64(h.worn);
                    w.close(state);
                }
                if(v.motion) writeVehicleMotion(w,*v.motion);
                w.close(at);
            }
            w.close(line);
        }
        w.close(c);
    }
    if (!citizenIdentities.empty()) {
        const bool identifiers = std::any_of(citizenIdentities.begin(), citizenIdentities.end(), [](const auto& identity) { return identity.identifier != 0xffffffffu; });
        const bool characters = std::any_of(citizenIdentities.begin(), citizenIdentities.end(), [](const auto& id) { return id.characterChoice != 0xffffffffu; });
        const auto state=w.open(0x4f435701); w.u32(characters ? 3 : identifiers ? 2 : 1);
        w.u32(static_cast<std::uint32_t>(citizenIdentities.size()));
        for(const auto& identity:citizenIdentities) {
            w.u32(identity.home); w.u32(identity.work);
            w.u8(identity.kind); w.u8(identity.duty); w.u16(0);
            if (identifiers || characters) w.u32(identity.identifier);
            if (characters) w.u32(identity.characterChoice);
        }
        w.close(state);
    }
    if(!passengers.empty()) {
        const auto state=w.open(0x4f435702); w.u32(2); w.u32(static_cast<std::uint32_t>(passengers.size()));
        for(const auto& passenger:passengers) writePassenger(w,passenger);
        w.close(state);
    }
    if(!walkers.empty()) {
        const bool routes = std::any_of(walkers.begin(), walkers.end(), [](const auto& walker) { return walker.person.nativeRoute; });
        const auto state=w.open(0x4f435703); w.u32(routes ? 3 : std::any_of(walkers.begin(), walkers.end(), [](const auto& walker) { return walker.state > 5; }) ? 2 : 1);
        w.u32(static_cast<std::uint32_t>(walkers.size()));
        for(const auto& walker:walkers) writeWalker(w,walker,routes);
        w.close(state);
    }
    if (!drivers.empty()) {
        const bool compositions = std::any_of(drivers.begin(), drivers.end(), [](const auto& driver) { return !driver.units.empty(); });
        const auto chunk=w.open(0x4f435704); w.u32(compositions ? 2 : 1); w.u32(static_cast<std::uint32_t>(drivers.size()));
        for(const auto& driver:drivers) {
            SavedPassenger trip; trip.ride=driver.trip;
            writePassenger(w,trip,1);
            for(const auto* name:{&driver.model,&driver.ownedModel}) {
                w.u32(static_cast<std::uint32_t>(name->size()));
                for(const char byte:*name) w.u8(static_cast<std::uint8_t>(byte));
            }
            if (compositions) {
                w.u32(static_cast<std::uint32_t>(driver.units.size()));
                for (const auto& unit : driver.units) {
                    w.u32(static_cast<std::uint32_t>(unit.size()));
                    for (char byte : unit) w.u8(static_cast<std::uint8_t>(byte));
                }
            }
            for(float value:{driver.tint.x,driver.tint.y,driver.tint.z}) w.f32(value);
            w.u32(driver.motion?1:0);
            if(driver.motion) writeVehicleMotion(w,*driver.motion);
        }
        w.close(chunk);
    }
    if(!citizenSchedules.empty()) {
        const auto chunk=w.open(0x4f435705); w.u32(std::any_of(citizenSchedules.begin(), citizenSchedules.end(), [](const auto& schedule) { return schedule.state > 5; }) ? 2 : 1);
        w.u32(static_cast<std::uint32_t>(citizenSchedules.size())); w.u32(citizenDrivers);
        for(const auto& schedule:citizenSchedules) {
            SavedPassenger trip; trip.ride=schedule.trip;
            writePassenger(w,trip,1);
            for(const auto* name:{&schedule.ownedModel,&schedule.vehicleModel}) {
                w.u32(static_cast<std::uint32_t>(name->size()));
                for(const char byte:*name) w.u8(static_cast<std::uint8_t>(byte));
            }
            w.f32(schedule.eagerness); w.u32(schedule.state); w.u32(schedule.parking?1:0);
            if(schedule.parking) for(const float coordinate:*schedule.parking) w.f32(coordinate);
        }
        w.close(chunk);
    }
    if(world) {
        const bool dynamic = std::any_of(world->vehicles.begin(), world->vehicles.end(), [](const auto& vehicle) { return !vehicle.dynamicRoute.empty(); });
        const auto chunk=w.open(0x4f435706); w.u32(dynamic ? 2 : 1);
        writeWorld(w,*world,dynamic); w.close(chunk);
    }
    if(strollers) {
        const bool routes = std::any_of(strollers->begin(), strollers->end(), [](const auto& stroller) { return stroller.person.nativeRoute; });
        const auto chunk=w.open(0x4f435707); w.u32(routes ? 2 : 1);
        w.u32(static_cast<std::uint32_t>(pedestrianRandomState)); w.u32(static_cast<std::uint32_t>(pedestrianRandomState>>32));
        w.u32(static_cast<std::uint32_t>(strollers->size()));
        for(const auto& stroller:*strollers) writeWalker(w,stroller,routes);
        w.close(chunk);
    }
    if(services) {
        const auto chunk=w.open(0x4f435708); w.u32(services->runtime?3:1);
        writeServices(w,*services); w.close(chunk);
    }
    if (accidents) {
        const auto chunk = w.open(0x4f43570a); w.u32(1);
        writeAccidents(w, *accidents); w.close(chunk);
    }
    if (roadAccess.has_value()) {
        const auto chunk = w.open(0x4f435709);
        w.u32(1);
        w.u32(*roadAccess ? 1 : 0);
        w.close(chunk);
    }
    if (animals) {
        const auto chunk = w.open(0x4f43570c);
        const bool routes = std::any_of(animals->begin(), animals->end(), [](const auto& animal) { return !animal.route.empty(); });
        w.u32(routes ? 3 : 2); w.u32(static_cast<std::uint32_t>(animals->size()));
        for (const auto& animal : *animals) {
            w.u32(static_cast<std::uint32_t>(animal.model.size()));
            for (const char letter : animal.model) w.u8(static_cast<std::uint8_t>(letter));
            w.f32(animal.position.x); w.f32(animal.position.y); w.f32(animal.position.z); w.f32(animal.yaw);
            for (const Vec3 point : {animal.runtime ? animal.origin : animal.position, animal.runtime ? animal.target : animal.position}) {
                w.f32(point.x); w.f32(point.y); w.f32(point.z);
            }
            w.f32(animal.pause); w.f32(animal.phase);
            w.u32(static_cast<std::uint32_t>(animal.random)); w.u32(static_cast<std::uint32_t>(animal.random >> 32));
            w.u32(animal.moving ? 1 : 0);
            if (routes) {
                w.u32(static_cast<std::uint32_t>(animal.route.size()));
                for (const auto point : animal.route) for (const float f : {point.x, point.y, point.z}) w.f32(f);
            }
        }
        w.close(chunk);
    }
    if (!waterKinds.empty()) {
        if (waterKinds.size() != cells.size()) throw FormatError("grid: water profile table size mismatch");
        const auto chunk = w.open(0x4f43570b);
        w.u32(1);
        std::uint32_t count = 0;
        for (const auto kind : waterKinds) if (kind != WaterKind::River) ++count;
        w.u32(count);
        for (std::size_t i = 0; i < waterKinds.size(); ++i) {
            if (waterKinds[i] == WaterKind::River) continue;
            if (waterKinds[i] > WaterKind::Sea) throw FormatError("grid: invalid water profile");
            w.u32(static_cast<std::uint32_t>(i));
            w.u32(static_cast<std::uint32_t>(waterKinds[i]));
        }
        w.close(chunk);
    }
    w.close(root);
    return std::move(w.out);
}

GridMap GridMap::parse(ByteView data) {
    ByteReader file(data);
    if (file.u32() != 0x07000000) throw FormatError("grid: unexpected chunk");
    ByteReader r(file.view(file.u32()));

    GridMap map;
    map.width = r.u32();
    map.depth = r.u32();
    map.cellSize = r.f32();
    if (!std::isfinite(map.cellSize) || map.cellSize <= 0 || map.cellSize > 1000)
        throw FormatError("grid: invalid cell size");
    r.skip(12); // 4, ground level (512), 0 in every known map
    if (!map.width || !map.depth || map.width > 16384 || map.depth > 16384) throw FormatError("grid: invalid size");

    while (!r.atEnd()) {
        const std::uint32_t type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type == 0x07010000) {
            const std::size_t count = std::size_t(map.width) * map.depth;
            if (c.remaining() != count * 4) throw FormatError("grid: cell table size mismatch");
            map.cells.resize(count);
            for (Cell& cell : map.cells) {
                cell.height = c.i16();
                cell.attributes = c.u16();
            }
        } else if (type == 0x07020000) {
            parseItems(map, c);
        } else if (type == 0x07040000 && c.remaining() >= 8) {
            parseNativeVehicles(map, c);
        } else if (type == 0x07050000 && c.remaining() >= 8) {
            parseNativeWalkers(map, c);
        } else if (type == 0x07060000) {
            parseLines(map, c);
        } else if (type == 0x4f43570c) {
            const auto version = c.u32();
            if (version != 1 && version != 2 && version != 3) continue;
            const auto count = c.u32();
            if (count > c.remaining() / 20) throw FormatError("grid: truncated animals");
            map.animals.emplace();
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto nameSize = c.u32();
                if (!nameSize || nameSize > 4096) throw FormatError("grid: invalid animal model");
                const auto name = c.view(nameSize);
                NativeWalker animal;
                animal.model.assign(reinterpret_cast<const char*>(name.data()), name.size());
                animal.position = {c.f32(), c.f32(), c.f32()}; animal.yaw = c.f32();
                if (version >= 2) {
                    animal.origin = {c.f32(), c.f32(), c.f32()}; animal.target = {c.f32(), c.f32(), c.f32()};
                    animal.pause = c.f32(); animal.phase = c.f32();
                    const auto low = c.u32(); animal.random = std::uint64_t(low) | (std::uint64_t(c.u32()) << 32);
                    const auto moving = c.u32();
                    if (moving > 1 || !animal.random || !std::isfinite(animal.pause) || animal.pause < 0 ||
                        !std::isfinite(animal.phase) || animal.phase < 0 ||
                        !std::isfinite(animal.origin.x) || !std::isfinite(animal.origin.y) || !std::isfinite(animal.origin.z) ||
                        !std::isfinite(animal.target.x) || !std::isfinite(animal.target.y) || !std::isfinite(animal.target.z))
                        throw FormatError("grid: invalid animal runtime");
                    animal.runtime = true; animal.moving = moving != 0;
                }
                if (version == 3) {
                    const auto points = c.u32();
                    if (points > c.remaining() / 12) throw FormatError("grid: truncated animal route");
                    for (std::uint32_t j = 0; j < points; ++j) {
                        const Vec3 point{c.f32(), c.f32(), c.f32()};
                        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
                            throw FormatError("grid: invalid animal route");
                        animal.route.push_back(point);
                    }
                }
                if (!std::isfinite(animal.position.x) || !std::isfinite(animal.position.y) ||
                    !std::isfinite(animal.position.z) || !std::isfinite(animal.yaw)) throw FormatError("grid: invalid animal pose");
                map.animals->push_back(std::move(animal));
            }
            if (!c.atEnd()) throw FormatError("grid: invalid animal table size");
        } else if (type == 0x4f43570b) {
            if (c.u32() != 1) continue;
            const auto count = c.u32();
            const std::size_t size = std::size_t(map.width) * map.depth;
            if (count > size || c.remaining() != std::size_t(count) * 8) throw FormatError("grid: invalid water profiles");
            // Written after the terrain table: never allocate a large profile
            // table from an unverified header in a truncated or damaged file.
            if (map.cells.size() != size) throw FormatError("grid: water profiles precede terrain");
            if (!count) { map.waterKinds.clear(); continue; }
            map.waterKinds.assign(size, WaterKind::River);
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto at = c.u32(), kind = c.u32();
                if (at >= size || kind < 1 || kind > 2 || map.waterKinds[at] != WaterKind::River)
                    throw FormatError("grid: invalid water profile");
                map.waterKinds[at] = static_cast<WaterKind>(kind);
            }
        } else if (type == 0x4f435709) {
            if (c.u32() != 1) continue;
            const auto enabled = c.u32();
            if (enabled > 1 || !c.atEnd()) throw FormatError("grid: invalid road access mode");
            map.roadAccess = enabled != 0;
        } else if (type == 0x4f43570a) {
            if (c.u32() == 1) map.accidents = readAccidents(c);
        } else if(type==0x4f435708) {
            const auto version=c.u32();
            if(version>=1 && version<=3) map.services=readServices(c,version);
        } else if(type==0x4f435706) {
            const auto version = c.u32();
            if(version == 1 || version == 2) map.world=readWorld(c, version == 2);
        } else if(type==0x4f435707) {
            const auto version = c.u32();
            if(version!=1 && version!=2) continue;
            const auto low=c.u32(); map.pedestrianRandomState=std::uint64_t(low)|(std::uint64_t(c.u32())<<32);
            if(!map.pedestrianRandomState) throw FormatError("grid: invalid pedestrian generator state");
            const auto count=c.u32();
            if(count>c.remaining()/128) throw FormatError("grid: truncated strollers");
            map.strollers.emplace();
            for(std::uint32_t i=0;i<count;++i) {
                auto stroller=readWalker(c, false, version == 2);
                if(stroller.trip.citizen!=0xffffffffu || stroller.phase!=0 || !stroller.person.path.empty() ||
                   stroller.person.x<0 || stroller.person.z<0 || static_cast<std::uint32_t>(stroller.person.x)>=map.width ||
                   static_cast<std::uint32_t>(stroller.person.z)>=map.depth)
                    throw FormatError("grid: invalid stroller");
                map.strollers->push_back(std::move(stroller));
            }
        } else if(type==0x4f435705) {
            const auto version = c.u32();
            if(version != 1 && version != 2) continue;
            const auto count=c.u32(); map.citizenDrivers=c.u32();
            if(count>c.remaining()/72 || map.citizenDrivers>count) throw FormatError("grid: invalid citizen schedules");
            for(std::uint32_t i=0;i<count;++i) {
                CitizenSchedule schedule;
                schedule.trip=readPassenger(c,1).ride;
                schedule.ownedModel=c.fixedString(c.u32()); schedule.vehicleModel=c.fixedString(c.u32());
                schedule.eagerness=c.f32(); const auto state=c.u32(), parked=c.u32();
                if(schedule.trip.citizen!=i || !std::isfinite(schedule.eagerness) || schedule.eagerness<0 || schedule.eagerness>1 || state>(version == 2 ? 7u : 5u) || parked>1)
                    throw FormatError("grid: invalid citizen schedule");
                schedule.state=static_cast<std::uint8_t>(state);
                if(parked) {
                    schedule.parking=std::array<float,4>{c.f32(),c.f32(),c.f32(),c.f32()};
                    for(float value:*schedule.parking) if(!std::isfinite(value)) throw FormatError("grid: invalid parking position");
                }
                map.citizenSchedules.push_back(std::move(schedule));
            }
        } else if(type==0x4f435704) {
            const auto version = c.u32();
            if(version != 1 && version != 2) continue;
            const auto count=c.u32();
            if(count>c.remaining()/76) throw FormatError("grid: truncated drivers");
            for(std::uint32_t i=0;i<count;++i) {
                SavedDriver driver;
                driver.trip=readPassenger(c,1).ride;
                driver.model=c.fixedString(c.u32()); driver.ownedModel=c.fixedString(c.u32());
                if (version == 2) {
                    const auto units = c.u32();
                    if (units > c.remaining() / 4) throw FormatError("grid: truncated private composition");
                    for (std::uint32_t j = 0; j < units; ++j) driver.units.push_back(c.fixedString(c.u32()));
                    if (!driver.units.empty() && driver.units.front() != driver.model) throw FormatError("grid: invalid private composition");
                }
                driver.tint={c.f32(),c.f32(),c.f32()};
                if(driver.model.empty() || !std::isfinite(driver.tint.x) || !std::isfinite(driver.tint.y) || !std::isfinite(driver.tint.z))
                    throw FormatError("grid: invalid driver model or tint");
                const auto moving=c.u32();
                if(moving>1) throw FormatError("grid: invalid driver phase");
                if(moving) {
                    if(c.u32()!=0x4f435603) throw FormatError("grid: missing driver motion");
                    ByteReader motion(c.view(c.u32()));
                    driver.motion=readVehicleMotion(motion);
                }
                map.drivers.push_back(std::move(driver));
            }
        } else if(type==0x4f435703) {
            const auto version = c.u32();
            if(version != 1 && version != 2 && version != 3) continue;
            const auto count=c.u32();
            if(count>c.remaining()/128) throw FormatError("grid: truncated walkers");
            for(std::uint32_t i=0;i<count;++i) map.walkers.push_back(readWalker(c, version >= 2, version == 3));
        } else if(type==0x4f435702) {
            const auto version=c.u32();
            if(version!=1 && version!=2) continue;
            const auto count=c.u32();
            if(count>c.remaining()/52) throw FormatError("grid: truncated passenger table");
            for(std::uint32_t i=0;i<count;++i) map.passengers.push_back(readPassenger(c,version));
        } else if(type==0x4f435701) {
            const auto version = c.u32();
            if (version != 1 && version != 2 && version != 3) continue;
            const auto count=c.u32();
            const std::size_t recordSize = version == 3 ? 20 : version == 2 ? 16 : 12;
            if(count!=c.remaining()/recordSize || c.remaining()%recordSize) throw FormatError("grid: invalid citizen identity table");
            map.citizenIdentities.resize(count);
            for(auto& identity:map.citizenIdentities) {
                identity.home=c.u32(); identity.work=c.u32();
                identity.kind=c.u8(); identity.duty=c.u8(); c.skip(2);
                if (version >= 2) identity.identifier = c.u32();
                if (version == 3) identity.characterChoice = c.u32();
                if(identity.kind>=7 || identity.duty>10) throw FormatError("grid: invalid citizen identity");
            }
        } else if (type == 0x07070000 && c.remaining() >= 4) {
            parseNativeCitizens(map, c);
        }
        // Other original running-game sections remain documented in docs/formats/grid.md.
    }
    if (map.cells.empty()) throw FormatError("grid: no cells");
    std::unordered_set<std::uint32_t> identifiers;
    for (std::uint32_t i = 0; i < map.citizenIdentities.size(); ++i) {
        const auto& identity = map.citizenIdentities[i];
        const auto identifier = identity.identifier == 0xffffffffu ? CitizenIdentity::generatedId(i) : identity.identifier;
        if (!identifiers.insert(identifier).second) throw FormatError("grid: duplicate citizen identifier");
    }
    for(const auto& identity:map.citizenIdentities)
        for(const auto item:{identity.home,identity.work})
            if(item!=0xffffffffu && item>=map.items.size()) throw FormatError("grid: citizen refers to an unknown building");
    for (const auto& citizen : map.nativeCitizens)
        for (const auto item : {citizen.home, citizen.work, citizen.start, citizen.target})
            if (item != 0xffffffffu && item >= map.items.size()) throw FormatError("grid: native citizen refers to an unknown item");
    if(!map.citizenIdentities.empty()) map.citizens=static_cast<std::uint32_t>(map.citizenIdentities.size());
    std::unordered_set<std::uint32_t> riding;
    for(const auto& p:map.passengers) {
        if(p.ride.citizen>=map.citizenIdentities.size() || !riding.insert(p.ride.citizen).second ||
           p.kind!=map.citizenIdentities[p.ride.citizen].kind || p.ride.start>=map.items.size() || p.ride.target>=map.items.size() ||
           p.destination>=map.items.size() ||
           (p.pendingArrival ? (p.line!=0xffffffffu || p.vehicle!=0xffffffffu || p.stop>=map.items.size() || p.stop!=p.destination) :
            (p.line>=map.lines.size() || (p.vehicle==0xffffffffu ? p.stop>=map.items.size() : p.vehicle>=map.lines[p.line].vehicles.size()))))
            throw FormatError("grid: invalid passenger reference");
        for(const auto& leg:p.rest)
            if(leg.line>=map.lines.size() || leg.from>=map.items.size() || leg.to>=map.items.size())
                throw FormatError("grid: invalid passenger transfer");
    }
    for(const auto& w:map.walkers) {
        if(w.trip.citizen>=map.citizenIdentities.size() || !riding.insert(w.trip.citizen).second ||
           w.kind!=map.citizenIdentities[w.trip.citizen].kind || w.trip.start>=map.items.size() || w.trip.target>=map.items.size())
            throw FormatError("grid: invalid walker identity");
        if(w.phase!=2 && (w.person.x<0 || w.person.z<0 || static_cast<std::uint32_t>(w.person.x)>=map.width || static_cast<std::uint32_t>(w.person.z)>=map.depth))
            throw FormatError("grid: invalid walker cell");
        for(const auto cell:w.person.path) if(cell>=map.cells.size()) throw FormatError("grid: walker path outside map");
        for(const auto& leg:w.journey) if(leg.line>=map.lines.size() || leg.from>=map.items.size() || leg.to>=map.items.size())
            throw FormatError("grid: invalid walker connection");
    }
    for(const auto& driver:map.drivers)
        if(driver.trip.citizen>=map.citizenIdentities.size() || !riding.insert(driver.trip.citizen).second ||
           driver.trip.start>=map.items.size() || driver.trip.target>=map.items.size())
            throw FormatError("grid: invalid driver identity");
    if(!map.citizenSchedules.empty() && map.citizenSchedules.size()!=map.citizenIdentities.size())
        throw FormatError("grid: citizen schedule count mismatch");
    for(const auto& schedule:map.citizenSchedules)
        for(const auto item:{schedule.trip.start,schedule.trip.target})
            if(item!=0xffffffffu && item>=map.items.size()) throw FormatError("grid: invalid citizen schedule building");
    if(map.services) {
        for(const auto& call:map.services->calls)
            if(call.base>=map.items.size() || call.target>=map.items.size()) throw FormatError("grid: invalid service building");
        for(const auto& fire:map.services->fires)
            if(fire.building>=map.items.size()) throw FormatError("grid: invalid burning building");
    }
    return map;
}

std::optional<std::array<std::uint32_t, 4>> GridMap::setWaterKind(int x, int z, WaterKind kind) {
    if (kind > WaterKind::Sea || x < 0 || z < 0 || x >= static_cast<int>(width) || z >= static_cast<int>(depth) ||
        cells.size() != std::size_t(width) * depth || !cell(x, z).water()) return std::nullopt;
    if (waterKinds.size() != cells.size()) waterKinds.assign(cells.size(), WaterKind::River);
    std::vector<std::uint8_t> visited(cells.size());
    std::vector<std::size_t> queue{std::size_t(z) * width + x};
    visited[queue.front()] = 1;
    std::array<std::uint32_t, 4> area{width, depth, 0, 0};
    bool changed = false;
    for (std::size_t next = 0; next < queue.size(); ++next) {
        const auto i = queue[next];
        const auto cx = static_cast<std::uint32_t>(i % width), cz = static_cast<std::uint32_t>(i / width);
        changed |= waterKinds[i] != kind;
        waterKinds[i] = kind;
        area[0] = std::min(area[0], cx); area[1] = std::min(area[1], cz);
        area[2] = std::max(area[2], cx + 1); area[3] = std::max(area[3], cz + 1);
        const auto visit = [&](std::size_t at) {
            if (!visited[at] && cells[at].water()) { visited[at] = 1; queue.push_back(at); }
        };
        if (cx) visit(i - 1);
        if (cx + 1 < width) visit(i + 1);
        if (cz) visit(i - width);
        if (cz + 1 < depth) visit(i + width);
    }
    return changed ? std::optional(area) : std::nullopt;
}

} // namespace ocim
