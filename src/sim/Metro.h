// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/City.h"
#include "sim/Company.h"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ocim {

/// Building the metro: tracks and stations, as the original engine
/// (GSystem.dll, gsGridPlayer) lays them. docs/formats/grid.md, "Building the
/// metro", lists the rules and where each comes from.
///
/// Tracks run between nodes 4 cells apart. Each node gets one piece, picked by
/// the directions it leaves by (8 bits, bit 0 towards -z, then clockwise seen
/// from above: bit 2 +x, bit 4 +z, bit 6 -x) and by its slope.
class MetroLayout {
public:
    /// The kinds of track: the engine's item types, and the build menu's
    /// modes GRIDMETRO_GROUND, _SUBWAY and _ELEVATED (7, 8 and 9). Mono is
    /// Tokyo's monorail: elevated tracks of variation 1 (toolbar.script,
    /// selectTool(GRIDMODE_LAY_TRACK, GRIDMETRO_ELEVATED, 1)), never joined to
    /// the metro's.
    enum class Kind : std::uint8_t { Ground = 13, Subway = 14, Elevated = 15, Mono = 16 };
    static constexpr int kStep = 4;     ///< cells between two nodes
    static constexpr int kRise = 128;   ///< most a track climbs from one piece to the next, in height units
    static constexpr int kLevel = 512;  ///< height units between two underground levels
    /// The build menu's underground levels (toolbar.script): buttons 1, 2, 3.
    static constexpr std::array<int, 3> kLevels{-2, -3, -4};
    static constexpr int kDefaultLevel = -3;
    static constexpr std::uint32_t kNone = 0xFFFFFFFF;
    /// Ids of what this class knows: the index of a map item, or this bit and
    /// the number of a piece laid since.
    static constexpr std::uint32_t kLaid = 0x80000000;

    explicit MetroLayout(const City& city);

    /// An item to add, as a .grid file stores one.
    struct Piece {
        const ObjectDef* def = nullptr;
        int x = 0, z = 0, height = 0, rotation = 0;
        std::uint32_t parent = kNone; ///< index in Plan::pieces of the piece it comes with
        std::uint32_t parentId = kNone; ///< without parent: an id already there that it hangs on (the timeline's roads and rails)
    };
    struct Plan {
        std::vector<Piece> pieces;
        std::vector<std::uint32_t> removed; ///< ids taken away: replaced track pieces, optional items in the way
        std::vector<Money> prices;          ///< before inflation, one per piece then one per removed id (negative or 0)
        std::vector<Vec3> way;              ///< nodes, to show the track before it is laid
        std::string refusal;
    };

    /// Tracks from the node nearest `from` to the one nearest `to`.
    /// `level` is the underground level, used for subway tracks.
    Plan plan(Vec3 from, Vec3 to, Kind kind, int level = kDefaultLevel) const;
    /// A station placed by its corner cell, turned by quarter turns.
    /// `check` false: everything the station brings, whatever is in the way (to compare with saved games).
    Plan planStation(const ObjectDef& station, int x, int z, int rotation, int level = kDefaultLevel, bool check = true) const;
    /// The corner cell of a station centred on a point.
    static std::pair<int, int> stationCorner(const ObjectDef& station, Vec3 centre, int rotation, float cellSize);
    /// Taking an item away (FUN_100fa330): a part stands for the item it came
    /// with, and what hangs on that goes too. The tracks next to it lose their
    /// connection: another piece takes their place, or they go as well when
    /// there is none. `plan.removed` starts with the item itself.
    Plan planRemoval(std::uint32_t id) const;
    /// The item a piece came with, or kNone.
    std::uint32_t parentOf(std::uint32_t id) const {
        const auto it = parents_.find(id);
        return it == parents_.end() ? kNone : it->second;
    }
    /// The id the next laid piece gets.
    std::uint32_t nextLaid() const { return kLaid | laid_; }
    /// The item a part belongs to (stairs, platforms, pillars), or itself.
    std::uint32_t rootOf(std::uint32_t id) const;
    /// An item and its parts; with `all`, also what merely hangs on it (signs on a wall).
    std::vector<std::uint32_t> familyOf(std::uint32_t id, bool all = false) const;
    /// What an id is, or null once it is gone.
    const ObjectDef* defOf(std::uint32_t id) const {
        const auto it = defs_.find(id);
        return it == defs_.end() ? nullptr : it->second;
    }
    /// Records what a plan lays; returns the ids of its pieces, in order.
    std::vector<std::uint32_t> apply(const Plan& plan);

    /// Base price of a new item, as hoverinfo.script's getPrice: its $price,
    /// or the price of its type, straight or diagonal.
    static Money price(const ObjectDef& def);
    /// The cell size and map that pieces are placed on.
    Placement place(const Piece& piece) const;

    /// The track piece for these connections and slope, and its quarter
    /// turns; for a slope, `up` is the direction it climbs towards.
    struct Model {
        const ObjectDef* def = nullptr;
        int rotation = 0;
    };
    std::optional<Model> model(Kind kind, std::uint8_t connections, bool slope = false, int up = 0) const;
    /// The node of an item and the cells it covers, from its corner (FUN_100e7d70).
    static std::pair<int, int> nodeOf(const ObjectDef& def, int rotation, int x, int z);
    static std::pair<int, int> cornerOf(const ObjectDef& def, int rotation, int nx, int nz);
    /// Connections turned by quarter turns, as the engine turns a model's.
    static std::uint8_t turn(std::uint8_t connections, int quarters);

    std::size_t nodeCount() const { return nodes_.size(); }

private:
    struct Node {
        std::uint32_t id = kNone; ///< the piece there
        std::uint8_t connections = 0;
        int height = 0;
        Kind kind = Kind::Subway;
        bool slope = false; ///< slopes are never joined (FUN_100f4790)
        std::int8_t up = -1; ///< the direction a slope climbs towards
    };
    struct Block {
        std::uint32_t id = kNone;
        int low = 0, high = 0; ///< height units
        bool optional = false; ///< GRID_ITEM_OPTIONAL (props, most trees, pillars): taken away when something is built there
        bool track = false;    ///< a metro track piece: the nodes deal with those
        bool subway = false;
    };
    static std::uint64_t key(int nx, int nz, bool subway, int height);
    static std::int8_t climb(const ObjectDef& def, int rotation);
    const Node* node(int nx, int nz, bool subway, int height) const;
    /// Height of the ground in height units, averaged over cells.
    float ground(int x, int z, int w, int l) const;
    int elevation(const ObjectDef& def, int rotation, int x, int z) const;
    /// The height of a viaduct piece once over what it crosses.
    int above(const ObjectDef& def, int rotation, int x, int z, int height) const;
    /// Why the piece cannot stand there, or "". Adds optional items in the way to `removed`.
    std::string blocked(const Piece& p, const std::unordered_set<std::uint32_t>& replaced, std::vector<std::uint32_t>& removed) const;
    void addBlocks(std::uint32_t id, const ObjectDef& def, int rotation, int x, int z, int height);
    /// Adds the pieces of a station's onPlace (and its stairs) to a plan.
    void stationChildren(Plan& plan, std::uint32_t parent, int level, std::unordered_map<std::uint64_t, std::size_t>& atNode) const;
    /// Puts or merges a track piece on a node.
    bool addTrack(Plan& plan, Kind kind, int nx, int nz, int height, std::uint8_t connections, std::uint32_t parent,
                  std::unordered_map<std::uint64_t, std::size_t>& atNode, std::unordered_set<std::uint32_t>& replaced) const;
    void finish(Plan& plan, const std::unordered_set<std::uint32_t>& replaced, bool check = true) const;

    const City& city_;
    std::map<std::tuple<int, int, bool>, std::pair<const ObjectDef*, int>> models_; ///< by type, connections, slope
    std::unordered_map<std::uint64_t, Node> nodes_;
    std::unordered_map<std::uint32_t, std::vector<Block>> blocks_; ///< by cell
    std::unordered_map<std::uint32_t, const ObjectDef*> defs_;     ///< what each id is
    std::unordered_map<std::uint32_t, std::uint64_t> nodeOfId_;
    std::unordered_map<std::uint32_t, std::uint32_t> parents_;                ///< the item each part came with
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> children_;
    /// Is it inseparable from its parent?
    bool part(std::uint32_t id) const { return id & kLaid ? parents_.contains(id) : city_.map.items[id].part(); }
    std::unordered_map<std::uint32_t, std::array<int, 4>> cellsOfId_; ///< x, z, w, l
    bool hasSlope(Kind kind, std::uint8_t connections) const { return models_.contains({static_cast<int>(kind), connections, true}); }
    std::uint32_t laid_ = 0;
};

/// Kind of a metro track type ("GRID_ITEM_SUBWAY_METRO") and variation, or none.
std::optional<MetroLayout::Kind> metroKind(const std::string& type, int variation = 0);

} // namespace ocim
