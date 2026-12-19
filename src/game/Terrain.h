// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/GridMap.h"

#include <cstdint>
#include <functional>

namespace ocim::terrain {

/// The map editor's ground tools, by the rules of the engine
/// (GSystem.dll: gridPlayer's pointer FUN_100fb460, timeline actions
/// FUN_10101800). The heights and attributes are those of the cell corners of
/// GridMap. A brush of size r (toolSize) is centred on the middle of cell
/// (x, z): the corners from -r to r + 1 around it, an offset d > 0 counting as
/// d - 1, so that the brush is the same on both sides.

/// Corners changed: x0, z0 included, x1, z1 not. Empty when x1 <= x0.
struct Area {
    int x0 = 0, z0 = 0, x1 = 0, z1 = 0;
    bool empty() const { return x1 <= x0 || z1 <= z0; }
    void add(const Area& other);
};

/// Attribute bits of a corner that the tools look at.
constexpr std::uint16_t kYard = 0x0008, kField = 0x0020, kLocked = 0x1000, kWater = 0x2000;
/// The brush shown under the pointer (cleared when it moves away, FUN_100b8fe0).
constexpr std::uint16_t kBrush = 0x4000;
/// Lowest height a corner is lowered to (-0x600, 18 m under flat ground's 0).
constexpr int kLowest = -0x600;
/// Water toggled on a cell needs a corner lower than this, and a raised
/// corner loses its water when it and its +x, +z neighbours are above it.
constexpr int kWaterDepth = -0x140;

/// How much of a change a corner gets at d2 (its squared distance, with the
/// offsets above) in a brush of size r: (sin((d2 / r2 + 0.5) pi) + 1) / 2,
/// 1 in the middle, 0 at the edge. r2 is at least 1.
float weight(int d2, int r);

/// The raise and lower tool (GRIDMODE_SHIFT_TERRAIN) and the ruin tool give
/// their strength by dragging up or down from where the button went down:
/// 16.384 height units a pixel plus 64, cut to whole steps of 128 (1.5 m).
int dragStrength(float pressY, float y);

/// Raises (strength > 0) or lowers every corner of the brush by its weight,
/// never below kLowest. Locked corners stay.
Area shift(GridMap& map, int x, int z, int r, int strength);
/// The ruin tool: the wear of the grass (attributes & 7, 0 to 7) of corners
/// that are neither field nor yard grows by (68 + random(32)) * strength *
/// weight / 10000. `random` gives numbers of at least 5 bits.
Area ruin(GridMap& map, int x, int z, int r, int strength, const std::function<std::uint32_t()>& random);
/// The level the levelling tool takes: the height of the corner under the
/// pointer, to the nearest step of 128.
int levelOf(const GridMap& map, int x, int z);
/// Brings every corner of the brush towards `level` by its weight.
Area level(GridMap& map, int x, int z, int r, int level);
/// Each corner of the brush becomes the mean of itself and its four
/// neighbours, as they were before, `passes` times (FUN_100f18d0).
Area soften(GridMap& map, int x, int z, int r, int passes);

/// The square brush of the paving and field tools: offsets dx, dz from -r to
/// r (dx² + dz² at most (r + 1)²). `paint` gets each corner's attributes.
Area paint(GridMap& map, int x, int z, int r, const std::function<void(std::uint16_t&)>& paint);
/// Paving 0 to 7 (GRIDMODE_SET_PAVEMENT), -1 to take it away (right button).
Area pave(GridMap& map, int x, int z, int r, int kind);
/// Field 0 to 3 (GRIDMODE_SET_FIELD), -1 to take it away.
Area sow(GridMap& map, int x, int z, int r, int kind);
/// Marks the brush under the pointer (kBrush), or clears it.
Area showBrush(GridMap& map, int x, int z, int r, bool shown);

/// GRIDMODE_TOGGLE_WATER: the cell (x, z) gets water or loses it, if one of
/// its four corners is deeper than kWaterDepth. Returns whether it changed.
bool toggleWater(GridMap& map, int x, int z);
/// After the ground moved: corners with water that are no longer deep
/// enough, nor their +x, +z and +x+z neighbours, lose it.
void drain(GridMap& map, const Area& area);

/// The corners of the brush, clipped to the map: for shift, level and soften.
Area brushArea(const GridMap& map, int x, int z, int r);

} // namespace ocim::terrain
