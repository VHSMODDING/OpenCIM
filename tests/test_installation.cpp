// SPDX-License-Identifier: GPL-3.0-or-later
// Checks against a real, legally installed copy of the game. Nothing is copied
// from it. Set OPENCIM_GAME_DIR when Steam is not in its usual place.
#include "core/Text.h"
#include "formats/ObjectMesh.h"
#include "game/City.h"
#include "game/IntegrityCheck.h"
#include "game/MapList.h"
#include "script/Interpreter.h"
#include "script/Parser.h"
#include "script/StateMachine.h"
#include "sim/Simulation.h"
#include "steam/SteamLocator.h"
#include "ui/Grid.h"
#include "game/GraphicsSettings.h"
#include "ui/UiEngine.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <tuple>

using namespace ocim;

namespace {

Vfs* game() {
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

/// Share of the cells under road tiles that the map itself marks as covered.
double coveredRoadShare(const City& city) {
    std::size_t covered = 0, total = 0;
    for (const Placement& p : city.placements) {
        if (!p.def->covers || p.def->generatedDiagonal || p.def->type.find("ROAD") == std::string::npos) continue;
        const bool swap = static_cast<int>(std::lround(p.yaw / (kPi / 2))) & 1;
        const int w = swap ? p.def->length : p.def->width, l = swap ? p.def->width : p.def->length;
        const int x0 = static_cast<int>(std::lround(p.position.x / city.map.cellSize - static_cast<float>(w) / 2));
        const int z0 = static_cast<int>(std::lround(p.position.z / city.map.cellSize - static_cast<float>(l) / 2));
        for (int z = std::max(0, z0); z < std::min<int>(z0 + l, static_cast<int>(city.map.depth)); ++z)
            for (int x = std::max(0, x0); x < std::min<int>(x0 + w, static_cast<int>(city.map.width)); ++x) {
                ++total;
                covered += city.map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).coverMask() != 0;
            }
    }
    return total ? static_cast<double>(covered) / static_cast<double>(total) : 0;
}

} // namespace

TEST_SUITE("installation") {

TEST_CASE("every file decompresses and every known format parses") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const IntegrityResult result = checkIntegrity(*vfs);
    for (const std::string& e : result.errors) MESSAGE(e);
    CHECK(result.errors.empty());
}

TEST_CASE("every script of the game parses") {
    const Vfs* vfs = game();
    if (!vfs) return;
    std::size_t scripts = 0;
    for (const auto& [key, file] : vfs->files()) {
        if (!key.ends_with(".script")) continue;
        ++scripts;
        INFO(file.path);
        CHECK_NOTHROW(script::parse(vfs->readText(file.path), file.path));
    }
    CHECK(scripts > 2000);
}

TEST_CASE("the game's state machines read and run") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const auto bytes = [&](const char* path) {
        const Bytes b = vfs->read(path);
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    };
    const std::string mainBytes = bytes("metro/scripts/main.states");
    const script::MachineDef main =
        script::MachineDef::read({reinterpret_cast<const std::uint8_t*>(mainBytes.data()), mainBytes.size()});
    CHECK(main.states.size() == 75);
    CHECK(main.transitions.size() > 150);
    const auto intro = std::find_if(main.states.begin(), main.states.end(), [](const auto& s) { return s.name == "Intro"; });
    REQUIRE(intro != main.states.end());
    CHECK(intro->flags == (script::MachineDef::Initial | script::MachineDef::Timed));
    CHECK(intro->seconds == doctest::Approx(0.01));

    // The loading machine, with a script of ours in place of the game's: it
    // goes through the list and ends when nothing is left.
    script::Interpreter in;
    in.reader = [&](const std::string& path) -> std::optional<std::string> {
        if (path == "metro/ui/loading/loading.script")
            return std::string("$toLoad = [1, 2, 3]; $loadPosition = 0; $loaded = \"\";\n"
                               "event this.enter::[\"LoadNext\"]() { $loaded += $toLoad[$loadPosition++]; this.perform(\"completed\"); }\n"
                               "event this.onEnd::() { $ended = true; }\n");
        if (!vfs->exists(path)) return std::nullopt;
        return bytes(path.c_str());
    };
    const auto machine = script::loadStateMachine(in, "/metro/ui/loading/loading.states", nullptr);
    REQUIRE(machine);
    CHECK(machine->state() == "Prepare");
    CHECK(machine->perform(in, "prepared"));
    CHECK(in.errors().empty());
    CHECK(machine->variables["loaded"].toString() == "123");
    CHECK(machine->variables["ended"].truthy());
    CHECK_FALSE(machine->perform(in, "prepared"));
}

TEST_CASE("every map loads with its meshes") {
    const Vfs* vfs = game();
    if (!vfs) return;
    std::size_t maps = 0;
    for (const auto& [key, file] : vfs->files()) {
        if (!key.ends_with(".grid")) continue;
        CAPTURE(file.path);
        const City city = City::load(*vfs, file.path);
        std::set<std::string> missing;
        for (const Placement& p : city.placements)
            if (!vfs->exists(p.def->meshPath)) missing.insert(p.def->meshPath);
        CHECK(missing.empty());
        CHECK(static_cast<double>(city.unresolved) < 0.001 * static_cast<double>(city.map.items.size()));
        ++maps;
    }
    CHECK(maps > 0);
}

TEST_CASE("road tiles match the terrain cover") {
    const Vfs* vfs = game();
    if (!vfs) return;
    // Guards the placement rule. With a wrong anchor the shares fall to about
    // 0.89, 0.81 and 0.93.
    const std::pair<std::string, double> expected[] = {
        {"metro/maps/berlin.grid", 0.94}, {"metro/maps/vienna.grid", 0.91}, {"metro/maps/amsterdam.grid", 0.96}};
    for (const auto& [map, minimum] : expected) {
        const double share = coveredRoadShare(City::load(*vfs, map));
        MESSAGE(map << ": " << share);
        CHECK(share > minimum);
    }
}

TEST_CASE("the population is the number of home places") {
    const Vfs* vfs = game();
    if (!vfs) return;
    // Scenario 1 is a saved game on the map of Berlin.
    const City saved = City::load(*vfs, "metro/maps/scenario01/map.grid"), plain = City::load(*vfs, "metro/maps/berlin.grid");
    std::uint32_t homes = 0;
    for (const Placement& p : plain.placements)
        for (const std::uint16_t n : p.def->places.homes) homes += n;
    CHECK(plain.map.citizens == 0);
    CHECK(saved.map.citizens == homes);
}

TEST_CASE("traffic is close to the saved games") {
    const Vfs* vfs = game();
    if (!vfs) return;
    // Cars on the road in the saved games: 1,019, 398 and 302.
    const std::tuple<std::string, std::size_t, std::size_t> expected[] = {
        {"metro/maps/scenario01/map.grid", 550, 1300}, {"metro/maps/scenario03/map.grid", 180, 500}, {"metro/maps/scenario04/map.grid", 180, 450}};
    for (const auto& [map, fewest, most] : expected) {
        const City city = City::load(*vfs, map);
        Simulation simulation(*vfs, city);
        CHECK(simulation.network().connectedShare() > 0.99);
        for (int i = 0; i < 300; ++i) simulation.update(1);
        const auto s = simulation.traffic().stats();
        MESSAGE(map << ": " << s.cars << " cars, " << s.standing << " standing, " << s.meanSpeed << " m/s");
        CHECK(s.cars >= fewest);
        CHECK(s.cars <= most);
        CHECK(s.standing * 5 < s.cars);
        CHECK(s.stuck * 50 < s.cars);
        CHECK(s.meanSpeed > 9);
        CHECK(simulation.citizens().count() == city.map.citizens);
        CHECK(simulation.citizens().tripsOnFoot() > 300);
        for (const auto& car : simulation.traffic().cars()) CHECK(car.speed < 30.5f); // 10 cells/s
    }
}

TEST_CASE("bus lines of the saved games run again") {
    const Vfs* vfs = game();
    if (!vfs) return;
    // Lines and vehicles in the saved games; trams and metros are left out.
    const std::tuple<std::string, std::size_t, std::size_t> expected[] = {{"metro/maps/scenario01/map.grid", 3, 5}, {"metro/maps/scenario08/map.grid", 3, 8}};
    for (const auto& [map, lines, buses] : expected) {
        const City city = City::load(*vfs, map);
        Simulation simulation(*vfs, city);
        const Transit& transit = simulation.transit();
        REQUIRE(transit.lines().size() == lines);
        CHECK(transit.stats().vehicles == buses);
        for (std::size_t i = 0; i < lines; ++i) {
            CHECK(transit.lines()[i].stops.size() == city.map.lines[i].stops.size());
            for (const auto& hop : transit.lines()[i].hops) CHECK_FALSE(hop.route.empty());
        }
        for (int i = 0; i < 400; ++i) simulation.update(1);
        const auto s = transit.stats();
        MESSAGE(map << ": " << s.carried << " carried, " << s.aboard << " aboard, " << s.waiting << " waiting, " << s.meanWait << " s");
        CHECK(s.carried > 60);
        CHECK(s.meanWait > 20);
        CHECK(s.meanWait < 150); // 72 and 101 s in the saved games
        CHECK(simulation.citizens().tripsByLine() > 30);
        for (const auto& l : transit.lines()) CHECK(l.carried >= 5); // every line is of use
    }
}

TEST_CASE("running costs are those of the saved companies") {
    const Vfs* vfs = game();
    if (!vfs) return;
    std::size_t accounts = 0, vehicles = 0, stops = 0;
    for (const MapInfo& m : listMaps(*vfs)) {
        if (!m.scenario) continue;
        const City city = City::load(*vfs, m.path);
        const auto saved = SavedAccounts::compare(*vfs, city);
        if (!saved || saved->game.expenses() == 0) continue; // no month closed yet
        ++accounts;
        INFO(m.path);
        CHECK(saved->unknown.empty());
        vehicles += saved->sameVehicleCosts();
        stops += saved->game.stopUpkeep == saved->computed.stopUpkeep;
    }
    MESSAGE(accounts << " saved companies, vehicle costs equal in " << vehicles << ", stop costs in " << stops);
    CHECK(accounts >= 14);
    CHECK(vehicles == accounts);
    CHECK(stops + 3 >= accounts); // stops were built or taken away after the month was closed
}

TEST_CASE("a saved company earns and pays every month") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/scenario01/map.grid");
    Simulation simulation(*vfs, city);
    const Company& company = simulation.company();
    CHECK_FALSE(company.unlimited());
    CHECK(company.money() == 979165);
    CHECK(company.date().month == 3);
    for (int i = 0; i < 400; ++i) simulation.update(1); // 46 days: two months end
    CHECK(company.date().month == 5);
    const Company::Ledger& last = company.lastMonth();
    CHECK(last.tickets[0] > 0);
    CHECK(last.wages == -16900); // five buses, as in the saved accounts
    CHECK(last.vehicleUpkeep == -2500);
    CHECK(last.stopUpkeep < 0);
    for (const auto& l : simulation.transit().lines())
        for (const auto& v : l.vehicles) CHECK(v.condition < 1);
}

TEST_CASE("worn vehicles break down, stand still and are repaired") {
    const Vfs* vfs = game();
    if (!vfs) return;
    // Scenario 9: 26 buses at 86 % on average.
    const City city = City::load(*vfs, "metro/maps/scenario09/map.grid");
    Simulation simulation(*vfs, city);
    // Conditions as gamedata.script lists them: 0.794 to 0.932 for the buses of the base game.
    float worst = 1, best = 0;
    for (const auto& l : simulation.transit().lines())
        for (const auto& v : l.vehicles) {
            worst = std::min(worst, v.condition);
            best = std::max(best, v.condition);
            CHECK(v.metres > 1000);
        }
    CHECK(worst == doctest::Approx(0.794).epsilon(0.002));
    CHECK(best < 1);
    const Money before = simulation.company().thisMonth().purchases;
    int broken = 0, breakdowns = 0;
    for (int i = 0; i < 600; ++i) {
        simulation.update(1);
        for (const auto& l : simulation.transit().lines())
            for (const auto& v : l.vehicles) {
                if (v.broken <= 0) continue;
                ++broken;
                const Traffic::Car* car = simulation.traffic().find(v.car);
                REQUIRE(car);
                CHECK(car->speed == 0);
            }
    }
    for (const auto& l : simulation.transit().lines())
        for (const auto& v : l.vehicles) breakdowns += v.breakdowns;
    MESSAGE(breakdowns << " breakdowns in 69 days");
    CHECK(breakdowns > 0);
    CHECK(broken > 0);
    CHECK(simulation.company().thisMonth().purchases + simulation.company().lastMonth().purchases < before);
}

TEST_CASE("saved tram lines run on their rails") {
    const Vfs* vfs = game();
    if (!vfs) return;
    for (const char* path : {"addons/munich/maps/germany03/map.grid", "metro/maps/scenario12/map.grid"}) {
        CAPTURE(path);
        const City city = City::load(*vfs, path);
        Simulation simulation(*vfs, city);
        const Transit& transit = simulation.transit();
        std::size_t trams = 0;
        for (const auto& l : transit.lines()) {
            if (l.transport != 1) continue;
            ++trams;
            CHECK(l.stops.size() >= 6);
            CHECK_FALSE(l.vehicles.empty());
            for (const std::uint32_t s : l.stops) CHECK(transit.sites()[s].way == RoadNetwork::Tram);
            for (const auto& h : l.hops) CHECK_FALSE(h.route.empty());
        }
        CHECK(trams >= 1);
        for (int i = 0; i < 200; ++i) simulation.update(1);
        for (const auto& l : transit.lines()) {
            if (l.transport != 1) continue;
            CHECK(l.carried > 10);
            for (const auto& v : l.vehicles)
                if (const Traffic::Car* car = simulation.traffic().find(v.car))
                    for (const std::uint32_t s : car->path) CHECK(simulation.network().segments()[s].way == RoadNetwork::Tram);
        }
        // Cars never take the rails.
        for (const auto& car : simulation.traffic().cars()) {
            bool line = false;
            for (const auto& l : transit.lines())
                for (const auto& v : l.vehicles) line = line || v.car == car.id;
            if (line) continue;
            for (const std::uint32_t s : car.path) CHECK_FALSE(simulation.network().segments()[s].way == RoadNetwork::Tram);
        }
    }
}

TEST_CASE("saved metro lines run through their stations") {
    const Vfs* vfs = game();
    if (!vfs) return;
    for (const char* path : {"metro/maps/scenario05/map.grid", "metro/maps/scenario07/map.grid", "addons/munich/maps/germany04/map.grid"}) {
        CAPTURE(path);
        const City city = City::load(*vfs, path);
        Simulation simulation(*vfs, city);
        const Transit& transit = simulation.transit();
        std::size_t metro = 0;
        for (const auto& l : transit.lines()) {
            if (l.transport != 2) continue;
            ++metro;
            CHECK(l.stops.size() >= 2);
            CHECK_FALSE(l.vehicles.empty());
            for (const std::uint32_t s : l.stops) CHECK(transit.sites()[s].way == RoadNetwork::Metro);
            for (const auto& h : l.hops) CHECK_FALSE(h.route.empty());
        }
        CHECK(metro >= 2);
        for (int i = 0; i < 400; ++i) simulation.update(1);
        for (const auto& l : transit.lines()) {
            if (l.transport != 2) continue;
            CHECK(l.carried > 10);
            for (const auto& v : l.vehicles) {
                CHECK(v.metres > 1000); // the trains go round, turning at the ends of the line
                if (const Traffic::Car* car = simulation.traffic().find(v.car))
                    for (const std::uint32_t s : car->path) CHECK(simulation.network().segments()[s].way == RoadNetwork::Metro);
            }
        }
    }
}

TEST_CASE("a new tram line takes only rails and trams") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "addons/munich/maps/germany03/map.grid");
    Simulation simulation(*vfs, city);
    const Transit& transit = simulation.transit();
    const Transit::Line* saved = nullptr;
    for (const auto& l : transit.lines())
        if (l.transport == 1) saved = &l;
    REQUIRE(saved);
    const std::vector<std::uint32_t> stops = saved->stops;
    const std::uint32_t tram = simulation.createLine(1), bus = simulation.createLine(0);
    for (const std::uint32_t s : stops) CHECK(simulation.addStop(tram, s, 0));
    CHECK_FALSE(simulation.addStop(bus, stops[0], 0));
    std::uint16_t tramType = 0, busType = 0;
    while (tramType < transit.types().size() && (transit.types()[tramType].transport != 1 || !simulation.onSale(tramType))) ++tramType;
    while (busType < transit.types().size() && (transit.types()[busType].transport != 0 || !simulation.onSale(busType))) ++busType;
    REQUIRE(tramType < transit.types().size());
    REQUIRE(busType < transit.types().size());
    const Money before = simulation.company().money();
    CHECK_FALSE(simulation.addVehicle(tram, busType));
    CHECK(simulation.company().money() == before);
    CHECK(simulation.addVehicle(tram, tramType));
    // Otherwise people take the saved lines, which have more trams.
    std::vector<std::uint32_t> others;
    for (const auto& l : transit.lines()) if (l.id != tram) others.push_back(l.id);
    for (const std::uint32_t id : others) simulation.setLineActive(id, false);
    for (int i = 0; i < 300; ++i) simulation.update(1);
    const Transit::Line* made = transit.line(tram);
    for (const auto& h : made->hops) CHECK_FALSE(h.route.empty());
    REQUIRE(made->vehicles.size() == 1);
    CHECK(made->vehicles[0].car != Transit::kNone);
    CHECK(made->carried > 0);
}

TEST_CASE("rail pieces are found again from their ports") {
    const Vfs* vfs = game();
    if (!vfs) return;
    std::size_t same = 0, total = 0;
    for (const char* path : {"metro/maps/scenario12/map.grid", "addons/munich/maps/germany03/map.grid"}) {
        const City city = City::load(*vfs, path);
        const RailSet rails(*vfs, city.catalog);
        for (const Placement& p : city.placements) {
            if (!isTramTrack(*p.def) || p.def->generatedDiagonal || p.def->name.starts_with("stop_")) continue;
            ++total;
            const auto piece = rails.fit(tilePorts(rails.lanes(*p.def), p.position, p.yaw));
            same += piece && piece->def == p.def && std::hypot(piece->position.x - p.position.x, piece->position.z - p.position.z) < 0.3f;
        }
    }
    MESSAGE(same << " of " << total);
    CHECK(total > 100);
    CHECK(same * 100 >= total * 98);
}

TEST_CASE("rails laid round a block carry a new tram line") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    // Four junctions of small roads at the corners of a rectangle, near the middle.
    std::vector<Vec3> junctions;
    for (const Placement& p : city.placements)
        if (p.def->name.starts_with("road_small_junction")) junctions.push_back(p.position);
    const Vec3 middle = city.center();
    std::sort(junctions.begin(), junctions.end(), [&](Vec3 a, Vec3 b) { return std::hypot(a.x - middle.x, a.z - middle.z) < std::hypot(b.x - middle.x, b.z - middle.z); });
    const auto at = [&](float x, float z) { return std::any_of(junctions.begin(), junctions.end(), [&](Vec3 j) { return std::hypot(j.x - x, j.z - z) < 1; }); };
    std::vector<Vec3> corners;
    for (const Vec3& a : junctions) {
        for (const Vec3& b : junctions) {
            const float dx = b.x - a.x, dz = b.z - a.z;
            if (std::abs(dz) > 0.5f || dx < 40 || dx > 150) continue;
            for (const Vec3& c : junctions) {
                const float ez = c.z - b.z;
                if (std::abs(c.x - b.x) > 0.5f || ez < 40 || ez > 150 || !at(a.x, c.z)) continue;
                corners = {a, b, c, {a.x, c.y, c.z}};
                break;
            }
            if (!corners.empty()) break;
        }
        if (!corners.empty()) break;
    }
    REQUIRE(corners.size() == 4);
    simulation.company().setMoney(100000000);
    const Money before = simulation.company().money();
    std::size_t pieces = 0;
    Money spent = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const RailLayout::Plan plan = simulation.planRails(corners[i], corners[(i + 1) % 4]);
        INFO(i << ": " << plan.refusal);
        REQUIRE(plan.refusal.empty());
        pieces += plan.changes.size();
        spent += simulation.railsPrice(plan);
        // hoverinfo.script: the class of each new piece; the road under it stays.
        Money expected = 0;
        for (const auto& change : plan.changes) expected += simulation.company().price(MetroLayout::price(*change.piece.def));
        if (i == 0) CHECK(simulation.railsPrice(plan) == expected);
        REQUIRE(simulation.layRails(corners[i], corners[(i + 1) % 4]));
    }
    CHECK(simulation.company().money() == before - spent);
    CHECK(simulation.railPieces() >= 8);
    CHECK(simulation.railPieces() <= pieces);
    // Again along the same roads: nothing to do.
    CHECK_FALSE(simulation.layRails(corners[0], corners[1]));

    // Two stops on opposite sides of the block.
    const Transit& transit = simulation.transit();
    const auto mid = [&](std::size_t i) { return (corners[i] + corners[(i + 1) % 4]) * 0.5f; };
    const std::uint32_t a = transit.nearestSite(mid(0), 40, true);
    REQUIRE(a != Transit::kNone);
    const std::uint32_t line = simulation.createLine(1);
    CHECK(simulation.addStop(line, a, 0));
    // The stop beyond the block that trams going round reach from the first.
    bool loop = false;
    for (std::uint32_t b = 0; b < transit.sites().size() && !loop; ++b) {
        const auto& site = transit.sites()[b];
        if (site.way != RoadNetwork::Tram || site.removed || std::hypot(site.position.x - mid(2).x, site.position.z - mid(2).z) > 40) continue;
        CHECK(simulation.addStop(line, b, 0));
        loop = std::none_of(transit.line(line)->hops.begin(), transit.line(line)->hops.end(), [](const auto& h) { return h.route.empty(); });
        if (!loop) simulation.removeStop(line, 1);
    }
    REQUIRE(loop);
    std::uint16_t type = 0;
    while (type < transit.types().size() && (transit.types()[type].transport != 1 || !simulation.onSale(type))) ++type;
    REQUIRE(type < transit.types().size());
    REQUIRE(simulation.addVehicle(line, type));
    for (int i = 0; i < 400; ++i) simulation.update(1);
    const Transit::Line* made = transit.line(line);
    REQUIRE(made->vehicles.size() == 1);
    CHECK(made->vehicles[0].metres > 200);
    MESSAGE(simulation.railPieces() << " pieces, " << made->carried << " passengers, " << made->vehicles[0].metres << " m");

    // Saved, then loaded as the game loads userdata/saves/NAME: the rails, the
    // stops and the line are those of the map now, and the tram runs again.
    const auto dir = std::filesystem::temp_directory_path() / "opencim-test-save";
    std::filesystem::create_directories(dir);
    const Bytes grid = simulation.saveMap().write();
    std::ofstream(dir / "map.grid", std::ios::binary).write(reinterpret_cast<const char*>(grid.data()), static_cast<std::streamsize>(grid.size()));
    std::ofstream(dir / "map.scenario") << vfs->readText("metro/maps/berlin.scenario");
    Vfs* files = game();
    files->mountDirectory(dir, "userdata/saves/test/");
    const City saved = City::load(*files, "userdata/saves/test/map.grid");
    CHECK(saved.map.items.size() == city.map.items.size() - simulation.removedItems().size() + simulation.railPieces() + 2);
    Simulation again(*files, saved, Simulation::Options{1, 0, false}); // as the game loads it: no time goes by
    REQUIRE(again.transit().lines().size() == 1);
    const Transit::Line& loaded = again.transit().lines()[0];
    CHECK(loaded.transport == 1);
    REQUIRE(loaded.stops.size() == 2);
    for (std::size_t i = 0; i < 2; ++i)
        CHECK(length(again.transit().sites()[loaded.stops[i]].position - transit.sites()[made->stops[i]].position) < 3);
    REQUIRE(loaded.vehicles.size() == 1);
    CHECK(loaded.vehicles[0].type == type);
    CHECK(loaded.vehicles[0].metres == doctest::Approx(made->vehicles[0].metres).epsilon(0.01));
    const double driven = loaded.vehicles[0].metres;
    for (int i = 0; i < 400; ++i) again.update(1);
    CHECK(again.transit().lines()[0].vehicles[0].metres > driven + 200);
}

TEST_CASE("scripts build stops, make a line and run buses on it") {
    Vfs* vfs = game();
    if (!vfs) return;
    ui::UiEngine engine(*vfs, std::filesystem::temp_directory_path() / "opencim-test-grid");
    script::Interpreter& in = engine.interpreter();
    const auto grid = std::make_shared<ui::Grid>(engine);
    in.globals["grid"] = script::Value(std::static_pointer_cast<script::Object>(grid));
    const auto made = in.run(R"(
$stops = 0; $boarded = 0; $free = 0; $arrived = 0; $spawned = 0; $broken = 0; $fixed = 0;
event $grid.transportStopCreated::($stop) { $stops++; }
event $grid.citizens.onCitizenArrive::($citizen) {
  if ($citizen.getState() == 48 && $citizen.usedTransport(0) && $citizen.usedTransport() == 1 && $citizen.getTarget() != null) $arrived++;
}
$grid.loadFromFile("metro/maps/amsterdam.grid");
)", "line.script");
    REQUIRE(grid->simulation());
    for (const Vec3 at : {Vec3{-255, 0, -66}, Vec3{6, 0, -297}, Vec3{345, 0, -150}, Vec3{246, 0, 135}, Vec3{-159, 0, 162}}) {
        const std::uint32_t site = grid->simulation()->transit().nearestSite(grid->toMap(at), 30);
        REQUIRE(site != Transit::kNone);
        REQUIRE(grid->buildStop(site, 1, "Stop " + std::to_string(grid->stops().size())));
        CHECK_FALSE(grid->buildStop(site, 1, "Twice"));
    }
    const auto line = in.run(R"(
$line = $grid.lines.createLine();
$line.type = 0;
$line.active = false;
$line.ticketPrice = 380;
)", "make.script")->variables.at("line");
    const auto l = std::dynamic_pointer_cast<ui::GridLine>(line.object());
    REQUIRE(l);
    for (const auto& s : grid->stops()) CHECK(grid->simulation()->transit().extend(l->id, s->site));
    CHECK_FALSE(in.member(line, "isClosed").truthy());
    CHECK(grid->simulation()->transit().extend(l->id, grid->stops()[0]->site));
    CHECK(in.member(line, "isClosed").truthy());
    in.globals["line"] = line;
    in.globals["seen"] = script::Value(std::static_pointer_cast<script::Object>(made));
    in.run(R"(
$bus = $line.addVehicle("bus01");
$line.addVehicle("bus01");
event $bus.onSpawn::() { $seen.$spawned++; }
event $bus.onGetPassenger::($citizen, $wait, $paid) { if ($paid) $seen.$free++; else $seen.$boarded++; }
event $bus.onBroken::() { $seen.$broken++; .stopTime = 20.0; }
event $bus.onFixed::() { $seen.$fixed++; }
$line.active = true;
)", "buses.script");
    const auto seen = [&](const char* what) { return made->variables.at(what).toInt(); };
    for (int i = 0; i < 1800; ++i) grid->advance(1);
    for (const auto& e : in.errors()) MESSAGE(e);
    CHECK(in.errors().empty());
    CHECK(seen("stops") == 5);
    CHECK(seen("spawned") == 1);
    CHECK(seen("boarded") > 10);
    CHECK(seen("free") == 0); // no second bus line to change to
    CHECK(seen("arrived") > 10);
    const auto bus = in.run("$bus = $line.getVehicles()[0]; $bus.condition = 0.001;", "worn.script")->variables.at("bus");
    for (int i = 0; i < 120 && !seen("fixed"); ++i) grid->advance(1);
    CHECK(seen("broken") >= 1);
    CHECK(seen("fixed") >= 1);
    CHECK(in.member(bus, "travelDistance").toFloat() > 1000);
    // The scripts own the vehicles: they do not go to OpenCiM's depot.
    in.run("delete $bus; delete $line;", "end.script");
    CHECK(in.errors().empty());
    CHECK(grid->simulation()->transit().lines().empty());
    CHECK(grid->simulation()->transit().depot().empty());
}

TEST_CASE("metro pieces of the saved games are picked again from their connections") {
    const Vfs* vfs = game();
    if (!vfs) return;
    std::size_t same = 0, total = 0;
    for (const char* path : {"metro/maps/scenario07/map.grid", "addons/munich/maps/germany04/map.grid"}) {
        const City city = City::load(*vfs, path);
        const MetroLayout layout(city);
        for (const GridMap::Item& item : city.map.items) {
            const ObjectDef* def = city.catalog.find(city.map.names[item.name]);
            if (!def || !metroKind(def->type) || def->stop || !def->connections || def->slope) continue;
            ++total;
            const auto m = layout.model(*metroKind(def->type), MetroLayout::turn(static_cast<std::uint8_t>(def->connections >> 24), item.rotation));
            const auto [nx, nz] = MetroLayout::nodeOf(*def, item.rotation, item.x, item.z);
            CHECK(nx % MetroLayout::kStep == 0);
            CHECK(nz % MetroLayout::kStep == 0);
            same += m && m->def == def && MetroLayout::cornerOf(*m->def, m->rotation, nx, nz) == std::pair<int, int>{item.x, item.z};
        }
    }
    MESSAGE(same << " of " << total);
    CHECK(total > 300);
    CHECK(same == total);
}

TEST_CASE("two new underground stations joined by a new track carry a metro line") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const float cs = city.map.cellSize;
    const Vec3 middle = city.center();
    // Two stations along x, 600 m apart, wherever both fit near the middle.
    MetroLayout::Plan first, second;
    Vec3 a;
    for (int tries = 0; tries < 400; ++tries) {
        a = middle + Vec3{static_cast<float>(tries % 20) * 36.0f - 360, 0, static_cast<float>(tries / 20) * 36.0f - 360};
        first = simulation.planStation("station_metrou0", a, 0);
        second = simulation.planStation("station_metrou0", a + Vec3{600, 0, 0}, 0);
        if (first.refusal.empty() && second.refusal.empty()) break;
    }
    INFO(first.refusal << " / " << second.refusal);
    REQUIRE(first.refusal.empty());
    REQUIRE(second.refusal.empty());
    // A station: its two platforms at 150000, its two ends of track at 16000,
    // stairs and the rest at the price of GRID_ITEM_NONE.
    Money platforms = 0;
    for (std::size_t i = 0; i < first.pieces.size(); ++i)
        if (first.pieces[i].def->stop) platforms += first.prices[i];
    CHECK(platforms == 300000);
    CHECK(first.pieces.front().height == MetroLayout::kDefaultLevel * MetroLayout::kLevel);
    const Money before = simulation.company().money();
    const Money price = simulation.metroPrice(first);
    REQUIRE(simulation.buildMetro(first));
    CHECK(simulation.company().money() == before - price);
    REQUIRE(simulation.buildMetro(second));
    // The track from the east end of the first to the west end of the second.
    const auto end = [&](const MetroLayout::Plan& plan, bool east) {
        Vec3 best{};
        for (const auto& p : plan.pieces)
            if (p.def->name == "metro_subway_deadend") {
                const auto [nx, nz] = MetroLayout::nodeOf(*p.def, p.rotation, p.x, p.z);
                const Vec3 v{(static_cast<float>(nx) + 2) * cs, 0, (static_cast<float>(nz) + 2) * cs};
                if (best.x == 0 || (east ? v.x > best.x : v.x < best.x)) best = v;
            }
        return best;
    };
    const MetroLayout::Plan track = simulation.planMetro(end(first, true), end(second, false), MetroLayout::Kind::Subway);
    INFO(track.refusal);
    REQUIRE(track.refusal.empty());
    // Straight along x; the two ends of the stations become straight pieces.
    for (const auto& p : track.pieces) CHECK(p.def->name == "metro_subway_basic");
    CHECK(track.removed.size() == 2);
    // The ends that replace the stations' cost nothing more (16000 less 16000).
    CHECK(simulation.metroPrice(track) == simulation.company().price(16000) * static_cast<Money>(track.pieces.size() - 2));
    REQUIRE(simulation.buildMetro(track));

    const Transit& transit = simulation.transit();
    const std::uint32_t line = simulation.createLine(2);
    std::vector<std::uint32_t> stops;
    for (std::uint32_t s = 0; s < transit.sites().size(); ++s) {
        const auto& site = transit.sites()[s];
        if (site.way != RoadNetwork::Metro || site.removed || !transit.stops()[s].built) continue;
        const float da = std::hypot(site.position.x - a.x, site.position.z - a.z), db = std::hypot(site.position.x - a.x - 600, site.position.z - a.z);
        if (da < 80 || db < 80) stops.push_back(s);
    }
    REQUIRE(stops.size() >= 2);
    CHECK(simulation.addStop(line, stops.front(), 0));
    CHECK(simulation.addStop(line, stops.back(), 0));
    for (const auto& h : transit.line(line)->hops) CHECK_FALSE(h.route.empty());
    std::uint16_t type = 0;
    while (type < transit.types().size() && (transit.types()[type].transport != 2 || !simulation.onSale(type))) ++type;
    REQUIRE(type < transit.types().size());
    REQUIRE(simulation.addVehicle(line, type));
    for (int i = 0; i < 600; ++i) simulation.update(1);
    const Transit::Line* made = transit.line(line);
    REQUIRE(made->vehicles.size() == 1);
    CHECK(made->vehicles[0].metres > 1000);
    MESSAGE(simulation.metroPieces() << " items, " << made->carried << " passengers, " << made->vehicles[0].metres << " m");
}

TEST_CASE("saved helicopter lines fly between their heliports") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/scenario06/map.grid");
    Simulation simulation(*vfs, city);
    const Transit& transit = simulation.transit();
    std::vector<std::uint32_t> lines;
    for (const auto& l : transit.lines())
        if (l.transport == 4) lines.push_back(l.id);
    REQUIRE(lines.size() == 2);
    for (const std::uint32_t id : lines) {
        const Transit::Line* l = transit.line(id);
        CHECK(l->stops.size() == 2);
        CHECK(l->vehicles.size() == 1);
        for (const auto& h : l->hops) CHECK_FALSE(h.route.empty());
    }
    double before = 0;
    for (const std::uint32_t id : lines) before += transit.line(id)->vehicles[0].metres;
    float highest = -1000;
    for (int i = 0; i < 400; ++i) {
        simulation.update(1);
        for (const Agent& a : simulation.agents())
            if (simulation.kinds()[a.kind].def->transport == 4) highest = std::max(highest, a.position.y);
    }
    double after = 0;
    for (const std::uint32_t id : lines) after += transit.line(id)->vehicles[0].metres;
    CHECK(after - before > 3000);
    // FUN_10113280: the curve climbs towards points 100 m above the heliports.
    CHECK(highest > 60);
    MESSAGE((after - before) << " m flown, " << highest << " m high at most");
}

TEST_CASE("new docks carry a boat line on the waterways") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/amsterdam.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const float cs = city.map.cellSize;
    // Docks along the shore: land, with water a few cells on. Away from the
    // edges of the map, where the waterways only lead out.
    std::vector<MetroLayout::Plan> docks;
    const int w = static_cast<int>(city.map.width), d = static_cast<int>(city.map.depth);
    for (int z = 48; z < d - 48 && docks.size() < 8; z += 8)
        for (int x = 48; x < w - 48 && docks.size() < 8; x += 4) {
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
    std::uint32_t line = 0;
    std::size_t pairs = 0;
    for (std::size_t i = 0; i < stops.size() && !line; ++i)
        for (std::size_t j = i + 1; j < stops.size() && !line; ++j) {
            const std::uint32_t l = simulation.createLine(3);
            REQUIRE(simulation.addStop(l, stops[i], 0));
            REQUIRE(simulation.addStop(l, stops[j], 0));
            ++pairs;
            const auto& hops = transit.line(l)->hops;
            if (std::none_of(hops.begin(), hops.end(), [](const auto& h) { return h.route.empty(); })) {
                line = l;
            } else {
                simulation.removeLine(l);
            }
        }
    MESSAGE(docks.size() << " docks, " << pairs << " pairs tried");
    REQUIRE(line != 0);
    std::uint16_t type = 0;
    while (type < transit.types().size() && (transit.types()[type].transport != 3 || !simulation.onSale(type))) ++type;
    REQUIRE(type < transit.types().size());
    REQUIRE(simulation.addVehicle(line, type));
    for (int i = 0; i < 600; ++i) simulation.update(1);
    const Transit::Line* made = transit.line(line);
    REQUIRE(made->vehicles.size() == 1);
    CHECK(made->vehicles[0].metres > 1000);
    MESSAGE(made->carried << " passengers, " << made->vehicles[0].metres << " m, loop of " << made->hops[0].seconds + made->hops[1].seconds << " s");
}

TEST_CASE("the banks of a campaign and of a new game") {
    const Vfs* vfs = game();
    if (!vfs) return;
    // Saved with scenario 1: Alpengeld, Bauernbank and Interglobal.
    const Company saved = Company::load(*vfs, "metro/maps/scenario01/map.grid");
    REQUIRE(saved.banks().size() == 3);
    CHECK(saved.bankLevel() == 3);
    for (const auto& b : saved.banks()) {
        CHECK(b.margin > 0);
        CHECK(b.months >= 24);
        CHECK_FALSE(b.title.empty());
    }
    CHECK(saved.loans().empty());
    // A new game in Germany at normal difficulty: the three banks of level 3 or less.
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    const Company fresh = Company::load(*vfs, city.path, 1, city.catalog.location());
    CHECK(fresh.banks().size() == 3);
}

TEST_CASE("a new line can be built in a city") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    const Transit& transit = simulation.transit();
    const std::uint32_t line = simulation.createLine();
    for (const Vec3 p : {Vec3{1209, 0, 1962}, Vec3{1209, 0, 1770}, Vec3{1002, 0, 1803}, Vec3{798, 0, 1803}, Vec3{771, 0, 1926}, Vec3{894, 0, 2013}}) {
        const std::uint32_t site = transit.nearestSite(p, 30);
        REQUIRE(site != Transit::kNone);
        CHECK(simulation.stopAgent(site, 1).has_value());
        CHECK(simulation.addStop(line, site, 1));
    }
    std::uint16_t type = 0;
    while (type < transit.types().size() && !simulation.onSale(type)) ++type;
    REQUIRE(type < transit.types().size());
    CHECK(transit.types()[type].capacity > 0);
    CHECK(simulation.addVehicle(line, type));
    CHECK(simulation.addVehicle(line, type));
    CHECK(simulation.company().unlimited());
    CHECK(simulation.company().thisMonth().purchases == -(6 * simulation.stopPrice(1) + 2 * simulation.vehiclePrice(type)));
    // A vehicle in the depot costs nothing a month, but is worth its price.
    const Company::Ledger costs = simulation.runningCosts();
    const Money value = simulation.fleetValue();
    REQUIRE(simulation.buyToDepot(type));
    CHECK(simulation.runningCosts().wages == costs.wages);
    CHECK(simulation.runningCosts().energy == costs.energy);
    CHECK(simulation.fleetValue() == value + transit.types()[type].price);
    for (int i = 0; i < 400; ++i) simulation.update(1);
    CHECK(transit.line(line)->carried > 20);
    CHECK(transit.depot().front().condition == 1); // no wear in the depot
    simulation.removeLine(line);
    CHECK(transit.stats().aboard + transit.stats().waiting == 0);
}

TEST_CASE("the game's graphics menu has and saves OpenCiM's settings") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-graphics";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    GraphicsSettings g;
    std::string file = g.writeTo(vfs->readText("metro/defaults/settings.script"));
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << file;

    ui::UiEngine engine(*vfs, user);
    engine.start(1440, 900);
    const auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
    };
    run(12);
    REQUIRE(engine.act("click:Settings"));
    run(3);
    REQUIRE(engine.act("click:Graphics"));
    run(3);
    engine.mouseMove(271, 639); // the box of the simplified models
    engine.mouseButton(0, true);
    engine.mouseButton(0, false);
    run(1);
    const int before = engine.settingsWrites();
    REQUIRE(engine.act("click:OK"));
    run(1);
    CHECK(engine.settingsWrites() > before);
    for (const std::string& e : engine.interpreter().errors()) FAIL_CHECK(e);

    std::ifstream in(user / "settings.script", std::ios::binary);
    g.read(std::string(std::istreambuf_iterator<char>(in), {}));
    CHECK_FALSE(g.lightModels);
    CHECK(g == GraphicsSettings{.lightModels = false});
    in.close();
    std::filesystem::remove_all(user);
}

}
