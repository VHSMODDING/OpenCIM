// SPDX-License-Identifier: GPL-3.0-or-later
// The roads and rules below are invented for the tests.
#include "game/CitizenRules.h"
#include "game/Lighting.h"
#include "game/Weather.h"
#include "sim/RoadNetwork.h"
#include "sim/Citizens.h"
#include "sim/Traffic.h"

#include <doctest/doctest.h>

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

} // namespace

TEST_SUITE("simulation") {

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

TEST_CASE("dates, eras and light") {
    CHECK(yearOfDay(719528) == 1970);
    CHECK(yearOfDay(719527) == 1969);
    CHECK(eraOfYear(1944) == 1);
    CHECK(eraOfYear(1995) == 4);
    const Location l;
    CHECK(lightingAt(l, 12).darkness == 0);
    CHECK(lightingAt(l, 0).darkness == 1);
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
