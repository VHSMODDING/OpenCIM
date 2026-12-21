// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "formats/GridMap.h"
#include "formats/Timeline.h"
#include "game/Location.h"
#include "game/ObjectCatalog.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace ocim {

/// An object placed in the world. World axes: x and z follow the map grid, in
/// metres, y is up and 0 is the height unit's origin.
struct Placement {
    const ObjectDef* def = nullptr;
    Vec3 position;
    float yaw = 0; ///< radians, counter-clockwise seen from above
    unsigned variation = 0;
    Vec3 tint{1, 1, 1};
    std::uint32_t item = 0; ///< index in GridMap::items
};

/// Static content of a map, independent from any rendering code.
class City {
public:
    static City load(const Vfs& vfs, std::string_view mapPath);
    /// The map as the city is on that day (since 1 January 1920): its timeline
    /// (<map>.timeline) applied from the day the map was saved.
    static City load(const Vfs& vfs, std::string_view mapPath, std::uint32_t day);
    /// A new map of the editor: flat grass, nothing on it, the objects of
    /// that location (`$grid.setSize` after the map settings).
    static City empty(const Vfs& vfs, std::uint32_t width, std::uint32_t depth, const std::string& location);
    /// A map already in memory (the editor's memory/base.grid, a map its
    /// timeline changed) with these objects; `mapPath` is where the map
    /// belongs, for its location.
    static City fromMap(const Vfs& vfs, GridMap map, ObjectCatalog catalog, std::string_view mapPath);

    City(City&&) = default;
    City& operator=(City&&) = default;

    std::uint64_t serial = 0; ///< another one for each city loaded
    std::string path; ///< the .grid file
    GridMap map;
    ObjectCatalog catalog;
    Location location;
    std::vector<Placement> placements;
    /// Per cell, the covered triangles that show paving instead of an object.
    std::vector<std::uint8_t> pavedMask;
    /// Covered quarters intentionally open below the surface (ramps and stairs).
    std::vector<std::uint8_t> excavationMask;
    /// Every area cover() changed, in order.
    std::vector<std::array<std::uint32_t, 4>> changedCells;
    std::size_t unresolved = 0; ///< items whose name is in no environment script
    std::uint32_t day = 0; ///< the day of the timeline the map is at, 0 without one

    /// An object that covers the ground was built or taken away. Adds the
    /// cells touched to changedCells: first x and z, then those after the last.
    void cover(const Placement& placement, bool covered);

    /// Ground height in metres, interpolated between cell corners.
    float groundHeight(float x, float z) const;
    Vec3 center() const;
    /// Closes the roads that led to what a timeline took away (MetroLayout::planMend).
    void mend(const Vfs& vfs, const std::vector<Timeline::ItemRef>& taken);

private:
    // Multiple overlapping objects may own the same covered quarter.
    std::vector<std::array<std::uint16_t, 4>> coverCounts_, pavementCounts_, excavationCounts_;
    City(GridMap m, ObjectCatalog c) : map(std::move(m)), catalog(std::move(c)) {}
    static City build(GridMap map, ObjectCatalog catalog, const Vfs& vfs, std::string_view mapPath);
};

/// What a timeline must know of the objects of a catalog.
/// The catalog and the files must outlive them.
Timeline::Rules timelineRules(const ObjectCatalog& catalog, const Vfs& vfs);

/// Where an item's mesh goes. Verified against the original maps, see
/// docs/formats/grid.md ("Placing objects").
Placement placeItem(const GridMap::Item& item, const ObjectDef& def, float cellSize);
/// The other way: the item that placeItem() puts there. Name and parent are left to the caller.
GridMap::Item itemOf(const Placement& placement, float cellSize);

} // namespace ocim
