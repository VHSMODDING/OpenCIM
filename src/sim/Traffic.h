// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/VehicleMotion.h"
#include <map>
#include <optional>
#include "core/Parallel.h"
#include "sim/Agent.h"
#include "sim/RoadNetwork.h"

#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ocim {
class WaterReservations;
struct WaterVessel;

/// Vehicles that follow a route along the lanes, keep their distance and give
/// way at intersections.
///
/// Speeds and lengths follow what the original scenario maps store. Those show
/// no priority at intersections, only that cars hardly ever wait there. Here the
/// first to arrive goes first; the reservations are this project's own.
class Traffic {
public:
    std::uint64_t randomState() const { return random_.state(); }
    void restoreRandomState(std::uint64_t state) { random_.restoreState(state); }
    /// A car, or one part of an articulated lorry.
    struct Unit {
        std::uint16_t kind = 0;
        float front = 2, rear = 2; ///< metres from the origin to the bumpers
        /// Metres from the origin to the points that follow the lane (the
        /// script's frontAnchor and rearAnchor); 0: half way to the bumpers.
        float frontAnchor = 0, rearAnchor = 0;
        bool turned = false; ///< faces backwards in the vehicle ($trailers' second value)
    };
    struct Model {
        std::vector<Unit> units;
        float speed = 1, acceleration = 2;
        int waterNodes = 1;
        float braking = 0.5f, waterCell = 3;
        std::optional<std::uint16_t> parkedKind;
        float length() const {
            float l = 0;
            for (const Unit& u : units) l += u.front + u.rear;
            return l;
        }
    };
    struct Car {
        std::uint32_t driver = 0;        ///< as given to depart()
        std::uint16_t model = 0;
        std::uint32_t id = 0;
        std::vector<std::uint32_t> path; ///< segments, from the one under the rear to the planned ones
        std::size_t at = 0;              ///< path index of the segment under the front bumper
        std::vector<std::uint32_t> route; ///< whole way to the destination
        std::size_t planned = 0;         ///< how much of the route is in `path`
        float s = 0;                     ///< metres from that segment's start to the front bumper
        float speed = 0;
        float waiting = 0;               ///< seconds spent standing
        bool yielding = false;           ///< waits at an intersection
        std::vector<std::uint32_t> held; ///< crossing lanes this car may use
        std::vector<std::uint32_t> clearing; ///< crossing lanes a stopped vehicle has allowed to clear
        Vec3 tint{1, 1, 1};
        bool service = false;            ///< stays at the end of its route until proceed()
        bool halted = false;
        bool reversed = false;          ///< a metro has switched to its other driving cab
        bool throughTurn = false;       ///< may drive round the next track turn (no cab change possible there)
        bool emergencyService = false;   ///< an ambulance, police car or fire engine on a call
        bool emergency = false;          ///< responding with priority and warning lights
        float passingCooldown = 0;
        /// Metres to the right of its lane's middle: an emergency vehicle
        /// between two lines of cars, or a car that lets it through.
        float aside = 0, asideTo = 0, asideRear = 0;
        float makesWay = -10;            ///< when a siren last asked it to, in the traffic's time
        bool kept = false;               ///< a wreck that waits for the emergency services
        float halt = 0;                  ///< where to stop on the last segment, in metres
        float stalled = 0;               ///< seconds it cannot move, broken down
        float age = 0;                   ///< seconds since it set out
        /// Its acceleration in m/s^2, followed at 4 m/s^2 a second at most:
        /// how hard its engine works, for its sound (FUN_1010e3f0).
        float load = 0;
        bool reckless = false;           ///< brakes for nobody until it runs into someone
        bool crashed = false;            ///< a wreck, sliding to a stop, then removed
        Vec3 slideWay{0, 0, 0}, slide{0, 0, 0}; ///< where a wreck slides to, and how far it has
    };
    struct Stats { std::size_t cars = 0, standing = 0, stuck = 0; float meanSpeed = 0; };

    Traffic(const RoadNetwork& network, std::vector<Model> models, std::uint64_t seed);
    /// The fastest a model can go anywhere, m/s.
    float topSpeed(std::uint16_t model) const { return network_.fastest() * (model < models_.size() ? models_[model].speed : 1.0f); }

    /// Puts a car on the road. False if there is no room or no way there.
    bool depart(std::uint32_t driver, std::uint16_t model, std::uint32_t from, std::uint32_t to, Vec3 tint);
    /// The same along a route found before by way(); it starts at its first segment.
    bool depart(std::uint32_t driver, std::uint16_t model, std::vector<std::uint32_t> route, Vec3 tint);
    /// The route a driver would take now, as depart() finds it; empty if there is none.
    std::vector<std::uint32_t> way(std::uint32_t from, std::uint32_t to);
    /// The same in two steps: the variety of the next driver's way (drawn as
    /// way() draws it), then the ways of several drivers at once, on all the
    /// cores, each as way() would give it with that variety.
    std::uint32_t wayVariety() { return random_.next(); }
    struct WayAsked { std::uint32_t from = 0, to = 0, variety = 0; };
    std::vector<std::vector<std::uint32_t>> ways(const std::vector<WayAsked>& asked) const;
    /// Ways looked for while the simulation goes on, with the standing cars
    /// as they are now. `found` is ready after `batch.finish()`, which must
    /// come before the network or the traffic changes again.
    struct WayBatch {
        std::vector<WayAsked> asked;
        std::vector<std::vector<std::uint32_t>> found;
        std::vector<std::uint16_t> queues;
        Batch batch;
    };
    void askWays(WayBatch& ways) const;
    /// Blocked cars take the other ways looked for during the step.
    void takeDetours();
    /// Seconds along a route at the speed limits, for that model.
    float seconds(std::uint16_t model, const std::vector<std::uint32_t>& route) const;
    void step(float seconds, bool reservationsReady = false);

    static constexpr std::uint32_t kNone = 0xFFFFFFFF;
    std::uint16_t addModel(Model model);
    /// The network has new lanes.
    void grow();
    /// Reproject and reroute traffic immediately when construction retires
    /// its lanes, so a former car lane cannot remain usable as tram track.
    void reconcileRemovedLanes();
    /// Puts a vehicle of a line on the road, standing with its front `halt`
    /// metres along a segment. Returns its id, or kNone while there is no room.
    std::uint32_t launch(std::uint16_t model, std::uint32_t segment, float halt, Vec3 tint, bool emergency = false);
    /// Sends a halted vehicle on. False if there is no way. With an
    /// alternative, it takes the nearer of the two places.
    bool proceed(std::uint32_t id, std::uint32_t segment, float halt, std::uint32_t alternative = kNone, float alternativeHalt = 0);
    /// A halted boat turns round at its dock: it stands at the start of the
    /// dock's other lane (where both lanes meet), facing the way out.
    bool turnAround(std::uint32_t id, std::uint32_t segment);
    void remove(std::uint32_t id);
    /// A driver leaves the car after standing `giveUp` seconds (150 by
    /// default), and is there at once after `longest` seconds on the road
    /// (never by default): realistic time, where a second is a minute.
    void setLimits(float giveUp, float longest) {
        giveUp_ = giveUp;
        longestTrip_ = longest;
    }
    void setEmergency(std::uint32_t id, bool on);
    /// The vehicle stops where it is, and those behind wait.
    void stall(std::uint32_t id, float seconds);
    const Car* find(std::uint32_t id) const;

    /// Accidents, as the engine has them: now and then a driver on the move
    /// stops braking for the others (FUN_100ceee0), and runs into someone
    /// (FUN_1010de50); both vehicles are then wrecks. Off by default.
    void setAccidents(bool on) { accidents_ = on; }
    /// That driver brakes for nobody any more.
    void setReckless(std::uint32_t id);
    /// A wreck come to rest, where its debris lie.
    struct Wreck { std::uint32_t car = 0; Vec3 position; };
    /// A reckless car that ran into someone, how fast against it, and all the wrecks of it.
    struct Crash { std::uint32_t car = 0; float speed = 0; std::vector<std::uint32_t> wrecks; };
    /// Crashes, and wrecks at rest, since the last call.
    std::vector<Crash> takeCrashes() { return std::exchange(crashes_, {}); }
    std::vector<Wreck> takeWrecks() { return std::exchange(wrecks_, {}); }
    /// Those not taken yet, for a saved game, and back.
    const std::vector<Crash>& pendingCrashes() const { return crashes_; }
    const std::vector<Wreck>& pendingWrecks() const { return wrecks_; }
    void restoreAccidents(std::vector<Crash> crashes, std::vector<Wreck> wrecks, std::uint64_t random) {
        crashes_ = std::move(crashes);
        wrecks_ = std::move(wrecks);
        accidentRandom_.restoreState(random);
    }
    std::uint64_t accidentRandomState() const { return accidentRandom_.state(); }
    /// The debris of an accident close the lanes they lie on (crash.script:
    /// two GRID_PATH_BLOCKER ways 12 m long that cross at `centre`), until
    /// unblock() with the number returned.
    std::uint32_t block(Vec3 centre);
    void unblock(std::uint32_t number);
    /// Level crossings: the road lanes that cross the main line, taken in turn
    /// with its trains, which run on a network of their own (WorldVehicles).
    /// Returns the crossing's number.
    std::size_t addLevelCrossing(std::vector<std::uint32_t> lanes);
    /// A train holds it: nobody drives onto it any more.
    void closeLevelCrossing(std::size_t crossing, bool closed);
    /// Someone is on it, or may still drive onto it.
    bool levelCrossingUsed(std::size_t crossing) const;
    /// Boats that are not in the traffic: the city's own.
    struct Hull {
        std::vector<Vec3> body; ///< points along its middle line
        Vec3 velocity;
        float beam = 0; ///< half its width, metres
    };
    void setWaterReservations(WaterReservations* book);
    void reserveWater();
    void waterVessels(std::vector<WaterVessel>& out) const;
    void setHulls(std::vector<Hull> hulls) { hulls_ = std::move(hulls); }
    /// Half the width of a line's boat (*assumed*: the game's water buses are 4 to 5 m wide).
    static constexpr float kBeam = 2.5f;
    /// The points of a vehicle's middle line, and of the way it needs to stop.
    std::vector<Vec3> bodyPoints(const Car& car) const;
    std::vector<Vec3> wayPoints(const Car& car) const;
    /// A wreck is not taken away while it is kept.
    void keepWreck(std::uint32_t id, bool on);
    /// The place `metres` behind the front of a car on its lanes: a segment and where on it.
    std::pair<std::uint32_t, float> behind(std::uint32_t id, float metres) const;
    /// An emergency vehicle that cannot get nearer stops where it is, as if arrived.
    void haltHere(std::uint32_t id);
    /// Seconds a wreck stands before its driver leaves it, or its line takes it away.
    static constexpr float kWreckSeconds = 30, kLineWreckSeconds = 60;
    VehicleMotion::Segment savedSegment(std::uint32_t segment) const;
    std::uint32_t resolveSegment(const VehicleMotion::Segment& key);
    std::optional<VehicleMotion> saveMotion(std::uint32_t id) const;
    std::uint32_t restoreMotion(std::uint16_t model, const VehicleMotion& state, std::uint32_t driver = 0xffffffffu, Vec3 tint = {1, 1, 1}, bool emergencyService=false, bool emergency=false);
    /// Ids of the vehicles that reached their halt since the last call.
    std::vector<std::uint32_t> takeHalts() { return std::exchange(halts_, {}); }

    /// Drivers that reached their destination since the last call.
    const std::vector<std::uint32_t>& pendingArrivals() const { return arrivals_; }
    void restoreArrival(std::uint32_t driver) { arrivals_.push_back(driver); }
    std::vector<std::uint32_t> takeArrivals() { return std::exchange(arrivals_, {}); }

    const std::vector<Car>& cars() const { return cars_; }
    const std::vector<Model>& models() const { return models_; }
    void appendAgents(const Car& car, std::vector<Agent>& out) const;
    Stats stats() const;
    /// A moving vehicle near a pedestrian's next crossing, on the same rule
    /// as the simulation's former full scan.
    bool crossingDanger(Vec3 point) const;
    /// Close the road between a tram and its shelter. Let vehicles already
    /// inside clear the crossing before passengers start walking.
    bool reserveTramCrossing(std::uint32_t tram, const RoadNetwork::StopSite& site, float seconds);
    void holdTramCrossing(std::uint32_t tram, float seconds);
    /// Distance between the front of a car and the rear of the next one on its
    /// path, or a large number.
    float gapAhead(const Car& car, float& leaderSpeed) const;
    /// The same for the cars beside a lane change, nearer than `best`.
    float besideGap(const Car& car, float best, float& leaderSpeed) const;

private:
    WaterReservations* waterReservations_ = nullptr;
    void addWaterCosts(std::vector<std::uint16_t>& costs, std::uint64_t except = UINT64_MAX) const;
    mutable std::size_t waterIndexed_ = 0;
    mutable std::unordered_map<std::uint32_t, std::uint32_t> waterLanes_;
    std::map<VehicleMotion::Segment, std::uint32_t> restoreSegments_;
    struct Claim { std::uint32_t car = 0; float since = 0, seen = -10; };

    void plan(Car& car);
    void crash(Car& car);
    /// How fast it goes against the limit there: 1, more for a siren on a free lane.
    float priority(const Car& car, const RoadNetwork::Lane& lane) const;
    /// The side of a lane's segment with another lane along it, where a siren
    /// goes between the two: 1 right, -1 left, 0 none.
    int openSide(std::uint32_t segment);
    /// The room of an emergency vehicle that goes over to `to` metres aside:
    /// whatever stands within its width there, whichever way that goes.
    float corridorGap(const Car& car, float to, float& leaderSpeed) const;
    /// Nobody beside its own body if it went over to `to` metres aside.
    bool mayGoTo(const Car& car, float to) const;
    void steer(Car& car, float laneGap, float laneSpeed, float wanted);
    void makeWay();
    /// gapAhead, or for a siren that of its corridor.
    float clearAhead(const Car& car, float& leaderSpeed) const { return car.emergency ? corridorGap(car, car.asideTo, leaderSpeed) : gapAhead(car, leaderSpeed); }
    Vec3 bodyPoint(const Car& car, float back) const;
    /// The vehicles that car runs into where it is now, by index.
    std::vector<std::uint32_t> contacts(const Car& car) const;
    bool reverseTrain(Car& car, std::uint32_t destination, float halt);
    /// At a buffer stop's turn, where reverseTrain cannot: onto the other track.
    bool crossOver(Car& car);
    /// Whether vehicles use the lanes crossing its way onto that track; claims them if so.
    bool crossOverBusy(const Car& car);
    bool blocksCrossing(const Car& holder, std::uint32_t lane, bool requireStopped = true) const;
    bool approachesCrossing(const Car& holder, std::uint32_t lane) const;
    void tryPass(Car& car, float gap);
    bool holdOccupiedCrossings(Car& car, bool requireFree = false);
    /// The nearest boat across the way of a line's boat: the city's, and those of the lines on other waterways.
    bool hullFree(const Car& car) const;
    float hullGap(const Car& car, float best, float& leaderSpeed) const;
    bool levelLane(std::uint32_t lane) const { return lane < levelLanes_.size() && levelLanes_[lane]; }
    /// Lanes that must be reserved before driving onto them.
    bool reserved(std::uint32_t lane) const { return RoadNetwork::conflictCount(network_.lanes()[lane]) || levelLane(lane); }
    void index();
    void configureSpace();
    void addSpatial(std::uint32_t car, Vec3 point);
    template <typename F> bool nearby(Vec3 point, float radius, F&& test) const { return nearbyIn(spatial_, point, radius, test); }
    /// The cells of a square around a point: first and last column, first and last row.
    struct Cells { int x0, x1, z0, z1; };
    Cells cellsAround(Vec3 point, float radius) const;
    /// Calls `test` for each car listed near a point until it returns true.
    template <typename F> bool nearbyIn(const std::vector<std::vector<std::uint32_t>>& grid, Vec3 point, float radius, F&& test) const {
        const Cells c = cellsAround(point, radius);
        for (int z = c.z0; z <= c.z1; ++z) for (int x = c.x0; x <= c.x1; ++x)
            for (const auto car : grid[static_cast<std::size_t>(z) * static_cast<std::size_t>(spatialWidth_) + static_cast<std::size_t>(x)])
                if (test(car)) return true;
        return false;
    }
    /// On a lane change, or about to take one.
    bool changing(const Car& c) const;
    float distanceTo(const Car& car, std::size_t pathIndex) const;
    /// What a car sees ahead before it decides, worked out for every car at
    /// once at the start of a step, on the other cores: the gap to the next
    /// car and the segments up to the first crossing it has not reserved.
    struct Look {
        float gap = 0, leaderSpeed = 0;
        std::size_t crossing = 0; ///< path index of that crossing, or the end of the look
        float start = 0;          ///< metres from the front bumper to its start
        bool atCrossing = false;  ///< the look stopped at such a crossing
        bool brake = false;       ///< a lower limit ahead needs full braking
    };
    /// From path index `i`, `start` metres ahead: along the segments until a
    /// crossing whose lanes are not held yet (true) or the end of the look.
    bool lookAhead(const Car& car, std::size_t& i, float& start, bool& brake) const;
    /// Calls `visit` for each car whose front is on that segment, by index.
    template <typename F> void onSegment(std::uint32_t segment, F&& visit) const {
        for (std::uint32_t k = head_[segment]; k != kNone; k = link_[k]) visit(k);
    }
    float headStart(const Car& car) const;
    enum class Reservation { Granted, Busy, NoRoom };
    /// Reserves the lanes from path index `entry` up to the first place where
    /// the car could stop without blocking a crossing: all of them or none.
    Reservation reserve(Car& car, std::size_t entry);
    void release(Car& car, bool all);
    Vec3 pointBehind(const Car& car, float back) const;

    const RoadNetwork& network_;
    std::vector<Model> models_;
    std::vector<float> lengths_; ///< of the models
    std::vector<Car> cars_;
    std::vector<std::uint32_t> head_; ///< by front segment: the first car index there, or kNone
    std::vector<std::uint32_t> link_; ///< by car index: the next car on the same segment, or kNone
    std::vector<Look> looks_;          ///< by car index, for the current step
    WayBatch detourWays_;
    std::vector<std::pair<std::uint32_t, std::size_t>> detours_; ///< car id, last path index kept
    std::vector<std::uint32_t> used_;
    std::vector<Vec3> positions_; ///< front positions, refreshed with the traffic index
    std::vector<std::vector<std::uint32_t>> spatial_;
    std::vector<std::uint32_t> spatialUsed_;
    std::vector<std::vector<std::uint32_t>> changingSpatial_; ///< the same, for the cars on a lane change
    std::vector<std::uint32_t> changingUsed_;
    float spatialX_ = 0, spatialZ_ = 0;
    int spatialWidth_ = 1, spatialDepth_ = 1;
    std::vector<std::uint16_t> holders_; ///< per lane
    std::vector<std::uint16_t> queues_;  ///< standing cars per lane
    std::vector<Claim> claims_;          ///< per lane, oldest waiting car
    std::vector<std::uint32_t> arrivals_, halts_;
    struct Closed { std::uint32_t number; float from, to; }; ///< metres along the segment
    std::unordered_map<std::uint32_t, std::vector<Closed>> closed_; ///< by segment
    std::uint32_t nextBlock_ = 1;
    std::unordered_map<std::uint32_t, int> openSides_; ///< openSide, once worked out
    std::vector<std::vector<std::uint32_t>> roadCells_; ///< road segments by spatial cell, for openSide
    std::vector<std::vector<std::uint32_t>> levelCrossings_; ///< their road lanes
    std::vector<std::uint8_t> levelLanes_; ///< by lane: 1 on a level crossing, 2 while it is closed
    std::vector<Hull> hulls_;
    bool accidents_ = false;
    std::vector<Crash> crashes_;
    std::vector<Wreck> wrecks_;
    Random accidentRandom_; ///< apart, so that the traffic is the same with and without
    float giveUp_ = 150;    ///< seconds without moving: the driver leaves the car
    float longestTrip_ = 1e30f; ///< seconds on the road
    Random random_;
    struct TramCrossing {
        std::uint32_t tram;
        Vec3 front, along, across;
        float back, width, remaining;
        bool contains(Vec3 point) const;
    };
    std::vector<TramCrossing> tramCrossings_;
    bool overlapsTramCrossing(Vec3 front, Vec3 direction, float length) const;
    float tramCrossingGap(const Car& car, float gap) const;
    float time_ = 0;
    std::uint32_t nextId_ = 0;
    float longest_ = 5; ///< of the models
    float longestHere_ = 0, longestChanging_ = 0; ///< of the vehicles on the road, and of those in changingSpatial_
};

} // namespace ocim
