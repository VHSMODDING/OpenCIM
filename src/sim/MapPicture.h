// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/City.h"

#include <cstdint>
#include <vector>

namespace ocim {

class Simulation;

/// The small map as the engine draws it (GSystem.dll, renderMap: FUN_100b6240
/// counts what each pixel covers, FUN_100b71f0 colours it): the ground with a
/// little noise, fields, water, trees, buildings and roads, the ways of the
/// lines in the colours of their kind, and in a data mode the value of each
/// building or road from red to green. See docs/formats/grid.md ("Small map").
namespace mappicture {

constexpr int kSize = 256; ///< the engine's picture is always 256 x 256

// GRID_VIEW_* modes, as the scripts give them.
constexpr std::uint32_t kModeMask = 0xF0000;
constexpr std::uint32_t kHomes = 0x10000, kWorkplaces = 0x20000, kShopping = 0x30000, kLeisure = 0x40000, kGovernment = 0x50000,
                        kTraffic = 0x60000, kCatchment = 0x70000, kPopularity = 0x80000;

/// The engine's number for a GRID_ITEM_* type, 0 for none.
int itemType(const std::string& type);

/// Cells covered by a placement: corner and size, as the engine keeps them.
struct Footprint { int x = 0, z = 0, width = 1, length = 1; };
Footprint footprint(const Placement& placement, float cellSize);

/// What the engine tells of each object of the map in a data mode
/// (FUN_100eafd0): 0 (red) to 255 (green), or -1 when it has nothing to show;
/// by index in the city's placements.
std::vector<int> dataValues(const City& city, const Simulation& sim, std::uint32_t mode);

/// The main view in a data mode (FUN_100ec350): each object of the map that
/// has a value gets its colour over it, a quarter opaque. Items of the map
/// and colours 0xAARRGGBB.
/// `planned`: stops the player is placing (kind and position), which the
/// catchment mode counts as the engine counts its stop under the pointer
/// (kind -1: of the kind the mode shows).
std::vector<std::pair<std::uint32_t, std::uint32_t>> overlay(const City& city, const Simulation& sim, std::uint32_t mode,
                                                             const std::vector<std::pair<int, Vec3>>& planned = {});

/// The colour of a value, 0xAARRGGBB: red, yellow, then green (FUN_100e7c90).
std::uint32_t ramp(int value);

/// The picture, kSize x kSize pixels, 0xAABBGGRR (bytes R, G, B, A).
std::vector<std::uint32_t> draw(const City& city, const Simulation& sim, std::uint32_t mode);

} // namespace mappicture
} // namespace ocim
