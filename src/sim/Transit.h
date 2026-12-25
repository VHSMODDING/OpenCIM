// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedPassenger.h"
#include "formats/VehicleHistory.h"
#include "sim/RoadNetwork.h"
#include "sim/Traffic.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ocim {

/// Stops, bus lines, their vehicles and the people who use them.
///
/// Distances walked, patience, stopping time, breakdowns and how a line is put
/// together come from the engine (GSystem.dll); the place where a vehicle stops
/// was measured on the original's saved games, see docs/formats/grid.md. How
/// long people take to board is this project's own choice.
class Transit {
public:
    std::uint64_t randomState() const { return random_.state(); }
    void restoreRandomState(std::uint64_t state) { random_.restoreState(state); }
    static constexpr std::uint32_t kNone = 0xFFFFFFFF;
    /// A stop's catchment area, the most one walks to it in a straight line
    /// (FUN_10119070 sets 100 m for bus and tram stops, 150 m for the others;
    /// FUN_10114560 finds the stops in reach).
    static constexpr float kCatchment[2] = {100, 150};
    /// From the last stop to the target: within this many metres along each
    /// axis (50 cells, FUN_1011a200).
    static constexpr float kWalkFromStop = 150;
    /// A vehicle leaves after 4 s at least, and 1 s after the last passenger
    /// (FUN_101152a0: the clock waits 1 s before the end while people get on).
    static constexpr float kStopTime = 4, kLastBoarding = 1;
    static constexpr float kBoarding = 1;       ///< seconds per passenger
    /// Seconds someone waits: between these two, always the same for a citizen.
    static constexpr int kMinPatience = 256, kMaxPatience = 511;
    static int patience(std::uint32_t citizen) { return kMinPatience + static_cast<int>(citizen * 2654435761u >> 24); }
    /// Chance of a breakdown per second of driving for a vehicle in that condition
    /// (FUN_101152a0). It happens at the next stop, and lasts kRepair unless
    /// repair() says otherwise.
    static float breakdownChance(float condition) {
        return condition >= 0.99999f ? 0.0f : std::min(1.0f, 0.001f * (1 - condition) / std::max(condition, 1e-3f));
    }
    /// OpenCiM's realistic wear (Remastered option): the same chance, but
    /// counted as if the condition were never below kWornFloor, so that a
    /// worn vehicle does not break down at almost every stop, and scaled by
    /// upkeep, 1.5 times at 0 to half at 100 (1 at the default 50).
    static float realisticBreakdownChance(float condition, float upkeep) {
        if (condition >= 0.99999f) return 0.0f;
        const float base = 0.001f * (1 - condition) / std::max(condition, kWornFloor);
        return base * (1.5f - std::clamp(upkeep, 0.0f, 100.0f) / 100.0f);
    }
    static constexpr float kWornFloor = 0.35f;
    static constexpr float kRepair = 60;
    /// Places in the depot for each kind of transport (vehiclepanel.script).
    static constexpr std::size_t kDepotPlaces = 6;

    struct VehicleType {
        std::string name, title;
        std::uint16_t model = 0; ///< in Traffic
        int capacity = 0, price = 0; ///< price in cents, before inflation
        float speed = 1;
        int transport = 0;           ///< 0 bus, 1 tram, 2 metro, 3 boat, 4 helicopter
        float fuel = 0, electricity = 0, reliability = 0.5f;
        float attractiveness = 1; ///< the model's $attractiveness
        /// People who get on, and as many off, each kBoarding: 1 as in the
        /// original, or every door with the Remastered option.
        int doors = 1;
        int operatingPremium = 0; ///< basis points on upkeep and energy
    };
    /// Part of a journey on one line.
    struct Leg { std::uint32_t line = kNone, from = kNone, to = kNone; };
    /// The catchment area of a place for a stop, by its kind of way.
    static float catchment(int way) { return kCatchment[way >= 2 ? 1 : 0]; }
    /// Up to three lines. Between two of them people walk to a stop within the
    /// larger catchment area of the two (FUN_10118830 links them so), maybe the same one.
    static constexpr std::size_t kMaxLegs = 3;
    struct Journey {
        std::array<Leg, kMaxLegs> legs{};
        std::uint8_t count = 0;
        std::uint8_t paid = 0; ///< kinds of line already taken, a bit each: one ticket pays for a kind
        bool empty() const { return count == 0; }
        bool changes() const { return count > 1; }
        std::uint32_t from() const { return legs[0].from; }
        void moveStop(std::uint32_t old, std::uint32_t now) {
            for (Leg& leg : legs) {
                if (leg.from == old) leg.from = now;
                if (leg.to == old) leg.to = now;
            }
        }
        void add(const Leg& leg) { if (count < kMaxLegs) legs[count++] = leg; }
        /// What is left after the first line.
        Journey rest() const {
            Journey r;
            for (std::size_t i = 1; i < count; ++i) r.add(legs[i]);
            r.paid = paid;
            return r;
        }
    };
    /// A place for a stop, with or without one. Its index is the stop's id.
    struct Stop {
        bool built = false;
        bool original = false; ///< part of the map, which shows it already
        std::uint8_t look = 1;
        float attractiveness = 0.7f; ///< the model's $attractiveness
        struct Waiting {
            std::uint32_t citizen = 0;
            std::uint8_t kind = 0;
            std::uint32_t line = 0, to = 0;
            float since = 0;
            Journey rest{}; ///< lines to take after this one
            std::uint8_t paid = 0; ///< kinds of line already taken on this trip
            /// 0 calm, 1 from half the patience, 2 from three quarters.
            int mood() const {
                const float limit = static_cast<float>(patience(citizen));
                return since >= limit * 0.75f ? 2 : since >= limit * 0.5f ? 1 : 0;
            }
        };
        std::vector<Waiting> queue;
        struct Gone { std::uint32_t line = 0; float seconds = 0; };
        std::vector<Gone> gone; ///< who left angry, for a while
        std::optional<float> todaysAttractiveness; ///< set by the game's scripts
        std::string name;
    };
    struct Passenger {
        std::uint32_t citizen = 0, to = 0;
        std::uint8_t kind = 0;
        Journey rest{}; ///< lines to take after this one
        std::uint8_t paid = 0; ///< kinds of line taken so far, this one included
    };
    struct Vehicle : VehicleHistory {
        std::uint32_t id = 0;        ///< never given twice
        std::uint16_t type = 0;
        std::uint32_t car = kNone;   ///< in Traffic, none while it waits for room on the road
        std::uint32_t stop = kNone;  ///< where it stands, or goes
        bool standing = false;
        bool finishingService = false; ///< withdraw at the next stop after closing
        float timer = 0, exchange = 0;
        float stood = 0;             ///< seconds since it stopped there
        std::vector<Passenger> aboard;
        bool failing = false;        ///< breaks down at the next stop
        float broken = 0;            ///< seconds until it is repaired
        std::size_t stopsSinceLaunch = 0;
        float dispatchWait = 0;

    };
    /// From one stop of a line to the next.
    struct Hop {
        std::vector<std::uint32_t> route; ///< empty if there is no way
        float seconds = 0;                ///< estimate, including the stop
        float length = 0;                 ///< metres
    };
    struct Line {
        std::uint32_t id = 0;
        int transport = 0; ///< 0 bus, 1 tram, 2 metro: what runs on it and where its stops stand
        bool active = true;
        int serviceStart = 0, serviceEnd = 0; ///< minutes since midnight; equal means 24 h
        bool serviceOpen = true;
        bool closed = true; ///< the last stop leads back to the first; nothing runs on an open line
        std::optional<float> ticket; ///< cents, set by the game's scripts
        std::vector<std::uint32_t> stops;
        /// Who got on at each stop, and the seconds they had waited, all together.
        struct Use { std::size_t carried = 0; double waited = 0; };
        std::map<std::uint32_t, Use> use;
        std::vector<Hop> hops;
        std::uint32_t shuttleSection = kNone; ///< shared section where the service reverses
        std::vector<Vehicle> vehicles;
        std::size_t carried = 0;
        double waited = 0; ///< seconds, all passengers together
        std::size_t changed = 0; ///< passengers who came from another line
    };
    /// Someone got off. With more of the journey left, they walk to its next stop.
    struct Arrival {
        std::uint32_t citizen = 0, stop = 0;
        Journey next{};
        std::uint8_t used = 0;
        std::optional<Vec3> from; ///< where they set out on foot: the door they left by, else the stop
    };
    /// Someone who went in or out by a door of a vehicle at a stop, for the
    /// walk through it (the doors' paths of the vehicle's model).
    struct DoorUse {
        std::uint32_t car = 0, citizen = 0, stop = 0;
        std::uint8_t kind = 0;
        int door = 0;        ///< which of the vehicle's doors that turn
        bool enter = false;
        std::size_t queued = 0; ///< place they had in the queue
    };
    struct Boarding {
        std::uint32_t line = 0;
        std::size_t vehicle = 0;
        std::uint8_t kind = 0;
        std::uint32_t citizen = 0, vehicleId = 0;
        float waited = 0;
        bool alreadyPaid = false; ///< took a line of that kind before on this trip
    };
    struct Breakdown { std::uint32_t line = 0; std::size_t vehicle = 0; };
    /// Where a vehicle's doors are (FUN_101152a0): opening in the first second
    /// at a stop, open, closing in the last second, when nobody gets on or off
    /// any more. `fraction` of the opening or the closing.
    struct Doors { bool closing = false; float fraction = 1; };
    /// None while they are shut: on the way, or broken down.
    static std::optional<Doors> doors(const Vehicle& v) {
        if (!v.standing || v.broken > 0) return std::nullopt;
        if (v.stood < 1) return Doors{false, v.stood};
        if (v.timer < kLastBoarding) return Doors{true, std::clamp(1 - v.timer / kLastBoarding, 0.0f, 1.0f)};
        return Doors{false, 1};
    }
    /// The doors of a vehicle started to open (or to close), for their sounds.
    struct DoorEvent { std::uint32_t car = 0, stop = 0; bool closing = false; };
    std::vector<DoorEvent> takeDoorEvents() { return std::exchange(doorEvents_, {}); }
    struct Stats { std::size_t lines = 0, vehicles = 0, aboard = 0, waiting = 0, carried = 0; float meanWait = 0; };

    Transit(const RoadNetwork& network, std::vector<VehicleType> types, std::uint64_t seed = 1);

    const std::vector<VehicleType>& types() const { return types_; }
    const std::vector<RoadNetwork::StopSite>& sites() const { return network_.stopSites(); }
    const std::vector<Stop>& stops() const { return stops_; }
    const std::vector<Line>& lines() const { return lines_; }
    const Line* line(std::uint32_t id) const;
    Stats stats() const;

    /// Closest place for a stop on that kind of way, or kNone.
    std::uint32_t nearestSite(Vec3 point, float reach, int way = RoadNetwork::Road) const;
    void buildStop(std::uint32_t stop, std::uint8_t look, bool original = false, float attractiveness = 0.7f);
    /// The map's own model of the stop is no longer shown.
    void drawAnew(std::uint32_t stop) { stops_[stop].original = false; }
    /// The stop gets another model, which shows instead of the map's.
    void changeLook(std::uint32_t stop, std::uint8_t look, float attractiveness);
    /// Ticket prices in cents and upkeep levels of the stops (0 to 100), by
    /// kind of transport, as the citizens weigh them.
    void setFares(const std::array<float, 5>& tickets, const std::array<int, 5>& stopCare) {
        tickets_ = tickets;
        stopCare_ = stopCare;
    }
    /// A stop's attractiveness today: its model's, times the effect of its upkeep (player.script).
    float attractiveness(std::uint32_t stop) const;
    /// False while a line uses the stop. The map's own stops only with `original`.
    bool removeStop(std::uint32_t stop, bool original = false);
    /// Is there a line through that stop?
    bool used(std::uint32_t stop) const;
    /// The rails under a stop were replaced: it goes on at another place, with
    /// its lines, passengers and name. Call rerouted() after.
    void moveStop(std::uint32_t from, std::uint32_t to);
    /// Vehicles on ways that are gone, or about to take one, start again at their stop.
    void leaveRemoved(Traffic& traffic);

    /// The network changed: new places for stops, other ways between them.
    void rerouted();

    /// A line made by the game's scripts starts open (closed = false).
    std::uint32_t createLine(int transport = 0, bool closed = true);
    /// Adds a stop as the game's "add stop" tool does (FUN_10119660): at the
    /// end of an open line, the first stop again closes it; on a closed line
    /// where the detour is the shortest. False if it cannot.
    bool extend(std::uint32_t line, std::uint32_t stop);
    /// FUN_10119980: the first stop of a closed line only opens it.
    void shorten(std::uint32_t line, std::size_t index);
    /// Puts a line back as it was before a stop was tried on it.
    void restore(std::uint32_t line, std::vector<std::uint32_t> stops, bool closed);
    bool restoreVehicleMotion(std::uint32_t line, std::size_t index, const VehicleMotion& state, Traffic& traffic);
    bool restoreNativeVehicle(std::uint32_t line, std::size_t index, std::uint32_t stop, float timer,
                              const std::optional<VehicleMotion>& motion, Traffic& traffic);
    void resetNativeTraffic(Traffic& traffic, const std::vector<GridMap::SavedLine>& saved);
    void restoreLineHistory(std::uint32_t id,bool closed,bool serviceOpen,std::optional<float> ticket,
                            std::size_t carried,std::size_t changed,double waited,std::map<std::uint32_t,Line::Use> use);
    void restoreVehicleHistory(std::uint32_t line, std::size_t index, const VehicleHistory& history);
    /// FUN_10119b90: two stops change places.
    void swapStops(std::uint32_t line, std::size_t a, std::size_t b);
    /// Its vehicles go to the depot.
    void removeLine(std::uint32_t id, Traffic& traffic);
    /// Adds a built stop at the end. False if the line has it already, or if
    /// the stop is not on the line's kind of way: rails for trams, roads for
    /// buses, metro tracks for trains.
    bool addStop(std::uint32_t line, std::uint32_t stop);
    void takeStopOff(std::uint32_t line, std::size_t index);
    /// The vehicle starts at the stop with that index, when there is one. Only vehicles of the line's kind.
    /// Without an index (kSpread), at the stop furthest along the line from the vehicles already on it.
    static constexpr std::size_t kSpread = static_cast<std::size_t>(-1);
    bool addVehicle(std::uint32_t line, std::uint16_t type, std::size_t at = kSpread, float condition = 1, double metres = 0);
    /// The index of the stop furthest along the line, by its hops, from the stops its vehicles go to.
    std::size_t spreadStart(const Line& line) const;
    void removeVehicle(std::uint32_t line, std::size_t index, Traffic& traffic);
    /// The vehicle and its line, by Vehicle::id.
    std::pair<const Line*, std::size_t> locate(std::uint32_t vehicle) const;
    /// What runs on a line without stops and vehicles.
    void setTransport(std::uint32_t line, int transport);
    /// Vehicles bought and kept off the lines: they cost nothing and do not wear.
    const std::vector<Vehicle>& depot() const { return depot_; }
    std::size_t inDepot(int transport) const;
    /// A new vehicle for the depot. False if it is full.
    bool store(std::uint16_t type);
    /// From a line to the depot. Passengers get off at the next stop.
    bool park(std::uint32_t line, std::size_t index, Traffic& traffic);
    /// From the depot to the end of a line.
    bool dispatch(std::size_t index, std::uint32_t line);
    void removeFromDepot(std::size_t index);
    /// Daily hours in game-clock minutes; equal endpoints mean 24 h service.
    void setServiceHours(std::uint32_t id, int start, int end);
    void setHour(float hour);
    static bool serviceAt(int start, int end, float hour);
    /// A manually paused line withdraws its vehicles immediately.
    void setActive(std::uint32_t line, bool active, Traffic& traffic);

    /// Who travels, as the engine weighs a journey.
    struct Rider {
        float walkSpeed = 1.4f;     ///< m/s, the `this.speed` of the citizen's model
        float significance = 0.15f; ///< setPriceSignificance of the citizen's kind
        Random* random = nullptr;   ///< none: the middle of each random range
    };
    /// The cheapest journey, three lines at most, as FUN_1011a200 weighs it, if
    /// it costs less than `limit` (seconds).
    struct Choice {
        Journey journey;
        float cost = 0;
        float fare = 0; ///< part of the cost due to tickets, one per kind of line (FUN_100d18f0)
    };
    std::optional<Choice> plan(Vec3 from, Vec3 to, const Rider& rider, float limit, unsigned kinds = ~0u) const;
    /// The cheapest journey if it costs less than walking.
    std::optional<Journey> plan(Vec3 from, Vec3 to) const {
        const Rider rider;
        const auto c = plan(from, to, rider, distance(from, to) / rider.walkSpeed);
        return c ? std::optional<Journey>(c->journey) : std::nullopt;
    }
    static float distance(Vec3 a, Vec3 b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z)); }
    /// A citizen has come to the first stop of a journey.
    void wait(std::uint32_t citizen, std::uint8_t kind, const Journey& journey);
    bool restorePassenger(const SavedPassenger& passenger, bool apply=true);
    void step(float seconds, Traffic& traffic);
    /// Who got off, and who does not want to wait any longer, since the last call.
    struct PendingArrival { Arrival arrival; float left=0; bool delayed=false; };
    std::vector<PendingArrival> pendingArrivals() const;
    std::vector<Arrival> takeArrivals() { return std::exchange(arrivals_, {}); }
    std::vector<std::uint32_t> takeDeserters() { return std::exchange(deserters_, {}); }
    /// Among the deserters, those whose patience ran out, and the stop they
    /// leave angry (FUN_100cc990: they walk away with the angry mood).
    struct Angry { std::uint32_t citizen = 0, stop = 0; };
    std::vector<Angry> takeAngry() { return std::exchange(angry_, {}); }
    /// Who got on since the last call, to make them pay (unless alreadyPaid).
    std::vector<Boarding> takeBoardings() { return std::exchange(boardings_, {}); }
    std::vector<DoorUse> takeDoorUses() { return std::exchange(doorUses_, {}); }
    /// The vehicle of that car does not leave before `seconds`: someone still
    /// walks through its doors.
    void holdVehicle(std::uint32_t car, float seconds);
    /// The citizen who got off comes out of the door in `seconds`, at `from`
    /// (none: from the stop, or the station's entrance).
    void delayArrival(std::uint32_t citizen, float seconds, std::optional<Vec3> from);
    /// The ways into the stations from the street: under the ground, the
    /// stations' entrances (station_metroEntrance).
    void setEntrances(std::vector<Vec3> entrances) { entrances_ = std::move(entrances); }
    /// Stops other than the metro's that are reached by stairs: the monorail's
    /// platforms, up in the air.
    void setRaised(std::vector<std::uint32_t> stops) { raised_ = std::move(stops); }
    /// The stop is reached by the stairs of its station: the metro's, and the raised ones.
    bool climbs(std::uint32_t stop) const {
        return sites()[stop].way == RoadNetwork::Metro || std::find(raised_.begin(), raised_.end(), stop) != raised_.end();
    }
    /// Where one walks to, or from, to use a stop coming from `toward`: an
    /// entrance of its station within reach, the nearest to `toward`, or the stop.
    Vec3 walkPoint(std::uint32_t stop, Vec3 toward) const;
    /// Vehicles that broke down since the last call. repair() says how long each stays still.
    std::vector<Breakdown> takeBreakdowns() { return std::exchange(breakdowns_, {}); }
    void repair(const Breakdown& breakdown, float seconds);
    // What the game's scripts set.
    void setTicket(std::uint32_t line, float cents);
    void setStopAttractiveness(std::uint32_t stop, float value);
    void setStopName(std::uint32_t stop, std::string name);
    void setCondition(std::uint32_t line, std::size_t vehicle, float condition, std::optional<double> metres = std::nullopt, std::optional<std::size_t> carried = std::nullopt);
    float ticket(const Line& line) const;
    /// 0 to 3, as the game's faces: someone waits long, very long, two left (FUN_101110c0).
    int mood(std::uint32_t stop) const;
    /// Stops of the line from which one walks to a line in service of those kinds.
    std::size_t connectedStops(const Line& line, unsigned kinds) const;
    /// Money a passenger paid, kept by the vehicle.
    void credit(const Boarding& boarding, std::int64_t cents);
    /// Vehicles at the end of a month: wear, and their takings start again.
    void closeMonth(const std::array<int, 5>& care);
    /// OpenCiM's realistic wear and breakdowns instead of the original's.
    void setRealisticWear(bool on) { realisticWear_ = on; }
    bool realisticWear() const { return realisticWear_; }
    void setUpkeep(std::uint32_t line, std::size_t vehicle, float upkeep);
    /// The realistic wear of a vehicle at the end of a month (the game's
    /// scripts call it through the vehicle): its new condition, which it takes.
    float wearMonth(std::uint32_t line, std::size_t vehicle, float reliability, int care, double ageYears);

private:
    float serviceHour_ = 8.5f;
    void refreshService(Line& line);
    Line* find(std::uint32_t id);
    void updateHops(Line& line);
    bool usable(const Line& line) const;
    /// Every line of the journey still runs and serves its stops.
    bool valid(const Journey& journey) const;
    /// Seconds a vehicle takes round the line, and between two of its stops.
    float loop(const Line& line) const;
    void withdraw(Vehicle& vehicle, Traffic& traffic);
    void stand(Line& line, Vehicle& vehicle, float seconds, Traffic& traffic, bool relief);
    /// Tells those who wait for a line that does not serve them any more.
    void disappoint(const Line& line);

    const RoadNetwork& network_;
    std::vector<VehicleType> types_;
    std::vector<Stop> stops_;
    std::vector<Line> lines_;
    std::vector<Vehicle> depot_;
    std::vector<Arrival> arrivals_;
    std::vector<std::uint32_t> deserters_;
    std::vector<Angry> angry_;
    std::vector<Boarding> boardings_;
    std::vector<DoorUse> doorUses_;
    std::vector<DoorEvent> doorEvents_;
    using Held=PendingArrival;
    std::vector<Held> held_;
    std::vector<Vec3> entrances_;
    std::vector<std::uint32_t> raised_;
    std::vector<Breakdown> breakdowns_;
    bool realisticWear_ = false;
    Random random_;
    std::array<float, 5> tickets_{380, 420, 520, 650, 1250};
    std::array<int, 5> stopCare_{50, 50, 50, 50, 50};
    std::uint32_t nextLine_ = 1, nextVehicle_ = 1;
};

} // namespace ocim
