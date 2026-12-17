// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sim/RoadNetwork.h"
#include "sim/Traffic.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ocim {

/// Stops, bus lines, their vehicles and the people who use them.
///
/// The distances walked come from the engine (GSystem.dll), the stopping time
/// and the place where a vehicle stops were measured on the original's saved
/// games, see docs/formats/grid.md. How long people take to board or lose
/// patience is this project's own choice.
class Transit {
public:
    static constexpr std::uint32_t kNone = 0xFFFFFFFF;
    /// A stop's catchment area, the most one walks to it in a straight line
    /// (FUN_10119070 sets 100 m for bus and tram stops, 150 m for the others;
    /// FUN_10114560 finds the stops in reach).
    static constexpr float kCatchment[2] = {100, 150};
    /// From the last stop to the target: within this many metres along each
    /// axis (50 cells, FUN_1011a200).
    static constexpr float kWalkFromStop = 150;
    static constexpr float kStopTime = 3;       ///< seconds after the last passenger
    static constexpr float kBoarding = 1;       ///< seconds per passenger
    static constexpr float kPatience = 480;     ///< seconds at a stop
    /// Chance of a breakdown per day of driving for a vehicle in that
    /// condition: (1 - condition) * (1.2 - reliability) * kBreakdowns. The
    /// engine decides it in the original, with an unknown rule.
    static constexpr float kBreakdowns = 0.05f;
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
        bool paid = false; ///< after a change: the ticket was paid on the first line
        bool empty() const { return count == 0; }
        bool changes() const { return count > 1; }
        std::uint32_t from() const { return legs[0].from; }
        void add(const Leg& leg) { if (count < kMaxLegs) legs[count++] = leg; }
        /// What is left after the first line.
        Journey rest() const {
            Journey r;
            for (std::size_t i = 1; i < count; ++i) r.add(legs[i]);
            r.paid = true;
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
            bool paid = false; ///< changing lines: the ticket is paid
        };
        std::vector<Waiting> queue;
    };
    struct Passenger {
        std::uint32_t citizen = 0, to = 0;
        std::uint8_t kind = 0;
        Journey rest{}; ///< lines to take after this one
    };
    struct Vehicle {
        std::uint16_t type = 0;
        std::uint32_t car = kNone;   ///< in Traffic, none while it waits for room on the road
        std::uint32_t stop = kNone;  ///< where it stands, or goes
        bool standing = false;
        float timer = 0, exchange = 0;
        std::vector<Passenger> aboard;
        std::size_t carried = 0;
        float condition = 1;         ///< 1 when new
        double metres = 0;           ///< driven since it was bought
        std::int64_t earned = 0, earnedLastMonth = 0; ///< cents
        float broken = 0;            ///< seconds until it is repaired
        int breakdowns = 0;
    };
    /// From one stop of a line to the next.
    struct Hop {
        std::vector<std::uint32_t> route; ///< empty if there is no way
        float seconds = 0;                ///< estimate, including the stop
    };
    struct Line {
        std::uint32_t id = 0;
        int transport = 0; ///< 0 bus, 1 tram, 2 metro: what runs on it and where its stops stand
        bool active = true;
        std::vector<std::uint32_t> stops;
        std::vector<Hop> hops;
        std::vector<Vehicle> vehicles;
        std::size_t carried = 0;
        double waited = 0; ///< seconds, all passengers together
        std::size_t changed = 0; ///< passengers who came from another line
    };
    /// Someone got off. With more of the journey left, they walk to its next stop.
    struct Arrival { std::uint32_t citizen = 0, stop = 0; Journey next{}; };
    struct Boarding { std::uint32_t line = 0; std::size_t vehicle = 0; std::uint8_t kind = 0; };
    struct Breakdown { std::uint32_t line = 0; std::size_t vehicle = 0; };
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
    /// Ticket prices in cents and upkeep levels of the stops (0 to 100), by
    /// kind of transport, as the citizens weigh them.
    void setFares(const std::array<float, 5>& tickets, const std::array<int, 5>& stopCare) {
        tickets_ = tickets;
        stopCare_ = stopCare;
    }
    /// A stop's attractiveness today: its model's, times the effect of its upkeep (player.script).
    float attractiveness(std::uint32_t stop) const;
    /// False while a line uses the stop.
    bool removeStop(std::uint32_t stop);

    /// The network changed: new places for stops, other ways between them.
    void rerouted();

    std::uint32_t createLine(int transport = 0);
    /// Its vehicles go to the depot.
    void removeLine(std::uint32_t id, Traffic& traffic);
    /// Adds a built stop at the end. False if the line has it already, or if
    /// the stop is not on the line's kind of way: rails for trams, roads for
    /// buses, metro tracks for trains.
    bool addStop(std::uint32_t line, std::uint32_t stop);
    void takeStopOff(std::uint32_t line, std::size_t index);
    /// The vehicle starts at the stop with that index. Only vehicles of the line's kind.
    bool addVehicle(std::uint32_t line, std::uint16_t type, std::size_t at = 0, float condition = 1, double metres = 0);
    void removeVehicle(std::uint32_t line, std::size_t index, Traffic& traffic);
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
    /// A paused line has no vehicles on the road.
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
    std::optional<Choice> plan(Vec3 from, Vec3 to, const Rider& rider, float limit) const;
    /// The cheapest journey if it costs less than walking.
    std::optional<Journey> plan(Vec3 from, Vec3 to) const {
        const Rider rider;
        const auto c = plan(from, to, rider, distance(from, to) / rider.walkSpeed);
        return c ? std::optional<Journey>(c->journey) : std::nullopt;
    }
    static float distance(Vec3 a, Vec3 b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z)); }
    /// A citizen has come to the first stop of a journey.
    void wait(std::uint32_t citizen, std::uint8_t kind, const Journey& journey);
    void step(float seconds, Traffic& traffic);
    /// Who got off, and who does not want to wait any longer, since the last call.
    std::vector<Arrival> takeArrivals() { return std::exchange(arrivals_, {}); }
    std::vector<std::uint32_t> takeDeserters() { return std::exchange(deserters_, {}); }
    /// Who got on since the last call, to make them pay.
    std::vector<Boarding> takeBoardings() { return std::exchange(boardings_, {}); }
    /// Vehicles that broke down since the last call. Each stays still until repair() says how long.
    std::vector<Breakdown> takeBreakdowns() { return std::exchange(breakdowns_, {}); }
    void repair(const Breakdown& breakdown, float seconds, Traffic& traffic);
    /// Money a passenger paid, kept by the vehicle.
    void credit(const Boarding& boarding, std::int64_t cents);
    /// Vehicles at the end of a month: wear, and their takings start again.
    void closeMonth(const std::array<int, 5>& care);

private:
    Line* find(std::uint32_t id);
    void updateHops(Line& line);
    bool usable(const Line& line) const;
    /// Every line of the journey still runs and serves its stops.
    bool valid(const Journey& journey) const;
    /// Seconds a vehicle takes round the line, and between two of its stops.
    float loop(const Line& line) const;
    void withdraw(Vehicle& vehicle, Traffic& traffic);
    void stand(Line& line, Vehicle& vehicle, float seconds, Traffic& traffic);
    /// Tells those who wait for a line that does not serve them any more.
    void disappoint(const Line& line);

    const RoadNetwork& network_;
    std::vector<VehicleType> types_;
    std::vector<Stop> stops_;
    std::vector<Line> lines_;
    std::vector<Vehicle> depot_;
    std::vector<Arrival> arrivals_;
    std::vector<std::uint32_t> deserters_;
    std::vector<Boarding> boardings_;
    std::vector<Breakdown> breakdowns_;
    Random random_;
    std::array<float, 5> tickets_{380, 420, 520, 650, 1250};
    std::array<int, 5> stopCare_{50, 50, 50, 50, 50};
    std::uint32_t nextLine_ = 1;
};

} // namespace ocim
