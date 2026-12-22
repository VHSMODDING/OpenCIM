// SPDX-License-Identifier: GPL-3.0-or-later
// The engine's conflict test (gsGridItem::checkConflict) on the original maps,
// and the joins of the track tool (createTrackBlock).
#include "core/Paths.h"
#include "formats/ObjectMesh.h"
#include "game/City.h"
#include "game/IntegrityCheck.h"
#include "game/MapList.h"
#include "sim/Metro.h"
#include "sim/Simulation.h"
#include "game/VehicleAnimation.h"
#include "steam/SteamLocator.h"
#include "vfs/Vfs.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <tuple>

using namespace ocim;

namespace {

const Vfs* gameFiles() {
    static const std::unique_ptr<Vfs> vfs = [] {
        auto v = std::make_unique<Vfs>();
        const auto install = locateGame();
        if (!install || !validate(*install).ok()) v.reset();
        else v->mountGame(install->dataDir);
        return v;
    }();
    if (!vfs) std::puts("SKIPPED: game not installed");
    return vfs.get();
}

/// The game with OpenCiM's own content, as the game mounts it.
const Vfs* gameWithContent() {
    static const std::unique_ptr<Vfs> vfs = [] {
        auto v = std::make_unique<Vfs>();
        const auto install = locateGame();
        if (!install || !validate(*install).ok()) v.reset();
        else v->mountGame(install->dataDir, contentDir());
        return v;
    }();
    return vfs.get();
}

RoadNetwork::Way network_way(const Simulation& simulation, const Traffic::Car& car) { return simulation.network().segments()[car.path[car.at]].way; }

} // namespace

TEST_SUITE("installation") {

TEST_CASE("the items of the original maps are in nobody's way, as the original editor laid them") {
    // gsGridItem::checkConflict on every pair of neighbouring items of each
    // installed map. The original editor laid them, so the rule finds almost
    // none: a few props set by hand into others (a guard in his sentry box).
    const Vfs* vfs = gameFiles();
    if (!vfs) return;
    std::size_t items = 0, clashes = 0;
    std::map<std::string, int> pairs;
    for (const MapInfo& m : listMaps(*vfs)) {
        const City city = City::load(*vfs, m.path);
        const MetroLayout layout(city, vfs);
        const auto found = layout.mapConflicts();
        items += city.map.items.size();
        clashes += found.size();
        for (const auto& [a, b] : found) {
            std::string x = layout.defOfId(a)->name, y = layout.defOfId(b)->name;
            if (y < x) std::swap(x, y);
            ++pairs[x + " / " + y];
        }
        if (found.size() * 2000 > city.map.items.size()) MESSAGE(m.path << ": " << found.size() << " of " << city.map.items.size() << " items");
        CHECK(found.size() * 2000 <= city.map.items.size()); // at most one pair in 2,000 items
    }
    std::multimap<int, std::string, std::greater<>> worst;
    for (const auto& [k, n] : pairs) worst.emplace(n, k);
    int shown = 0;
    for (const auto& [n, k] : worst)
        if (shown++ < 15) MESSAGE(n << " x " << k);
    MESSAGE(clashes << " pairs in each other's way among " << items << " items");
}

TEST_CASE("a metro track ending one node from another joins it, as createTrackBlock does") {
    const Vfs* vfs = gameFiles();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const float cs = city.map.cellSize;
    const auto at = [&](int x, int z) { return Vec3{(static_cast<float>(x) + 2) * cs, 0, (static_cast<float>(z) + 2) * cs}; };
    const int cx = static_cast<int>(city.center().x / cs) & ~3, cz = static_cast<int>(city.center().z / cs) & ~3;
    // A first tunnel of 6 nodes along x, wherever one fits near the middle.
    int x = 0, z = 0;
    MetroLayout::Plan first;
    for (int tries = 0; tries < 400; ++tries) {
        x = cx + (tries % 20 - 10) * 8;
        z = cz + (tries / 20 - 10) * 8;
        first = simulation.planMetro(at(x, z), at(x + 20, z), MetroLayout::Kind::Subway);
        if (first.refusal.empty() && simulation.planMetro(at(x + 24, z), at(x + 44, z), MetroLayout::Kind::Subway).refusal.empty()) break;
    }
    REQUIRE(first.refusal.empty());
    REQUIRE(simulation.buildMetro(first));
    // The second starts on the next node east of the first's end: that end
    // becomes a straight piece towards it, and its first piece one towards
    // the first track.
    const MetroLayout::Plan second = simulation.planMetro(at(x + 24, z), at(x + 44, z), MetroLayout::Kind::Subway);
    INFO(second.refusal);
    REQUIRE(second.refusal.empty());
    CHECK(second.removed.size() == 1);
    int straight = 0;
    for (const auto& p : second.pieces) straight += p.def->name == "metro_subway_basic";
    CHECK(straight == 6); // 5 of its own (its far end is a dead end) and the first track's end
    CHECK(simulation.buildMetro(second));
}

TEST_CASE("a subway ramp can be rebuilt when its end is clear of overlapping tracks") {
    const Vfs* vfs = gameWithContent();
    if (!vfs || !vfs->exists("addons/cimcity/maps/CIMcity.grid")) return;
    City city = City::load(*vfs, "addons/cimcity/maps/CIMcity.grid");
    // CiMcity has a turn and a straight on the same ground-track node
    // (588, 516). The turn is in conflict with the straight and adjoining
    // tracks, so rebuilding the ramp must respect that collision.
    const auto find = [&](const char* name, int x, int z) {
        return std::find_if(city.map.items.begin(), city.map.items.end(), [&](const auto& item) {
            return item.x == x && item.z == z && city.map.names[item.name] == name;
        });
    };
    const auto ramp = find("metro_subway_ground", 589, 520);
    const auto duplicate = find("metro_ground_turnr", 589, 515);
    REQUIRE(ramp != city.map.items.end());
    REQUIRE(duplicate != city.map.items.end());
    const auto* def = city.catalog.find("metro_subway_ground");
    REQUIRE(def);
    const auto item = *ramp;
    const auto empty = static_cast<std::uint16_t>(city.map.names.size());
    city.map.names.push_back("-");
    ramp->name = empty;
    MetroLayout layout(city, vfs);
    CHECK_FALSE(layout.planStation(*def, item.x, item.z, item.rotation, item.height / MetroLayout::kLevel).refusal.empty());
    const auto id = static_cast<std::uint32_t>(duplicate - city.map.items.begin());
    const auto removal = layout.planRemoval(id);
    REQUIRE(removal.refusal.empty());
    REQUIRE(removal.removed.size() == 1);
    CHECK(removal.removed.front() == id);
    CHECK(removal.pieces.empty());
    layout.apply(removal);
    const auto plan = layout.planStation(*def, item.x, item.z, item.rotation, item.height / MetroLayout::kLevel);
    INFO(plan.refusal);
    REQUIRE(plan.refusal.empty());
    CHECK(plan.pieces.size() == 3);
    CHECK(plan.removed.size() == 2);
}

TEST_CASE("tram rails cross the bridges of the cities") {
    // The spans stand over water and do not cover the ground: the rails hang
    // on them all the same, at every node, on the short and the long spans.
    const Vfs* vfs = gameWithContent();
    if (!vfs) return;
    for (const std::string map : {"metro/maps/amsterdam.grid", "metro/maps/berlin.grid", "addons/london/maps/london.grid", "addons/paris/maps/paris.grid", "addons/usa/maps/newyork.grid"}) {
        CAPTURE(map);
        const City city = City::load(*vfs, map);
        const MetroLayout layout(city, vfs);
        MetroLayout::RoadTool tool;
        tool.road = MetroLayout::Road::Tram;
        const float cs = city.map.cellSize;
        std::map<std::tuple<bool, int, int, int>, std::vector<std::pair<int, int>>> lines; // axis, line, type, height: starts and ends
        for (const auto& item : city.map.items) {
            const ObjectDef* def = city.catalog.find(city.map.names[item.name]);
            if (!def || !def->bridge || def->disableTram || def->typeCode < 2 || def->typeCode > 6) continue;
            const bool alongX = ((def->connections2 & 0x44) != 0) != ((item.rotation & 1) != 0);
            const auto [x, z] = MetroLayout::wayNodeOf(*def, item.rotation, item.x, item.z);
            const int from = alongX ? item.x : item.z, length = def->width;
            lines[{alongX, alongX ? z : x, def->typeCode, item.height}].push_back({from, from + length});
        }
        int bridges = 0, crossed = 0;
        for (auto& [key, spans] : lines) {
            std::sort(spans.begin(), spans.end());
            const auto [alongX, fixed, type, height] = key;
            for (std::size_t first = 0; first < spans.size();) {
                std::size_t last = first;
                while (last + 1 < spans.size() && spans[last + 1].first <= spans[last].second) ++last;
                const int low = spans[first].first, high = spans[last].second;
                const auto at = [&](int along) {
                    const float a = static_cast<float>(along) * cs, b = static_cast<float>(fixed + 2) * cs;
                    return alongX ? Vec3{a, 0, b} : Vec3{b, 0, a};
                };
                ++bridges;
                std::string refusals;
                bool ok = false;
                // From the road just before to the one just after, both ways.
                for (const int margin : {2, 6, 10, 18}) {
                    const auto there = layout.planRoad(at(low - margin), at(high + margin), tool), back = layout.planRoad(at(high + margin), at(low - margin), tool);
                    refusals += " " + std::to_string(margin) + ": '" + there.refusal + "' '" + back.refusal + "'";
                    ok = ok || (there.refusal.empty() && back.refusal.empty() && there.pieces.size() > 2 && back.pieces.size() > 2);
                }
                crossed += ok;
                if (!ok) MESSAGE("type " << type << " along " << (alongX ? "x" : "z") << " line " << fixed << " from " << low << " to " << high << " height " << height << refusals);
                first = last + 1;
            }
        }
        MESSAGE(map << ": " << crossed << " bridges of " << bridges << " take rails");
        CHECK(bridges >= 20);
        CHECK(crossed == bridges);
    }
}

TEST_CASE("a tram runs over an Amsterdam canal bridge") {
    // The small bridge at z = 1122, x = 804 to 900: rails across it, a stop on each bank.
    const Vfs* vfs = gameWithContent();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/amsterdam.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const Vec3 west{786, 0, 1122}, east{918, 0, 1122};
    REQUIRE(simulation.layRails(west, east));
    const Transit& transit = simulation.transit();
    const std::uint32_t a = transit.nearestSite(west, 25, true), b = transit.nearestSite(east, 25, true);
    REQUIRE(a != Transit::kNone);
    REQUIRE(b != Transit::kNone);
    REQUIRE(a != b);
    const std::uint32_t line = simulation.createLine(1);
    REQUIRE(simulation.addStop(line, a, 0));
    REQUIRE(simulation.addStop(line, b, 0));
    for (const auto& hop : transit.line(line)->hops) CHECK_FALSE(hop.route.empty());
    std::uint16_t type = 0;
    while (type < transit.types().size() && (transit.types()[type].transport != 1 || !simulation.onSale(type))) ++type;
    REQUIRE(type < transit.types().size());
    REQUIRE(simulation.addVehicle(line, type));
    const Transit::Line* made = transit.line(line);
    float low = 1e9f, high = -1e9f;
    for (int i = 0; i < 600; ++i) {
        simulation.update(1);
        if (const auto* car = simulation.traffic().find(made->vehicles[0].car)) {
            const float x = simulation.network().position(car->path[car->at], car->s).x;
            low = std::min(low, x);
            high = std::max(high, x);
        }
    }
    CHECK(made->vehicles[0].metres > 300);
    CHECK(low < 804);
    CHECK(high > 900);
    // Saved with the bridge under them as parent, as rails on any road.
    const GridMap saved = simulation.saveMap();
    int onBridge = 0;
    for (const auto& item : saved.items) {
        const ObjectDef* def = city.catalog.find(saved.names[item.name]);
        if (!def || !isTramTrack(*def) || !item.parent) continue;
        const ObjectDef* road = city.catalog.find(saved.names[saved.items[item.parent - 1].name]);
        onBridge += road && road->bridge;
    }
    CHECK(onBridge >= 6);
}

TEST_CASE("rails along a large road's two slope pieces lie on both, as the engine's walk steps over them") {
    // Berlin, the large road coming down from the bridge at z = 1278: two
    // slope pieces (corners x = 702 and 710). After the first one the walk
    // goes on by 8 cells, not 16 (mouseMoveLayTram doubles a step of 4 only).
    const Vfs* vfs = gameFiles();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation sim(*vfs, city);
    const auto plan = sim.planRails({2100, 0, 1278}, {2160, 0, 1278});
    INFO(plan.refusal);
    REQUIRE(plan.refusal.empty());
    int slopes = 0;
    for (const auto& q : plan.pieces) slopes += q.def->name == "tram_large_slope2";
    CHECK(slopes == 2);
}

TEST_CASE("a tram line on rails with two dead ends shuttles, turning at each end as a metro") {
    // The original's tram dead ends have no lane: a line needed a loop. Here
    // they are OpenCiM's terminus: the tram stops at the end, changes cab and
    // leaves over the crossover onto the other track.
    const Vfs* vfs = gameWithContent();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    for (const char* kind : {"small", "large", "avenue"}) {
        const ObjectDef* end = city.catalog.find(std::string("tram_") + kind + "_deadend");
        REQUIRE(end);
        CHECK(end->meshPath == std::string("addons/opencim/tracks/") + kind + "_terminus.object");
    }
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const Vec3 west{1520, 0, 1470}, east{1640, 0, 1470};
    REQUIRE(simulation.layRails(west, east));
    const Transit& transit = simulation.transit();
    const std::uint32_t a = transit.nearestSite(west + Vec3{15, 0, 0}, 30, true);
    REQUIRE(a != Transit::kNone);
    // Put the second stop on the opposite side of the street, so the
    // return journey actually serves a stop with the other cab leading.
    std::uint32_t b = Transit::kNone;
    float nearest = 30;
    for (std::uint32_t n = 0; n < transit.sites().size(); ++n) {
        const auto& site = transit.sites()[n];
        if (site.way != RoadNetwork::Tram || std::cos(site.yaw - transit.sites()[a].yaw) > -0.8f) continue;
        const float distance = Transit::distance(site.position, east - Vec3{15, 0, 0});
        if (distance < nearest) { nearest = distance; b = n; }
    }
    REQUIRE(b != Transit::kNone);
    REQUIRE(a != b);
    const std::uint32_t line = simulation.createLine(1);
    REQUIRE(simulation.addStop(line, a, 0));
    REQUIRE(simulation.addStop(line, b, 0));
    // Both ways have a route: there and back on the other track.
    for (const auto& hop : transit.line(line)->hops) CHECK_FALSE(hop.route.empty());
    std::uint16_t type = 0;
    while (type < transit.types().size() && (transit.types()[type].transport != 1 || !simulation.onSale(type))) ++type;
    REQUIRE(type < transit.types().size());
    REQUIRE(simulation.addVehicle(line, type));
    const Transit::Line* made = transit.line(line);
    REQUIRE(made->vehicles.size() == 1);
    int turns = 0;
    std::array<int, 2> opened{};
    bool cab = false, through = false;
    for (int i = 0; i < 900; ++i) {
        simulation.update(1);
        if (const auto* car = simulation.traffic().find(made->vehicles[0].car)) {
            turns += car->reversed != cab;
            cab = car->reversed;
            through = through || car->throughTurn;
            const auto& vehicle = made->vehicles[0];
            if (Transit::doors(vehicle) && vehicle.stop < transit.sites().size()) {
                for (const Agent& agent : simulation.agents()) {
                    if (agent.effectId != car->id * 257u + 1u || agent.frame == 0) continue;
                    const auto* motion = simulation.kinds()[agent.kind].motion.get();
                    REQUIRE(motion);
                    REQUIRE(motion->tramDoors);
                    const int set = (agent.frame - 1) / (2 * VehicleAnimation::kSteps);
                    REQUIRE(set < 2);
                    const Vec3 offset = transit.sites()[vehicle.stop].position - agent.position;
                    const float localX = offset.x * std::cos(agent.yaw) - offset.z * std::sin(agent.yaw);
                    CHECK(localX * motion->side[set] > 0);
                    ++opened[car->reversed ? 1 : 0];
                }
            }
        }
    }
    // It changes cab at each end, never driving round the turn.
    CHECK(turns >= 4);
    CHECK_FALSE(through);
    CHECK(opened[0] > 0);
    CHECK(opened[1] > 0);
    // The rails are 120 m long: more than 360 m is there and back at least once and a half.
    CHECK(made->vehicles[0].metres > 360);
    MESSAGE(made->vehicles[0].metres << " m, " << turns << " turns, " << made->carried << " passengers");
}

TEST_CASE("trams and cars on the same street keep out of each other's body") {
    // Trams and cars have lanes of their own over the same street: each
    // follows the other ahead of it as it follows a vehicle of its own kind.
    const Vfs* vfs = gameWithContent();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const Vec3 west{1520, 0, 1470}, east{1640, 0, 1470};
    REQUIRE(simulation.layRails(west, east));
    const Transit& transit = simulation.transit();
    const std::uint32_t a = transit.nearestSite(west + Vec3{15, 0, 0}, 30, true), b = transit.nearestSite(east - Vec3{15, 0, 0}, 30, true);
    REQUIRE(a != Transit::kNone);
    REQUIRE(b != Transit::kNone);
    const std::uint32_t line = simulation.createLine(1);
    REQUIRE(simulation.addStop(line, a, 0));
    REQUIRE(simulation.addStop(line, b, 0));
    std::uint16_t type = 0;
    while (type < transit.types().size() && (transit.types()[type].transport != 1 || !simulation.onSale(type))) ++type;
    REQUIRE(type < transit.types().size());
    REQUIRE(simulation.addVehicle(line, type));
    REQUIRE(simulation.addVehicle(line, type));
    int inside = 0, near = 0;
    for (int i = 0; i < 1200; ++i) {
        simulation.update(1);
        std::vector<Agent> trams;
        for (const auto& v : transit.line(line)->vehicles)
            if (const auto* car = simulation.traffic().find(v.car)) simulation.traffic().appendAgents(*car, trams);
        for (const auto& car : simulation.traffic().cars()) {
            if (std::any_of(transit.line(line)->vehicles.begin(), transit.line(line)->vehicles.end(), [&](const auto& v) { return v.car == car.id; })) continue;
            std::vector<Agent> body;
            simulation.traffic().appendAgents(car, body);
            for (const Agent& c : body)
                for (const Agent& t : trams) {
                    const float d = std::hypot(c.position.x - t.position.x, c.position.z - t.position.z);
                    if (d > 30 || std::abs(c.position.y - t.position.y) > 2) continue;
                    if (std::cos(c.yaw - t.yaw) < 0.8f) continue; // the same way
                    ++near;
                    inside += d < 1.5f;
                }
        }
    }
    MESSAGE(near << " car and tram units within 30 m going the same way, " << inside << " inside each other");
    CHECK(near > 0);
    CHECK(inside == 0);
}

TEST_CASE("trams and cars that cross each other's way take turns") {
    // Berlin: twelve lines across junctions, including the small road at
    // z = 1470 and the crossovers of the termini over the oncoming lane.
    const Vfs* vfs = gameWithContent();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const Vec3 west{1520, 0, 1470}, east{1640, 0, 1470};
    REQUIRE(simulation.layRails(west, east));
    const Transit& transit = simulation.transit();
    const std::uint32_t a = transit.nearestSite(west + Vec3{15, 0, 0}, 30, true), b = transit.nearestSite(east - Vec3{15, 0, 0}, 30, true);
    REQUIRE(a != Transit::kNone);
    REQUIRE(b != Transit::kNone);
    const std::uint32_t line = simulation.createLine(1);
    REQUIRE(simulation.addStop(line, a, 0));
    REQUIRE(simulation.addStop(line, b, 0));
    std::uint16_t type = 0;
    while (type < transit.types().size() && (transit.types()[type].transport != 1 || !simulation.onSale(type))) ++type;
    REQUIRE(type < transit.types().size());
    REQUIRE(simulation.addVehicle(line, type));
    REQUIRE(simulation.addVehicle(line, type));
    std::vector<std::uint32_t> lines{line};
    std::vector<Vec3> centres{(west + east) * 0.5f};
    for (const auto& p : city.placements) {
        if (lines.size() >= 12) break;
        if (p.def->name != "road_small_junction4" && p.def->name != "road_large_junction4") continue;
        if (Transit::distance(p.position, city.center()) > 1200 ||
            std::any_of(centres.begin(), centres.end(), [&](Vec3 q) { return Transit::distance(p.position, q) < 160; })) continue;
        for (const Vec3 d : {Vec3{60, 0, 0}, Vec3{0, 0, 60}}) {
            if (!simulation.layRails(p.position - d, p.position + d)) continue;
            const auto first = transit.nearestSite(p.position - d * 0.7f, 20, RoadNetwork::Tram);
            const auto last = transit.nearestSite(p.position + d * 0.7f, 20, RoadNetwork::Tram);
            if (first == Transit::kNone || last == Transit::kNone || first == last) continue;
            const auto other = simulation.createLine(1);
            if (!simulation.addStop(other, first, 0) || !simulation.addStop(other, last, 0)) continue;
            REQUIRE(simulation.addVehicle(other, type));
            REQUIRE(simulation.addVehicle(other, type));
            lines.push_back(other);
            centres.push_back(p.position);
            break;
        }
    }
    REQUIRE(lines.size() == 12);
    std::vector<Agent> trams, cars;
    struct Delay { int halted = 0, queued = 0, clearing = 0, moving = 0; float speed = 0; };
    std::map<std::uint32_t, Delay> delays;
    int near = 0, inside = 0, seconds = 0;
    float roadSpeed = 0;
    std::size_t roadStuck = 0, roadSamples = 0;
    for (int i = 0; i < 1200; ++i) {
        simulation.update(1);
        trams.clear();
        for (const auto id : lines) for (const auto& v : transit.line(id)->vehicles)
            if (const auto* c = simulation.traffic().find(v.car)) {
                auto& d = delays[id];
                d.halted += c->halted;
                d.queued += !c->halted && c->speed < 0.3f;
                d.clearing += !c->clearing.empty();
                d.moving += !c->halted && c->speed >= 0.3f;
                d.speed += c->speed;
            }
        for (const auto id : lines) for (const auto& v : transit.line(id)->vehicles)
            if (const auto* car = simulation.traffic().find(v.car)) simulation.traffic().appendAgents(*car, trams);
        bool hit = false;
        for (const auto& c : simulation.traffic().cars()) {
            if (network_way(simulation, c) != RoadNetwork::Road) continue;
            roadSpeed += c.speed;
            roadStuck += c.waiting > 30;
            ++roadSamples;
            cars.clear();
            simulation.traffic().appendAgents(c, cars);
            for (const Agent& t : trams)
                for (const Agent& u : cars) {
                    const float dx = u.position.x - t.position.x, dz = u.position.z - t.position.z;
                    if (std::abs(u.position.y - t.position.y) > 2 || std::hypot(dx, dz) > 25 || std::cos(u.yaw - t.yaw) > 0.8f) continue;
                    ++near;
                    // The car's front, middle and rear against the body of the tram's unit.
                    bool in = false;
                    for (const float back : {-0.8f, 0.0f, 0.8f}) {
                        const float px = dx + std::sin(u.yaw) * back * u.rear, pz = dz + std::cos(u.yaw) * back * u.rear;
                        const float along = -px * std::sin(t.yaw) - pz * std::cos(t.yaw), across = px * std::cos(t.yaw) - pz * std::sin(t.yaw);
                        in |= along < t.front - 0.3f && along > -t.rear + 0.3f && std::abs(across) < 1.0f;
                    }
                    if (in) {
                        if (inside < 20) MESSAGE("hit at " << i << "s road " << c.id << " pos " << u.position.x << "," << u.position.z << " tram " << t.position.x << "," << t.position.z << " speed " << c.speed << "/" << t.speed << " road lane " << simulation.network().segments()[c.path[c.at]].lane << " held " << c.held.size());
                        ++inside;
                        hit = true;
                    }
                }
        }
        seconds += hit;
    }
    MESSAGE(near << " car and tram units near, going other ways, " << inside << " inside each other, in " << seconds << " s");
    MESSAGE(transit.line(line)->vehicles[0].metres << " m, " << transit.line(line)->vehicles[1].metres << " m");
    CHECK(near > 0);
    CHECK(seconds == 0);
    REQUIRE(roadSamples > 0);
    MESSAGE("Road mean speed: " << roadSpeed / static_cast<float>(roadSamples) << " m/s, stuck: " << 100.0 * roadStuck / roadSamples << "%");
    CHECK(roadStuck * 20 < roadSamples);
    CHECK(roadSpeed / static_cast<float>(roadSamples) > 10);
    double least = 1e30, most = 0;
    for (const auto id : lines) {
        CAPTURE(id);
        const auto& d = delays[id];
        MESSAGE("line " << id << " halted " << d.halted << " queued " << d.queued << " clearing " << d.clearing << " moving " << d.moving << " speed " << d.speed / 2400);
        for (const auto& vehicle : transit.line(id)->vehicles) {
            least = std::min(least, vehicle.metres);
            most = std::max(most, vehicle.metres);
            CHECK(vehicle.metres > 2500);
        }
    }
    MESSAGE("Tram distance range: " << least << " to " << most << " m");
}

TEST_CASE("boats share waterways and docks without touching") {
    const Vfs* vfs = gameWithContent();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/amsterdam.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const float cs = city.map.cellSize;
    // Docks along the shore: land, with water a few cells on. Away from the
    // edges of the map, where the waterways only lead out.
    std::vector<MetroLayout::Plan> docks;
    const int w = static_cast<int>(city.map.width), d = static_cast<int>(city.map.depth);
    for (int z = 48; z < d - 48 && docks.size() < 10; z += 8)
        for (int x = 48; x < w - 48 && docks.size() < 10; x += 4) {
            if (city.map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).water()) continue;
            int rotation = -1;
            for (int r = 0; r < 4 && rotation < 0; ++r) {
                const int dx = r == 0 ? 1 : r == 2 ? -1 : 0, dz = r == 1 ? -1 : r == 3 ? 1 : 0;
                if (city.map.cell(static_cast<std::uint32_t>(x + 8 * dx), static_cast<std::uint32_t>(z + 8 * dz)).water()) rotation = r;
            }
            if (rotation < 0) continue;
            const Vec3 at{static_cast<float>(x) * cs, 0, static_cast<float>(z) * cs};
            if (std::any_of(docks.begin(), docks.end(), [&](const auto& p) { return std::hypot(p.way[0].x - at.x, p.way[0].z - at.z) < 300; })) continue;
            for (int r = 0; r < 4; ++r) {
                MetroLayout::Plan plan = simulation.planStation("dock", at, (rotation + r) & 3);
                if (plan.refusal.empty()) {
                    docks.push_back(std::move(plan));
                    break;
                }
            }
        }
    REQUIRE(docks.size() >= 2);
    // A dock brings stairs and a platform; only the platform has a price (1,000.00).
    CHECK(docks[0].pieces.size() == 3);
    CHECK(simulation.metroPrice(docks[0]) == simulation.company().price(100000));
    for (const auto& plan : docks) REQUIRE(simulation.buildMetro(plan));
    const Transit& transit = simulation.transit();
    std::vector<std::uint32_t> stops;
    for (std::uint32_t s = 0; s < transit.sites().size(); ++s)
        if (transit.sites()[s].way == RoadNetwork::Water && transit.stops()[s].built) stops.push_back(s);
    CHECK(stops.size() == docks.size());
    // The waterways go one way by pairs of rows and columns: in narrow canals
    // some docks cannot be reached. A line between two that can.
    std::vector<std::uint32_t> lines;
    for (std::size_t i = 0; i < stops.size() && lines.size() < 3; ++i)
        for (std::size_t j = i + 1; j < stops.size() && lines.size() < 3; ++j) {
            const auto l = simulation.createLine(3);
            REQUIRE(simulation.addStop(l, stops[i], 0));
            REQUIRE(simulation.addStop(l, stops[j], 0));
            const auto& hops = transit.line(l)->hops;
            if (std::none_of(hops.begin(), hops.end(), [](const auto& h) { return h.route.empty(); })) lines.push_back(l);
            else simulation.removeLine(l);
        }
    REQUIRE(lines.size() == 3);
    std::uint16_t type = 0;
    while (type < transit.types().size() && (transit.types()[type].transport != 3 || !simulation.onSale(type))) ++type;
    REQUIRE(type < transit.types().size());
    for (auto line : lines) for (int i = 0; i < 4; ++i) REQUIRE(simulation.addVehicle(line, type));
    simulation.setWorldVehicles(WorldVehicles::Kind::Boat, {{"cargo-ship-01"}, {"cargo-ship-02"}, {"tug-01-a"}});
    simulation.world().setEnabled(true);
    int cityHits = 0, lineHits = 0;
    const auto sampleContacts = [&](const Simulation& running) {
        std::vector<std::vector<Vec3>> bodies;
        for (const auto& c : running.traffic().cars())
            if (network_way(running, c) == RoadNetwork::Water) bodies.push_back(running.traffic().bodyPoints(c));
        const auto touching = [](const auto& a, const auto& b, float room) {
            for (auto p : a) for (auto q : b) if (std::hypot(p.x-q.x, p.z-q.z) < room) return true;
            return false;
        };
        for (std::size_t a = 0; a < bodies.size(); ++a) {
            for (const auto& h : running.world().boats()) cityHits += touching(bodies[a], h.body, Traffic::kBeam + h.beam - 0.5f);
            for (std::size_t b = a + 1; b < bodies.size(); ++b) lineHits += touching(bodies[a], bodies[b], 2 * Traffic::kBeam - 0.5f);
        }
    };
    for (int i = 0; i < 1200; ++i) {
        simulation.update(0.5f);
        sampleContacts(simulation);
    }
    MESSAGE("boat contacts: city " << cityHits << ", lines " << lineHits);
    CHECK(cityHits == 0);
    CHECK(lineHits == 0);
    for (auto line : lines) for (const auto& v : transit.line(line)->vehicles) {
        if (const auto* c = simulation.traffic().find(v.car)) {
            const auto p = simulation.network().position(c->path[c->at], c->s);
            MESSAGE("boat " << c->id << " line " << line << " metres " << v.metres << " at " << p.x << "," << p.z << " speed " << c->speed << " halted " << c->halted << " wait " << c->waiting << " lane " << simulation.network().segments()[c->path[c->at]].lane);
        }
        CHECK(v.metres > 1000);
    }
    // Rebuild the shared ownership from saved vehicle motion, then continue
    // through the same busy docks without new contacts or lost boats.
    for (const auto& vessel : simulation.world().vehicles()) if (vessel.kind == WorldVehicles::Kind::Boat) {
        const auto p = simulation.world().middle(vessel);
        MESSAGE("city boat before load " << vessel.id << " at " << p.x << "," << p.z << " s " << vessel.s << " wait " << vessel.wait << " route " << vessel.total);
    }
    const auto saved = GridMap::parse(simulation.saveMap().write());
    const auto loadedCity = City::fromMap(*vfs, saved, ObjectCatalog::forMap(*vfs, "metro/maps/amsterdam.grid"), "metro/maps/amsterdam.grid");
    Simulation resumed(*vfs, loadedCity);
    for (auto line : lines) {
        const auto* before = transit.line(line);
        const auto* after = resumed.transit().line(line);
        REQUIRE(after);
        REQUIRE(after->vehicles.size() == before->vehicles.size());
        for (std::size_t k = 0; k < before->vehicles.size(); ++k) {
            const auto* a = simulation.traffic().find(before->vehicles[k].car);
            const auto* b = resumed.traffic().find(after->vehicles[k].car);
            REQUIRE(a);
            REQUIRE(b);
            CHECK(length(simulation.network().position(a->path[a->at],a->s) - resumed.network().position(b->path[b->at],b->s)) < 0.01f);
            CHECK(b->speed == doctest::Approx(a->speed));
        }
    }
    for (int i = 0; i < 1200; ++i) {
        resumed.update(0.5f);
        sampleContacts(resumed);
    }
    for (const auto& vessel : resumed.world().vehicles()) if (vessel.kind == WorldVehicles::Kind::Boat) {
        const auto p = resumed.world().middle(vessel);
        MESSAGE("city boat after load " << vessel.id << " at " << p.x << "," << p.z << " s " << vessel.s << " wait " << vessel.wait << " route " << vessel.total);
    }
    CHECK(cityHits == 0);
    CHECK(lineHits == 0);
    for (auto line : lines) {
        double travelled = 0;
        const auto* before = transit.line(line);
        const auto* after = resumed.transit().line(line);
        for (std::size_t k = 0; k < before->vehicles.size(); ++k) {
            CHECK(resumed.traffic().find(after->vehicles[k].car));
            CAPTURE(line);
            CAPTURE(k);
            const auto* boat = resumed.traffic().find(after->vehicles[k].car);
            if (boat) {
                const auto point = resumed.network().position(boat->path[boat->at], boat->s);
                MESSAGE("boat " << boat->id << " at " << point.x << "," << point.z << " waiting " << boat->waiting
                        << " halted " << boat->halted << " speed " << boat->speed);
            }
            CHECK(after->vehicles[k].metres - before->vehicles[k].metres > 1000);
            travelled += after->vehicles[k].metres - before->vehicles[k].metres;
        }
        CHECK(travelled > 100);
    }

}

TEST_CASE("a stop on a slope lies along it, its posts upright") {
    // Berlin, the large road coming down from the bridge at z = 1278: from
    // y = 12 at x = 2106 to y = 6 at x = 2154, two slope pieces.
    const Vfs* vfs = gameFiles();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation sim(*vfs, city);
    sim.company().setMoney(100000000);
    REQUIRE(sim.layRails({2100, 0, 1278}, {2190, 0, 1278}));
    const auto ground = [](float x) { return 12 - std::clamp((x - 2106) / 8, 0.0f, 6.0f); };
    for (const int way : {static_cast<int>(RoadNetwork::Road), static_cast<int>(RoadNetwork::Tram)})
        for (const float side : {-4.0f, 4.0f})
            for (const float x : {2118.0f, 2142.0f, 2166.0f})
                for (std::uint8_t look = 0; look < 3; ++look) {
                    CAPTURE(way);
                    CAPTURE(side);
                    CAPTURE(x);
                    const std::uint32_t site = sim.stopSiteAt({x, 0, 1278 + side}, way);
                    REQUIRE(site != Transit::kNone);
                    const auto a = sim.stopAgent(site, look);
                    REQUIRE(a);
                    CHECK(a->position.y == doctest::Approx(ground(a->position.x)));
                    const auto& kind = sim.kinds()[a->kind];
                    CHECK(static_cast<bool>(kind.mesh) == (x < 2160));
                    if (!kind.mesh) continue;
                    // The first vertices are those of the flat model, in order.
                    const ObjectMesh flat = ObjectMesh::parse(vfs->read(city.catalog.find(kind.def->name)->meshPath));
                    float worst = 0;
                    for (std::size_t i = 0; i < flat.mesh.vertices.size(); ++i) {
                        const Vec3 f = flat.mesh.vertices[i].position, b = kind.mesh->mesh.vertices[i].position;
                        const float world = a->position.x + b.x * std::cos(a->yaw) + b.z * std::sin(a->yaw);
                        worst = std::max(worst, std::abs(a->position.y + b.y - f.y - ground(world)));
                    }
                    CHECK(worst < 0.03f);
                    CHECK(kind.mesh->mesh.indices.size() >= flat.mesh.indices.size());
                }
    // The same bend is made once.
    const std::size_t kinds = sim.kinds().size();
    sim.stopAgent(sim.stopSiteAt({2118, 0, 1274}, RoadNetwork::Tram), 1);
    CHECK(sim.kinds().size() == kinds);
}

TEST_CASE("no tram stop stands on a junction that its rails go straight over") {
    const Vfs* vfs = gameFiles();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation sim(*vfs, city);
    sim.company().setMoney(100000000);
    int crossed = 0, tried = 0, stops = 0;
    for (const auto& p : city.placements) {
        if (crossed >= 12 || tried >= 400) break;
        const std::string& n = p.def->name;
        if (n != "road_small_junction3" && n != "road_small_junction4" && n != "road_large_junction4" && n != "road_large_small_j4" && n != "road_large_small_j3") continue;
        ++tried;
        for (const Vec3 d : {Vec3{24, 0, 0}, Vec3{0, 0, 24}}) {
            if (!sim.layRails(p.position - d, p.position + d)) continue;
            ++crossed;
            CAPTURE(n);
            CAPTURE(p.position.x);
            CAPTURE(p.position.z);
            for (const float x : {-4.0f, 0.0f, 4.0f})
                for (const float z : {-4.0f, 0.0f, 4.0f}) CHECK(sim.stopSiteAt(p.position + Vec3{x, 0, z}, RoadNetwork::Tram) == Transit::kNone);
            // Beside it stops still go.
            stops += sim.stopSiteAt(p.position + d * 0.6f + Vec3{2, 0, 2}, RoadNetwork::Tram) != Transit::kNone;
            break;
        }
    }
    CHECK(crossed >= 5);
    CHECK(stops > 0);
    MESSAGE(crossed << " junctions crossed, stops beside " << stops);
}

TEST_CASE("a tram terminus at the top of a slope crosses over on the slope's rails") {
    // Berlin, the large road coming down from the bridge at z = 1278: rails
    // from its flat top (y 12) down two slope pieces (to y 6). The crossover
    // of the west terminus runs 24 m back, over the first slope piece.
    const Vfs* vfs = gameWithContent();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    REQUIRE(simulation.layRails({2100, 0, 1278}, {2190, 0, 1278}));
    const RoadNetwork& network = simulation.network();
    int crossovers = 0;
    for (const std::uint32_t l : network.crossovers()) {
        const auto& lane = network.lanes()[l];
        if (lane.removed) continue;
        const auto& first = network.segments()[lane.firstSegment];
        if (first.from.x < 2080 || first.from.x > 2200 || std::abs(first.from.z - 1278) > 10) continue;
        ++crossovers;
        // It leads on to the other track, at its height.
        const auto& last = network.segments()[lane.firstSegment + lane.segmentCount - 1];
        CHECK(last.nextCount > 0);
        for (std::uint32_t n = 0; n < last.nextCount; ++n) CHECK(std::abs(network.segments()[network.next(last, n)].from.y - last.to.y) < 0.05f);
    }
    CHECK(crossovers == 2);
    const Transit& transit = simulation.transit();
    const std::uint32_t a = simulation.stopSiteAt({2166, 0, 1274}, RoadNetwork::Tram), b = simulation.stopSiteAt({2166, 0, 1282}, RoadNetwork::Tram);
    REQUIRE(a != Transit::kNone);
    REQUIRE(b != Transit::kNone);
    REQUIRE(a != b);
    CHECK(transit.sites()[a].alternative != RoadNetwork::kNone);
    CHECK(transit.sites()[b].alternative == RoadNetwork::kNone);
    const std::uint32_t line = simulation.createLine(1);
    REQUIRE(simulation.addStop(line, a, 0));
    REQUIRE(simulation.addStop(line, b, 0));
    for (const auto& hop : transit.line(line)->hops) CHECK_FALSE(hop.route.empty());
    std::uint16_t type = 0;
    while (type < transit.types().size() && (transit.types()[type].transport != 1 || !simulation.onSale(type))) ++type;
    REQUIRE(type < transit.types().size());
    REQUIRE(simulation.addVehicle(line, type));
    const Transit::Line* made = transit.line(line);
    int turns = 0;
    bool cab = false;
    for (int i = 0; i < 900; ++i) {
        simulation.update(1);
        if (const auto* car = simulation.traffic().find(made->vehicles[0].car)) {
            turns += car->reversed != cab;
            cab = car->reversed;
        }
    }
    // The stop at x = 2166 on the south track is between the east dead end
    // and its crossover's join: the tram serves it from the north track.
    CHECK(turns >= 4);
    MESSAGE(made->vehicles[0].metres << " m, " << turns << " turns");
}

TEST_CASE("what a timeline builds takes the place of what stands there") {
    // FUN_10105a50. The timelines do not say what a new building or road goes
    // over: without the rule, houses stand on roads (80 pairs in Amsterdam in 1980).
    const Vfs* vfs = gameFiles();
    if (!vfs) return;
    for (const char* map : {"metro/maps/amsterdam.grid", "metro/maps/berlin.grid", "metro/maps/vienna.grid", "metro/maps/helsinki.grid"}) {
        CAPTURE(std::string(map));
        // Up to 1980 at once, as a new game does.
        const City city = City::load(*vfs, map, 21915);
        // The original maps have a few of their own (a guard in his sentry box).
        std::size_t built = 0;
        const auto pairs = MetroLayout(city, vfs).mapConflicts();
        for (const auto& [a, b] : pairs) {
            const auto& first = city.map.items[a];
            const auto& second = city.map.items[b];
            if (!first.timelineAdded && !second.timelineAdded) continue;
            ++built;
            MESSAGE(city.map.names[first.name] << " at " << first.x << "," << first.z << " height " << first.height
                    << " overlaps " << city.map.names[second.name] << " at " << second.x << "," << second.z << " height " << second.height);
        }
        MESSAGE(map << " in 1980: " << built << " pairs with a new item, " << pairs.size() - built << " of the map's own");
        CHECK(built == 0);
    }
    // The same day after day, during a game.
    const City city = City::load(*vfs, "metro/maps/amsterdam.grid", 10000);
    Simulation sim(*vfs, city, Simulation::Options{1, 0, false});
    const auto report = sim.applyTimeline(Timeline::parse(vfs->read("metro/maps/amsterdam.timeline")), 21915);
    CHECK(report.added > 0);
    const City later = City::fromMap(*vfs, sim.saveMap(), city.catalog, city.path);
    const auto pairs = MetroLayout(later, vfs).mapConflicts();
    MESSAGE("during a game: " << report.added << " added, " << report.removed << " removed, " << report.leftOut << " in the way, " << pairs.size() << " pairs");
    for (const auto& [a, b] : pairs) MESSAGE("  " << later.map.names[later.map.items[a].name] << " / " << later.map.names[later.map.items[b].name]);
    CHECK(pairs.empty());
}

}
