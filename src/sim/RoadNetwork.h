// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/ObjectMesh.h"
#include "game/City.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ocim {

/// Directed graph of the traffic lanes, built from the t-* nodes of the road
/// tiles. A lane is a chain of segments inside one tile; lanes of neighbouring
/// tiles join where their points coincide. Where the tile's script starts or
/// ends GRID_PATH_INTERSECTION along a chain, the chain is cut in two lanes:
/// cars give way at the start of the flagged part.
class RoadNetwork {
public:
    /// What runs on a way. The values are those of a line's transport.
    /// Rail and Runway are the city's own trains and planes (WorldVehicles), no line runs there.
    enum Way : std::uint8_t { Road = 0, Tram = 1, Metro = 2, Water = 3, Air = 4, Rail = 5, Runway = 6 };
    /// GRID_PATH_* flags of a path node that OpenCiM reads, as setPathFlags gives them.
    enum PathFlag : std::uint16_t {
        kPathStart = 1,        ///< GRID_PATH_START
        kPathEnd = 2,          ///< GRID_PATH_END
        kPathStop = 4,         ///< GRID_PATH_STOP
        kPathAlternative = 8,  ///< GRID_PATH_ALTERNATIVE_STOP
        kPathPark = 16,        ///< GRID_PATH_PARK
        kPathExternal = 32,    ///< GRID_PATH_EXTERNAL: beyond the map's edge
        kPathTrain = 64,       ///< GRID_PATH_TRAIN_TRACK
        kPathRunway = 128,     ///< GRID_PATH_RUNWAY
        kPathFast = 256,       ///< GRID_PATH_IGNORE_TRAFFIC
    };
    /// The flags written in a setPathFlags(...) call.
    static std::uint16_t pathFlags(std::string_view call);
    static constexpr std::uint32_t kNone = 0xFFFFFFFF;

    struct Segment {
        Vec3 from, to;
        Vec3 fromTangent, toTangent; ///< unit vectors
        float length = 0;
        std::uint32_t lane = 0;
        std::uint32_t firstNext = 0, nextCount = 0;
        std::uint32_t firstPrevious = 0, previousCount = 0;
        float speedLimit = 0; ///< m/s
        std::uint8_t stop = 0; ///< leads to the middle of a place for a stop: 1 GRID_PATH_STOP, 2 GRID_PATH_ALTERNATIVE_STOP
        Way way = Way::Road;
        std::uint16_t flags = 0, endFlags = 0; ///< PathFlag of its first and of its last node
    };
    /// A place where a stop can be built, as the saved games have them: on the
    /// pavement side of half a road tile. For the metro: one track of a station,
    /// which serves both directions.
    struct StopSite {
        std::uint32_t segment = 0; ///< where the vehicle stands
        float halt = 0;            ///< metres from that segment's start to the front bumper
        std::uint32_t alternative = kNone; ///< where a vehicle coming the other way stands, or kNone
        float alternativeHalt = 0;
        Vec3 position;             ///< of the shelter's mesh
        float yaw = 0;
        enum class Road : std::uint8_t { Small, Large, Avenue } road = Road::Small;
        bool diagonal = false;
        Way way = Way::Road;
        bool removed = false; ///< its rails were taken away
    };
    struct Lane {
        std::uint32_t firstSegment = 0, segmentCount = 0;
        std::uint32_t firstConflict = 0, conflictCount = 0;
        std::uint32_t firstCrossing = 0, crossingCount = 0; ///< in crossings_, found again by each connect()
        bool laneChange = false;
        bool intersection = false;
        Way way = Way::Road;
        bool removed = false; ///< nothing leads to it any more
        std::uint32_t singleTrack = kNone; ///< connected reserved tram lanes sharing one physical track
    };

    /// Lanes of one tile, in the tile's own coordinates.
    struct TileLane {
        std::vector<PathNode> points;
        bool laneChange = false, intersection = false;
        std::vector<std::uint8_t> stops; ///< per segment: 1 flagged GRID_PATH_STOP, 2 GRID_PATH_ALTERNATIVE_STOP
        std::vector<std::uint32_t> conflicts; ///< lanes of the same tile that cross this one
        std::vector<std::uint16_t> flags; ///< PathFlag, per point
        /// End of a metro line: a train goes in on the lane flagged
        /// GRID_PATH_END and comes back on the one flagged GRID_PATH_START.
        bool turnIn = false, turnOut = false;
    };
    /// `script` is the tile's own script, which flags segments by their first node.
    static std::vector<TileLane> tileLanes(const std::vector<PathNode>& nodes, std::string_view script, std::string_view prefix = "t-");

    static RoadNetwork build(const Vfs& vfs, const City& city);

    /// For tests: adds one tile, then call connect() once.
    /// Ways connect only to ways of the same kind: rails to rails, roads to roads.
    void addTile(const std::vector<TileLane>& lanes, Vec3 position, float yaw, float speedLimit, Way way = Road);
    /// Adds the places for stops of the tile that was just added.
    void addStopSites(std::size_t firstSegment, Vec3 position, float yaw, StopSite::Road road, bool diagonal);
    /// The same for a metro station: one place per track. A vehicle stops with
    /// its front `halt` metres past the middle.
    void addPlatforms(std::size_t firstSegment, Way way = Metro, float halt = 0);
    /// Waterways, as the engine lays them over the water (FUN_100c1840): one
    /// lane each way through every 4 x 4 block of water cells whose
    /// neighbouring cells are water too, diagonals on every other block, and
    /// lanes to turn from one to the other.
    void addWater(const GridMap& map);
    /// Flights between the heliports, as the engine plans them (FUN_10113280).
    /// Adds those not made yet; call connect() after.
    void addFlights(float cellSize);
    /// Speed limit on the waterways, in cells per second (FUN_100c1840).
    static constexpr float kWaterSpeed = 6;
    /// Does a waterway start or end at this point (within 0.6 m)?
    bool onWaterway(Vec3 point) const;
    void connect();
    /// Adds a road or rail tile placed in the world, with its places for stops;
    /// call connect() after. Returns the lanes added: first and count.
    std::pair<std::uint32_t, std::uint32_t> addObject(const ObjectDef& def, const std::vector<TileLane>& lanes, Vec3 position, float yaw, float cellSize);
    /// Takes lanes away, with their places for stops. They stay in the lists
    /// so that indices hold, and still lead on, for whoever is on them, but
    /// nothing leads to them after the next connect().
    void removeLanes(std::uint32_t first, std::uint32_t count);

    const std::vector<Segment>& segments() const { return segments_; }
    float fastest() const { return fastest_; } ///< highest speed limit, m/s
    /// Weight of the estimate in route searches: 1 finds the best way; more
    /// searches far less and may take a slightly longer one (realistic city).
    void setRouteGreed(float greed) { greed_ = greed; }
    const std::vector<Lane>& lanes() const { return lanes_; }
    std::uint32_t next(const Segment& s, std::uint32_t i) const { return next_[s.firstNext + i]; }
    std::uint32_t previous(const Segment& s, std::uint32_t i) const { return previous_[s.firstPrevious + i]; }
    /// The lanes in the way of one: those of its own tile that its script
    /// names, then those of rails and streets that cross each other.
    static std::uint32_t conflictCount(const Lane& l) { return l.conflictCount + l.crossingCount; }
    std::uint32_t conflict(const Lane& l, std::uint32_t i) const {
        return i < l.conflictCount ? conflicts_[l.firstConflict + i] : crossings_[l.firstCrossing + i - l.conflictCount];
    }

    const std::vector<StopSite>& stopSites() const { return stopSites_; }
    /// The crossover lanes of the tram termini (index into lanes()), as high as the rails they cross.
    const std::vector<std::uint32_t>& crossovers() const { return crossovers_; }
    /// Lanes of a track, rails, a dock or a heliport of the map, by its index in GridMap::items: first and count.
    std::pair<std::uint32_t, std::uint32_t> itemLanes(std::uint32_t item) const {
        const auto it = itemLanes_.find(item);
        return it == itemLanes_.end() ? std::pair<std::uint32_t, std::uint32_t>{0, 0} : it->second;
    }

    /// Candidate mapping of an original packed segment reference, verified by its neighbours on use.
    std::uint32_t nativeSegment(std::uint32_t reference) const;
    std::span<const std::uint32_t> nativeTileSegments(std::uint32_t reference) const;
    void registerNativeTile(std::uint32_t item, std::uint32_t first, const std::vector<TileLane>& sourceLanes);
    struct NativePath {
        std::vector<std::uint32_t> segments;
        std::size_t at = 0;
        float distance = 0;
    };
    std::optional<NativePath> resolveNativePath(const GridMap::NativeVehicle& vehicle, Way way, std::uint32_t initial = kNone, bool fullLength = false) const;
    std::optional<NativePath> resolveNativeHelicopter(const GridMap::NativeVehicle& vehicle, Vec3 origin, std::uint32_t destination) const;
    std::uint32_t addNativeFlight(const GridMap::NativeVehicle::FlightSegment& segment);

    /// Quickest way between two segments, both included; empty if there is none.
    /// `variety` makes drivers disagree on equivalent ways and lanes; `queues`
    /// is the number of standing cars per lane, to be avoided.
    std::vector<std::uint32_t> route(std::uint32_t from, std::uint32_t to, std::uint32_t variety = 0, const std::vector<std::uint16_t>* queues = nullptr, bool allowStationTurns = true, bool allowBufferTurns = true) const;

    /// Gets what route() keeps between calls ready, so that route() may then
    /// be called from several threads at once while the network is unchanged.
    void prepareRoutes() const { prepareLandmarks(); }

    /// A station reversal changes cab on the same track. Opposite segments
    /// are geometrically coincident and point in the other direction.
    bool stationTurn(std::uint32_t from, std::uint32_t to) const;
    /// A metro's turn from one track onto the other: at a platform (stationTurn)
    /// or at a buffer stop; a tram's at the dead end of its rails. Trains and
    /// trams change cab there instead of driving round it.
    bool trackTurn(std::uint32_t from, std::uint32_t to) const;
    std::uint32_t opposite(std::uint32_t segment) const { return segment < opposite_.size() ? opposite_[segment] : kNone; }
    Vec3 position(std::uint32_t segment, float distance) const;
    Vec3 direction(std::uint32_t segment, float distance) const;

    /// Share of the lanes whose end leads somewhere, waterways left out; close to 1 on real maps.
    double connectedShare() const;

private:
    std::vector<Segment> segments_;
    std::vector<Lane> lanes_;
    std::vector<std::uint32_t> next_, previous_, conflicts_, crossings_;
    void findCrossings();
    /// What a route search keeps between calls (no allocation for the segments reached).
    struct Search {
        struct Open {
            float estimate = 0;
            std::uint32_t segment = 0;
            bool operator<(const Open& o) const { return estimate > o.estimate; }
        };
        /// One segment's, together: a search goes from one to another all over the map.
        struct Reached {
            std::uint32_t seen = 0, cached = 0, before = 0;
            float cost = 0, heuristic = 0, traversal = 0;
        };
        std::vector<Reached> reached;
        std::vector<Open> open;
        std::uint32_t round = 0;
    };
    /// What a route search reads of a segment.
    struct RouteStep {
        float seconds = 0, penalty = 0; ///< at the speed limit; for changing lanes
        std::uint32_t lane = 0, firstNext = 0, nextCount = 0;
        float x = 0, z = 0; ///< of its end
        bool rails = false; ///< may have a track turn at its end
    };
    static constexpr std::size_t kLandmarks = 8;
    /// Seconds at least from each landmark to a segment, and from it to them.
    struct LandmarkTimes {
        std::array<float, kLandmarks> from{}, to{};
    };
    void prepareLandmarks() const;
    mutable std::vector<RouteStep> routeSteps_;
    mutable std::vector<LandmarkTimes> landmarkTimes_; ///< by segment; empty without roads
    mutable std::size_t landmarkSize_ = 0;
    mutable bool landmarksReady_ = false;
    float greed_ = 1;
    std::unordered_set<std::uint32_t> stationTurns_;
    std::vector<std::uint32_t> opposite_;
    std::unordered_map<std::uint32_t, std::uint32_t> turns_; ///< last segment in, first segment out, at the end of a metro line
    std::unordered_set<std::uint32_t> tramTurns_; ///< the turns_ of tram rails' dead ends, found again by each connect()
    /// Lanes of OpenCiM's tram termini that cross from one track to the other
    /// over the pieces behind: connect() gives them the height of those rails.
    std::vector<std::uint32_t> crossovers_;
    std::unordered_set<std::uint32_t> reservedTramLanes_; ///< opposing paths on a single reserved physical track
    std::vector<std::pair<std::uint32_t, std::uint32_t>> reservedTramPairs_;
    std::unordered_set<std::uint32_t> tramAlternatives_; ///< stop sites given an alternative by connect(), on the other track
    std::vector<StopSite> stopSites_;
    std::unordered_map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> itemLanes_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> nativeSegments_;
    std::vector<std::uint32_t> nativeWaterSegments_;
    std::unordered_set<std::uint32_t> nativeGarageTiles_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> nativeAccessSegments_;
    std::unordered_set<std::uint32_t> accessStarts_, accessEnds_;
    std::unordered_set<std::uint64_t> waterPoints_; ///< ends of the waterways, in whole cells
    float waterCell_ = 3;
    std::vector<std::uint32_t> heliports_; ///< places for stops already joined by flights
    /// Adds a lane of one segment, from a point and direction to another.
    void addLane(Vec3 from, Vec3 fromTangent, Vec3 to, Vec3 toTangent, float speedLimit, Way way, bool laneChange = false);
    float fastest_ = 1; ///< highest speed limit
};

/// True for the road tiles that cars use.
bool isCarRoad(const ObjectDef& def);
/// Tokyo's monorail: its tracks (GRID_ITEM_ELEVATED_METRO), station and
/// passing place (GRID_ITEM_SMALL_TRAM), all of variation 1. Tram lanes.
bool isMonorail(const ObjectDef& def);
/// Tram rails: laid on a road, or alone (GRID_ITEM_SMALL_TRAM, _LARGE_TRAM, _AVENUE_TRAM), not the monorail.
bool isTramTrack(const ObjectDef& def);
/// Metro tracks, underground, at ground level or elevated, and the stations they run through.
bool isMetroTrack(const ObjectDef& def);
/// Where boats and helicopters stop: the platform of a dock, a heliport. Both have lanes.
bool isDockPlatform(const ObjectDef& def);
bool isHeliport(const ObjectDef& def);

} // namespace ocim
