// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"
#include "formats/GridMap.h"

#include <cstdint>
#include <array>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ocim {

/// A map's timeline (`<map>.timeline`): what the city builds, demolishes and
/// renames, day after day from 1 January 1920. See docs/formats/timeline.md.
struct Timeline {
    /// An object of the map, as an action names it.
    struct ItemRef {
        std::string name;
        std::int16_t x = 0, height = 0, z = 0, rotation = 0;
        std::uint32_t flags = 0; ///< the item's flags when added; else its part flag (0x2000000) or 0
    };
    enum Type : std::uint32_t {
        Group = 0x07081010,
        Add = 0x07081020,
        AddChild = 0x07081030, ///< added with a parent
        Remove = 0x07081040,
        Ground = 0x07081050, ///< a stroke of the editor's ground brush
        Water = 0x07081060,
        WaterProfile = 0x4f435701, ///< OpenCiM: connected water body's river/lake/sea profile
        Label8 = 0x07081070,  ///< a label in Latin-1
        Label16 = 0x07081071, ///< a label in UTF-8
        Value = 0x07081080, ///< the low bits of an item's flags (texture variation...)
    };
    struct Action {
        std::uint32_t type = 0;
        ItemRef item;
        std::optional<ItemRef> parent;
        std::uint32_t value = 0;
        std::string label; ///< UTF-8
        // Ground brush: kind, radius in cells, strength, cells it went over.
        std::int8_t brush = 0, radius = 0;
        std::int16_t strength = 0;
        std::vector<std::pair<std::int16_t, std::int16_t>> points;
        std::uint16_t spare = 0; ///< the two bytes after a stroke's strength or a water cell's x, kept as read
    };
    struct Changes {
        bool lone = false; ///< an action of its own in the day (a stroke of the ground brush...), not a group
        std::string name;
        std::vector<Action> actions; ///< in the file's order; applied from the last
    };
    struct Day {
        std::uint32_t day = 0; ///< since 1 January 1920
        std::vector<Changes> groups; ///< applied from the last; a lone action is a group of one
    };

    std::uint32_t lastDay = 0;  ///< first header field, past the last day (*assumed*)
    std::uint32_t savedDay = 0; ///< the day the map file was saved at
    std::vector<Day> days;      ///< in the file's order

    static Timeline parse(ByteView data);
    /// The file again: parse(write()) gives the same timeline.
    Bytes write() const;
    /// The same file, saved at another day.
    static void setSavedDay(Bytes& file, std::uint32_t day);

    /// What apply() did, and what it could not find.
    struct Report {
        std::size_t added = 0, removed = 0, labelled = 0, valued = 0, strokes = 0, missing = 0, unknownNames = 0, leftOut = 0;
        std::vector<std::string> notFound; ///< the first actions that found nothing, described
        std::vector<ItemRef> taken;        ///< what new roads and buildings took the place of
    };

    /// What becomes of an item added where another stands (FUN_10105a50): a road,
    /// a rail or a building takes its place, with the whole it is a part of
    /// (TakesPlace). Anything else is left out, or hides that one item when only
    /// that one is optional (Hides: OpenCiM takes it away).
    enum class Meeting { Clear, TakesPlace, Hides, LeftOut };
    /// What a timeline must know of the objects of the map (timelineRules).
    struct Rules {
        /// The cells an item covers, turned.
        std::function<std::pair<int, int>(const std::string& name, int rotation)> extent;
        /// The items `there` and `added` of the map.
        std::function<Meeting(const GridMap& map, std::uint32_t there, std::uint32_t added)> meet;
        /// Whether the item `added` deletes `other` as it is created (FUN_100c1570).
        /// May set the height of `other` first, as the engine settles it on the ground.
        std::function<bool(GridMap& map, std::uint32_t added, std::uint32_t other)> clears;
        /// Shapes and locks the ground under the new item (FUN_100e9730).
        std::function<void(GridMap& map, std::uint32_t added)> fit;
        /// How far round `added` clears() reaches, in cells.
        std::function<int(const GridMap& map, std::uint32_t added)> reach;
    };

    /// Applies the changes of the days in [from, to] to the map, as the engine's
    /// applyChanges does (FUN_10105560 with mode 0). Saved lines keep their stops.
    /// Without rules, what is added takes nothing away.
    Report apply(GridMap& map, std::uint32_t from, std::uint32_t to, const Rules& rules = {}) const;
    /// One stroke of the ground brush on the map (FUN_10101800 in mode 0), as
    /// apply() does. Returns the cells it may have changed: x0, z0, x1, z1
    /// (past the last), empty when none.
    static std::array<std::uint32_t, 4> stroke(GridMap& map, const Action& stroke);
    /// The actions of the days in [from, to] in the order the engine applies them:
    /// day after day, each day's groups from the last, each group from its last action.
    std::vector<std::pair<std::uint32_t, const Action*>> ordered(std::uint32_t from, std::uint32_t to) const;
    /// Whether a day of [from, to] changes something.
    bool changes(std::uint32_t from, std::uint32_t to) const;
};

} // namespace ocim
