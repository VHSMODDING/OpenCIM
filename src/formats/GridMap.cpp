// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/GridMap.h"

#include <algorithm>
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

GridMap::SavedLine parseLine(ByteReader r, const std::vector<std::string>& names, std::size_t itemCount) {
    GridMap::SavedLine line;
    r.skip(4); // unknown
    line.type = r.u32();
    r.skip(16); // unknown, vehicles, stops, average wait
    line.ticket = r.f32();
    r.skip(4); // passengers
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
        } else if (type == 0x07060220) {
            const std::uint32_t item = c.u32(); // counted from 1
            if (!item || item > itemCount) throw FormatError("grid: a line stops at an unknown item");
            line.stops.push_back(item - 1);
        } else if (type == 0x07060210) {
            GridMap::SavedLine::Vehicle v;
            c.skip(4);
            if (const std::uint32_t last = c.u32()) v.lastStop = last - 1;
            c.skip(32);
            v.attractiveness = c.f32();
            v.distance = c.f32();
            const std::uint32_t units = c.u32();
            c.skip(8);
            for (std::uint32_t i = 0; i < units; ++i) {
                const std::uint32_t name = c.u32() & 0xFFFF; // the last wagon of some trains is marked as turned round
                if (name >= names.size()) throw FormatError("grid: a line uses an unknown vehicle");
                v.units.push_back(names[name]);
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
                w.close(at);
            }
            w.close(line);
        }
        w.close(c);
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
        } else if (type == 0x07060000) {
            parseLines(map, c);
        } else if (type == 0x07070000 && c.remaining() >= 4) {
            map.citizens = c.u32();
        }
        // The rest of 0x0704-0x0707 is the state of a running game: traffic,
        // people on foot and citizens. See docs/formats/grid.md.
    }
    if (map.cells.empty()) throw FormatError("grid: no cells");
    return map;
}

} // namespace ocim
