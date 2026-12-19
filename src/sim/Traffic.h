// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sim/Agent.h"
#include "sim/RoadNetwork.h"

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace ocim {

/// Vehicles that follow a route along the lanes, keep their distance and give
/// way at intersections.
///
/// Speeds and lengths follow what the original scenario maps store. Those show
/// no priority at intersections, only that cars hardly ever wait there. Here the
/// first to arrive goes first; the reservations are this project's own.
class Traffic {
public:
    /// A car, or one part of an articulated lorry.
    struct Unit {
        std::uint16_t kind = 0;
        float front = 2, rear = 2; ///< metres from the origin to the bumpers
    };
    struct Model {
        std::vector<Unit> units;
        float speed = 1, acceleration = 2;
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
        Vec3 tint{1, 1, 1};
        bool service = false;            ///< stays at the end of its route until proceed()
        bool halted = false;
        bool reversed = false;          ///< a metro has switched to its other driving cab
        bool emergencyService = false;   ///< an ambulance, police car or fire engine on a call
        bool emergency = false;          ///< responding with priority and warning lights
        float passingCooldown = 0;
        float halt = 0;                  ///< where to stop on the last segment, in metres
        float stalled = 0;               ///< seconds it cannot move, broken down
        float age = 0;                   ///< seconds since it set out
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
    /// Seconds along a route at the speed limits, for that model.
    float seconds(std::uint16_t model, const std::vector<std::uint32_t>& route) const;
    void step(float seconds);

    static constexpr std::uint32_t kNone = 0xFFFFFFFF;
    std::uint16_t addModel(Model model);
    /// The network has new lanes.
    void grow();
    /// Puts a vehicle of a line on the road, standing with its front `halt`
    /// metres along a segment. Returns its id, or kNone while there is no room.
    std::uint32_t launch(std::uint16_t model, std::uint32_t segment, float halt, Vec3 tint, bool emergency = false);
    /// Sends a halted vehicle on. False if there is no way. With an
    /// alternative, it takes the nearer of the two places.
    bool proceed(std::uint32_t id, std::uint32_t segment, float halt, std::uint32_t alternative = kNone, float alternativeHalt = 0);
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
    /// Ids of the vehicles that reached their halt since the last call.
    std::vector<std::uint32_t> takeHalts() { return std::exchange(halts_, {}); }

    /// Drivers that reached their destination since the last call.
    std::vector<std::uint32_t> takeArrivals() { return std::exchange(arrivals_, {}); }

    const std::vector<Car>& cars() const { return cars_; }
    const std::vector<Model>& models() const { return models_; }
    void appendAgents(const Car& car, std::vector<Agent>& out) const;
    Stats stats() const;
    /// A moving vehicle near a pedestrian's next crossing, on the same rule
    /// as the simulation's former full scan.
    bool crossingDanger(Vec3 point) const;
    /// Distance between the front of a car and the rear of the next one on its
    /// path, or a large number.
    float gapAhead(const Car& car, float& leaderSpeed) const;

private:
    struct Claim { std::uint32_t car = 0; float since = 0, seen = -10; };

    void plan(Car& car);
    bool reverseTrain(Car& car, std::uint32_t destination, float halt);
    void tryPass(Car& car, float gap);
    void index();
    void configureSpace();
    void addSpatial(std::uint32_t car, Vec3 point);
    bool nearby(Vec3 point, float radius, const std::function<bool(std::uint32_t)>& test) const;
    float distanceTo(const Car& car, std::size_t pathIndex) const;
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
    std::vector<std::vector<std::uint32_t>> onSegment_; ///< car indices by front segment
    std::vector<std::uint32_t> used_;
    std::vector<Vec3> positions_; ///< front positions, refreshed with the traffic index
    std::vector<std::vector<std::uint32_t>> spatial_;
    std::vector<std::uint32_t> spatialUsed_;
    float spatialX_ = 0, spatialZ_ = 0;
    int spatialWidth_ = 1, spatialDepth_ = 1;
    std::vector<std::uint16_t> holders_; ///< per lane
    std::vector<std::uint16_t> queues_;  ///< standing cars per lane
    std::vector<Claim> claims_;          ///< per lane, oldest waiting car
    std::vector<std::uint32_t> arrivals_, halts_;
    float giveUp_ = 150;    ///< seconds without moving: the driver leaves the car
    float longestTrip_ = 1e30f; ///< seconds on the road
    Random random_;
    float time_ = 0;
    std::uint32_t nextId_ = 0;
    float longest_ = 5;
};

} // namespace ocim
