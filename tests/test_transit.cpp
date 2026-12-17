// SPDX-License-Identifier: GPL-3.0-or-later
// The loop road, its stops and the vehicles below are invented for the tests.
#include "game/ObjectCatalog.h"
#include "sim/Transit.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>

using namespace ocim;

namespace {

/// A round one-way road of four tiles, with a place for a stop on each.
RoadNetwork loopRoad() {
    constexpr float kRadius = 200;
    RoadNetwork n;
    for (int tile = 0; tile < 4; ++tile) {
        const auto at = [&](float quarter) {
            const float a = (static_cast<float>(tile) + quarter) * kPi / 2;
            return std::pair{Vec3{std::cos(a) * kRadius, 0, std::sin(a) * kRadius}, Vec3{-std::sin(a), 0, std::cos(a)}};
        };
        const Vec3 middle = at(0.5f).first;
        std::vector<PathNode> nodes;
        for (int i = 0; i <= 4; ++i) {
            PathNode p;
            p.name = "t-a" + std::to_string(i);
            const auto [position, forward] = at(static_cast<float>(i) / 4);
            p.position = position - middle;
            p.forward = forward;
            nodes.push_back(p);
        }
        const std::size_t first = n.segments().size();
        n.addTile(RoadNetwork::tileLanes(nodes, "this.setPathFlags(\"t-a1\", GRID_PATH_STOP);"), middle, 0, 15);
        n.addStopSites(first, middle, 0, RoadNetwork::StopSite::Road::Small, false);
    }
    n.connect();
    return n;
}

struct World {
    RoadNetwork network = loopRoad();
    Traffic traffic{network, {}, 1};
    Transit transit;
    std::uint32_t line = 0;

    explicit World(int capacity) : transit(network, {type(capacity)}) {
        Traffic::Model bus;
        bus.units = {{0, 4, 4}};
        traffic.addModel(bus);
        line = transit.createLine();
        for (std::uint32_t s = 0; s < 4; ++s) {
            transit.buildStop(s, 1);
            REQUIRE(transit.addStop(line, s));
        }
    }
    static Transit::VehicleType type(int capacity) {
        Transit::VehicleType t;
        t.capacity = capacity;
        return t;
    }
    void run(float seconds) {
        for (float t = 0; t < seconds; t += 0.05f) {
            transit.step(0.05f, traffic);
            traffic.step(0.05f);
        }
    }
};

/// A journey on one line.
Transit::Journey trip(std::uint32_t line, std::uint32_t from, std::uint32_t to) {
    Transit::Journey j;
    j.add({line, from, to});
    return j;
}

} // namespace

TEST_SUITE("transit") {

TEST_CASE("places for stops come from the flag of the road") {
    const RoadNetwork n = loopRoad();
    REQUIRE(n.stopSites().size() == 4);
    const auto& s = n.stopSites()[0];
    CHECK(s.segment == 2); // after the flagged one
    CHECK(s.halt == doctest::Approx(5));
    CHECK(n.segments()[1].stop);
    CHECK_FALSE(n.segments()[2].stop);
}

TEST_CASE("a stop faces the direction of its lane") {
    const auto node = [](const char* name, float x, float z, float way) {
        PathNode p;
        p.name = name;
        p.position = {x, 0, z};
        p.forward = {way, 0, 0};
        return p;
    };
    const auto lanes = RoadNetwork::tileLanes({node("t-a0", 6, -1.5f, -1), node("t-a1", 0, -1.5f, -1), node("t-a2", -6, -1.5f, -1),
                                               node("t-b0", -6, 1.5f, 1), node("t-b1", 0, 1.5f, 1), node("t-b2", 6, 1.5f, 1)},
                                              "this.setPathFlags(\"t-a0\", GRID_PATH_STOP); this.setPathFlags(\"t-b0\", GRID_PATH_STOP);");
    RoadNetwork n;
    n.addTile(lanes, {100, 0, 50}, 0, 10);
    n.addStopSites(0, {100, 0, 50}, 0, RoadNetwork::StopSite::Road::Small, false);
    n.connect();
    REQUIRE(n.stopSites().size() == 2);
    CHECK(n.stopSites()[0].position.z == doctest::Approx(47)); // on the side of its own lane
    CHECK(n.stopSites()[0].yaw == doctest::Approx(kPi));
    CHECK(n.stopSites()[1].position.z == doctest::Approx(53));
    CHECK(n.stopSites()[1].yaw == doctest::Approx(0));
}

namespace {
PathNode node(std::string name, float x, float z, float way) {
    PathNode p;
    p.name = std::move(name);
    p.position = {x, 0, z};
    p.forward = {way, 0, 0};
    return p;
}
/// A straight lane along x, one node every 6 m.
void straight(std::vector<PathNode>& nodes, const std::string& letter, float from, float to, float z) {
    const float way = to > from ? 1.0f : -1.0f;
    for (int i = 0; i * 6 <= std::abs(to - from); ++i) nodes.push_back(node("t-" + letter + std::to_string(i), from + way * 6 * i, z, way));
}
} // namespace

TEST_CASE("a metro station has one place per track, served from both sides") {
    // As in metrou_station0: on each track a lane ends in the middle, flagged
    // GRID_PATH_STOP on its last segment, and one comes the other way, flagged
    // GRID_PATH_ALTERNATIVE_STOP.
    std::vector<PathNode> nodes;
    straight(nodes, "i", 48, 0, -4.5f);
    straight(nodes, "j", 0, -48, -4.5f);
    straight(nodes, "o", -48, 0, -4.5f);
    straight(nodes, "p", 0, 48, -4.5f);
    const auto lanes = RoadNetwork::tileLanes(nodes, "this.setPathFlags(\"t-i7\", GRID_PATH_STOP); this.setPathFlags(\"t-o7\", GRID_PATH_ALTERNATIVE_STOP);");
    RoadNetwork n;
    n.addTile(lanes, {500, 0, 300}, 0, 30, RoadNetwork::Metro);
    n.addPlatforms(0);
    n.connect();
    REQUIRE(n.stopSites().size() == 1);
    const auto& site = n.stopSites()[0];
    CHECK(site.way == RoadNetwork::Metro);
    CHECK(site.position.x == doctest::Approx(500));
    CHECK(site.position.z == doctest::Approx(295.5f));
    // The front of the train 40.5 m past the middle, in either direction.
    REQUIRE(site.alternative != RoadNetwork::kNone);
    CHECK(n.position(site.segment, site.halt).x == doctest::Approx(459.5f));
    CHECK(n.position(site.alternative, site.alternativeHalt).x == doctest::Approx(540.5f));
}

TEST_CASE("a metro train turns round at the end of the line") {
    // metrou_deadend: in on the lane flagged GRID_PATH_END, out on the one flagged GRID_PATH_START.
    const auto lanes = RoadNetwork::tileLanes({node("t-a0", 1.5f, -1.5f, -1), node("t-a1", -4.5f, -1.5f, -1), node("t-b0", -4.5f, 1.5f, 1), node("t-b1", 1.5f, 1.5f, 1)},
                                              "this.setPathFlags(\"t-a0\", GRID_PATH_START); this.setPathFlags(\"t-b0\", GRID_PATH_END);");
    RoadNetwork n;
    n.addTile(lanes, {0, 0, 0}, 0, 30, RoadNetwork::Metro);
    n.connect();
    REQUIRE(n.segments().size() == 2);
    const auto in = n.segments()[0].from.z > 0 ? 0u : 1u; // lane b, flagged GRID_PATH_END
    REQUIRE(n.segments()[in].nextCount == 1);
    CHECK(n.next(n.segments()[in], 0) == 1 - in);
    CHECK(n.segments()[1 - in].nextCount == 0);
}

TEST_CASE("a bus goes round and carries people to their stop") {
    World w(2);
    CHECK_FALSE(w.transit.addStop(w.line, 1)); // the line has it already
    CHECK_FALSE(w.transit.removeStop(1));      // in use
    REQUIRE(w.transit.addVehicle(w.line, 0));
    for (std::uint32_t citizen = 10; citizen < 13; ++citizen) w.transit.wait(citizen, 0, trip(w.line, 1, 3));
    CHECK(w.transit.stats().waiting == 3);

    w.run(60); // about 310 m between two stops
    CHECK(w.transit.stats().aboard == 2); // no room for the third
    CHECK(w.transit.stats().waiting == 1);
    std::vector<Transit::Arrival> arrived;
    for (int i = 0; i < 300; ++i) {
        w.run(1);
        for (const auto& a : w.transit.takeArrivals()) arrived.push_back(a);
    }
    REQUIRE(arrived.size() == 3);
    for (const auto& a : arrived) CHECK(a.stop == 3);
    CHECK(w.transit.stats().carried == 3);
    CHECK(w.transit.stats().meanWait > 10);
    CHECK(w.transit.takeDeserters().empty());
}

TEST_CASE("a bus stands with its front at the stop, for three seconds") {
    World w(5);
    REQUIRE(w.transit.addVehicle(w.line, 0));
    float standing = 0;
    int halts = 0;
    bool before = true;
    for (int i = 0; i < 2400; ++i) {
        w.transit.step(0.05f, w.traffic);
        w.traffic.step(0.05f);
        REQUIRE(w.traffic.cars().size() == 1);
        const auto& car = w.traffic.cars()[0];
        if (car.halted) {
            standing += 0.05f;
            CHECK(std::abs(car.s - car.halt) < 0.3f);
        }
        halts += car.halted && !before;
        before = car.halted;
    }
    CHECK(halts >= 3);
    CHECK(standing / static_cast<float>(halts + 1) == doctest::Approx(3).epsilon(0.1));
}

TEST_CASE("only useful journeys are proposed") {
    World w(5);
    const auto& sites = w.transit.sites();
    const Vec3 home = sites[0].position + Vec3{50, 0, 0}, work = sites[2].position + Vec3{-50, 0, 0};
    CHECK_FALSE(w.transit.plan(home, work)); // no vehicle
    for (int i = 0; i < 4; ++i) REQUIRE(w.transit.addVehicle(w.line, 0, static_cast<std::size_t>(i)));
    const auto journey = w.transit.plan(home, work);
    REQUIRE(journey);
    CHECK(journey->count == 1);
    CHECK(journey->from() == 0);
    CHECK(journey->legs[0].to == 2);
    CHECK_FALSE(w.transit.plan(home + Vec3{200, 0, 0}, work));          // too far to walk to the stop
    CHECK_FALSE(w.transit.plan(home, sites[0].position));               // sooner on foot
    CHECK_FALSE(w.transit.plan(home, sites[2].position + Vec3{-250, 0, 0}));
}

TEST_CASE("nobody is lost when a line changes") {
    World w(5);
    REQUIRE(w.transit.addVehicle(w.line, 0));
    for (std::uint32_t citizen = 0; citizen < 4; ++citizen) w.transit.wait(citizen, 0, trip(w.line, 0, citizen < 2 ? 2u : 3u));
    w.transit.wait(4, 0, trip(w.line, 1, 3));
    w.run(12);
    CHECK(w.transit.stats().aboard == 4);

    w.transit.takeStopOff(w.line, 3); // three of them were going there
    CHECK(w.transit.takeDeserters() == std::vector<std::uint32_t>{4});
    w.run(25); // as far as the next stop only
    CHECK(w.transit.stats().aboard == 2);
    CHECK(w.transit.takeArrivals().size() == 2);

    w.transit.setActive(w.line, false, w.traffic);
    CHECK(w.traffic.cars().empty());
    CHECK(w.transit.takeArrivals().size() == 2);
    w.transit.wait(5, 0, trip(w.line, 0, 2)); // came to the stop too late
    CHECK(w.transit.takeDeserters() == std::vector<std::uint32_t>{5});

    w.transit.setActive(w.line, true, w.traffic);
    w.run(1);
    CHECK(w.traffic.cars().size() == 1);
    w.transit.removeLine(w.line, w.traffic);
    CHECK(w.traffic.cars().empty());
    CHECK(w.transit.lines().empty());
    CHECK(w.transit.removeStop(0));
}

TEST_CASE("people do not wait for ever") {
    World w(1);
    REQUIRE(w.transit.addVehicle(w.line, 0));
    for (std::uint32_t citizen = 0; citizen < 30; ++citizen) w.transit.wait(citizen, 0, trip(w.line, 0, 3));
    w.run(Transit::kPatience + 5);
    CHECK(w.transit.stats().waiting == 0);
    CHECK(w.transit.takeDeserters().size() + w.transit.stats().carried == 30);
}

}

TEST_CASE("the depot keeps six vehicles of a kind, and those of a deleted line") {
    World w(10);
    for (std::size_t i = 0; i < Transit::kDepotPlaces; ++i) REQUIRE(w.transit.store(0));
    CHECK_FALSE(w.transit.store(0));
    REQUIRE(w.transit.addVehicle(w.line, 0, 0, 0.5f, 1234));
    CHECK_FALSE(w.transit.park(w.line, 0, w.traffic)); // full

    // From the depot to the line, and back.
    REQUIRE(w.transit.dispatch(0, w.line));
    CHECK(w.transit.depot().size() == Transit::kDepotPlaces - 1);
    CHECK(w.transit.line(w.line)->vehicles.size() == 2);
    w.run(60); // the second waits until the first has left the stop
    CHECK(w.traffic.cars().size() == 2);
    REQUIRE(w.transit.park(w.line, 0, w.traffic)); // the worn one
    CHECK(w.traffic.cars().size() == 1);
    CHECK(w.transit.depot().back().condition == 0.5f);
    CHECK(w.transit.depot().back().metres >= 1234);

    // A deleted line leaves its vehicles to the company, even past the places.
    w.transit.removeLine(w.line, w.traffic);
    CHECK(w.traffic.cars().empty());
    CHECK(w.transit.depot().size() == Transit::kDepotPlaces + 1);
    CHECK(w.transit.inDepot(0) == Transit::kDepotPlaces + 1);
    w.transit.removeFromDepot(0);
    CHECK(w.transit.depot().size() == Transit::kDepotPlaces);
}

TEST_CASE("changing lines at a shared stop, with one ticket") {
    World w(10);
    // The world's line serves the four stops: take it off, and make two short lines meeting at stop 1.
    w.transit.removeLine(w.line, w.traffic);
    const std::uint32_t a = w.transit.createLine(), b = w.transit.createLine();
    REQUIRE(w.transit.addStop(a, 0));
    REQUIRE(w.transit.addStop(a, 1));
    REQUIRE(w.transit.addStop(b, 1));
    REQUIRE(w.transit.addStop(b, 2));
    REQUIRE(w.transit.addVehicle(a, 0));
    REQUIRE(w.transit.addVehicle(b, 0));

    const Vec3 home = w.transit.sites()[0].position, work = w.transit.sites()[2].position;
    const auto journey = w.transit.plan(home, work);
    REQUIRE(journey);
    REQUIRE(journey->count == 2);
    CHECK(journey->legs[0].line == a);
    CHECK(journey->from() == 0);
    CHECK(journey->legs[0].to == 1);
    CHECK(journey->legs[1].line == b);
    CHECK(journey->legs[1].from == 1);
    CHECK(journey->legs[1].to == 2);

    w.transit.wait(7, 3, *journey);
    std::vector<Transit::Arrival> arrivals;
    std::size_t boardings = 0;
    for (int i = 0; i < 600 && arrivals.empty(); ++i) {
        w.run(1);
        boardings += w.transit.takeBoardings().size();
        arrivals = w.transit.takeArrivals();
    }
    REQUIRE(arrivals.size() == 1);
    CHECK(arrivals[0].citizen == 7);
    CHECK(arrivals[0].stop == 2);
    CHECK(boardings == 1); // paid on the first line only
    CHECK(w.transit.line(a)->carried == 1);
    CHECK(w.transit.line(b)->carried == 1);
    CHECK(w.transit.line(b)->changed == 1);
    CHECK(w.transit.takeDeserters().empty());
}

TEST_CASE("a direct line is preferred to a change") {
    World w(10);
    REQUIRE(w.transit.addVehicle(w.line, 0));
    const std::uint32_t other = w.transit.createLine();
    REQUIRE(w.transit.addStop(other, 1));
    REQUIRE(w.transit.addStop(other, 2));
    REQUIRE(w.transit.addVehicle(other, 0));
    const auto journey = w.transit.plan(w.transit.sites()[0].position, w.transit.sites()[2].position);
    REQUIRE(journey);
    CHECK_FALSE(journey->changes());
    CHECK(journey->legs[0].line == w.line);
}

TEST_CASE("the ticket weighs on a journey as the engine counts it") {
    World w(10);
    REQUIRE(w.transit.addVehicle(w.line, 0));
    const Vec3 from = w.transit.sites()[0].position, to = w.transit.sites()[2].position;
    const auto free = w.transit.plan(from, to, Transit::Rider{1.4f, 0.0f, nullptr}, 1e9f);
    const auto paid = w.transit.plan(from, to, Transit::Rider{1.4f, 0.1f, nullptr}, 1e9f);
    REQUIRE(free);
    REQUIRE(paid);
    // FUN_1011a200: max(1, ticketPrice - 200) times the weight of prices; a bus ticket is 380.
    CHECK(paid->cost - free->cost == doctest::Approx(18));
    CHECK(paid->fare == doctest::Approx(18));
    // A journey is proposed only below the limit, the cost of walking or driving.
    CHECK_FALSE(w.transit.plan(from, to, Transit::Rider{1.4f, 0.1f, nullptr}, free->cost));
}

TEST_CASE("two changes on three lines") {
    World w(10);
    w.transit.removeLine(w.line, w.traffic);
    std::uint32_t lines[3];
    for (std::uint32_t i = 0; i < 3; ++i) {
        lines[i] = w.transit.createLine();
        REQUIRE(w.transit.addStop(lines[i], i));
        REQUIRE(w.transit.addStop(lines[i], i + 1));
        for (int k = 0; k < 4; ++k) REQUIRE(w.transit.addVehicle(lines[i], 0, static_cast<std::size_t>(k % 2)));
    }
    // Beyond the last stop, out of reach of the others.
    const Vec3 last = w.transit.sites()[3].position;
    const Vec3 goal = last * (1 + 190 / std::sqrt(last.x * last.x + last.z * last.z));
    // Whatever walking costs, and for someone who does not mind the price.
    const Transit::Rider rider{1.4f, 0.0f, nullptr};
    const auto choice = w.transit.plan(w.transit.sites()[0].position, goal, rider, 1e9f);
    REQUIRE(choice);
    const auto journey = std::optional<Transit::Journey>(choice->journey);
    REQUIRE(journey->count == 3);
    for (std::uint32_t i = 0; i < 3; ++i) {
        CHECK(journey->legs[i].line == lines[i]);
        CHECK(journey->legs[i].from == i);
        CHECK(journey->legs[i].to == i + 1);
    }
    w.transit.wait(9, 0, *journey);
    std::vector<Transit::Arrival> arrivals;
    std::size_t boardings = 0;
    for (int i = 0; i < 900; ++i) {
        w.run(1);
        boardings += w.transit.takeBoardings().size();
        for (const auto& a : w.transit.takeArrivals()) arrivals.push_back(a);
        if (!arrivals.empty()) break;
    }
    REQUIRE(arrivals.size() == 1);
    CHECK(arrivals[0].stop == 3);
    CHECK(arrivals[0].next.empty());
    CHECK(boardings == 1);
}
