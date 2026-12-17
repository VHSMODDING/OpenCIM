// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/GridMap.h"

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
        }
    }
    if (map.names.size() != nameCount || map.items.size() != itemCount) throw FormatError("grid: incomplete item section");
}

GridMap::SavedLine parseLine(ByteReader r, const std::vector<std::string>& names, std::size_t itemCount) {
    GridMap::SavedLine line;
    r.skip(4); // unknown
    line.type = r.u32();
    r.skip(24); // unknown, vehicles, stops, average wait, ticket price, passengers
    line.active = r.u32() != 0;
    while (!r.atEnd()) {
        const std::uint32_t type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type == 0x07060220) {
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

} // namespace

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
