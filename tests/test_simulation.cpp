// SPDX-License-Identifier: GPL-3.0-or-later
// The roads and rules below are invented for the tests.
#include "game/CitizenRules.h"
#include "game/Lighting.h"
#include "game/Weather.h"
#include "sim/RoadNetwork.h"
#include "sim/Citizens.h"
#include "sim/Traffic.h"
#include "sim/WorldVehicles.h"
#include "sim/WaterReservations.h"
#include "sim/WaterGeometry.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <limits>
#include <set>

using namespace ocim;

namespace {

PathNode node(const char* name, float x, float z, Vec3 forward) {
    PathNode n;
    n.name = name;
    n.position = {x, 0, z};
    n.forward = forward;
    return n;
}

const Vec3 kEast{1, 0, 0}, kSouth{0, 0, 1};

/// A crossing at the origin, with a straight road of `length` metres on each
/// of the four sides. Cars go east or south.
RoadNetwork crossing(float length) {
    RoadNetwork n;
    const auto cross = RoadNetwork::tileLanes({node("t-a0", -6, 0, kEast), node("t-a1", 6, 0, kEast), node("t-b0", 0, -6, kSouth), node("t-b1", 0, 6, kSouth)},
                                              "this.setPathFlags(\"t-a0\", GRID_PATH_INTERSECTION); this.setPathFlags(\"t-b0\", GRID_PATH_INTERSECTION);");
    n.addTile(cross, {}, 0, 8);
    const auto road = RoadNetwork::tileLanes({node("t-a0", -length / 2, 0, kEast), node("t-a1", 0, 0, kEast), node("t-a2", length / 2, 0, kEast)}, "");
    for (const float side : {-1.0f, 1.0f}) {
        n.addTile(road, {side * (6 + length / 2), 0, 0}, 0, 8);
        n.addTile(road, {0, 0, side * (6 + length / 2)}, -kPi / 2, 8);
    }
    n.connect();
    return n;
}

std::uint32_t segmentAt(const RoadNetwork& n, float x, float z) {
    for (std::uint32_t i = 0; i < n.segments().size(); ++i)
        if (const Vec3 p = n.segments()[i].from; std::abs(p.x - x) < 0.1f && std::abs(p.z - z) < 0.1f) return i;
    FAIL("no such segment");
    return 0;
}

Vec3 positionOf(const RoadNetwork& n, const Traffic::Car& c) { return n.position(c.path[c.at], c.s); }

} // namespace

TEST_SUITE("simulation") {

TEST_CASE("cached route bounds preserve cheapest paths with congestion and added roads") {
    RoadNetwork n;
    const auto lane = [&](std::vector<PathNode> points, float speed) {
        n.addTile(RoadNetwork::tileLanes(points, ""), {}, 0, speed);
    };
    lane({node("t-s0", -10, 0, kEast), node("t-s1", 0, 0, kEast)}, 8);
    lane({node("t-a0", 0, 0, kEast), node("t-a1", 40, 0, kEast)}, 4);
    lane({node("t-b0", 0, 0, kEast), node("t-b1", 20, 20, kEast), node("t-b2", 40, 0, kEast)}, 12);
    lane({node("t-e0", 40, 0, kEast), node("t-e1", 50, 0, kEast)}, 8);
    n.connect();
    const auto from = segmentAt(n, -10, 0), to = segmentAt(n, 40, 0);
    const auto check = [&](std::uint32_t variety, bool congested) {
        std::vector<std::uint16_t> queues(n.lanes().size(), 0);
        if (congested) queues[n.segments()[segmentAt(n, 20, 20)].lane] = 20;
        const auto cost = [&](std::uint32_t i) {
            const auto& s = n.segments()[i];
            std::uint32_t h = (s.lane ^ variety) * 2654435761u;
            h ^= h >> 15;
            return s.length / s.speedLimit * (0.8f + 0.4f * static_cast<float>(h & 255) / 255.0f) +
                   (n.lanes()[s.lane].laneChange ? 1.5f : 0) + 4 * queues[s.lane];
        };
        // Independent Dijkstra scan, without the production search cache or heuristic.
        std::vector<float> distance(n.segments().size(), std::numeric_limits<float>::infinity());
        std::vector<bool> done(n.segments().size(), false);
        distance[from] = 0;
        for (std::size_t count = 0; count < distance.size(); ++count) {
            std::uint32_t best = RoadNetwork::kNone;
            for (std::uint32_t i = 0; i < distance.size(); ++i)
                if (!done[i] && (best == RoadNetwork::kNone || distance[i] < distance[best])) best = i;
            if (best == RoadNetwork::kNone || !std::isfinite(distance[best])) break;
            done[best] = true;
            const auto& s = n.segments()[best];
            for (std::uint32_t j = 0; j < s.nextCount; ++j) {
                const auto next = n.next(s, j);
                distance[next] = std::min(distance[next], distance[best] + cost(next));
            }
        }
        const auto path = n.route(from, to, variety, &queues);
        REQUIRE(!path.empty());
        CHECK(path.front() == from);
        CHECK(path.back() == to);
        float actual = 0;
        for (std::size_t i = 1; i < path.size(); ++i) actual += cost(path[i]);
        CHECK(actual == doctest::Approx(distance[to]).epsilon(0.0001));
    };
    for (const auto variety : {0u, 42u, 12345u}) {
        check(variety, false);
        check(variety, true);
    }
    lane({node("t-f0", 0, 0, kEast), node("t-f1", 40, 0, kEast)}, 60);
    n.connect();
    check(0, false);
    check(42, true);
}

TEST_CASE("clear, broken cloud and overcast skies remain distinct without producing rain") {
    RemasteredSettings settings;
    const Climate climate = Climate::of("germany");
    Weather weather(42);
    settings.weather = RemasteredSettings::WeatherClear;
    weather.reset(settings, climate, 172, 12);
    CHECK(weather.sky().clouds == 0);
    settings.weather = RemasteredSettings::WeatherPartlyCloudy;
    weather.update(300, settings, climate, 172, 12);
    const float broken = weather.sky().clouds;
    CHECK(broken > 0.2f);
    CHECK(broken < 0.5f);
    CHECK(weather.sky().rain == 0);
    settings.weather = RemasteredSettings::WeatherOvercast;
    weather.update(1, settings, climate, 172, 12);
    CHECK(weather.sky().clouds > broken);
    CHECK(weather.sky().clouds < 0.5f); // gradual transition, no one-frame jump
    weather.update(300, settings, climate, 172, 12);
    CHECK(weather.sky().clouds > 0.95f);
    CHECK(weather.sky().rain == 0);
    CHECK(weather.sky().snow == 0);
    CHECK(weather.sky().flash == 0);
    const Lighting noon = lightingAt(Location{}, 12, 172);
    CHECK(weather.apply(noon).sunColor.x < noon.sunColor.x * 0.2f);
    settings.weather = RemasteredSettings::WeatherClear;
    weather.update(300, settings, climate, 172, 12);
    CHECK(weather.sky().clouds < 0.001f);
}

TEST_CASE("the sky follows the actual seasonal sun instead of the night lighting moon") {
    Location london;
    london.region = "england";
    CHECK(skySunAt(london, 12, 172).y > skySunAt(london, 12, 355).y);
    CHECK(skySunAt(london, 0, 79).y < 0);
    CHECK(lightingAt(london, 0, 79).toSun.y > 0);
    CHECK(length(skySunAt(london, 6, 172)) == doctest::Approx(1));
}

TEST_CASE("snow showers vary and settled snow remains below freezing") {
    RemasteredSettings settings;
    settings.weather = RemasteredSettings::WeatherSnow;
    settings.seasons = true;
    const Climate climate = Climate::of("finland");
    Weather weather(42);
    weather.reset(settings, climate, 15, 12);
    float lightest = 1, heaviest = 0;
    for (int second = 0; second < 400; ++second) {
        weather.update(1, settings, climate, 15, 12);
        if (second > 60) {
            lightest = std::min(lightest, weather.sky().snow);
            heaviest = std::max(heaviest, weather.sky().snow);
        }
    }
    CHECK(heaviest - lightest > 0.2f);
    CHECK(weather.sky().snowCover > 0.5f);
    settings.weather = RemasteredSettings::WeatherClear;
    weather.update(300, settings, climate, 15, 12);
    const float settled = weather.sky().snowCover;
    CHECK(settled > 0.5f);
    CHECK(weather.visibility() > 0.95f);
    weather.update(300, settings, climate, 15, 12);
    CHECK(weather.sky().snowCover == doctest::Approx(settled));
    weather.update(300, settings, climate, 180, 12);
    CHECK(weather.sky().snowCover < settled);
}

TEST_CASE("emergency traffic uses a clear lane change and retains collision spacing") {
    RoadNetwork network;
    const auto add = [&](std::initializer_list<Vec3> points, bool change = false) {
        RoadNetwork::TileLane lane;
        lane.laneChange = change;
        for (Vec3 p : points) lane.points.push_back(node("p", p.x, p.z, kEast));
        network.addTile({lane}, {}, 0, 8);
    };
    add({{0, 0, 0}, {20, 0, 0}});
    add({{20, 0, 0}, {80, 0, 0}, {100, 0, 0}});
    add({{20, 0, 0}, {36, 0, 4}}, true);
    add({{36, 0, 4}, {84, 0, 4}});
    add({{84, 0, 4}, {100, 0, 0}}, true);
    add({{100, 0, 0}, {140, 0, 0}});
    network.connect();
    const auto segment = [&](std::size_t lane) { return network.lanes()[lane].firstSegment; };
    Traffic::Model model;
    model.units = {{0, 2, 2}};
    Traffic traffic(network, {model}, 5);
    const auto blocker = traffic.launch(0, segment(1), 25, {1, 1, 1});
    REQUIRE(blocker != Traffic::kNone);
    const auto emergency = traffic.launch(0, segment(0), 10, {1, 1, 1}, true);
    REQUIRE(emergency != Traffic::kNone);
    REQUIRE(traffic.proceed(emergency, segment(5), 35));
    bool passed = false, quicker = false, arrived = false;
    for (int frame = 0; frame < 1200; ++frame) {
        traffic.step(0.05f);
        const auto* car = traffic.find(emergency);
        REQUIRE(car);
        const auto lane = network.segments()[car->path[car->at]].lane;
        passed |= lane == 2 || lane == 3 || lane == 4;
        quicker |= car->speed > 8.3f;
        if (car->halted) {
            arrived = true;
            break;
        }
    }
    CHECK(passed);
    CHECK(quicker);
    CHECK(arrived);
    std::vector<Agent> agents;
    traffic.appendAgents(*traffic.find(emergency), agents);
    REQUIRE_FALSE(agents.empty());
    CHECK((agents.front().lights & 8) != 0);
    traffic.setEmergency(emergency, false);
    agents.clear();
    traffic.appendAgents(*traffic.find(emergency), agents);
    CHECK((agents.front().lights & 8) == 0);
}

TEST_CASE("emergency traffic passes a stopped vehicle only when the opposing lane is clear") {
    RoadNetwork network;
    for (const auto& points : std::vector<std::vector<PathNode>>{
             {node("a", 0, 0, kEast), node("b", 20, 0, kEast)},
             {node("a", 20, 0, kEast), node("b", 180, 0, kEast)},
             {node("a", 180, 3, kEast * -1), node("b", 0, 3, kEast * -1)}}) {
        RoadNetwork::TileLane lane;
        lane.points = points;
        network.addTile({lane}, {}, 0, 8);
    }
    network.connect();
    const auto segment = [&](std::size_t lane) { return network.lanes()[lane].firstSegment; };
    Traffic::Model model;
    model.units = {{0, 2, 2}};
    Traffic traffic(network, {model}, 5);
    const auto blocker = traffic.launch(0, segment(1), 30, {1, 1, 1});
    const auto opposing = traffic.launch(0, segment(2), 120, {1, 1, 1});
    const auto emergency = traffic.launch(0, segment(0), 10, {1, 1, 1}, true);
    REQUIRE(blocker != Traffic::kNone);
    REQUIRE(opposing != Traffic::kNone);
    REQUIRE(emergency != Traffic::kNone);
    REQUIRE(traffic.proceed(emergency, segment(1), 140));
    bool passed = false;
    for (int frame = 0; frame < 1600; ++frame) {
        if (frame == 400) traffic.remove(opposing);
        traffic.step(0.05f);
        const auto* car = traffic.find(emergency);
        REQUIRE(car);
        const Vec3 front = positionOf(network, *car) + Vec3{0, 0, car->aside};
        passed |= car->aside > 2.5f;
        for (const auto id : {blocker, opposing}) {
            const auto* other = traffic.find(id);
            if (!other) continue;
            const Vec3 head = positionOf(network, *other);
            const float rear = head.x + (id == opposing ? 4.0f : -4.0f);
            if (std::abs(front.z - head.z) < 1.85f) {
                const float gap = std::max(front.x - 4 - std::max(head.x, rear), std::min(head.x, rear) - front.x);
                CHECK(gap >= 0);
            }
        }
        if (frame < 400) CHECK(front.x < 60);
        if (car->halted) break;
    }
    CHECK(passed);
    CHECK(traffic.find(emergency)->halted);
}

TEST_CASE("path flags cut and mark the lanes") {
    const auto lanes = RoadNetwork::tileLanes({node("t-a0", 0, 0, kEast), node("t-a1", 6, 0, kEast), node("t-a2", 12, 0, kEast), node("t-a3", 18, 0, kEast),
                                               node("t-e0", 0, 0, kEast), node("t-e1", 6, 0, kEast), node("t-e2", 12, 3, kEast), node("s-a0", 0, 9, kEast), node("s-a1", 6, 9, kEast)},
                                              "this.setPathFlags(\"t-a1\", GRID_PATH_INTERSECTION);\nthis.setPathFlags(\"t-e1\", GRID_PATH_LANE_CHANGE);");
    REQUIRE(lanes.size() == 4); // a before, in and after the intersection, then e
    CHECK_FALSE(lanes[0].intersection);
    CHECK(lanes[1].intersection);
    CHECK_FALSE(lanes[2].intersection);
    CHECK(lanes[1].points.size() == 2);
    CHECK(lanes[3].laneChange);
}

TEST_CASE("routes follow the lanes") {
    const RoadNetwork n = crossing(60);
    CHECK(n.lanes().size() == 6);
    const std::uint32_t west = segmentAt(n, -66, 0), east = segmentAt(n, 36, 0), south = segmentAt(n, 0, 36);
    const auto way = n.route(west, east);
    REQUIRE(way.size() == 5);
    CHECK(way.front() == west);
    CHECK(way.back() == east);
    CHECK(n.route(west, south).empty()); // this crossing has no turns
    CHECK(n.route(east, west).empty());
}

TEST_CASE("vehicle proximity queries agree with a full scan as traffic moves and is removed") {
    RoadNetwork n = crossing(120);
    Traffic::Model model;
    model.units = {{0, 2, 2}};
    Traffic traffic(n, {model}, 1);
    const auto west = segmentAt(n, -126, 0), east = segmentAt(n, 66, 0);
    const auto north = segmentAt(n, 0, -126), south = segmentAt(n, 0, 66);
    REQUIRE(traffic.depart(0, 0, west, east, {1, 1, 1}));
    CHECK_FALSE(traffic.depart(1, 0, west, east, {1, 1, 1})); // a departure is indexed immediately
    REQUIRE(traffic.depart(2, 0, north, south, {1, 1, 1}));
    for (int tick = 0; tick < 300; ++tick) {
        traffic.step(0.05f);
        if (tick % 15) continue;
        for (int x = -130; x <= 130; x += 17) for (const float z : {-10.0f, 0.0f, 10.0f}) {
            const Vec3 point{static_cast<float>(x), 0, z};
            bool expected = false;
            for (const auto& car : traffic.cars()) {
                if (car.speed < 1) continue;
                const auto segment = car.path[car.at];
                const Vec3 d = point - n.position(segment, car.s);
                if (d.x * d.x + d.z * d.z > 100) continue;
                const Vec3 way = n.direction(segment, car.s);
                expected |= d.x * way.x + d.z * way.z > -1;
            }
            CHECK(traffic.crossingDanger(point) == expected);
        }
    }
    while (!traffic.cars().empty()) traffic.remove(traffic.cars().front().id);
    CHECK_FALSE(traffic.crossingDanger({0, 0, 0}));
    REQUIRE(traffic.depart(3, 0, west, east, {1, 1, 1}));
    traffic.grow();
    CHECK_FALSE(traffic.depart(4, 0, west, east, {1, 1, 1}));
}

TEST_CASE("cars cross without touching and all arrive") {
    const RoadNetwork n = crossing(120);
    Traffic::Model car;
    car.units = {{0, 2, 2}};
    Traffic traffic(n, {car}, 1);
    const std::uint32_t west = segmentAt(n, -126, 0), east = segmentAt(n, 66, 0), north = segmentAt(n, 0, -126), south = segmentAt(n, 0, 66);
    std::uint32_t left = 0;
    std::size_t arrived = 0;
    float closest = 100;
    for (int step = 0; step < 6000; ++step) {
        if (step % 20 == 0 && left < 40 && traffic.depart(left, 0, left % 2 ? west : north, left % 2 ? east : south, {1, 1, 1})) ++left;
        traffic.step(0.05f);
        arrived += traffic.takeArrivals().size();
        std::vector<Agent> agents;
        for (const auto& c : traffic.cars()) {
            CHECK(c.speed <= doctest::Approx(8));
            traffic.appendAgents(c, agents);
        }
        for (std::size_t i = 0; i < agents.size(); ++i)
            for (std::size_t j = i + 1; j < agents.size(); ++j) closest = std::min(closest, length(agents[i].position - agents[j].position));
    }
    CHECK(left == 40);
    CHECK(arrived == 40);
    CHECK(traffic.cars().empty());
    CHECK(closest > 2.8f); // 4 m long cars, 2 m wide, crossing at a right angle
}

TEST_CASE("a tram waits for a stopped car beyond the new cab on a terminus crossover") {
    RoadNetwork n;
    const auto lane = [&](Vec3 from, Vec3 to, RoadNetwork::Way way) {
        const Vec3 direction = normalize(to - from);
        RoadNetwork::TileLane piece;
        piece.points = {node("a", from.x, from.z, direction), node("b", to.x, to.z, direction)};
        n.addTile({piece}, {}, 0, 10, way);
    };
    lane({-60, 0, 0}, {0, 0, 0}, RoadNetwork::Tram);
    lane({0, 0, 6}, {-24, 0, 6}, RoadNetwork::Tram);
    lane({-24, 0, 6}, {-60, 0, 6}, RoadNetwork::Tram);
    lane({-16, 0, 3}, {-16, 0, 40}, RoadNetwork::Road);
    n.connect();
    REQUIRE(n.trackTurn(0, 1));
    REQUIRE(n.lanes()[1].crossingCount > 0);
    Traffic::Model tram, car;
    tram.units = {{0, 4, 4}};
    car.units = {{0, 2, 2}};
    Traffic traffic(n, {tram, car}, 1);
    const auto road = traffic.launch(1, 3, 5, {});
    const auto rail = traffic.launch(0, 0, 20, {});
    REQUIRE(road != Traffic::kNone);
    REQUIRE(rail != Traffic::kNone);
    REQUIRE(traffic.proceed(rail, 2, 20));
    for (int i = 0; i < 500; ++i) traffic.step(0.05f);
    REQUIRE(traffic.find(rail));
    CHECK(positionOf(n, *traffic.find(rail)).x > -6);
    CHECK(positionOf(n, *traffic.find(rail)).x < -1);
    CHECK(traffic.find(rail)->speed < 0.1f);
    CHECK_FALSE(traffic.find(rail)->reversed);
    traffic.remove(road);
    for (int i = 0; i < 400; ++i) traffic.step(0.05f);
    REQUIRE(traffic.find(rail));
    CHECK(traffic.find(rail)->reversed);
    CHECK(traffic.find(rail)->halted);
    CHECK(positionOf(n, *traffic.find(rail)).x == doctest::Approx(-44).epsilon(0.01));
}

TEST_CASE("road and tram crossings remain protected during a long wait") {
    RoadNetwork n;
    for (const auto way : {RoadNetwork::Road, RoadNetwork::Tram}) {
        const Vec3 direction = way == RoadNetwork::Road ? kEast : kSouth;
        const float edge = way == RoadNetwork::Road ? 12 : 6;
        for (const auto& range : {std::pair{-90.0f, -50.0f}, std::pair{-50.0f, -edge}, std::pair{-edge, edge}, std::pair{edge, 90.0f}}) {
            RoadNetwork::TileLane lane;
            const Vec3 a = direction * range.first, b = direction * range.second;
            lane.points = {node("a", a.x, a.z, direction), node("b", b.x, b.z, direction)};
            n.addTile({lane}, {}, 0, 8, way);
        }
    }
    n.connect();
    REQUIRE(n.lanes()[2].crossingCount > 0);
    REQUIRE(n.lanes()[6].crossingCount > 0);
    Traffic::Model car, tram;
    car.units = {{0, 2, 2}};
    tram.units = {{0, 8, 8}};
    Traffic traffic(n, {car, tram}, 1);
    REQUIRE(traffic.depart(1, 0, 0, 3, {1, 1, 1}));
    for (int i = 0; i < 400 && positionOf(n, traffic.cars().front()).x < 2; ++i) traffic.step(0.05f);
    const auto road = traffic.cars().front().id;
    REQUIRE(positionOf(n, *traffic.find(road)).x >= 2);
    // Loading a vehicle already inside the crossing must restore its hold.
    const auto motion = traffic.saveMotion(road);
    REQUIRE(motion);
    Traffic restored(n, {car, tram}, 1);
    const auto loaded = restored.restoreMotion(0, *motion, 1);
    REQUIRE(loaded != Traffic::kNone);
    restored.stall(loaded, 40);
    REQUIRE(restored.depart(2, 1, 4, 7, {1, 1, 1}));
    const auto restoredTram = restored.cars().back().id;
    for (int i = 0; i < 700; ++i) restored.step(0.05f);
    REQUIRE(restored.find(restoredTram));
    CHECK(positionOf(n, *restored.find(restoredTram)).z < -6);

    // A stopped car elsewhere on the long reserved lane has already cleared
    // the actual crossing. The tram can pass without waiting for its stall.
    auto clearMotion = *motion;
    clearMotion.s = 21;
    clearMotion.speed = 0;
    clearMotion.waiting = 5;
    clearMotion.stalled = 40;
    Traffic clear(n, {car, tram}, 1);
    const auto stopped = clear.restoreMotion(0, clearMotion, 1);
    REQUIRE(stopped != Traffic::kNone);
    REQUIRE(clear.depart(2, 1, 4, 7, {1, 1, 1}));
    for (int i = 0; i < 700; ++i) clear.step(0.05f);
    CHECK(clear.find(stopped));
    CHECK(clear.takeArrivals() == std::vector<std::uint32_t>{2});

    // Reconstruct a save taken during a handoff, with the road vehicle
    // stopped before the crossing and the tram currently passing it.
    auto yieldingMotion = clearMotion;
    yieldingMotion.s = 3;
    Traffic handoff(n, {car, tram}, 1);
    const auto yielding = handoff.restoreMotion(0, yieldingMotion, 1);
    REQUIRE(yielding != Traffic::kNone);
    REQUIRE(handoff.depart(2, 1, 4, 7, {1, 1, 1}));
    const auto crossingTram = handoff.cars().back().id;
    for (int i = 0; i < 600 && positionOf(n, *handoff.find(crossingTram)).z < 4; ++i) handoff.step(0.05f);
    REQUIRE(positionOf(n, *handoff.find(crossingTram)).z >= 4);
    auto crossingMotion = handoff.saveMotion(crossingTram);
    REQUIRE(crossingMotion);
    crossingMotion->speed = 0;
    crossingMotion->stalled = 10;
    yieldingMotion.stalled = 0;
    Traffic resumed(n, {car, tram}, 1);
    const auto roadAgain = resumed.restoreMotion(0, yieldingMotion, 1);
    REQUIRE(roadAgain != Traffic::kNone);
    REQUIRE(resumed.restoreMotion(1, *crossingMotion, 2) != Traffic::kNone);
    for (int i = 0; i < 160; ++i) resumed.step(0.05f);
    REQUIRE(resumed.find(roadAgain));
    // A handoff lets it approach the yield line, while keeping its bumper
    // outside the stopped tram's body (the crossing is at x = 0).
    CHECK(positionOf(n, *resumed.find(roadAgain)).x > -6);
    CHECK(positionOf(n, *resumed.find(roadAgain)).x < -2.8f);
    for (int i = 0; i < 1000 && !resumed.cars().empty(); ++i) resumed.step(0.05f);
    CHECK(resumed.takeArrivals().size() == 2);

    traffic.stall(road, 40);
    REQUIRE(traffic.depart(2, 1, 4, 7, {1, 1, 1}));
    const auto rail = traffic.cars().back().id;
    for (int i = 0; i < 700; ++i) traffic.step(0.05f);
    REQUIRE(traffic.find(rail));
    CHECK(traffic.find(rail)->waiting > 20);
    CHECK(positionOf(n, *traffic.find(rail)).z < -6);
    for (int i = 0; i < 1200 && !traffic.cars().empty(); ++i) traffic.step(0.05f);
    CHECK(traffic.takeArrivals().size() == 2);
    CHECK(traffic.cars().empty());

    traffic.setLimits(1000, 1000);
    // Alternating arrivals form queues on both approaches. Every driver must
    // reach the exit within the test, with no overlapping vehicle bodies.
    std::uint32_t departed = 0;
    std::size_t arrived = 0;
    bool overlap = false;
    for (int tick = 0; tick < 8000; ++tick) {
        if (tick % 20 == 0 && departed < 40) {
            const bool rails = departed % 2 != 0;
            if (traffic.depart(departed, rails ? 1 : 0, rails ? 4 : 0, rails ? 7 : 3, {1, 1, 1})) ++departed;
        }
        traffic.step(0.05f);
        arrived += traffic.takeArrivals().size();
        for (const auto& roadCar : traffic.cars()) {
            if (roadCar.model != 0) continue;
            const Vec3 front = positionOf(n, roadCar);
            if (front.x < -1 || front.x > 5) continue;
            for (const auto& railCar : traffic.cars()) {
                if (railCar.model != 1) continue;
                const Vec3 tramFront = positionOf(n, railCar);
                overlap |= tramFront.z > -1 && tramFront.z < 17;
            }
        }
    }
    CHECK_FALSE(overlap);
    CHECK(departed == 40);
    CHECK(arrived == 40);
}


TEST_CASE("a reckless driver runs into the others: both slide, stand as wrecks and go") {
    const RoadNetwork n = crossing(120);
    Traffic::Model car;
    car.units = {{0, 2, 2}};
    Traffic traffic(n, {car}, 1);
    const std::uint32_t west = segmentAt(n, -126, 0), east = segmentAt(n, 66, 0);
    REQUIRE(traffic.depart(1, 0, west, east, {1, 1, 1}));
    for (int i = 0; i < 100; ++i) traffic.step(0.05f);
    REQUIRE(traffic.depart(2, 0, west, east, {1, 1, 1}));
    const std::uint32_t first = traffic.cars()[0].id, second = traffic.cars()[1].id;
    traffic.stall(first, 60);
    traffic.setReckless(second);
    float speed = 0;
    int steps = 0;
    for (; steps < 1200 && !traffic.find(second)->crashed; ++steps) {
        speed = traffic.find(second)->speed;
        traffic.step(0.05f);
    }
    REQUIRE(traffic.find(second)->crashed);
    CHECK(traffic.find(first)->crashed);
    CHECK(speed > 5); // it did not brake
    const auto crashes = traffic.takeCrashes();
    REQUIRE(crashes.size() == 1);
    CHECK(crashes[0].car == second);
    CHECK(crashes[0].wrecks == std::vector<std::uint32_t>{second, first});
    CHECK(crashes[0].speed > 5);
    // Another one behind waits for them without touching.
    REQUIRE(traffic.depart(3, 0, west, east, {1, 1, 1}));
    const std::uint32_t third = traffic.cars()[2].id;
    for (int i = 0; i < 400; ++i) traffic.step(0.05f);
    REQUIRE(traffic.find(first));
    REQUIRE(traffic.find(second));
    CHECK(traffic.find(second)->speed == 0);
    CHECK_FALSE(traffic.find(third)->crashed);
    CHECK(traffic.find(third)->speed < 0.3f);
    const auto wrecks = traffic.takeWrecks();
    REQUIRE(wrecks.size() == 2);
    // The debris close the lane while they lie there, after the wrecks are gone.
    const std::uint32_t closed = traffic.block(wrecks[1].position);
    for (int i = 0; i < 400; ++i) traffic.step(0.05f);
    CHECK_FALSE(traffic.find(first)); // after 30 s
    CHECK_FALSE(traffic.find(second));
    CHECK(traffic.takeArrivals().size() == 2);
    REQUIRE(traffic.find(third));
    CHECK(traffic.find(third)->speed < 0.3f);
    traffic.unblock(closed);
    for (int i = 0; i < 1200; ++i) traffic.step(0.05f);
    CHECK(traffic.takeArrivals() == std::vector<std::uint32_t>{3});
    CHECK(traffic.cars().empty());
}

TEST_CASE("a driver who ignores a crossing hits those who cross; no accident unless allowed") {
    const RoadNetwork n = crossing(120);
    Traffic::Model car;
    car.units = {{0, 2, 2}};
    Traffic::Model tram;
    tram.units = {{0, 8, 8}};
    Traffic traffic(n, {car, tram}, 1);
    const std::uint32_t west = segmentAt(n, -126, 0), east = segmentAt(n, 66, 0), north = segmentAt(n, 0, -126), south = segmentAt(n, 0, 66);
    REQUIRE(traffic.depart(1, 1, north, south, {1, 1, 1}));
    while (traffic.cars()[0].path[traffic.cars()[0].at] == north) traffic.step(0.05f);
    // The long one stands across the junction.
    for (int i = 0; i < 2000 && positionOf(n, traffic.cars()[0]).z < 7; ++i) traffic.step(0.05f);
    const std::uint32_t across = traffic.cars()[0].id;
    traffic.stall(across, 300);
    REQUIRE(traffic.depart(2, 0, west, east, {1, 1, 1}));
    const std::uint32_t other = traffic.cars()[1].id;
    traffic.setReckless(other);
    for (int i = 0; i < 600 && !traffic.find(other)->crashed; ++i) traffic.step(0.05f);
    REQUIRE(traffic.find(other)->crashed);
    CHECK(traffic.find(across)->crashed);
    const Vec3 at = positionOf(n, *traffic.find(other));
    CHECK(at.x > -2.5f); // against its flank, not from afar
    CHECK(at.x < 0.5f);
}

TEST_CASE("a siren goes between two lines of cars, which squeeze aside, and back into its lane") {
    RoadNetwork network;
    const auto add = [&](float z, bool east) {
        RoadNetwork::TileLane lane;
        for (int i = 0; i <= 20; ++i) {
            const float x = static_cast<float>(east ? i : 20 - i) * 20;
            lane.points.push_back(node("p", x, z, east ? kEast : Vec3{-1, 0, 0}));
        }
        network.addTile({lane}, {}, 0, 14);
    };
    add(3, true);
    add(0, false);
    network.connect();
    const std::uint32_t east = 0, west = network.lanes()[1].firstSegment;
    Traffic::Model model;
    model.units = {{0, 2, 2}};
    Traffic traffic(network, {model}, 5);
    // A queue of cars that cannot go on, and two coming the other way.
    std::vector<std::uint32_t> queue;
    REQUIRE(traffic.depart(9, 0, east + 9, east + 19, {1, 1, 1}));
    traffic.stall(traffic.cars().back().id, 60);
    for (std::uint32_t i = 0; i < 4; ++i) {
        REQUIRE(traffic.depart(i, 0, east + 8 - i, east + 19, {1, 1, 1}));
        queue.push_back(traffic.cars().back().id);
    }
    for (int i = 0; i < 160; ++i) traffic.step(0.05f);
    REQUIRE(traffic.depart(20, 0, west, west + 19, {1, 1, 1}));
    const auto siren = traffic.launch(0, east, 15, {1, 1, 1}, true);
    REQUIRE(siren != Traffic::kNone);
    REQUIRE(traffic.proceed(siren, east + 19, 10));
    bool arrived = false;
    float aside = 0, fastest = 0, closest = 100, squeezed = 0;
    int steps = 0;
    for (; steps < 1200 && !arrived; ++steps) {
        traffic.step(0.05f);
        const auto* car = traffic.find(siren);
        arrived = car->halted;
        aside = std::max(aside, std::abs(car->aside));
        fastest = std::max(fastest, car->speed);
        std::vector<Agent> me, other;
        traffic.appendAgents(*car, me);
        for (const auto& c : traffic.cars()) {
            if (c.id == siren) continue;
            squeezed = std::max(squeezed, std::abs(c.aside));
            other.clear();
            traffic.appendAgents(c, other);
            if (std::abs(other[0].position.x - me[0].position.x) < 3.5f) closest = std::min(closest, std::abs(other[0].position.z - me[0].position.z));
        }
    }
    MESSAGE("there after " << steps * 0.05f << " s, " << aside << " m aside, " << fastest << " m/s, " << closest << " m between middle lines at least");
    CHECK(arrived);
    CHECK(steps * 0.05f < 50); // the queue stands for longer
    CHECK(aside > 1.4f);
    CHECK(squeezed > 0.8f);
    CHECK(closest > 1.85f);
    CHECK(fastest > 14 * 1.3f);
    CHECK(std::abs(traffic.find(siren)->aside) < 0.1f); // back in its lane
    // The others too, once it has gone.
    for (int i = 0; i < 100; ++i) traffic.step(0.05f);
    for (const auto& c : traffic.cars()) CHECK(std::abs(c.aside) < 0.1f);
}

TEST_CASE("a trailer follows its tractor") {
    const RoadNetwork n = crossing(120);
    Traffic::Model lorry;
    lorry.units = {{0, 2.6f, 1.4f}, {1, 3.9f, 5.5f}};
    Traffic traffic(n, {lorry}, 1);
    REQUIRE(traffic.depart(0, 0, segmentAt(n, -126, 0), segmentAt(n, 66, 0), {1, 1, 1}));
    for (int i = 0; i < 100; ++i) traffic.step(0.05f);
    std::vector<Agent> agents;
    traffic.appendAgents(traffic.cars()[0], agents);
    REQUIRE(agents.size() == 2);
    CHECK(agents[0].position.x - agents[1].position.x == doctest::Approx(5.3f).epsilon(0.02));
    CHECK(agents[0].yaw == doctest::Approx(-kPi / 2));
}

TEST_CASE("citizen rules come from scripts") {
    CitizenRules r;
    r.read(R"js(
$grid.citizens.minCycleDuration = 30;
$grid.citizens.addCar(GRID_VISIT_GENERIC, GRID_CITIZEN_STUDENT, 0x5, 72);
$grid.citizens.addCar(GRID_VISIT_DELIVERY, GRID_CITIZEN_STUDENT, 0x8, 20, "cab", "trailer");
// $grid.citizens.addCar(GRID_VISIT_GENERIC, GRID_CITIZEN_STUDENT, 0x1, 5, "comment");
$grid.citizens.addCharacter(GRID_CITIZEN_TOURIST, 0xC, 1, "walker");
$grid.citizens.setReasonProbability(GRID_CITIZEN_TOURIST, 0, 50 * $shoppingMultiplier, 66, 3);
)js");
    REQUIRE(r.cars.size() == 2);
    CHECK(r.cars[0].eras == 5);
    CHECK(r.cars[0].weight == 72);
    CHECK(r.cars[0].models.empty());
    CHECK(r.cars[1].models == std::vector<std::string>{"cab", "trailer"});
    REQUIRE(r.characters.size() == 1);
    CHECK(r.characters[0].model == "walker");
    CHECK(r.reasons[static_cast<std::size_t>(Citizen::Tourist)].shopping == 50);
    CHECK(r.minCycle == 30);

    CHECK(CitizenRules::carMultiplier(5000) == doctest::Approx(0.8f));
    CHECK(CitizenRules::carMultiplier(31300) == doctest::Approx((0.3f + 0.24f) * 0.8f));
    r.read("$grid.citizens.setUtilProbability(GRID_VISIT_EMERGENCY_FIRE, 0.6);");
    CHECK(r.dutyProbability[static_cast<std::size_t>(Visit::Fire)] == doctest::Approx(0.6f));
    const Places fire = Places::parse("this.addWorkPlaces(GRID_CITIZEN_STUDENT, 2); this.addWorkPlaces(GRID_CITIZEN_STUDENT, 3, GRID_VISIT_EMERGENCY_FIRE);");
    CHECK(fire.works[static_cast<std::size_t>(Citizen::Student)] == 5);
    CHECK(fire.duties[static_cast<std::size_t>(Citizen::Student)].jobs == 3);
    CHECK(fire.duties[static_cast<std::size_t>(Citizen::Student)].visit == Visit::Fire);
    const Places p = Places::parse("this.addHomePlaces(GRID_CITIZEN_STUDENT, 3); this.addWorkPlaces(GRID_CITIZEN_BUSINESS, 2); this.addVisitPlaces(GRID_VISIT_SHOPPING, 7);");
    CHECK(p.any());
    CHECK(p.homes[static_cast<std::size_t>(Citizen::Student)] == 3);
    CHECK(p.works[static_cast<std::size_t>(Citizen::Business)] == 2);
    CHECK(p.visitors(Visit::Shopping) == 7);
}

namespace {

/// 40 x 20 cells of pavement, with a road across and a building to walk round.
Pavements pavement() {
    Pavements p;
    p.width = 40;
    p.depth = 20;
    p.walkable.assign(800, 1);
    p.cost.assign(800, Pavements::kPavement);
    for (std::size_t z = 0; z < 20; ++z) {
        p.cost[z * 40 + 20] = z == 18 ? Pavements::kJunction : Pavements::kRoadway;
        if (z < 12) p.cost[z * 40 + 10] = 0;
    }
    return p;
}

} // namespace

TEST_CASE("people look like those of the year") {
    Pedestrians::Model old, modern;
    old.citizens = {1, 1, 0, 0}; // bit 0: one kind of citizen, in the first two eras
    modern.citizens = {0, 0, 1, 1};
    CHECK(old.users(0x1) == 1);
    CHECK(old.users(0x4) == 0);
    Pedestrians people(pavement(), {old, modern}, {}, 1);
    people.setModelMask(0x1);
    people.setStrollers(20);
    for (const auto& p : people.people()) CHECK(p.model == 0);
    people.setModelMask(0x8);
    people.setStrollers(0);
    people.setStrollers(20);
    REQUIRE(people.people().size() == 20);
    for (const auto& p : people.people()) CHECK(p.model == 1);
}

TEST_CASE("waiting citizens use independent idle phases while their walking pose stays separate") {
    Pedestrians::Model model; model.kind=11; model.frames=30;
    model.idleKind=22; model.idleFrames=100; model.idleSeconds=4;
    Pedestrians people(pavement(),{model},{},1);
    const Vec3 position{12,6,45};
    const auto first=people.standing(42,0,position,1.25f,10);
    const auto later=people.standing(42,0,position,1.25f,10.5);
    CHECK(first.kind==22);CHECK(later.kind==22);CHECK(first.frame!=later.frame);
    CHECK(length(later.position-position)==0);CHECK(later.yaw==1.25f);
    CHECK(people.standing(42,0,position,1.25f,10).frame==first.frame);
    CHECK(people.standing(42,0,position,1.25f,14).frame==first.frame);
    std::set<std::uint16_t> poses;
    for(std::uint32_t citizen=0;citizen<32;++citizen) poses.insert(people.standing(citizen,0,position,0,10).frame);
    CHECK(poses.size()>8);
    CHECK(people.walking(42,0,position,0,1).kind==11);
    model.idleFrames=0;
    Pedestrians missing(pavement(),{model},{},1);
    CHECK(missing.standing(42,0,position,0,10).kind==11);
    CHECK(missing.standing(42,0,position,0,10).frame==0);
}

TEST_CASE("people find a way around buildings and wait for cars") {
    const Pavements p = pavement();
    const std::uint32_t from = 5 * 40 + 5, to = 5 * 40 + 35;
    const auto way = p.path(from, to);
    REQUIRE_FALSE(way.empty());
    CHECK(way.front() == to); // last first
    for (const std::uint32_t cell : way) CHECK(p.cost[cell] > 0);

    Pedestrians::Model m;
    Pedestrians people(p, {m}, {}, 1);
    REQUIRE(people.depart(7, 0, {16, 0, 16}, {106, 0, 16}));
    bool car = true;
    for (int i = 0; i < 1600; ++i) people.step(0.05f, [&](Vec3) { return car; });
    REQUIRE(people.people().size() == 1); // at the kerb, or just past it
    CHECK(people.takeArrivals().empty());
    car = false;
    for (int i = 0; i < 3000; ++i) people.step(0.05f);
    CHECK(people.people().empty());
    CHECK(people.takeArrivals() == std::vector<std::uint32_t>{7});
}

TEST_CASE("walks whose way is looked for beside the simulation") {
    Pavements p = pavement();
    for (std::size_t z = 0; z < 20; ++z) p.cost[z * 40 + 30] = 0; // a wall: the right side is cut off
    p.findAreas();
    CHECK(p.apart(5 * 40 + 5, 5 * 40 + 35));
    CHECK_FALSE(p.apart(5 * 40 + 5, 5 * 40 + 25));
    CHECK(p.path(5 * 40 + 5, 5 * 40 + 35).empty());

    Pedestrians::Model m;
    Pedestrians people(p, {m}, {}, 1);
    CHECK_FALSE(people.departSoon(3, 0, {16, 0, 16}, {106, 0, 16})); // plain at once: nothing joins them
    REQUIRE(people.departSoon(7, 0, {16, 0, 16}, {76, 0, 16}));
    REQUIRE(people.departSoon(8, 0, {16, 0, 30}, {76, 0, 30}));
    CHECK(people.people().empty()); // not yet
    people.step(0.05f);
    REQUIRE(people.people().size() == 2);
    CHECK(people.people()[0].citizen == 7); // in the order asked for
    CHECK(people.people()[1].citizen == 8);
    for (int i = 0; i < 4000; ++i) people.step(0.05f);
    auto arrived = people.takeArrivals();
    std::sort(arrived.begin(), arrived.end());
    CHECK(arrived == std::vector<std::uint32_t>{7, 8});
}

TEST_CASE("native quarter-cell walks preserve bends and resume without a duplicate arrival") {
    Pedestrians::Model model; model.speed=1;
    Pedestrians source(pavement(),{model},{},1), resumed(pavement(),{model},{},2);
    const std::vector<Vec3> route{{9.75f,6,45.75f},{9.75f,6,45},{9,6,45}};
    REQUIRE(source.resumeNativeWalk(42,0,{8.25f,6,45},0,{100,0,45},route));
    source.step(1);
    REQUIRE(source.people().size()==1);
    CHECK(source.people().front().position.x==doctest::Approx(9.25));
    CHECK(source.people().front().position.z==45);
    const auto saved=source.saveWalks(); REQUIRE(saved.size()==1);
    REQUIRE(resumed.restoreWalk(saved.front().first,saved.front().second));
    for(int tick=0;tick<20;++tick) {
        source.step(0.125f); resumed.step(0.125f);
        REQUIRE(source.people().size()==resumed.people().size());
        if(!source.people().empty()) {
            CHECK(length(source.people().front().position-resumed.people().front().position)<0.0001f);
            CHECK(source.people().front().phase==resumed.people().front().phase);
        }
    }
    CHECK(source.people().empty());
    CHECK(source.takeArrivals()==std::vector<std::uint32_t>{42});
    CHECK(resumed.takeArrivals()==std::vector<std::uint32_t>{42});
    source.step(1); resumed.step(1);
    CHECK(source.takeArrivals().empty()); CHECK(resumed.takeArrivals().empty());
}

TEST_CASE("native stroller routes finish before normal pavement roaming") {
    Pedestrians::Model model; model.speed=1;
    Pedestrians source(pavement(),{model},{},1), restored(pavement(),{model},{},2);
    REQUIRE(source.resumeNativeStroller(0,{8.25f,6,45},0,{{9.75f,6,45.75f},{9.75f,6,45},{9,6,45}}));
    source.step(1);
    REQUIRE(source.people().size()==1);
    REQUIRE(restored.restoreStroller(source.people().front()));
    restored.restoreRandomState(source.randomState());
    for(int tick=0;tick<20;++tick) {
        source.step(0.125f);restored.step(0.125f);
        REQUIRE(source.people().size()==1);REQUIRE(restored.people().size()==1);
        CHECK(length(source.people().front().position-restored.people().front().position)<0.001f);
        CHECK(source.people().front().nativeRoute==restored.people().front().nativeRoute);
    }
    CHECK_FALSE(source.people().front().nativeRoute);
    CHECK(source.takeArrivals().empty());CHECK(restored.takeArrivals().empty());
}

TEST_CASE("imported walking routes still wait before entering road traffic") {
    Pedestrians::Model model; model.speed=1;
    Pedestrians people(pavement(),{model},{},1);
    REQUIRE(people.resumeNativeWalk(42,0,{59.25f,0,45},0,{},{{60.75f,0,45},{60,0,45}}));
    people.step(1,[](Vec3) { return true; });
    REQUIRE(people.people().size()==1);
    CHECK(people.people().front().position.x==59.25f);
    CHECK(people.people().front().waited==1);
    people.step(1,[](Vec3) { return false; });
    CHECK(people.people().front().position.x==doctest::Approx(60.25));
    CHECK(people.people().front().waited==0);
}

TEST_CASE("walking snapshots preserve active pending and arrived phases without advancing the source") {
    for(const bool pending:{false,true}) {
        Pedestrians::Model model;
        Pedestrians source(pavement(),{model},{},1), resumed(pavement(),{model},{},1);
        if(pending) REQUIRE(source.departSoon(42,0,{3,0,45},{100,0,45}));
        else { REQUIRE(source.depart(42,0,{3,0,45},{100,0,45})); source.step(0.25f); }
        const auto before=source.people().size();
        const auto snapshot=source.saveWalks(); REQUIRE(snapshot.size()==1);
        CHECK(source.people().size()==before);
        CHECK(snapshot[0].second==(pending?1:0));
        REQUIRE(resumed.restoreWalk(snapshot[0].first,snapshot[0].second));
        CHECK_FALSE(resumed.restoreWalk(snapshot[0].first,snapshot[0].second));
        for(int i=0;i<3000;++i) {
            source.step(0.05f); resumed.step(0.05f);
            REQUIRE(source.people().size()==resumed.people().size());
            if(source.people().empty()) break;
            CHECK(length(source.people()[0].position-resumed.people()[0].position)<0.0001f);
            CHECK(source.people()[0].phase==resumed.people()[0].phase);
        }
        const auto arrivals=source.saveWalks(); REQUIRE(arrivals.size()==1);
        CHECK(arrivals[0].second==2);
        Pedestrians arrived(pavement(),{model},{},1);
        REQUIRE(arrived.restoreWalk(arrivals[0].first,2));
        CHECK(arrived.takeArrivals()==std::vector<std::uint32_t>{42});
        CHECK(arrived.takeArrivals().empty());
    }
}

TEST_CASE("dates, eras and light") {
    CHECK(yearOfDay(719528) == 1970);
    CHECK(yearOfDay(719527) == 1969);
    CHECK(eraOfYear(1944) == 1);
    CHECK(eraOfYear(1995) == 4);
    const Location l;
    CHECK(lightingAt(l, 12).darkness == 0);
    CHECK(lightingAt(l, 0).darkness == 1);
    CHECK(lightingAt(l, 0).ambient.x >= 0.14f); // readable unlit facades
    CHECK(lightingAt(l, 0).ambient.x < 0.2f);
    CHECK(lightingAt(l, 0).fogColor.x < 0.02f);
    CHECK(lightingAt(l, 12).ambient.x > lightingAt(l, 0).ambient.x * 3);
    CHECK(sunDirection(12, 45).y > 0.7f);
    CHECK(sunDirection(8, 45).x > 0); // east in the morning
    for (float h = 0; h < 24; h += 0.25f) {
        CHECK(lightingAt(l, h).toSun.y > 0);
        CHECK(length(lightingAt(l, h).toSun) == doctest::Approx(1));
    }
    Location tokyo;
    tokyo.region = "japan";
    Location petersburg;
    petersburg.region = "russia";
    CHECK(lightingAt(tokyo, 12, 0).darkness == 0);
    CHECK(lightingAt(tokyo, 0, 0).darkness == 1);
    CHECK(lightingAt(petersburg, 12, 171).toSun.y > lightingAt(petersburg, 12, 355).toSun.y + 0.5f);
    CHECK(lightingAt(petersburg, 23, 355).darkness == 1);
    CHECK(Climate::of("russia").temperature(0, 12) < 0);
    CHECK(Climate::of("japan").wetness(180) > Climate::of("japan").wetness(0));
    CHECK(Climate::of("london").january > Climate::of("germany").january);
}

}

TEST_CASE("waterways cover open water and lead everywhere") {
    // 32 x 32 cells of water with a one-cell island at the corner of block (3, 3).
    GridMap map;
    map.width = map.depth = 32;
    map.cells.resize(32 * 32);
    for (auto& c : map.cells) c.attributes = 0x2000;
    map.cells[12 * 32 + 12].attributes = 0;
    RoadNetwork n;
    n.addWater(map);
    n.connect();
    // 64 blocks; the island closes its block, and the two whose sides the
    // engine checks one cell into it.
    std::size_t straight = 0;
    for (const auto& s : n.segments()) {
        CHECK(s.way == RoadNetwork::Water);
        CHECK(s.speedLimit == doctest::Approx(RoadNetwork::kWaterSpeed * 3));
        const bool alongX = std::abs(s.from.z - s.to.z) < 0.01f, alongZ = std::abs(s.from.x - s.to.x) < 0.01f;
        straight += (alongX || alongZ) && std::abs(s.length - 12) < 0.01f;
    }
    CHECK(straight == 2 * (64 - 3));
    CHECK(n.onWaterway({6, 0, 0}));       // the start of block (0, 0)'s lane along z
    CHECK_FALSE(n.onWaterway({7, 0, 0}));
    CHECK_FALSE(n.onWaterway({42, 0, 42})); // the island's block
    // On open water: lanes near the edge of the map lead out of it or come in
    // (the outer lanes are the engine's GRID_PATH_START and _END); between the
    // others, every pair has a way. (The lanes go one way by pairs
    // of rows and columns, so an island can cut some ways off.)
    GridMap wide;
    wide.width = wide.depth = 64;
    wide.cells.resize(64 * 64);
    for (auto& c : wide.cells) c.attributes = 0x2000;
    RoadNetwork open;
    open.addWater(wide);
    open.connect();
    std::vector<std::uint32_t> lanes;
    const auto inside = [](Vec3 p) { return p.x > 25 && p.z > 25 && p.x < 167 && p.z < 167; };
    for (std::uint32_t i = 0; i < open.segments().size(); ++i) {
        const auto& s = open.segments()[i];
        if (std::abs(s.length - 12) < 0.01f && inside(s.from) && inside(s.to)) lanes.push_back(i);
    }
    CHECK(lanes.size() > 40);
    std::size_t missing = 0;
    for (std::size_t i = 0; i < lanes.size(); i += 3)
        for (std::size_t j = 1; j < lanes.size(); j += 5)
            missing += i != j && open.route(lanes[i], lanes[j]).empty();
    CHECK(missing == 0);
}

TEST_CASE("path flags are read whole from setPathFlags") {
    using RN = RoadNetwork;
    CHECK(RN::pathFlags("setPathFlags(\"t-i7\", GRID_PATH_TRAIN_TRACK | GRID_PATH_ALTERNATIVE_STOP)") == (RN::kPathTrain | RN::kPathAlternative));
    CHECK(RN::pathFlags("setPathFlags(\"t-j7\", GRID_PATH_TRAIN_TRACK | GRID_PATH_END | GRID_PATH_STOP)") == (RN::kPathTrain | RN::kPathEnd | RN::kPathStop));
    CHECK(RN::pathFlags("setPathFlags(\"t-a0\", GRID_PATH_IGNORE_TRAFFIC | GRID_PATH_RUNWAY | GRID_PATH_START)") == (RN::kPathFast | RN::kPathRunway | RN::kPathStart));
    CHECK(RN::pathFlags("setPathFlags(\"t-a0\", GRID_PATH_START | GRID_PATH_PARK)") == (RN::kPathStart | RN::kPathPark));
    // The flags of the last node of a lane are kept too: a portal ends there.
    const std::vector<PathNode> nodes{node("t-a0", 0, 0, kEast), node("t-a1", 10, 0, kEast), node("t-a2", 20, 0, kEast)};
    const auto lanes = RN::tileLanes(nodes, "this.setPathFlags(\"t-a0\", GRID_PATH_START); this.setPathFlags(\"t-a2\", GRID_PATH_END | GRID_PATH_EXTERNAL);");
    REQUIRE(lanes.size() == 1);
    REQUIRE(lanes[0].flags.size() == 3);
    CHECK(lanes[0].flags[0] == RN::kPathStart);
    CHECK(lanes[0].flags[2] == (RN::kPathEnd | RN::kPathExternal));
}

namespace {

RoadNetwork::TileLane flaggedLane(std::vector<std::pair<Vec3, std::uint16_t>> points) {
    RoadNetwork::TileLane lane;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const Vec3 p = points[i].first;
        const Vec3 forward = i + 1 < points.size() ? normalize(points[i + 1].first - p) : normalize(p - points[i - 1].first);
        lane.points.push_back(node("t", p.x, p.z, forward));
        lane.flags.push_back(points[i].second);
    }
    return lane;
}

} // namespace

TEST_CASE("the city's trains come in by the engine's counts and leave over the edge") {
    using RN = RoadNetwork;
    RoadNetwork network;
    // Two lines across the map, from one edge portal to the other: four start
    // nodes (each counts for passengers and cargo), so one train at a time.
    for (const float z : {0.0f, 10.0f})
        network.addTile({flaggedLane({{{0, 0, z}, RN::kPathStart | RN::kPathExternal}, {{500, 0, z}, 0}, {{1000, 0, z}, RN::kPathEnd | RN::kPathExternal}})}, {}, 0, 30, RN::Rail);
    network.connect();
    WorldVehicles world(network, 3, 1);
    CHECK(world.lists().passengerStarts.size() == 2);
    CHECK(world.lists().cargoEnds.size() == 2);
    WorldVehicles::Unit engine;
    engine.front = engine.rear = 8;
    world.setCompositions(WorldVehicles::Kind::PassengerTrain, {{engine, engine, engine}});
    world.setCompositions(WorldVehicles::Kind::CargoTrain, {{engine, engine}});
    world.step(0.1f);
    CHECK(world.vehicles().empty()); // not enabled yet
    world.setEnabled(true);
    // A start and an end are drawn at random: from one line to the other there is no way.
    for (int i = 0; i < 50 && world.vehicles().empty(); ++i) world.step(0.1f);
    REQUIRE(world.vehicles().size() == 1);
    const float length = world.vehicles()[0].length();
    std::vector<Agent> agents;
    world.appendAgents(agents);
    CHECK(agents.size() == world.vehicles()[0].units.size());
    bool left = false;
    for (int i = 0; i < 2000 && !left; ++i) {
        world.step(0.1f);
        CHECK(world.vehicles().size() <= 1);
        left = world.vehicles().empty() || world.vehicles()[0].s < 100;
    }
    CHECK(left);
    CHECK(length > 0);
}

TEST_CASE("a passenger train stands at its terminus; a plane lands and stands at its gate") {
    using RN = RoadNetwork;
    RoadNetwork network;
    // A terminus track, start at the buffers, to the edge, and back in.
    network.addTile({flaggedLane({{{0, 0, 0}, RN::kPathStart | RN::kPathStop}, {{400, 0, 0}, RN::kPathEnd | RN::kPathExternal}})}, {}, 0, 30, RN::Rail);
    // A runway and a taxiway to a gate.
    network.addTile({flaggedLane({{{0, 0, 100}, RN::kPathStart | RN::kPathFast}, {{300, 0, 100}, RN::kPathFast}})}, {}, 0, 18, RN::Runway);
    network.addTile({flaggedLane({{{300, 0, 100}, 0}, {{330, 0, 130}, 0}, {{330, 0, 160}, RN::kPathEnd | RN::kPathStop}})}, {}, 0, 9, RN::Runway);
    network.connect();
    WorldVehicles world(network, 3, 2);
    CHECK(world.lists().passengerStarts.size() == 1);
    CHECK(world.lists().cargoStarts.empty()); // a platform is not for cargo
    CHECK(world.lists().runwayStarts.size() == 1);
    CHECK(world.lists().gateEnds.size() == 1);
    WorldVehicles::Unit car;
    world.setCompositions(WorldVehicles::Kind::PassengerTrain, {{car, car}});
    world.setCompositions(WorldVehicles::Kind::Airplane, {{car}});
    // Passenger trains first: the coin may pick cargo, which has no start here.
    bool train = false;
    for (int i = 0; i < 20 && !train; ++i) train = world.spawnTrain();
    REQUIRE(train);
    CHECK(world.vehicles()[0].phase == WorldVehicles::Phase::Waiting);
    CHECK(world.vehicles()[0].s == doctest::Approx(world.vehicles()[0].length()));
    REQUIRE(world.spawnPlane(true));
    const WorldVehicles::Vehicle& plane = world.vehicles()[1];
    CHECK(plane.s == doctest::Approx(-WorldVehicles::kFlight));
    CHECK(plane.climbBefore >= 150);
    CHECK(plane.climbBefore <= 200);
    std::vector<Agent> agents;
    world.appendAgents(agents);
    REQUIRE(agents.size() == 3);
    CHECK(agents[2].position.y > 140); // in the air
    CHECK(agents[2].pitch < 0);        // coming down
    // The train has gone over the edge and the plane stood at its gate, then went.
    bool stood = false;
    for (int i = 0; i < 3000; ++i) {
        world.step(0.1f);
        for (const auto& v : world.vehicles())
            if (v.kind == WorldVehicles::Kind::Airplane && v.phase == WorldVehicles::Phase::Waiting) stood = v.s == doctest::Approx(v.total);
    }
    CHECK(stood);
    CHECK(world.vehicles().empty());
}

TEST_CASE("the city's boats come in at the map's edges and sail out over another") {
    using RN = RoadNetwork;
    // 64 x 64 cells of open water: 16 x 16 blocks.
    GridMap map;
    map.width = map.depth = 64;
    map.cellSize = 3;
    map.cells.resize(64 * 64);
    for (auto& c : map.cells) c.attributes = 0x2000;
    RoadNetwork network;
    network.addWater(map);
    network.connect();
    // FUN_100c1840: on the blocks of the edges, the lane across the edge starts
    // there when it leads away from it, ends there when it leads to it.
    std::size_t starts = 0, ends = 0;
    for (const RN::Segment& s : network.segments()) {
        if (s.flags & RN::kPathStart) {
            ++starts;
            const bool atEdge = s.from.x < 7 || s.from.z < 7 || s.from.x > 185 || s.from.z > 185;
            CHECK(atEdge);
        }
        if (s.endFlags & RN::kPathEnd) ++ends;
    }
    // Four edges of 16 blocks, the ways alternating by pairs: half start, half end.
    CHECK(starts == 32);
    CHECK(ends == 32);
    WorldVehicles world(network, 3, 4);
    CHECK(world.lists().boatStarts.size() == 32);
    WorldVehicles::Unit ship;
    ship.front = ship.rear = 20;
    ship.length = 4;
    world.setCompositions(WorldVehicles::Kind::Boat, {{ship}});
    world.setEnabled(true);
    // Keep the full hull until the stern has left the map.
    for (int i = 0; i < 100 && world.vehicles().empty(); ++i) world.spawnBoat(); // some draws are too short a way
    REQUIRE_FALSE(world.vehicles().empty());
    {
        const auto& v = world.vehicles().front();
        CHECK(v.end == doctest::Approx(v.total + v.length()));
    }
    // At most the square root of the starts: 5.
    std::size_t most = 0;
    for (int i = 0; i < 6000; ++i) {
        world.step(0.1f);
        most = std::max(most, world.count(WorldVehicles::Kind::Boat));
        for (const auto& v : world.vehicles()) {
            const Vec3 a = network.segments()[v.route.front()].from, b = network.segments()[v.route.back()].to;
            CHECK(std::hypot(a.x - b.x, a.z - b.z) >= WorldVehicles::kBoatReach);
        }
    }
    CHECK(most == 5);
}

TEST_CASE("water path ownership is shared across graphs and released behind the stern") {
    RoadNetwork n;
    for (const Vec3 way : {kEast, kSouth})
        for (const auto range : {std::pair{-30.0f,-10.0f}, std::pair{-10.0f,10.0f}, std::pair{10.0f,30.0f}}) {
            const auto a = way * range.first, b = way * range.second;
            n.addTile(RoadNetwork::tileLanes({node("t-a0", a.x,a.z,way), node("t-a1",b.x,b.z,way)}, ""), {}, 0, 9, RoadNetwork::Water);
        }
    n.connect();
    // Independently constructed graphs must identify the same path.
    const RoadNetwork copy = n;
    WaterReservations book;
    std::vector<std::uint32_t> paths;
    for (std::uint32_t k = 0; k < n.segments().size(); ++k) {
        paths.push_back(book.path(n,k));
        CHECK(book.path(copy,k) == paths.back());
    }
    using Vessel = WaterReservations::Vessel;
    const auto city = (std::uint64_t{1} << 32) | 1;
    Vessel line{1, 8, 3, false, {{paths[0],-10,10},{paths[1],10,30},{paths[2],30,50}}};
    Vessel ship{city,8,3,false,{{paths[3],-10,10},{paths[4],10,30},{paths[5],30,50}}};
    book.update({line,ship});
    CHECK(book.limit(1) > 1e20f);
    CHECK(book.limit(city) == doctest::Approx(9.7f));
    CHECK_FALSE(book.free(paths[1], city));
    // The bow has left the crossing, but the stern still occupies it.
    line.path = {{paths[1],-25,-5},{paths[2],-5,15}};
    book.update({line,ship});
    CHECK(book.limit(city) < 10);
    line.path = {{paths[2],-12,8}};
    book.update({line,ship});
    CHECK(book.limit(city) > 1e20f);
    // Removing a ship releases its forward reservations as well.
    book.update({line});
    CHECK(book.free(paths[4], city+1));
    CHECK_FALSE(book.free(paths[2], city+1));
    book.release(line.owner);
    CHECK(book.free(paths[2], city+1));
    // Updating one simulator must preserve the other simulator's live ships.
    book.updateGroup(1, {ship});
    book.updateGroup(0, {line});
    CHECK(book.owns(paths[4], city));
    CHECK(book.owns(paths[2], line.owner));
    book.updateGroup(1, {});
    CHECK(book.free(paths[4], city+1));
    CHECK(book.owns(paths[2], line.owner));

    // A crossing itself is free, but its exit is occupied: don't claim half
    // the junction and trap a different boat that has to clear the exit.
    book.update({});
    line.path = {{paths[0],-10,10},{paths[1],10,30,true},{paths[2],30,50}};
    Vessel exiting{city,8,2,false,{{paths[2],-5,15}}};
    book.update({line,exiting});
    CHECK(book.limit(line.owner) == doctest::Approx(9.7f));
    CHECK(book.free(paths[1], city+1));
    book.update({line});
    CHECK(book.limit(line.owner) > 1e20f);
    CHECK(book.owns(paths[1], line.owner));

    // A long hull turning off a different path cannot use its reservation
    // until the ship beside its stern leaves. Give that ship its exit first.
    book.update({});
    line.beam = ship.beam = 2.5f;
    line.hull = {{-20,0,0},{-20,0,-14}};
    line.sweep = {{{-10,0,0},{-4,0,-14}}};
    ship.hull = {{0,0,-25},{0,0,-15}};
    book.update({line});
    REQUIRE(book.owns(paths[1], line.owner));
    line.waiting = 10;
    book.update({line,ship});
    CHECK(book.owns(paths[0], line.owner));
    CHECK_FALSE(book.owns(paths[1], line.owner));
    CHECK(book.owns(paths[4], city));
    CHECK(book.limit(city) > 1e20f);
}

TEST_CASE("a boat leaving its dock routes around shared forward reservations") {
    RoadNetwork n;
    const auto lane = [&](std::vector<PathNode> points) {
        n.addTile(RoadNetwork::tileLanes(points,""),{},0,9,RoadNetwork::Water);
    };
    lane({node("t-a0",-30,0,kEast),node("t-a1",-20,0,kEast)});
    lane({node("t-b0",-20,0,kEast),node("t-b1",0,0,kEast),node("t-b2",20,0,kEast)});
    const auto detour = static_cast<std::uint32_t>(n.segments().size());
    lane({node("t-c0",-20,0,kEast),node("t-c1",0,20,kEast),node("t-c2",20,0,kEast)});
    const auto finish = static_cast<std::uint32_t>(n.segments().size());
    lane({node("t-d0",20,0,kEast),node("t-d1",30,0,kEast)});
    n.connect();
    WaterReservations book;
    RoadNetwork crossing;
    crossing.addTile(RoadNetwork::tileLanes({node("t-x0",10,-5,kSouth),node("t-x1",10,5,kSouth)},""),{},0,9,RoadNetwork::Water);
    crossing.connect();
    // Another graph owns a crossing path, rather than our upper lane itself.
    const auto busy = book.path(crossing,0);
    book.update({{(std::uint64_t{1}<<32)|1,4,1,true,{{busy,-10,10}}}});
    Traffic::Model boat;
    boat.units = {{0,2,2}};
    Traffic traffic(n,{boat},1);
    traffic.setWaterReservations(&book);
    const auto id = traffic.launch(0,0,5,{1,1,1});
    REQUIRE(id != Traffic::kNone);
    REQUIRE(traffic.proceed(id,finish,5));
    const auto& route = traffic.find(id)->route;
    CHECK(std::find(route.begin(),route.end(),detour) != route.end());
    CHECK(std::find(route.begin(),route.end(),2) == route.end());
}

TEST_CASE("nearby boats keep moving when their hull clearance does not decrease") {
    RoadNetwork n;
    for (const float side : {0.0f,5.3f})
        n.addTile(RoadNetwork::tileLanes({node("t-a0",0,side,kEast),node("t-a1",100,side,kEast),node("t-a2",200,side,kEast)},""),{},0,9,RoadNetwork::Water);
    n.connect();
    Traffic::Model boat;
    boat.units = {{0,10,10}};
    Traffic traffic(n,{boat},1);
    WaterReservations book;
    traffic.setWaterReservations(&book);
    std::vector<std::uint32_t> ids;
    for (const float side : {0.0f,5.3f}) {
        VehicleMotion motion;
        const auto from = segmentAt(n,0,side);
        motion.path = {traffic.savedSegment(from),traffic.savedSegment(from+1)};
        motion.route = motion.path;
        motion.planned = 2;
        motion.s = 40;
        motion.speed = 2;
        ids.push_back(traffic.restoreMotion(0,motion,static_cast<std::uint32_t>(ids.size())));
        REQUIRE(ids.back() != Traffic::kNone);
    }
    for (int tick = 0; tick < 50; ++tick) {
        traffic.step(0.05f);
        REQUIRE(traffic.find(ids[0]));
        REQUIRE(traffic.find(ids[1]));
        CHECK(waterHullDistance(traffic.bodyPoints(*traffic.find(ids[0])),traffic.bodyPoints(*traffic.find(ids[1]))) > 5.29f);
    }
    for (auto id : ids) CHECK(positionOf(n,*traffic.find(id)).x > 45);
}

TEST_CASE("a boat waits before a bend until its hull can finish turning") {
    RoadNetwork n;
    n.addTile(RoadNetwork::tileLanes({node("t-a0",0,0,kEast),node("t-a1",40,0,kEast),node("t-a2",60,20,kSouth),node("t-a3",60,100,kSouth)},""),{},0,9,RoadNetwork::Water);
    n.connect();
    Traffic::Model boat;
    boat.units = {{0,10,10}};
    Traffic traffic(n,{boat},1);
    VehicleMotion motion;
    for (std::uint32_t k = 0; k < n.segments().size(); ++k) motion.path.push_back(traffic.savedSegment(k));
    motion.route = motion.path;
    motion.planned = motion.path.size();
    motion.s = 30;
    motion.speed = 2;
    const auto id = traffic.restoreMotion(0,motion,1);
    REQUIRE(id != Traffic::kNone);
    traffic.setHulls({{{{60,0,28},{60,0,45}}, {}, 3.5f}});
    for (int tick = 0; tick < 300; ++tick) traffic.step(0.05f);
    REQUIRE(traffic.find(id));
    CHECK(traffic.find(id)->at == 0);
    CHECK(positionOf(n,*traffic.find(id)).x < 40);
    CHECK(traffic.find(id)->speed < 0.1f);
    traffic.setHulls({});
    for (int tick = 0; tick < 100; ++tick) traffic.step(0.05f);
    REQUIRE(traffic.find(id));
    CHECK(traffic.find(id)->at > 0);
}

TEST_CASE("boats cannot appear or turn into an occupied berth") {
    RoadNetwork n;
    auto forward = RoadNetwork::tileLanes({node("t-a0", 0, 0, kEast), node("t-a1", 100, 0, kEast), node("t-a2", 200, 0, kEast)}, "");
    auto backward = RoadNetwork::tileLanes({node("t-b0", 200, 5.3f, kEast * -1), node("t-b1", 100, 5.3f, kEast * -1), node("t-b2", 0, 5.3f, kEast * -1)}, "");
    n.addTile(forward, {}, 0, 9, RoadNetwork::Water);
    n.addTile(backward, {}, 0, 9, RoadNetwork::Water);
    n.connect();
    Traffic::Model boat;
    boat.units = {{0, 10, 10}};
    Traffic traffic(n, {boat}, 1);
    const auto a = segmentAt(n, 0, 0), b = segmentAt(n, 200, 5.3f);
    const auto first = traffic.launch(0, a, 40, {1, 1, 1});
    REQUIRE(first != Traffic::kNone);
    // This fits the physical beam, but is inside the movement safety margin.
    // Allowing a spawn here freezes the departing boat on the next step.
    CHECK(traffic.launch(0, b + 1, 60, {1, 1, 1}) == Traffic::kNone);
    const auto second = traffic.launch(0, b, 0, {1, 1, 1});
    REQUIRE(second != Traffic::kNone);
    CHECK_FALSE(traffic.turnAround(first, b));
    CHECK(positionOf(n, *traffic.find(first)).x == doctest::Approx(40));
    traffic.remove(second);
    traffic.setHulls({{{{200, 0, 3}}, {}, 4}});
    CHECK_FALSE(traffic.turnAround(first, b));
    traffic.setHulls({});
    REQUIRE(traffic.turnAround(first, b));
    CHECK(positionOf(n, *traffic.find(first)).x == doctest::Approx(200));
}

TEST_CASE("a blocked boat waits without disappearing and resumes when the way clears") {
    using RN = RoadNetwork;
    RoadNetwork network;
    std::vector<std::pair<Vec3, std::uint16_t>> way;
    for (int i = 0; i <= 40; ++i) way.push_back({{static_cast<float>(i) * 12, 0, 0}, static_cast<std::uint16_t>(i == 0 ? RN::kPathStart : i == 40 ? RN::kPathEnd : 0)});
    network.addTile({flaggedLane(way)}, {}, 0, 9, RN::Water);
    network.connect();
    WorldVehicles world(network, 3, 4);
    WorldVehicles::Unit ship;
    ship.front = ship.rear = 10;
    world.setCompositions(WorldVehicles::Kind::Boat, {{ship}});
    REQUIRE(world.spawnBoat());
    WorldVehicles::Hull hull;
    hull.beam = 2.5f;
    for (float z = -10; z <= 10; z += 2) hull.body.push_back({200, 0, z});
    world.setLineBoats({hull});
    float stood = 0;
    for (int i = 0; i < 4000 && !world.vehicles().empty(); ++i) {
        world.step(0.1f);
        if (world.vehicles().empty()) break;
        CHECK(world.vehicles()[0].s < 197.5f);
        if (world.vehicles()[0].speed < 0.01f && world.vehicles()[0].s > 100) stood += 0.1f;
    }
    REQUIRE(world.vehicles().size() == 1);
    CHECK(stood > WorldVehicles::kLongestStand);
    // With the way free it sails on.
    world.setLineBoats({});
    bool passed = false;
    for (int i = 0; i < 2000 && !world.vehicles().empty(); ++i) {
        world.step(0.1f);
        passed |= !world.vehicles().empty() && world.vehicles()[0].s > 300;
    }
    CHECK(passed);
}

TEST_CASE("a level crossing: the train closes it and brakes for who is on it, the cars wait") {
    using RN = RoadNetwork;
    RoadNetwork rails;
    std::vector<std::pair<Vec3, std::uint16_t>> way;
    for (int i = 0; i <= 100; ++i) way.push_back({{static_cast<float>(i) * 6 - 300, 0, 0}, static_cast<std::uint16_t>(i == 0 ? RN::kPathStart | RN::kPathExternal : i == 100 ? RN::kPathEnd | RN::kPathExternal : 0)});
    rails.addTile({flaggedLane(way)}, {}, 0, 30, RN::Rail);
    rails.connect();
    WorldVehicles world(rails, 3, 4);
    WorldVehicles::Unit car;
    car.length = 3;
    car.braking = 0.1f;
    world.setCompositions(WorldVehicles::Kind::CargoTrain, {{car, car}});
    const std::size_t crossing = world.addCrossing({3, 0, 0});
    bool train = false;
    for (int i = 0; i < 50 && !train; ++i) train = world.spawnTrain();
    REQUIRE(train);
    // Someone on it: the gates close all the same, the train stops before it.
    world.setCrossingUsed(crossing, true);
    for (int i = 0; i < 1200; ++i) world.step(0.1f);
    REQUIRE(world.vehicles().size() == 1);
    CHECK(world.crossingTaken(crossing));
    CHECK(world.vehicles()[0].speed < 0.1f);
    CHECK(world.vehicles()[0].s < 300);
    CHECK(world.vehicles()[0].s > 280);
    world.setCrossingUsed(crossing, false);
    bool before = true, over = false;
    for (int i = 0; i < 3000 && !world.vehicles().empty(); ++i) {
        world.step(0.1f);
        if (world.vehicles().empty()) break;
        const auto& v = world.vehicles()[0];
        if (v.s - v.length() < 306) before &= world.crossingTaken(crossing);
        else if (v.s - v.length() > 313) over |= !world.crossingTaken(crossing);
    }
    CHECK(before);
    CHECK(over);

    // The road: nobody drives onto a closed one, not even a reckless driver.
    RoadNetwork roads;
    const auto cross = RoadNetwork::tileLanes({node("t-a0", -6, 0, kEast), node("t-a1", 6, 0, kEast)}, "");
    roads.addTile(cross, {}, 0, 8);
    const auto road = RoadNetwork::tileLanes({node("t-a0", -60, 0, kEast), node("t-a1", 0, 0, kEast), node("t-a2", 60, 0, kEast)}, "");
    for (const float side : {-1.0f, 1.0f}) roads.addTile(road, {side * 66, 0, 0}, 0, 8);
    roads.connect();
    for (const bool reckless : {false, true}) {
        Traffic::Model model;
        model.units = {{0, 2, 2}};
        Traffic traffic(roads, {model}, 1);
        const std::uint32_t on = segmentAt(roads, -6, 0);
        const std::size_t c = traffic.addLevelCrossing({roads.segments()[on].lane});
        traffic.closeLevelCrossing(c, true);
        const auto id = traffic.launch(0, segmentAt(roads, -126, 0), 5, {1, 1, 1});
        REQUIRE(id != Traffic::kNone);
        REQUIRE(traffic.proceed(id, segmentAt(roads, 66, 0), 40));
        if (reckless) traffic.setReckless(id);
        for (int i = 0; i < 1200; ++i) traffic.step(0.05f);
        REQUIRE(traffic.find(id));
        CHECK(positionOf(roads, *traffic.find(id)).x < -6);
        CHECK(positionOf(roads, *traffic.find(id)).x > -20);
        CHECK_FALSE(traffic.levelCrossingUsed(c));
        traffic.closeLevelCrossing(c, false);
        bool used = false;
        for (int i = 0; i < 600; ++i) {
            traffic.step(0.05f);
            used |= traffic.levelCrossingUsed(c);
        }
        CHECK(used);
        CHECK_FALSE(traffic.levelCrossingUsed(c));
        REQUIRE(traffic.find(id));
        CHECK(positionOf(roads, *traffic.find(id)).x > 50);
    }
}

TEST_CASE("service motion restores pose and continues without creating a driver") {
    RoadNetwork n=crossing(120);
    Traffic::Model model; model.units={{0,2,2}};
    Traffic first(n,{model},1), second(n,{model},1);
    const auto west=segmentAt(n,-126,0), east=segmentAt(n,66,0);
    const auto id=first.launch(0,west,2,{1,1,1});
    REQUIRE(id!=Traffic::kNone); REQUIRE(first.proceed(id,east,2));
    for(int i=0;i<50;++i) first.step(0.05f);
    const auto snapshot=first.saveMotion(id); REQUIRE(snapshot);
    const auto loaded=second.restoreMotion(0,*snapshot); REQUIRE(loaded!=Traffic::kNone);
    CHECK(second.find(loaded)->driver==Traffic::kNone);
    for(int i=0;i<50;++i) {
        first.step(0.05f); second.step(0.05f);
        std::vector<Agent> a,b;
        first.appendAgents(*first.find(id),a); second.appendAgents(*second.find(loaded),b);
        REQUIRE(a.size()==b.size());
        CHECK(length(a[0].position-b[0].position)<0.001f);
    }
    auto invalid=*snapshot; invalid.at=static_cast<std::uint32_t>(invalid.path.size());
    CHECK(second.restoreMotion(0,invalid)==Traffic::kNone);
    CHECK(second.cars().size()==1);
    for(int i=0;i<2000 && !first.find(id)->halted;++i) first.step(0.05f);
    REQUIRE(first.find(id)->halted);
    const auto arrived=first.saveMotion(id); REQUIRE(arrived);
    Traffic third(n,{model},1);
    const auto resumed=third.restoreMotion(0,*arrived); REQUIRE(resumed!=Traffic::kNone);
    CHECK(third.takeHalts()==std::vector<std::uint32_t>{resumed});
}

TEST_CASE("saved service motion remaps graph indices after lanes are reordered") {
    RoadNetwork original, rebuilt;
    const auto main=flaggedLane({{{0,0,0},0},{{100,0,0},0},{{300,0,0},0}});
    const auto unrelated=flaggedLane({{{0,0,100},0},{{100,0,100},0}});
    original.addTile({main},{},0,20,RoadNetwork::Road);
    rebuilt.addTile({unrelated},{},0,20,RoadNetwork::Road);
    rebuilt.addTile({main},{},0,20,RoadNetwork::Road);
    original.connect(); rebuilt.connect();
    Traffic::Model model; model.units={{0,2,2}};
    Traffic a(original,{model},1), b(rebuilt,{model},1);
    const auto id=a.launch(0,0,10,{1,1,1}); REQUIRE(id!=Traffic::kNone);
    REQUIRE(a.proceed(id,1,90));
    a.step(1);
    const auto state=a.saveMotion(id); REQUIRE(state);
    const auto loaded=b.restoreMotion(0,*state); REQUIRE(loaded!=Traffic::kNone);
    CHECK(a.find(id)->path[a.find(id)->at]!=b.find(loaded)->path[b.find(loaded)->at]);
    std::vector<Agent> before,after;
    a.appendAgents(*a.find(id),before); b.appendAgents(*b.find(loaded),after);
    CHECK(length(before[0].position-after[0].position)<0.001f);
}

TEST_CASE("private driver motion restores the driver and delivers arrival once") {
    RoadNetwork network;
    network.addTile({flaggedLane({{{0,0,0},0},{{100,0,0},0},{{300,0,0},0}})}, {}, 0, 20, RoadNetwork::Road);
    network.connect();
    Traffic::Model model;
    model.units={{0,2,2}};
    Traffic source(network,{model},1), restored(network,{model},1);
    REQUIRE(source.depart(42,0,0,1,{0.2f,0.5f,0.7f}));
    source.step(0.5f);
    const auto snapshot=source.saveMotion(source.cars().front().id);
    REQUIRE(snapshot);
    const auto id=restored.restoreMotion(0,*snapshot,42,{0.2f,0.5f,0.7f});
    REQUIRE(id!=Traffic::kNone);
    CHECK_FALSE(restored.find(id)->service);
    CHECK(restored.find(id)->driver==42);
    CHECK(restored.find(id)->tint.x==0.2f);
    for(int i=0;i<3000 && !restored.cars().empty();++i) restored.step(0.05f);
    CHECK(restored.cars().empty());
    CHECK(restored.takeArrivals()==std::vector<std::uint32_t>{42});
    CHECK(restored.takeArrivals().empty());
}
