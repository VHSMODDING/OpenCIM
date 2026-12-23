// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/City.h"
#include "sim/Company.h"
#include "vfs/Vfs.h"

#include <array>
#include <cstdint>
#include <functional>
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

    /// `vfs` gives the walk maps (name.bmp) the conflict test reads; without
    /// it, items share no cell.
    explicit MetroLayout(const City& city, const Vfs* vfs = nullptr);

    /// An item to add, as a .grid file stores one.
    struct Piece {
        const ObjectDef* def = nullptr;
        int x = 0, z = 0, height = 0, rotation = 0;
        std::uint32_t parent = kNone; ///< index in Plan::pieces of the piece it comes with
        std::uint32_t parentId = kNone; ///< without parent: an id already there that it hangs on (the timeline's roads and rails)
        int texture = 0; ///< the item's texture variation (flags & 3): the road tools' road0, road1, road2
        std::uint32_t flags = 0; ///< the item's other flags, as a timeline gives them (0x40000000 raised...)
        bool loose = false; ///< hangs on its parent without being a part of it (a timeline item without flag 0x2000000)
    };
    struct Plan {
        std::vector<Piece> pieces;
        std::vector<std::uint32_t> removed; ///< ids taken away: replaced track pieces, optional items in the way
        std::vector<Money> prices;          ///< before inflation, one per piece then one per removed id (negative or 0)
        std::vector<Vec3> way;              ///< nodes, to show the track before it is laid
        std::string refusal;
        bool integratedRails = false; ///< explicit construction of an integrated road, rather than a rail upgrade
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
    /// An item as the timeline names it.
    Timeline::ItemRef refOf(std::uint32_t id) const;
    /// The item a piece came with, or kNone.
    std::uint32_t parentOf(std::uint32_t id) const {
        const auto it = parents_.find(id);
        return it == parents_.end() ? kNone : it->second;
    }
    /// The id the next laid piece gets.
    std::uint32_t nextLaid() const { return kLaid | laid_; }
    /// The item a part belongs to (stairs, platforms, pillars), or itself.
    std::uint32_t rootOf(std::uint32_t id, bool bulldozer = false) const;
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
    /// createTrackBlock at a drag's end: the tracks on the nodes around join the piece at plan.pieces.back().
    void joinNeighbours(Plan& plan, Kind kind, int nx, int nz, int height, std::uint8_t connections, int up,
                        std::unordered_set<std::uint32_t>& replaced) const;
    /// The node of an item and the cells it covers, from its corner (FUN_100e7d70).
    static std::pair<int, int> nodeOf(const ObjectDef& def, int rotation, int x, int z);
    static std::pair<int, int> cornerOf(const ObjectDef& def, int rotation, int nx, int nz);
    /// Connections turned by quarter turns, as the engine turns a model's.
    static std::uint8_t turn(std::uint8_t connections, int quarters);

    std::size_t nodeCount() const { return nodes_.size(); }

    // Roads, alleys, railways, bridges and tunnels: the map editor's traffic
    // menu (sim/Roads.cpp). docs/formats/grid.md, "Building roads", lists the
    // rules and the engine functions they come from.

    /// The traffic menu's tools: toolMode of GRIDMODE_LAY_ROAD (GRIDROAD_SMALL 0,
    /// GRIDRAMP_GROUND 1, GRIDRAMP_ELEVATED 2, GRIDROAD_LARGE 3, _AVENUE 4,
    /// _EXPRESS 5), GRIDTRACK_DOUBLE 6 (GRIDMODE_LAY_TRACK) and the alleys
    /// (GRIDMODE_LAY_ALLEY), here 10.
    enum class Road : std::uint8_t { Small = 0, GroundRamp = 1, ElevatedRamp = 2, Large = 3, Avenue = 4, Express = 5, Rail = 6, Alley = 10, Tram = 17 };
    /// GRIDMODE_LAY_ROAD (or _TRACK, _ALLEY), _BRIDGE and _TUNNEL.
    enum class Way : std::uint8_t { Lay, Bridge, Tunnel };
    struct RoadTool {
        Road road = Road::Small;
        Way way = Way::Lay;
        int variation = 0; ///< toolType: 1 the zebra crossings; for bridges, which bridge
        int texture = 0;   ///< toolSize: the look of the road (road0, road1, road2)
        bool repaint = false; ///< internal: keep existing rail tiles when changing their road profile
    };
    /// What the tool lays from the cell under `from` (where the button went
    /// down) to the one under `to`.
    Plan planRoad(Vec3 from, Vec3 to, const RoadTool& tool) const;
    /// Update existing integrated models without changing saved item identities.
    std::vector<std::pair<std::uint32_t, Piece>> tramRefresh() const;
    /// The engine's item type of a way: GRID_ITEM_ALLEY 1 to GRID_ITEM_DOUBLE_TRACK 9, or 0.
    static int wayType(const std::string& type);
    /// A model as FUN_100ba260 finds it: by type, variation, connections,
    /// second connections and the flags of 0xcf0f0; the rotation turns the
    /// model's connections into these.
    std::optional<Model> roadModel(int type, int variation, std::uint32_t connections, std::uint32_t connections2, std::uint32_t flags) const;
    /// Connections turned by quarter turns, each byte (FUN_100e7be0).
    static std::uint32_t turn32(std::uint32_t connections, int quarters);
    /// The node of a way piece placed at its corner (FUN_100e7d70; alleys: nodes of 1 cell).
    static std::pair<int, int> wayNodeOf(const ObjectDef& def, int rotation, int x, int z);
    static std::pair<int, int> wayCornerOf(const ObjectDef& def, int rotation, int nx, int nz);
    /// The id of the way piece on a node, or kNone.
    std::uint32_t roadAt(int nx, int nz) const;
    /// FUN_100f7520 (GRIDMODE_CREATE_STOP): the way piece on that cell that
    /// takes a stop, or kNone: a road (types 2 to 6) for buses, rails (10 to
    /// 12) for trams, straight (one byte of connections 0x44, 0x11, 0x22 or
    /// 0x88), and neither a stop, a bridge nor a tunnel, nor on one.
    std::uint32_t stopWayAt(int x, int z, bool tram) const;
    /// The cells an item covers: x, z, width, length.
    std::optional<std::array<int, 4>> cellsOf(std::uint32_t id) const {
        const auto it = cellsOfId_.find(id);
        return it == cellsOfId_.end() ? std::nullopt : std::optional(it->second);
    }
    /// Every way piece on a node (a road and the rails on it).
    std::vector<std::uint32_t> roadsAt(int nx, int nz) const;
    /// Road pieces on nodes (for the tests and the studies).
    std::size_t roadNodeCount() const;
    /// The pairs of the map's own items that the engine's conflict test
    /// (gsGridItem::checkConflict) says are in each other's way. The original
    /// editor laid them all, so there should be none (for the tests).
    std::vector<std::pair<std::uint32_t, std::uint32_t>> mapConflicts() const;
    /// An item as the conflict test sees it: its template, where it stands,
    /// its flags (the item's and the template's) and who it hangs on.
    struct Held {
        const ObjectDef* def = nullptr;
        std::uint32_t id = kNone;
        int x = 0, z = 0, rotation = 0, height = 0;
        std::uint32_t flags = 0;
        std::uint32_t parent = kNone; ///< the id it hangs on
        std::uint32_t grand = kNone;  ///< and the one that hangs on
        bool temp = false;            ///< a piece of a plan (GRID_ITEM_TEMP)
    };
    /// gsGridItem::checkConflict: are a and b in each other's way? `roadFlags`
    /// gives the flags of the road under a tram piece, if there is one.
    using RoadFlags = std::function<std::optional<std::uint32_t>(const Held& rails)>;
    static bool clash(const Held& a, const Held& b, const Vfs* vfs, const RoadFlags& roadFlags);
    /// FUN_100c1570, as a new item is created (timeline additions): an item that
    /// covers the ground, and is not optional, deletes the optional items it
    /// overlaps (FUN_100ea260: extents, heights and cells; walk maps do not count).
    /// With GRID_ITEM_PAVEMENT it deletes every tree within 3 cells of its extent.
    static bool clears(const Held& added, const Held& other);
    /// FUN_100ed530 for an optional item, as FUN_100c1570 calls it before the
    /// test: an item without GRID_ITEM_LOCK_GROUND nor parent stands at the mean
    /// of the heights of its corners. Nothing for the others.
    static std::optional<int> settledHeight(const Held& h, const GridMap& map);
    /// FUN_100e9730 as an item is created, for its ground: with
    /// GRID_ITEM_LOCK_GROUND (rails: their road's), each corner inside its
    /// shape is locked (attribute 0x1000), and brought to the item's own height
    /// at that corner when it covers without a base, or is a block that does
    /// not hang on a bridge or tunnel. `lock`: the flags giving the lock.
    /// Calls `changed` with each cell whose height changed.
    static void fitGround(const Held& h, std::uint32_t lock, bool onBridge, GridMap& map,
                          const std::function<void(std::uint32_t x, std::uint32_t z)>& changed = {});
    /// How far round an item clears() can reach, in cells.
    static int clearReach(const Held& added);
    /// Whether FUN_100c1570 looks at `other` for `added`: the engine keeps each
    /// item in the block of 16 cells under its centre (FUN_100c4190) and goes
    /// through the blocks round the extent of the new item, one more each side.
    static bool inClearRange(const Held& added, const Held& other);
    /// What the timeline does of an item added where another stands (FUN_10105a50).
    static Timeline::Meeting meet(const Held& there, const Held& added, const Vfs* vfs, const RoadFlags& roadFlags);
    /// What a piece the timeline adds takes the place of, among the items and
    /// the pieces of the plan. `gone`: ids already taken away.
    struct Arrival {
        bool leftOut = false;            ///< it gives way: not placed
        bool planned = false;            ///< a piece of the plan is in its way
        std::vector<std::uint32_t> taken; ///< ids
        /// Optional items it settles on the ground as it is created (FUN_100ed530
        /// from FUN_100c1570): id (kPlanned + index for a piece of the plan) and height.
        std::vector<std::pair<std::uint32_t, int>> settled;
    };
    Arrival arrival(const Piece& piece, std::uint32_t itemFlags, const std::vector<Piece>& pieces, const std::unordered_set<std::uint32_t>& gone) const;
    /// Ids given to the pieces of a plan while they are checked (index added).
    static constexpr std::uint32_t kPlanned = 0xF0000000u;
    /// An item or laid piece as the rules see it.
    Held held(std::uint32_t id) const;
    const ObjectDef* defOfId(std::uint32_t id) const {
        const auto it = defs_.find(id);
        return it == defs_.end() ? nullptr : it->second;
    }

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
        std::uint32_t way = kNone; ///< a road, alley or railway piece: its node (nodeKey). Pieces of different nodes may overlap
        /// A shape cut along its corners: the quarters it covers in this cell
        /// (cellShape); 0xf00 for a plain item.
        std::uint32_t quarters = 0xf00;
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
    std::string blocked(const Piece& p, const std::vector<Piece>& pieces, const std::unordered_set<std::uint32_t>& replaced, std::vector<std::uint32_t>& removed) const;
    void addBlocks(std::uint32_t id, const ObjectDef& def, int rotation, int x, int z, int height, std::uint32_t itemFlags = 0);
    /// gsGridItem::checkConflict among the items here.
    bool clash(const Held& a, const Held& b) const;
    /// The road a tram piece lies on: its parent, else the road of its node at its height.
    std::uint32_t tramRoad(const Held& h) const;
    /// The walk map of a template, or null.
    static const std::vector<std::uint32_t>* walkOf(const ObjectDef& def, const Vfs* vfs);
    struct Standing {
        int rotation = 0, height = 0;
        std::uint32_t flags = 0; ///< the item's own flags (the map's)
    };
    std::unordered_map<std::uint32_t, Standing> standing_;
    const Vfs* vfs_ = nullptr;
    /// Adds the pieces of a station's onPlace (and its stairs) to a plan.
    void stationChildren(Plan& plan, std::uint32_t parent, int level, std::unordered_map<std::uint64_t, std::size_t>& atNode) const;
    /// Puts or merges a track piece on a node.
    bool addTrack(Plan& plan, Kind kind, int nx, int nz, int height, std::uint8_t connections, std::uint32_t parent,
                  std::unordered_map<std::uint64_t, std::size_t>& atNode) const;
    void finish(Plan& plan, const std::unordered_set<std::uint32_t>& replaced, bool check = true) const;

    /// A way piece on a node (roads, alleys, railway tracks).
    struct RoadNode {
        std::uint32_t id = kNone;
        int type = 0, variation = 0, texture = 0;
        std::uint32_t connections = 0, connections2 = 0, flags = 0; ///< turned as placed; flags: the model's key flags
        int height = 0;
        int x = 0, z = 0, rotation = 0; ///< the item's corner and turns
    };
    static std::uint32_t nodeKey(int nx, int nz) { return std::uint32_t(static_cast<std::uint16_t>(nx)) | std::uint32_t(static_cast<std::uint16_t>(nz)) << 16; }
    void addRoadNode(std::uint32_t id, const ObjectDef& def, int x, int z, int height, int rotation, int texture);
    void removeRoadNode(std::uint32_t id);
    /// Taking a way piece away: its neighbours lose the connection towards it
    /// (`left`: what each keeps), or go too when no model is left (`open`).
    void roadRemoval(std::uint32_t id, const std::unordered_set<std::uint32_t>& gone, std::map<std::uint32_t, std::uint32_t>& left,
                     std::vector<std::uint32_t>& open) const;
    void cutWays(const RoadNode node, int nx, int nz, const std::unordered_set<std::uint32_t>& gone, std::map<std::uint32_t, std::uint32_t>& left,
                 std::vector<std::uint32_t>& open) const;
    /// The pieces that the neighbours left by roadRemoval get.
    void roadLeftovers(Plan& plan, const std::map<std::uint32_t, std::uint32_t>& left) const;
    /// The road models and nodes of the map (constructor).
    void initRoads();
    /// Roads of the nodes in a square of 2 * reach + 1 nodes around (nx, nz).
    std::vector<const RoadNode*> roadsNear(int nx, int nz, int reach) const;
    std::map<std::tuple<int, int, std::uint32_t, std::uint32_t, std::uint32_t>, std::pair<const ObjectDef*, int>> roadModels_;
    std::unordered_map<std::uint32_t, std::vector<RoadNode>> roadNodes_; ///< by node
    std::unordered_map<std::uint32_t, std::uint32_t> roadNodeOfId_;
    std::unordered_map<std::uint32_t, int> textures_; ///< texture variations of the pieces laid since

    const City& city_;
    std::map<std::tuple<int, int, bool>, std::pair<const ObjectDef*, int>> models_; ///< by type, connections, slope
    std::unordered_map<std::uint64_t, Node> nodes_;
    std::unordered_map<std::uint32_t, std::vector<Block>> blocks_; ///< by cell
    std::unordered_map<std::uint32_t, const ObjectDef*> defs_;     ///< what each id is
    std::unordered_map<std::uint32_t, std::uint64_t> nodeOfId_;
    std::unordered_map<std::uint32_t, std::uint32_t> parents_;                ///< the item each part came with
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> children_;
    /// Is it inseparable from its parent?
    bool part(std::uint32_t id) const { return id & kLaid ? parents_.contains(id) && !loose_.contains(id) : city_.map.items[id].part(); }
    std::unordered_set<std::uint32_t> loose_; ///< laid items hung on a parent that are not parts of it
    std::unordered_map<std::uint32_t, std::array<int, 4>> cellsOfId_; ///< x, z, w, l
    bool hasSlope(Kind kind, std::uint8_t connections) const { return models_.contains({static_cast<int>(kind), connections, true}); }
    std::uint32_t laid_ = 0;
};

/// Kind of a metro track type ("GRID_ITEM_SUBWAY_METRO") and variation, or none.
std::optional<MetroLayout::Kind> metroKind(const std::string& type, int variation = 0);

/// The shape of an item cut along its corners (this.diagonals), as the engine
/// tests what is in the way. `diagonals` is turned with the item
/// (turnDiagonals); w and l are its turned size in cells; x and z a cell of
/// it, from its corner.
std::uint32_t turnDiagonals(std::uint32_t diagonals, int rotation);
/// Which quarters of the cell the item covers (FUN_100e8f50): 0 none, 0xf00
/// all; two items meet in a cell when their quarters share a bit.
std::uint32_t cellShape(std::uint32_t diagonals, bool concave, int w, int l, int x, int z);

} // namespace ocim
