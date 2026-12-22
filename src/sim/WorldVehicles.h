// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedWorld.h"
#include <functional>
#include "game/City.h"
#include "sim/Agent.h"
#include "sim/RoadNetwork.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ocim {
class WaterReservations;
struct WaterVessel;

/// The city's own trains and planes, which nobody owns (the engine's
/// world vehicles, `$grid.vehicles`): passenger and cargo trains on the main
/// line tracks, between the map's edges, its railway terminals and its dead
/// ends, aircraft that land on the runways and taxi to a gate, or leave a
/// gate and take off, and ships and tugs that cross the water from one edge
/// of the map to another. They carry nobody: the engine's spawning touches no
/// citizen; the stations and airports are places of work and visits.
///
/// The rules are those of FUN_1010f1e0 (the per-frame update), FUN_1010ae20
/// (a train), FUN_1010b430 and FUN_1010c190 (a landing and a take-off),
/// FUN_1010ce70 (a boat), the waterways of FUN_100c1840 and the
/// node lists of FUN_100e4dd0. game.script's updateERA chooses the models.
class WorldVehicles {
public:
    enum class Kind : std::uint8_t { PassengerTrain, CargoTrain, Airplane, Boat };
    static constexpr std::size_t kKinds = 4;

    /// One car or engine of a composition.
    struct Unit {
        std::uint16_t kind = 0;       ///< index into Simulation::kinds()
        float front = 5, rear = 5;    ///< metres from the origin to the bumpers
        float frontAnchor = 0, rearAnchor = 0; ///< points that follow the way (see Traffic::Unit)
        float speed = 1, acceleration = 1; ///< the model's own, as in its script
        bool reversed = false;        ///< "!name" in setPassengerTrains: turned round
        int height = 0;               ///< this.height of its script, in cells
        int length = 1;               ///< this.length: the nodes it holds beyond its braking (FUN_101089d0)
        float braking = 0.5f;         ///< this.braking
    };
    using Composition = std::vector<Unit>;

    /// The main line tracks and the runways of the city's placements, and the
    /// waterways over its water.
    WorldVehicles(const Vfs& vfs, const City& city, std::uint64_t seed);
    /// For tests: a network made by hand, with Rail and Runway lanes.
    WorldVehicles(RoadNetwork network, float cellSize, std::uint64_t seed);

    /// setPassengerTrains(...) and the others: no composition clears the kind.
    void setCompositions(Kind kind, std::vector<Composition> compositions) { compositions_[static_cast<std::size_t>(kind)] = std::move(compositions); }
    const std::vector<Composition>& compositions(Kind kind) const { return compositions_[static_cast<std::size_t>(kind)]; }
    /// `$grid.vehicles.enabled`: off, nothing new comes (those on their way go on).
    void setEnabled(bool on) { enabled_ = on; }
    bool enabled() const { return enabled_; }

    void step(float seconds, bool reservationsReady = false);
    /// unspawnVehicles: all of them go at once.
    void clear();
    void appendAgents(std::vector<Agent>& out) const;
    SavedWorld save(const std::function<std::string(std::uint16_t)>& name) const;
    bool restore(const SavedWorld& snapshot,const std::function<Composition(const std::vector<std::string>&)>& units);
    bool restoreNativeTrain(const GridMap& map, std::uint32_t head, Kind kind, Composition units);
    bool restoreNativeBoat(const GridMap& map, std::uint32_t head, Composition units);
    void prepareNativeFlights(const GridMap& map);
    bool restoreNativePlane(const GridMap& map, std::uint32_t head, Composition units);
    void clearNativeVehicles();


    enum class Phase : std::uint8_t { Waiting, Running, Gone };
    struct Vehicle {
        Kind kind = Kind::PassengerTrain;
        Composition units;
        std::vector<std::uint32_t> route; ///< segments of the network
        std::vector<float> starts;        ///< distance to the start of each, from the route's start
        float total = 0;                  ///< length of the route
        float s = 0;                      ///< where its front is, from the route's start; may lie before or after it
        float speed = 0;                  ///< m/s
        float wait = 0;                   ///< seconds left standing or yielding at a junction; a boat: seconds it has stood
        std::size_t nextStop = 0;         ///< next station stop to make, index into stops
        std::vector<float> stops;         ///< where the front halts at stations
        float end = 0;                    ///< where it is gone: its front this far
        bool standAtEnd = false;          ///< stays at the end of the route before going (a terminus, a gate)
        float climbBefore = 0, climbAfter = 0; ///< planes: height above the route's ends where they leave the air or reach it
        Phase phase = Phase::Running;
        std::uint32_t id = 0;             ///< its number, from 1, for the query tool
        float length() const;
    };
    const std::vector<Vehicle>& vehicles() const { return vehicles_; }
    /// The one of that number still on its way, or null.
    const Vehicle* find(std::uint32_t id) const;
    /// The middle of the vehicle, between its bumpers.
    Vec3 middle(const Vehicle& v) const { return pointAt(v, v.s - v.length() / 2); }
    std::size_t count(Kind kind) const;
    const RoadNetwork& network() const { return network_; }

    /// The engine's node lists, as segments: where a route starts (its first
    /// node) or ends (its last node).
    struct Lists {
        std::vector<std::uint32_t> passengerStarts, passengerEnds, cargoStarts, cargoEnds;
        std::vector<std::uint32_t> runwayStarts, runwayEnds, gateStarts, gateEnds;
        std::vector<std::uint32_t> boatStarts, boatEnds; ///< waterways at the map's edges
    };
    const Lists& lists() const { return lists_; }

    /// Seconds a passenger train stands at a station or terminus, and a plane
    /// at its gate. *assumed*: no such timer was found in the engine.
    static constexpr float kDwell = 20;
    /// Metres flown between the runway's end and the height where a plane
    /// appears or goes. *assumed*.
    static constexpr float kFlight = 1500;
    /// Tries to bring a new vehicle now, as the engine does when there are
    /// fewer than it allows. False when refused (no route, or its way is held).
    bool spawnTrain();
    bool spawnPlane(bool landing);
    bool spawnBoat();
    /// A boat goes only to an end this far from where it starts, in metres
    /// (FUN_1010ce70: 40,000 for the square of the distance).
    static constexpr float kBoatReach = 200;
    /// Metres kept beyond the braking distance when holding the nodes ahead (*assumed*).
    static constexpr float kHoldGap = 10;
    /// Historical timeout, retained for comparisons; blocked boats now wait.
    static constexpr float kLongestStand = 60;

    /// Level crossings. In the engine a train and the cars hold the nodes of
    /// a crossing in turn (FUN_100e14b0: a node is free only while those that
    /// cross it are). The cars drive on another network here (Traffic), so
    /// each side is told what the other holds.
    /// Adds the crossing whose square of 4 cells is centred there; returns its number.
    std::size_t addCrossing(Vec3 centre);
    /// Held by a train on it or coming: its gates are closed (FUN_100eb5a0).
    bool crossingTaken(std::size_t crossing) const { return !crossings_[crossing].trains.empty(); }
    /// Road vehicles are on it: a train that comes brakes before it.
    void setCrossingUsed(std::size_t crossing, bool used) { crossings_[crossing].used = used; }

    /// Something afloat, for those that do not know its way: points along its
    /// middle line, and along the way it is about to take.
    struct Hull {
        std::vector<Vec3> body, way;
        Vec3 velocity;
        float beam = 0; ///< half its width, metres
    };
    /// The city's boats, for the boats of the lines.
    std::vector<Hull> boats() const;
    /// Shared water path ownership, plus the line boats' actual hulls.
    void setWaterReservations(WaterReservations* book) { waterReservations_ = book; }
    void setFerryPaths(std::vector<Vec3> points, float clearance);
    void reserveWater();
    void waterVessels(std::vector<WaterVessel>& out) const;
    void setLineBoats(std::vector<Hull> hulls) { lineBoats_ = std::move(hulls); }

private:
    WaterReservations* waterReservations_ = nullptr;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> nativeFlights_;
    std::unordered_set<std::uint32_t> dynamicFlightSegments_;
    static constexpr std::size_t kNoOne = static_cast<std::size_t>(-1);
    /// Metres between the points that stand for a body.
    static constexpr float kBodyStep = 2;
    /// The nearest place ahead where another vehicle's body lies.
    struct Obstacle {
        float distance = 0;
        std::size_t other = kNoOne;
        bool body = false; ///< its body; else its way ahead, which it reaches first
    };
    static float clearance(Kind kind);
    struct Crossing {
        std::unordered_set<std::uint32_t> segments; ///< the rails on it
        std::vector<std::uint32_t> trains;          ///< the ids of those that hold it
        bool used = false;
    };
    std::vector<Crossing> crossings_;
    std::vector<Hull> lineBoats_;
    /// The way along the route to that crossing: where it begins and ends, or nothing if the route does not cross it.
    std::optional<std::pair<float, float>> crossingOn(const Vehicle& v, const Crossing& crossing) const;
    /// Metres a train holds ahead of its front, by the engine's rule.
    float hold(const Vehicle& v) const;
    /// The crossings each train holds; per vehicle, how far ahead one is still in use.
    std::vector<float> holdCrossings(const std::vector<Obstacle>& first);
    /// Remove a boat only when its stern has passed the edge of the map.
    float boatEnd(const Vehicle& v) const;
    bool yieldingBoat(const Vehicle& boat) const;
    bool waterClear(Vehicle v) const;
    bool hullOnWater(const std::vector<Vec3>& hull) const;
    std::vector<std::uint16_t> boatRouteCosts(float berthRadius) const;
    std::vector<Vec3> body(const Vehicle& v) const;
    void appendAgents(const Vehicle& v, std::vector<Agent>& out) const;
    /// Is `a` ahead of `b`, along the mean of their two ways?
    bool ahead(const Vehicle& a, const Vehicle& b) const;
    /// Along `ways[i]`, the points ahead of vehicle i: the first that comes
    /// near another's body, or near its way ahead where it is nearer.
    Obstacle obstacle(std::size_t i, const std::vector<std::vector<Vec3>>& bodies, const std::vector<std::vector<Vec3>>& ways, std::size_t ignore) const;
    /// No other body under this one, nor just ahead of it.
    bool clear(const Vehicle& v, float gap = kHoldGap) const;
    void findLists();
    void prepare(Vehicle& v) const;
    /// Is any segment of the route held by a vehicle on its way?
    bool held(const std::vector<std::uint32_t>& route) const;
    Vec3 pointAt(const Vehicle& v, float s) const;

    RoadNetwork network_;
    float cell_ = 3;
    Random random_;
    bool enabled_ = false;
    std::array<std::vector<Composition>, kKinds> compositions_;
    std::vector<Vehicle> vehicles_;
    Lists lists_;
    std::uint32_t nextId_ = 1;
    /// Cells under a way or bridge between 8.5 m below and 10.5 m above the
    /// height origin: a tall ship does not pass there (FUN_1010ce70).
    std::unordered_set<std::uint32_t> lowCells_;
    std::uint32_t width_ = 0, depth_ = 0;
    std::vector<std::uint8_t> blockedWater_;
    std::vector<Vec3> ferryPaths_;
    std::vector<std::uint16_t> ferryDistance_;
    std::vector<std::uint8_t> ferrySources_;
    float berthClearance_ = 0;
};

} // namespace ocim
