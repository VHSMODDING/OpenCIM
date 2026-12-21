// SPDX-License-Identifier: GPL-3.0-or-later
// The engine's conflict test (gsGridItem::checkConflict) on the original maps,
// and the joins of the track tool (createTrackBlock).
#include "core/Paths.h"
#include "game/City.h"
#include "game/IntegrityCheck.h"
#include "game/MapList.h"
#include "sim/Metro.h"
#include "sim/Simulation.h"
#include "steam/SteamLocator.h"
#include "vfs/Vfs.h"

#include <doctest/doctest.h>

#include <cstdio>
#include <map>
#include <memory>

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
    const std::uint32_t b = transit.nearestSite(east - Vec3{15, 0, 0}, 30, true);
    REQUIRE(a != Transit::kNone);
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
    bool cab = false, through = false;
    for (int i = 0; i < 900; ++i) {
        simulation.update(1);
        if (const auto* car = simulation.traffic().find(made->vehicles[0].car)) {
            turns += car->reversed != cab;
            cab = car->reversed;
            through = through || car->throughTurn;
        }
    }
    // It changes cab at each end, never driving round the turn.
    CHECK(turns >= 4);
    CHECK_FALSE(through);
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

TEST_CASE("no stop goes on a slope, as the engine has no sloped stop model") {
    // Berlin, the large road coming down from the bridge at z = 1278: slope
    // pieces centred at x = 2118 and 2142, a basic piece at 2166.
    const Vfs* vfs = gameFiles();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation sim(*vfs, city);
    sim.company().setMoney(100000000);
    REQUIRE(sim.layRails({2100, 0, 1278}, {2190, 0, 1278}));
    for (const int way : {static_cast<int>(RoadNetwork::Road), static_cast<int>(RoadNetwork::Tram)}) {
        CAPTURE(way);
        for (const float side : {-4.0f, 4.0f}) {
            CHECK(sim.stopSiteAt({2118, 0, 1278 + side}, way) == Transit::kNone);
            CHECK(sim.stopSiteAt({2142, 0, 1278 + side}, way) == Transit::kNone);
            CHECK(sim.stopSiteAt({2166, 0, 1278 + side}, way) != Transit::kNone);
        }
    }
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
        {
            const auto& last = network.segments()[lane.firstSegment + lane.segmentCount - 1];
            MESSAGE("crossover lane " << l << " from " << first.from.x << "," << first.from.y << "," << first.from.z << " to " << last.to.x << "," << last.to.y << "," << last.to.z << " next " << last.nextCount);
        }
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
    const std::uint32_t line = simulation.createLine(1);
    REQUIRE(simulation.addStop(line, a, 0));
    REQUIRE(simulation.addStop(line, b, 0));
    for (const auto& hop : transit.line(line)->hops) CHECK_FALSE(hop.route.empty());
    for (const auto st : {a, b}) {
        const auto& seg = network.segments()[transit.sites()[st].segment];
        MESSAGE("site " << st << " seg " << transit.sites()[st].segment << " " << seg.from.x << "," << seg.from.y << "," << seg.from.z << " -> " << seg.to.x << "," << seg.to.z);
    }
    for (std::uint32_t i = 0; i < network.segments().size(); ++i) {
        const auto& sg = network.segments()[i];
        if (sg.way != RoadNetwork::Tram || std::abs(sg.to.z - 1278) > 10 || sg.to.x < 2080 || sg.to.x > 2200) continue;
        if (sg.nextCount == 0 || sg.nextCount > 1 || i % 1 == 0) {
            std::string n;
            for (std::uint32_t k = 0; k < sg.nextCount; ++k) n += " " + std::to_string(network.next(sg, k));
            MESSAGE(i << " lane " << sg.lane << " " << sg.from.x << "," << sg.from.y << "," << sg.from.z << " -> " << sg.to.x << "," << sg.to.y << "," << sg.to.z << " next" << n);
        }
    }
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
    CHECK(turns >= 4);
    MESSAGE(made->vehicles[0].metres << " m, " << turns << " turns");
}

}
