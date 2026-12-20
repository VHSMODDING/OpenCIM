// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ocim {

/// Contents of a .grid map. Layout: docs/formats/grid.md.
struct GridMap {
    static constexpr float kHeightUnit = 3.0f / 256.0f; ///< metres per height step
    static constexpr int kGroundLevel = 512;            ///< height of flat, unmodified ground
    static constexpr int kWaterLevel = -302;            ///< height of every floating object

    struct Cell {
        std::int16_t height = kGroundLevel;
        std::uint16_t attributes = 0;

        bool water() const { return attributes & 0x2000; }
        /// Triangles covered by an object; bit 0: -z, 1: +x, 2: +z, 3: -x.
        unsigned coverMask() const { return (attributes >> 8) & 15; }
        bool field() const { return attributes & 0x20; }
        bool yard() const { return !field() && (attributes & 0x08); }
        /// Field type (0-3), yard paving (0-7) or wear of the grass (0-7).
        unsigned surface() const { return attributes & (field() ? 3u : 7u); }
    };

    struct Item {
        std::uint16_t name = 0;     ///< index into names
        std::uint8_t rotation = 0;  ///< quarter turns, 0-3
        std::uint16_t x = 0, z = 0; ///< cell coordinates
        std::int16_t height = 0;
        std::uint32_t parent = 0;   ///< 1 + index of the item this one belongs to, 0 for none
        std::uint32_t flags = 0;

        unsigned textureVariation() const { return flags & 3; }
        static constexpr std::uint32_t kPart = 0x2000000;
        /// A part of its parent, such as the pillar of a bridge: they go together.
        bool part() const { return flags & kPart; }
    };

    std::uint32_t width = 0, depth = 0;
    float cellSize = 3.0f;
    std::vector<Cell> cells; ///< row-major: z * width + x
    std::vector<std::string> names;
    std::vector<Item> items;
    std::vector<std::string> labels; ///< street names; see docs for how they map to items

    std::uint32_t citizens = 0; ///< population of a saved game, 0 on plain maps

    /// A transport line of a saved game.
    struct SavedLine {
        struct Vehicle {
            std::uint32_t lastStop = 0;      ///< index into stops
            std::vector<std::string> units;  ///< object names, the leading one first
            float attractiveness = 0;        ///< the model's $attractiveness times the vehicle's condition
            float distance = 0;              ///< metres driven since it was bought
        };
        std::uint32_t type = 0; ///< 0 bus, 1 tram, 2 metro, 3 boat, 4 helicopter
        bool active = false;
        int serviceStart = 0, serviceEnd = 0; ///< OpenCiM extension; equal means 24 h
        float ticket = 0; ///< price in cents, 380 for a bus in gamedata.script
        std::vector<std::uint32_t> stops; ///< indices into items, in order
        std::vector<Vehicle> vehicles;
    };
    std::vector<SavedLine> lines;

    const Cell& cell(std::uint32_t x, std::uint32_t z) const { return cells[std::size_t(z) * width + x]; }

    static GridMap parse(ByteView data);
    /// The map as a .grid file: cells, objects, labels and lines. The rest of a
    /// running game (traffic, people on foot, citizens) is not written.
    Bytes write() const;
};

} // namespace ocim
