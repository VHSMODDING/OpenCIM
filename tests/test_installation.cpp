// SPDX-License-Identifier: GPL-3.0-or-later
// Checks against a real, legally installed copy of the game. Nothing is copied
// from it. Set OPENCIM_GAME_DIR when Steam is not in its usual place.
#include "core/Paths.h"
#include "core/Text.h"
#include "formats/ObjectMesh.h"
#include "game/City.h"
#include "game/IntegrityCheck.h"
#include "game/MapList.h"
#include "game/VehicleCapacity.h"
#include "script/Interpreter.h"
#include "script/Parser.h"
#include "script/StateMachine.h"
#include "sim/Simulation.h"
#include "steam/SteamLocator.h"
#include "ui/FreeCamera.h"
#include "ui/Grid.h"
#include "game/GraphicsSettings.h"
#include "ui/UiEngine.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <array>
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

TEST_CASE("the markers that the scenarios look for are labels of their maps") {
    const Vfs* vfs = game();
    if (!vfs) return;
    std::size_t scenarios = 0, markers = 0, arriving = 0;
    for (const auto& [key, file] : vfs->files()) {
        if (!key.ends_with(".scenario") || (key.find("/scenarios/") == std::string::npos && key.find("/scenario/") == std::string::npos)) continue;
        const Bytes bytes = vfs->read(file);
        const std::string text(bytes.begin(), bytes.end());
        const auto level = text.find("$levelName = \"");
        if (level == std::string::npos) continue;
        const auto start = level + 14;
        const std::string map = text.substr(start, text.find('"', start) - start);
        if (!vfs->exists(map)) continue;
        CAPTURE(file.path);
        // The city as it is when the scenario starts: its timeline applied up to then.
        int d = 1, m = 1, y = 1920;
        if (const auto date = text.find("$currentDate = mkdate("); date != std::string::npos)
            std::sscanf(text.c_str() + date + 22, "%d,%d,%d", &d, &m, &y);
        const auto civil = [](int year, int month, int day) { // days since 1 March of year 0
            year -= month <= 2;
            const int era = year / 400, yoe = year - era * 400;
            const int doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
            return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy;
        };
        const auto startDay = static_cast<std::uint32_t>(civil(y, m, d) - civil(1920, 1, 1));
        const City city = City::load(*vfs, map, startDay);
        REQUIRE(city.map.labels.size() == city.map.items.size());
        std::set<std::string> labels(city.map.labels.begin(), city.map.labels.end());
        std::vector<std::string> later;
        for (std::size_t at = text.find("findItem(\"$"); at != std::string::npos; at = text.find("findItem(\"$", at + 1)) {
            const auto from = at + 10;
            const std::string marker = text.substr(from, text.find('"', from) - from);
            // Some tasks fall back on getRandomItem when the marker is missing.
            const bool fallback = text.compare(text.find('\n', at) + 1, 0, "") == 0 &&
                                  text.find("getRandomItem", at) < text.find('\n', text.find('\n', at) + 1);
            // No map nor timeline of the game has a golf course: the script skips the task.
            if (!fallback && marker != "$golfCourse" && !labels.count(marker)) later.push_back(marker);
            ++markers;
        }
        // The others come with the timeline during the game, within the scenario's years.
        if (!later.empty()) {
            const std::string path = map.substr(0, map.rfind('.')) + ".timeline";
            REQUIRE(vfs->exists(path));
            const Timeline timeline = Timeline::parse(vfs->read(path));
            Simulation sim(*vfs, city, Simulation::Options{1, 0, false});
            const auto report = sim.applyTimeline(timeline, startDay + 10 * 365);
            CHECK(report.added > 0);
            MESSAGE(map << ": " << report.added << " added, " << report.removed << " removed, " << report.labelled << " labels, " << report.missing << " not found, " << report.skipped << " left out");
            for (const auto& [thing, label] : sim.timelineLabels())
                if ((thing & Simulation::kBuiltThing ? sim.laidPlace(thing).has_value() : !sim.gone(thing))) labels.insert(label);
            // A game saved since keeps them.
            const GridMap saved = sim.saveMap();
            const std::set<std::string> savedLabels(saved.labels.begin(), saved.labels.end());
            for (const std::string& marker : later) {
                CAPTURE(marker);
                CHECK(labels.count(marker) > 0);
                CHECK(savedLabels.count(marker) > 0);
                ++arriving;
            }
        }
        ++scenarios;
    }
    MESSAGE(scenarios << " scenarios, " << markers << " markers, " << arriving << " brought by the timeline during the game");
    CHECK(scenarios >= 12);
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
    bool changedCab = false;
    for (int i = 0; i < 600; ++i) {
        simulation.update(1);
        if (const auto* train = simulation.traffic().find(transit.line(line)->vehicles.front().car))
            changedCab |= train->reversed;
    }
    CHECK(changedCab);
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

TEST_CASE("realistic capacities follow the size of the vehicles, and every door can be used") {
    const Vfs* vfs = game();
    if (!vfs) return;
    City city = City::load(*vfs, "metro/maps/berlin.grid");
    const auto places = [&](const char* name) {
        const ObjectDef* def = city.catalog.find(name);
        REQUIRE(def);
        int n = def->capacity;
        for (const std::string& t : def->trailers) n += city.catalog.find(t)->capacity;
        return n;
    };
    CHECK(places("bus07") == 20);
    CHECK(places("tram-06") == 34);
    const int helicopter = places("helicopter-01");
    CHECK(RealisticCapacity::apply(city.catalog, *vfs) > 50);
    CHECK(places("bus07") == 63);       // the Routemaster double-decker: 64 seated in reality
    CHECK(places("bus15") == 83);       // a 12 m bus
    CHECK(places("tram-06") == 205);    // the five-part Citadis
    CHECK(places("metro-01") == 388);   // four cars of the Berlin A-I
    CHECK(places("helicopter-01") == helicopter); // seats, already real ones
    for (const PlayerVehicle& v : city.catalog.playerVehicles())
        if (const ObjectDef* def = city.catalog.find(v.name)) CHECK_MESSAGE(def->capacity > 0, v.name);

    Simulation::Options options{1, 0, false};
    options.allDoors = true;
    Simulation open(*vfs, city, options);
    Simulation original(*vfs, city, Simulation::Options{1, 0, false});
    for (std::size_t t = 0; t < open.transit().types().size(); ++t) {
        CHECK(original.transit().types()[t].doors == 1);
        CHECK(open.transit().types()[t].doors >= 1);
        if (open.transit().types()[t].name == "metro-01") CHECK(open.transit().types()[t].doors == 16);
        CHECK(open.transit().types()[t].capacity == original.transit().types()[t].capacity);
    }
}

TEST_CASE("cars of each era drive in the city") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    std::array<std::set<std::string>, 4> seen;
    for (unsigned era = 0; era < 4; ++era) {
        Simulation simulation(*vfs, city, {1, 1u << era, true});
        for (int i = 0; i < 120; ++i) simulation.update(1);
        std::size_t cars = 0;
        for (const Agent& a : simulation.agents()) {
            const Simulation::Kind& k = simulation.kinds()[a.kind];
            if (k.walk || !k.def) continue;
            ++cars;
            seen[era].insert(k.def->name);
        }
        CHECK(cars > 100);
        std::string list;
        for (const std::string& n : seen[era]) list += " " + n;
        MESSAGE("era " << era + 1 << ": " << cars << " vehicles," << list);
    }
    // game.script mixes neighbouring eras (era3 cars after 1993, an era3 taxi
    // for the pensioners of era 2), never the first and the last.
    for (const std::string& n : seen[0]) CHECK_MESSAGE(!(n.starts_with("era3") || n.starts_with("era4")), n);
    for (const std::string& n : seen[3]) CHECK_MESSAGE(!n.starts_with("era1"), n);
    for (unsigned a = 0; a < 4; ++a)
        for (unsigned b = a + 1; b < 4; ++b) CHECK(seen[a] != seen[b]);
}

TEST_CASE("Berlin timeline starts traffic in the selected sandbox year") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid", 14610); // 1 January 1960
    REQUIRE(city.location.year == 1960);
    Simulation simulation(*vfs, city);
    for (int i = 0; i < 60; ++i) simulation.update(1);
    CHECK(simulation.traffic().cars().size() > 100);
    std::size_t era2 = 0;
    for (const Agent& a : simulation.agents()) {
        const Simulation::Kind& kind = simulation.kinds()[a.kind];
        if (kind.walk || !kind.def) continue;
        CHECK_FALSE(kind.def->name.starts_with("era1"));
        era2 += kind.def->name.starts_with("era2");
    }
    CHECK(era2 > 100);
}

TEST_CASE("installed vehicle packs expose all their vehicles and units") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const std::string map = vfs->exists("addons/ulm/maps/ulm.grid") ? "addons/ulm/maps/ulm.grid" : "metro/maps/berlin.grid";
    const City city = City::load(*vfs, map);
    Simulation simulation(*vfs, city, {1, 0, false});
    for (unsigned pack = 1; pack <= 5; ++pack) {
        const std::string suffix = "0" + std::to_string(pack);
        if (!vfs->exists("addons/vehiclepack" + suffix + "/scripts/environment.script")) continue;
        const std::string prefix = "x" + suffix + "-";
        std::size_t count = 0;
        for (const auto& type : simulation.transit().types()) {
            if (!type.name.starts_with(prefix)) continue;
            ++count;
            CHECK(type.capacity > 0);
            REQUIRE(type.model < simulation.traffic().models().size());
            const auto& model = simulation.traffic().models()[type.model];
            REQUIRE_FALSE(model.units.empty());
            for (const auto& unit : model.units) {
                REQUIRE(unit.kind < simulation.kinds().size());
                const ObjectDef* def = simulation.kinds()[unit.kind].def;
                REQUIRE(def);
                CHECK_MESSAGE(vfs->exists(def->meshPath), def->meshPath);
            }
        }
        CHECK_MESSAGE(count == 5, "vehicle pack " << suffix);
    }
}

TEST_CASE("asset names resolve in the original localized strings") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-asset-names";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::set<std::string> names;
    ui::UiEngine reader(*vfs, user);
    for (const auto& [key, file] : vfs->files()) {
        if (!key.ends_with(".script")) continue;
        const auto source = reader.readFile(key);
        if (!source) continue;
        const std::string name = scanAssignment(stripComments(*source), "this.displayName");
        if (name.starts_with("MAIN.$strings.$")) names.insert(name);
    }
    REQUIRE(names.size() > 100);
    for (const std::string language : {"en_US", "fr"}) {
        std::string file = vfs->readText("metro/defaults/settings.script");
        file.replace(file.find("$language = \"\""), 14, "$language = \"" + language + "\"");
        std::ofstream(user / "settings.script", std::ios::binary) << file;
        ui::UiEngine engine(*vfs, user);
        engine.start(1440, 900);
        for (double t = 0; t < 12; t += 1.0 / 30) engine.update(1.0 / 30);
        const auto strings = engine.interpreter().evaluate("return MAIN.$strings;", "asset-names", nullptr).object();
        REQUIRE(strings);
        if (vfs->exists("addons/usa/maps/sanfrancisco.grid")) {
            const auto city = strings->variables.find("cityname_sanfrancisco");
            REQUIRE(city != strings->variables.end());
            CHECK(city->second.toString() == "San Francisco");
        }
        for (const std::string& name : names) {
            const auto it = strings->variables.find(name.substr(15));
            CHECK_MESSAGE((it != strings->variables.end() && it->second.isString() && !it->second.string().empty()), language << ": " << name);
        }
        if (language == "en_US") {
            REQUIRE(engine.act("click:Settings"));
            for (double t = 0; t < 3; t += 1.0 / 30) engine.update(1.0 / 30);
            REQUIRE(engine.act("click:GENERAL"));
            for (double t = 0; t < 3; t += 1.0 / 30) engine.update(1.0 / 30);
            REQUIRE(engine.act("run:MAIN.$main.$submenu.selectLanguage(\"fr\")"));
            REQUIRE(engine.act("run:MAIN.$main.$submenu.setServicesTraffic(true)"));
            REQUIRE(engine.act("click:OK"));
            for (double t = 0; t < 3; t += 1.0 / 30) engine.update(1.0 / 30);
            CHECK(engine.interpreter().evaluate("return MAIN.$strings;", "after-language-setting", nullptr).object() == strings);
            CHECK(engine.interpreter().evaluate("return MAIN.$settings.$language;", "saved-language-setting", nullptr).toString() == "fr");
            CHECK(engine.interpreter().evaluate("return MAIN.$language;", "active-language-setting", nullptr).toString() == "en_US");
            CHECK(engine.interpreter().evaluate("return MAIN.$settings.$servicesTraffic;", "saved-traffic-setting", nullptr).truthy());
        }
        for (const std::string& error : engine.interpreter().errors()) FAIL_CHECK(error);
    }
    std::filesystem::remove_all(user);
}

TEST_CASE("services traffic dispatches period-appropriate vehicles and brings them back") {
    Vfs* vfs = game();
    if (!vfs) return;
    City city = City::load(*vfs, "metro/maps/berlin.grid");
    city.map.citizens = 80;
    Simulation::Options options{4, 4, false};
    options.servicesTraffic = true;
    Simulation simulation(*vfs, city, options);
    simulation.setDrivers(0);
    std::set<std::uint32_t> outbound, stopped, returning, finished;
    std::map<std::uint32_t, std::uint32_t> home;
    std::set<std::string> models;
    for (int second = 0; second < 900 && finished.empty(); ++second) {
        simulation.update(1);
        for (const Traffic::Car& car : simulation.traffic().cars()) {
            if (!car.emergencyService) continue;
            const auto& model = simulation.traffic().models()[car.model];
            const std::string name = simulation.kinds()[model.units.front().kind].def->name;
            CHECK(name.starts_with("era3-"));
            models.insert(name);
            if (car.emergency) {
                outbound.insert(car.id);
                home.try_emplace(car.id, car.route.front());
                if (car.halted) stopped.insert(car.id);
            } else if (stopped.contains(car.id)) {
                CHECK(car.route.back() == home.at(car.id));
                returning.insert(car.id);
            }
        }
        for (const auto id : returning)
            if (!simulation.traffic().find(id)) finished.insert(id);
    }
    CHECK_FALSE(outbound.empty());
    CHECK_FALSE(stopped.empty());
    CHECK_FALSE(returning.empty());
    CHECK_FALSE(finished.empty());
    CHECK_FALSE(models.empty());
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

TEST_CASE("the original main menu's support button opens Ko-fi") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-support-link";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string file = vfs->readText("metro/defaults/settings.script");
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << file;

    ui::UiEngine engine(*vfs, user);
    engine.start(1440, 900);
    for (double t = 0; t < 12; t += 1.0 / 30) engine.update(1.0 / 30);
    const auto logo = std::dynamic_pointer_cast<ui::Control>(
        engine.interpreter().evaluate("return MAIN.$main.$menu.$logo;", "original-logo", nullptr).object());
    const auto open = std::dynamic_pointer_cast<ui::Control>(
        engine.interpreter().evaluate("return MAIN.$main.$menu.$openLogo;", "open-logo", nullptr).object());
    REQUIRE(logo);
    REQUIRE(open);
    CHECK(logo->image.find("metro/ui/menus/cim-logo") != std::string::npos);
    CHECK(open->top < logo->top);
    REQUIRE(open->imageRef);
    CHECK(open->imageRef->path == "pixels:open-logo");
    const auto buttons = engine.interpreter().evaluate("return MAIN.$main.$menu.$buttons;", "support-order", nullptr).list();
    REQUIRE(buttons);
    REQUIRE(buttons->items.size() >= 2);
    const auto support = std::dynamic_pointer_cast<ui::Control>(buttons->items[buttons->items.size() - 2].object());
    const auto quit = std::dynamic_pointer_cast<ui::Control>(buttons->items.back().object());
    REQUIRE(support);
    REQUIRE(quit);
    CHECK(support->text == "SUPPORT ME");
    CHECK(quit->text == "EXIT");
    REQUIRE_FALSE(support->children.empty());
    const auto icon = std::dynamic_pointer_cast<ui::Control>(support->children.back());
    REQUIRE(icon);
    REQUIRE(icon->imageRef);
    CHECK(icon->imageRef->path == "pixels:kofi");
    REQUIRE(engine.act("click:Support me"));
    const auto url = engine.takeUrl();
    REQUIRE(url);
    CHECK(*url == "https://ko-fi.com/vhsmodding");
    for (const std::string& error : engine.interpreter().errors()) FAIL_CHECK(error);
    std::filesystem::remove_all(user);
}

TEST_CASE("after the restart message, back leaves the settings") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-restart";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string file = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << file;

    ui::UiEngine engine(*vfs, user);
    engine.start(1440, 900);
    const auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
    };
    run(12);
    REQUIRE(engine.act("click:Settings"));
    run(2);
    REQUIRE(engine.act("click:Graphics"));
    run(2);
    REQUIRE(engine.act("click:@768,240")); // full screen, which asks for a restart
    REQUIRE(engine.act("click:OK"));
    run(2);
    REQUIRE(engine.act("key:Enter")); // the message
    run(2);
    REQUIRE(engine.act("click:Graphics")); // the settings again
    REQUIRE(engine.act("click:Cancel"));
    run(2);
    REQUIRE(engine.act("key:Esc"));
    run(2);
    // The main menu, not the message once more.
    CHECK(engine.act("click:New game"));
    for (const std::string& e : engine.interpreter().errors()) FAIL_CHECK(e);
    std::filesystem::remove_all(user);
}


TEST_CASE("the free camera fits the game's scripts and is saved by the controls menu") {
    Vfs* vfs = game();
    if (!vfs) return;
    const std::string ui = vfs->readText("metro/scripts/ui.script");
    const std::string free = ui::extendGameUi(ui);
    CHECK(free != ui);
    CHECK(free.find("cameraPitch()") != std::string::npos);
    CHECK(free.find("0.6 + $cameraZoom * 0.0017, vector") == std::string::npos);

    const auto user = std::filesystem::temp_directory_path() / "opencim-test-free-camera";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string file = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << file;
    {
        ui::UiEngine engine(*vfs, user);
        engine.start(1440, 900);
        const auto run = [&](double seconds) {
            for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
        };
        run(12);
        REQUIRE(engine.act("click:Settings"));
        run(2);
        REQUIRE(engine.act("click:GENERAL"));
        run(2);
        REQUIRE(engine.act("click:@272,405")); // the free camera's box
        REQUIRE(engine.act("click:OK"));
        run(2);
        for (const std::string& e : engine.interpreter().errors()) FAIL_CHECK(e);
    }
    std::ifstream in(user / "settings.script", std::ios::binary);
    const std::string saved(std::istreambuf_iterator<char>(in), {});
    CHECK(saved.find("$freeCamera = true;") != std::string::npos);
    std::filesystem::remove_all(user);
}


TEST_CASE("in a sandbox game a click selects a building and films it in the secondary view") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-secondary-view";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string file = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << file;
    {
        ui::UiEngine engine(*vfs, user);
        engine.start(1440, 900);
        const auto run = [&](double seconds) {
            for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
        };
        int evaluated = 0; // each its own name: the interpreter keeps what it compiled by name
        const auto eval = [&](const std::string& e) {
            return engine.interpreter().evaluate("return (" + e + ");", "test#" + std::to_string(++evaluated), nullptr);
        };
        run(12);
        REQUIRE(engine.act("click:New game"));
        run(2);
        REQUIRE(engine.act("click:Sandbox"));
        run(3);
        REQUIRE(engine.act("click:Helsinki"));
        REQUIRE(engine.act("click:START"));
        run(40);
        REQUIRE(engine.act("click:Play"));
        run(3);
        CHECK(eval("MAIN.$petitionbar.$ticker.$clipChildren").truthy());
        // The toolbar's default tool, before any button is pressed.
        CHECK(eval("MAIN.$player.editMode").toInt() == 1);
        CHECK(eval("MAIN.$grid.citizens.getCharacter(GRID_CITIZEN_BLUE_COLLAR).$portraitNames").truthy());
        engine.mouseMove(730, 600);
        run(0.2);
        REQUIRE(engine.act("click:@730,600"));
        run(1);
        CHECK(eval("MAIN.$secondaryView.$secondaryViewport.visible").truthy());
        // The small map shows the outline of the view.
        const auto map = std::dynamic_pointer_cast<ui::Control>(eval("MAIN.$minimap.$viewport").object());
        REQUIRE(map);
        std::vector<ui::Control::Stroke> strokes;
        map->strokes(strokes);
        CHECK(strokes.size() == 4);
        // The small map is drawn by the engine; a data mode colours it and the main view.
        const auto texture = std::dynamic_pointer_cast<ui::TextureRef>(eval("MAIN.$minimap.$texture").object());
        REQUIRE(texture);
        CHECK(texture->pixels.size() == 256u * 256u);
        const auto plain = texture->pixels;
        CHECK(engine.grid()->dataOverlay().empty());
        eval("MAIN.$minimap.$datapanel.selectItem(GRID_VIEW_DEFAULT | GRID_VIEW_HOMES, true)");
        run(1.5);
        CHECK(texture->pixels != plain);
        const auto& overlay = engine.grid()->dataOverlay();
        CHECK(overlay.size() > 100);
        // A quarter opaque; green where many live, red where nobody does.
        CHECK(std::all_of(overlay.begin(), overlay.end(), [](const auto& o) { return o.second >> 24 == 0x40; }));
        CHECK(std::any_of(overlay.begin(), overlay.end(), [](const auto& o) { return (o.second >> 16 & 0xFF) < 0x10 && (o.second >> 8 & 0xFF) == 0xFF; }));
        CHECK(std::any_of(overlay.begin(), overlay.end(), [](const auto& o) { return (o.second & 0xFFFFFF) == 0xFF0000; }));
        eval("MAIN.$minimap.$datapanel.selectItem(GRID_VIEW_DEFAULT, false)");
        run(1.5);
        CHECK(engine.grid()->dataOverlay().empty());
        for (const std::string& e : engine.interpreter().errors()) FAIL_CHECK(e);
    }
    std::filesystem::remove_all(user);
}


TEST_CASE("the query tool picks people and cars and the secondary view follows their citizen") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-click-people";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string file = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << file;
    ui::UiEngine engine(*vfs, user);
    engine.start(1440, 900);
    const auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
    };
    int evaluated = 0;
    const auto eval = [&](const std::string& e) {
        return engine.interpreter().evaluate("return (" + e + ");", "test#clickpeople" + std::to_string(++evaluated), nullptr);
    };
    run(12);
    REQUIRE(engine.act("click:New game"));
    run(2);
    REQUIRE(engine.act("click:Sandbox"));
    run(3);
    REQUIRE(engine.act("click:Helsinki"));
    REQUIRE(engine.act("click:START"));
    run(40);
    REQUIRE(engine.act("click:Play"));
    run(20);
    const auto grid = engine.grid();
    REQUIRE(grid);
    Simulation& sim = *grid->simulation();
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SELECT_OBJECT)");
    const auto size = grid->viewSize();
    REQUIRE(size);
    // Something of that kind on the screen, away from the panels; clicked
    // without letting time go by, so that it is still there.
    const auto onScreen = [&](Vec3 at) -> std::optional<std::pair<float, float>> {
        const auto p = grid->project(at);
        if (!p || p->first < 300 || p->first > size->first - 300 || p->second < 150 || p->second > size->second - 250) return std::nullopt;
        return p;
    };
    const auto click = [&](std::pair<float, float> p) {
        engine.mouseMove(p.first, p.second);
        engine.mouseButton(0, true);
        engine.mouseButton(0, false);
    };
    const auto look = [&](Vec3 at) {
        const Vec3 pos = grid->toScript(at);
        eval("MAIN.$gameUI.setCameraPos(" + std::to_string(pos.x) + ", " + std::to_string(pos.z) + ", false)");
        run(0.5);
    };

    // Someone walking somewhere.
    bool picked = false;
    for (int tries = 0; tries < 40 && !picked; ++tries) {
        const auto& people = sim.pedestrians().people();
        const auto walker = std::find_if(people.begin(), people.end(), [](const Pedestrians::Person& p) { return p.citizen != Pedestrians::kStroller && p.path.size() > 20; });
        REQUIRE(walker != people.end());
        look(walker->position);
        for (const Pedestrians::Person& p : sim.pedestrians().people()) {
            if (p.citizen == Pedestrians::kStroller) continue;
            const auto at = onScreen({p.position.x, grid->city()->groundHeight(p.position.x, p.position.z) + 0.9f, p.position.z});
            if (!at) continue;
            const std::uint32_t citizen = p.citizen;
            click(*at);
            const auto character = std::dynamic_pointer_cast<ui::GridCharacter>(eval("MAIN.$secondaryView.$secondaryCamera.target").object());
            if (!character) break; // another walker in front of this one: try again elsewhere
            CHECK(eval("MAIN.$secondaryView.$citizenTarget != null").truthy());
            const auto who = std::dynamic_pointer_cast<ui::GridCitizen>(eval("MAIN.$secondaryView.$citizenTarget.$citizen").object());
            REQUIRE(who);
            CHECK(character->citizen == who->id);
            MESSAGE("walker " << citizen << ", picked " << who->id << ": " << eval("MAIN.$secondaryView.getCitizenName(MAIN.$secondaryView.$citizenTarget.$citizen)").toString() << ", "
                              << eval("MAIN.$secondaryView.$infoItemMap[\"method\"].$text.text").toString());
            CHECK(eval("MAIN.$secondaryView.$infoItemMap[\"home\"].$text.text").toString() != "-");
            picked = true;
            break;
        }
        run(1);
    }
    CHECK(picked);

    // Someone driving.
    picked = false;
    for (int tries = 0; tries < 40 && !picked; ++tries) {
        const auto car = std::find_if(sim.traffic().cars().begin(), sim.traffic().cars().end(), [&](const Traffic::Car& c) { return c.driver != Traffic::kNone && c.route.size() > 8; });
        REQUIRE(car != sim.traffic().cars().end());
        const std::uint32_t id = car->id;
        if (const auto at = sim.vehiclePlace(id)) look(at->first);
        const auto now = sim.vehiclePlace(id);
        if (!now) continue;
        const auto at = onScreen(now->first + Vec3{0, 0.8f, 0});
        if (!at) {
            run(1);
            continue;
        }
        click(*at);
        const auto target = std::dynamic_pointer_cast<ui::GridCar>(eval("MAIN.$secondaryView.$secondaryCamera.target").object());
        if (!target) {
            run(1);
            continue;
        }
        CHECK(eval("MAIN.$secondaryView.$citizenTarget != null").truthy());
        CHECK(eval("MAIN.$secondaryView.$infoItemMap[\"car\"].$text.text").toString() != "-");
        MESSAGE("car " << target->id << ": " << eval("MAIN.$secondaryView.getCitizenName(MAIN.$secondaryView.$citizenTarget.$citizen)").toString() << ", "
                       << eval("MAIN.$secondaryView.$infoItemMap[\"car\"].$text.text").toString());
        // The view follows the car while it drives, and lets it go at the end of the trip.
        const Vec3 before = *target->place();
        run(2);
        if (const auto after = target->place()) CHECK(length(*after - before) > 0.1f);
        picked = true;
    }
    CHECK(picked);
    for (const auto& error : engine.interpreter().errors()) MESSAGE(error);
    CHECK(engine.interpreter().errors().empty());
}

TEST_CASE("the map editor places, turns, names and removes objects, saves the map, loads it and plays it") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-editor";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string file = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << file;
    ui::UiEngine engine(*vfs, user);
    engine.start(1440, 900);
    const auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
    };
    int evaluated = 0;
    const auto eval = [&](const std::string& e) {
        return engine.interpreter().evaluate("return (" + e + ");", "test#editor" + std::to_string(++evaluated), nullptr);
    };
    const auto hover = [&](float x, float y) {
        engine.mouseMove(x + 2, y + 2);
        run(0.2);
        engine.mouseMove(x, y);
        run(0.2);
    };
    const auto click = [&](float x, float y, int button) {
        engine.mouseButton(button, true);
        run(0.1);
        engine.mouseButton(button, false);
        run(0.3);
        hover(x, y);
    };
    const auto read = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const std::size_t errors = engine.interpreter().errors().size();

    // A new map, empty.
    run(12);
    REQUIRE(engine.act("click:MAP EDITOR"));
    run(2);
    REQUIRE(engine.act("click:NEW MAP"));
    run(2);
    REQUIRE(engine.act("click:OK"));
    run(45);
    auto grid = engine.grid();
    REQUIRE(grid);
    REQUIRE(grid->city());
    CHECK(grid->city()->placements.empty());

    // A corner house, turned once: the odd turns take its "b" model (FUN_100f7060).
    eval("MAIN.$toolbar.selectObject(\"cornerhouse05\")");
    hover(700, 450);
    REQUIRE(eval("#MAIN.$player.getNewItems()").toInt() == 1);
    CHECK(eval("MAIN.$player.getNewItems()[0].idName").toString() == "cornerhouse05");
    click(700, 450, 2);
    CHECK(eval("MAIN.$player.getNewItems()[0].idName").toString() == "cornerhouse05b");
    click(700, 450, 2);
    CHECK(eval("MAIN.$player.getNewItems()[0].idName").toString() == "cornerhouse05");
    click(700, 450, 0);

    // Named with the rename tool, as hoverinfo.script does after its dialog.
    eval("MAIN.$toolbar.selectTool(GRIDMODE_RENAME, 0)");
    hover(700, 450);
    REQUIRE(eval("#MAIN.$player.getReplacedObjects()").toInt() == 1);
    engine.interpreter().evaluate("MAIN.$player.getReplacedObjects()[0].name = \"Test House\"; MAIN.$player.applyTool();", "test#editor-name", nullptr);
    run(1);

    // A marker of area 2.
    eval("MAIN.$toolbar.selectMarker(2)");
    hover(400, 300);
    REQUIRE(eval("#MAIN.$player.getNewItems()").toInt() == 1);
    click(400, 300, 0);

    eval("MAIN.$main.saveMapData(\"opencim-test\")");
    run(2);
    const std::string saved = read(user / "maps" / "opencim-test.grid");
    CHECK(saved.find("cornerhouse05") != std::string::npos);
    CHECK(saved.find("marker2") != std::string::npos);
    CHECK(saved.find("Test House") != std::string::npos);
    CHECK(std::filesystem::exists(user / "maps" / "opencim-test.dds"));
    CHECK(read(user / "maps" / "opencim-test.scenario").find("cellSize") != std::string::npos);

    // Loaded again: the objects and the name are there.
    REQUIRE(engine.act("key:Esc"));
    run(1);
    REQUIRE(engine.act("click:EXIT TO MAIN MENU"));
    run(2);
    engine.act("click:YES");
    engine.act("click:OK");
    run(10);
    REQUIRE(engine.act("click:MAP EDITOR"));
    run(2);
    REQUIRE(engine.act("click:LOAD MAP"));
    run(2);
    REQUIRE(engine.act("click:opencim-test"));
    REQUIRE(engine.act("click:OK"));
    run(45);
    grid = engine.grid();
    REQUIRE(grid);
    REQUIRE(grid->city());
    CHECK(grid->city()->placements.size() == 2);
    eval("MAIN.$toolbar.selectTool(GRIDMODE_RENAME, 0)");
    hover(700, 450);
    REQUIRE(eval("#MAIN.$player.getReplacedObjects()").toInt() == 1);
    CHECK(eval("MAIN.$player.getReplacedObjects()[0].name").toString() == "Test House");

    // The bulldozer takes the house; saved and played, the map has the marker left.
    eval("MAIN.$toolbar.selectTool(GRIDMODE_REMOVE_OBJECTS, 0)");
    hover(700, 450);
    REQUIRE(eval("#MAIN.$player.getReplacedObjects()").toInt() == 1);
    click(700, 450, 0);
    REQUIRE(engine.act("key:Esc"));
    run(1);
    REQUIRE(engine.act("click:SAVE & PLAY"));
    run(2);
    REQUIRE(engine.act("click:OK"));
    run(2);
    REQUIRE(engine.act("click:OK")); // "Map opencim-test already exists! Overwrite?"
    run(60);
    CHECK(eval("MAIN.$campaign.$campaign.$current").toString() == "sandbox");
    grid = engine.grid();
    REQUIRE(grid);
    REQUIRE(grid->city());
    CHECK(grid->city()->map.items.size() == 1); // the marker
    CHECK(grid->city()->placements.empty());    // which the game does not show
    CHECK(engine.interpreter().errors().size() == errors);
    for (std::size_t i = errors; i < engine.interpreter().errors().size(); ++i) MESSAGE(engine.interpreter().errors()[i]);
}

TEST_CASE("existing stop labels and shelters can be clicked to extend a line") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-click-stops";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string file = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << file;
    {
        ui::UiEngine engine(*vfs, user);
        engine.start(1440, 900);
        const auto run = [&](double seconds) {
            for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
        };
        int evaluated = 0;
        const auto eval = [&](const std::string& e) {
            return engine.interpreter().evaluate("return (" + e + ");", "test#clickstop" + std::to_string(++evaluated), nullptr);
        };
        run(12);
        REQUIRE(engine.act("click:New game"));
        run(2);
        REQUIRE(engine.act("click:Sandbox"));
        run(3);
        REQUIRE(engine.act("click:Helsinki"));
        REQUIRE(engine.act("click:START"));
        run(40);
        REQUIRE(engine.act("click:Play"));
        run(3);
        const auto grid = engine.grid();
        REQUIRE(grid);
        const auto& transit = grid->simulation()->transit();
        const auto view = grid->view();
        REQUIRE(view);
        const std::uint32_t first = transit.nearestSite(view->target, 200, RoadNetwork::Road);
        REQUIRE(first != Transit::kNone);
        const auto focus = [&](std::uint32_t site) {
            const Vec3 pos = grid->toScript(transit.sites()[site].position);
            eval("MAIN.$gameUI.setCameraPos(" + std::to_string(pos.x) + ", " + std::to_string(pos.z) + ", true)");
            run(1);
        };
        focus(first);
        eval("MAIN.$toolbar.selectTool(GRIDMODE_CREATE_STOP, 0, 0)");
        const auto player = std::dynamic_pointer_cast<ui::GridPlayer>(eval("MAIN.$player").object());
        REQUIRE(player);
        CHECK(player->showsStopDirections());
        const auto placement = grid->project(transit.sites()[first].position);
        REQUIRE(placement);
        engine.mouseMove(placement->first, placement->second);
        run(0.3);
        REQUIRE_FALSE(grid->preview.empty());
        CHECK(player->plannedStopSite() == first);
        engine.mouseButton(0, true);
        run(0.1);
        engine.mouseButton(0, false);
        run(0.5);
        REQUIRE(transit.stops()[first].built);
        const std::uint32_t second = transit.nearestSite(view->target + Vec3{100, 0, 0}, 100, RoadNetwork::Road);
        REQUIRE(second != Transit::kNone);
        REQUIRE(second != first);
        REQUIRE(grid->buildStop(second, 0, "Second"));

        eval("MAIN.$linepanel.createNewLine()");
        eval("MAIN.$linepanel.toggleAddStop()");
        const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$player.toolLine").object());
        REQUIRE(line);
        focus(first);
        for (const auto& error : engine.interpreter().errors()) MESSAGE(error);
        REQUIRE(grid->stop(first)->variables.contains("tracer1"));
        const auto label = std::dynamic_pointer_cast<ui::Control>(grid->stop(first)->variables.at("tracer1").object());
        REQUIRE(label);
        engine.mouseMove(label->screenLeft() + label->width / 2, label->screenTop() + label->height / 2);
        engine.mouseButton(0, true);
        engine.mouseButton(0, false);
        run(0.5);
        REQUIRE(line->line()->stops.size() == 1);
        CHECK(line->line()->stops.front() == first);
        CHECK_FALSE(line->tentative);
        focus(second);
        const auto marker = grid->project(transit.sites()[second].position + Vec3{0, 2, 0});
        REQUIRE(marker);
        engine.mouseMove(marker->first, marker->second);
        engine.mouseButton(0, true);
        engine.mouseButton(0, false);
        run(0.5);
        REQUIRE(line->line()->stops.size() == 2);
        CHECK(line->line()->stops.back() == second);
        CHECK_FALSE(line->tentative);
        for (const auto& error : engine.interpreter().errors()) FAIL_CHECK(error);
    }
    std::filesystem::remove_all(user);
}

TEST_CASE("in a sandbox game the build menu's dock and heliport are placed with the mouse") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-docks";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string file = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << file;
    {
        ui::UiEngine engine(*vfs, user);
        engine.start(1440, 900);
        const auto run = [&](double seconds) {
            for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
        };
        int evaluated = 0;
        const auto eval = [&](const std::string& e) {
            return engine.interpreter().evaluate("return (" + e + ");", "test#" + std::to_string(++evaluated), nullptr);
        };
        run(12);
        REQUIRE(engine.act("click:New game"));
        run(2);
        REQUIRE(engine.act("click:Sandbox"));
        run(3);
        REQUIRE(engine.act("click:Helsinki"));
        REQUIRE(engine.act("click:START"));
        run(40);
        REQUIRE(engine.act("click:Play"));
        run(3);
        const auto grid = engine.grid();
        REQUIRE(grid);
        Simulation& sim = *grid->simulation();
        const City& city = *grid->city();
        const float cs = city.map.cellSize;
        const auto built = [&](RoadNetwork::Way way) {
            std::size_t n = 0;
            for (std::uint32_t s = 0; s < sim.transit().sites().size(); ++s) n += sim.transit().sites()[s].way == way && sim.transit().stops()[s].built;
            return n;
        };
        // A place where the station fits with some turn, found as the tool would.
        const auto findPlace = [&](const std::string& name, bool shore) -> std::optional<Vec3> {
            const int w = static_cast<int>(city.map.width), d = static_cast<int>(city.map.depth);
            for (int z = 64; z < d - 64; z += 6)
                for (int x = 64; x < w - 64; x += 6) {
                    if (city.map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).water()) continue;
                    if (shore && !city.map.cell(static_cast<std::uint32_t>(x + 8), static_cast<std::uint32_t>(z)).water() &&
                        !city.map.cell(static_cast<std::uint32_t>(x - 8), static_cast<std::uint32_t>(z)).water() &&
                        !city.map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z + 8)).water() &&
                        !city.map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z - 8)).water())
                        continue;
                    const Vec3 at{(static_cast<float>(x) + 0.5f) * cs, 0, (static_cast<float>(z) + 0.5f) * cs};
                    for (int r = 0; r < 4; ++r)
                        if (sim.planStation(name, at, r).refusal.empty()) return at;
                }
            return std::nullopt;
        };
        // Looks at the place, points at it and turns the station with the right
        // button until the tool may build it; then the left button builds it.
        const auto place = [&](const Vec3& at) {
            const Vec3 s = grid->toScript(at);
            eval("MAIN.$gameUI.setCameraPos(" + std::to_string(s.x) + ", " + std::to_string(s.z) + ", true)");
            run(1);
            const auto screen = grid->project(at);
            REQUIRE(screen);
            engine.mouseMove(screen->first, screen->second);
            run(0.5);
            // What the tool would build shows in red when it cannot be built.
            const auto fits = [&] {
                return !grid->preview.empty() && std::none_of(grid->preview.begin(), grid->preview.end(), [](const Agent& a) { return a.marked; });
            };
            for (int turn = 0; turn < 4 && !fits(); ++turn) {
                engine.mouseButton(1, true);
                engine.mouseButton(1, false);
                run(0.3);
            }
            REQUIRE(fits());
            engine.mouseButton(0, true);
            run(0.1);
            engine.mouseButton(0, false);
            run(1);
        };
        REQUIRE(engine.act("click:#toolbar/build.dds"));
        run(0.5);
        REQUIRE(engine.act("click:#toolbar/waterbus.dds"));
        run(0.5);
        REQUIRE(engine.act("click:#toolbar/waterbus-stop01.dds"));
        run(0.5);
        CHECK(ui::Grid::typeName(eval("MAIN.$player.toolObject")) == "dock");
        const auto dock = findPlace("dock", true);
        REQUIRE(dock);
        const std::size_t docks = built(RoadNetwork::Water);
        const double money = eval("MAIN.$playerData.$scenarioData.$money").toFloat();
        place(*dock);
        CHECK(built(RoadNetwork::Water) == docks + 1);
        CHECK(eval("MAIN.$playerData.$scenarioData.$money").toFloat() < money); // paid by hoverinfo.script

        // The build menu closed with the click on the city.
        if (!engine.act("click:#toolbar/helicopter.dds")) {
            REQUIRE(engine.act("click:#toolbar/build.dds"));
            run(0.5);
            REQUIRE(engine.act("click:#toolbar/helicopter.dds"));
        }
        run(0.5);
        REQUIRE(engine.act("click:#toolbar/helicopter-port01.dds"));
        run(0.5);
        CHECK(ui::Grid::typeName(eval("MAIN.$player.toolObject")) == "heliport");
        const auto heliport = findPlace("heliport", false);
        REQUIRE(heliport);
        const std::size_t heliports = built(RoadNetwork::Air);
        place(*heliport);
        CHECK(built(RoadNetwork::Air) == heliports + 1);
        for (const std::string& e : engine.interpreter().errors()) FAIL_CHECK(e);
    }
    std::filesystem::remove_all(user);
}

}

TEST_CASE("every task of the scenarios starts and is checked without a script error") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-tasks";
    const char* names[] = {"Berlin Foundations", "A Relic of the Golden Age", "Modernizing Vienna", "A City Divided",
                           "The Heiress of Helsinki", "Vienna Goes Green", "Berlin Reunited", "High Living in Amsterdam",
                           "Financial Crisis", "Helsinki Olympic Games", "Part with Petrol", "The Fair City"};
    std::size_t started = 0, running = 0, objectives = 0;
    for (int n = 1; n <= 12; ++n) {
        char id[16];
        std::snprintf(id, sizeof id, "scenario%02d", n);
        const std::string path = std::string("metro/scenarios/") + id + ".scenario";
        if (!vfs->exists(path)) continue;
        CAPTURE(path);
        std::filesystem::remove_all(user);
        std::filesystem::create_directories(user);
        std::string file = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
        file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
        std::ofstream(user / "settings.script", std::ios::binary) << file;
        ui::UiEngine engine(*vfs, user);
        engine.start(1440, 900);
        const auto run = [&](double seconds) {
            for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
        };
        int evaluated = 0;
        const auto eval = [&](const std::string& e) {
            return engine.interpreter().evaluate("return (" + e + ");", "test#" + std::to_string(++evaluated), nullptr);
        };
        run(12);
        REQUIRE(engine.act("run:MAIN.$score.$scenariosUnlocked[\"" + path + "\"] = 0"));
        REQUIRE(engine.act("click:New game"));
        run(2);
        REQUIRE(engine.act("click:Scenarios"));
        run(3);
        REQUIRE(engine.act(std::string("click:") + names[n - 1]));
        REQUIRE(engine.act("click:START"));
        bool briefing = false;
        for (int i = 0; i < 120 && !briefing; ++i) {
            run(1);
            briefing = engine.act("click:Play");
        }
        REQUIRE(briefing);
        run(3);
        REQUIRE(engine.act("click:START"));
        run(3);
        // Every task as its date would start it (dateChanged), then a while for their conditions.
        const std::string text = vfs->readText(path);
        for (std::size_t at = text.find("function start_"); at != std::string::npos; at = text.find("function start_", at + 1)) {
            const std::string task = text.substr(at + 9, text.find('(', at) - at - 9);
            eval("MAIN.$scenario.addThread(MAIN.$scenario.$scenario, \"" + task + "\")");
            ++started;
        }
        run(3);
        // Accepted, a task becomes an objective whose condition is checked while the game runs.
        REQUIRE(engine.act("run:$ids = keys MAIN.$gameData.$activeIcons; foreach ($ids) { if (defined MAIN.$gameData.$activeIcons[current][\"task\"]) "
                           "MAIN.$scenario.petitionAccepted(current); }"));
        run(30);
        objectives += static_cast<std::size_t>(eval("#MAIN.$scenario.$scenario.$objectives").toInt());
        running += static_cast<std::size_t>(eval("#MAIN.$scenario.$scenario.$currentThreads").toInt());
        for (const std::string& e : engine.interpreter().errors()) FAIL_CHECK(e);
    }
    MESSAGE(started << " tasks started, " << objectives << " objectives checked, " << running << " threads still running");
    CHECK(started > 150);
    std::filesystem::remove_all(user);
}

namespace {
/// The game with OpenCiM's own content mounted, as the game runs it.
Vfs* gameWithContent() {
    static const std::unique_ptr<Vfs> vfs = [] {
        auto v = std::make_unique<Vfs>();
        const auto install = locateGame();
        const auto content = contentDir();
        if (!install || !validate(*install).ok() || content.empty()) return std::unique_ptr<Vfs>();
        v->mountGame(install->dataDir, content);
        // Tokyo's changes are left out without Tokyo.
        if (!v->exists("addons/tokyo/scripts/game.script")) return std::unique_ptr<Vfs>();
        return v;
    }();
    if (!vfs) std::puts("SKIPPED: game, Tokyo or OpenCiM's content missing");
    return vfs.get();
}
} // namespace

TEST_CASE("the monorail is in every city, beside the trams, and the trams are in Tokyo") {
    Vfs* vfs = gameWithContent();
    if (!vfs) return;
    const ObjectCatalog helsinki = ObjectCatalog::forMap(*vfs, "metro/maps/helsinki.grid");
    for (const char* name : {"mono_basic", "station_mono", "mono_passing", "mono-01", "tram-01", "tram_small_basic"}) CHECK(helsinki.find(name));
    const ObjectDef* track = helsinki.find("mono_basic");
    REQUIRE(track);
    CHECK(track->variation == 1);
    CHECK(isMonorail(*track));
    CHECK_FALSE(isMetroTrack(*track));
    const ObjectDef* station = helsinki.find("station_mono");
    REQUIRE(station);
    CHECK(isMonorail(*station));
    CHECK_FALSE(isTramTrack(*station));
    // Its two ends of track: GRID_ITEM_ELEVATED_METRO | (1 << 16).
    CHECK(std::count_if(station->children.begin(), station->children.end(), [](const auto& c) { return c.track && c.variation == 1; }) == 2);
    // Tokyo's buildings come renamed, the city's own stay.
    CHECK(helsinki.find("tokyo_tokyo-tower"));
    CHECK_FALSE(helsinki.find("tokyo-tower"));
    const ObjectCatalog tokyo = ObjectCatalog::forMap(*vfs, "addons/tokyo/maps/tokyo.grid");
    for (const char* name : {"tram-01", "tram-07", "stop_tram01_small", "tram_small_basic", "mono-02", "tokyo-tower"}) CHECK(tokyo.find(name));
}

TEST_CASE("two monorail stations joined by a monorail track carry a line of monorail trains") {
    Vfs* vfs = gameWithContent();
    if (!vfs) return;
    const City city = City::load(*vfs, "addons/tokyo/maps/tokyo03/map.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const float cs = city.map.cellSize;
    const Vec3 middle = city.center();
    // Metro viaducts never take monorail pieces, nor the other way round.
    const MetroLayout::Plan metro = simulation.planMetro(middle, middle + Vec3{120, 0, 0}, MetroLayout::Kind::Elevated);
    for (const auto& p : metro.pieces) CHECK_FALSE(p.def->name.starts_with("mono"));
    MetroLayout::Plan first, second;
    Vec3 a;
    for (int tries = 0; tries < 900; ++tries) {
        a = middle + Vec3{static_cast<float>(tries % 30) * 36.0f - 540, 0, static_cast<float>(tries / 30) * 36.0f - 540};
        first = simulation.planStation("station_mono", a, 0);
        second = simulation.planStation("station_mono", a + Vec3{300, 0, 0}, 0);
        if (!first.refusal.empty() || !second.refusal.empty()) continue;
        // Somewhere the track between them can go too, without climbing over buildings.
        const MetroLayout::Plan span = simulation.planMetro(a - Vec3{60, 0, 0}, a + Vec3{360, 0, 0}, MetroLayout::Kind::Mono);
        int low = 1 << 20, high = -(1 << 20);
        for (const auto& p : span.pieces)
            if (p.def->type == "GRID_ITEM_ELEVATED_METRO") {
                low = std::min(low, p.height);
                high = std::max(high, p.height);
            }
        if (span.refusal.empty() && high - low <= 128) break;
        first.refusal = "no flat way";
    }
    INFO(first.refusal << " / " << second.refusal);
    REQUIRE(first.refusal.empty());
    REQUIRE(second.refusal.empty());
    // The station brings its two ends of track, platforms, stairs and pillars.
    CHECK(std::count_if(first.pieces.begin(), first.pieces.end(), [](const auto& p) { return p.def->name == "mono_deadend"; }) == 2);
    CHECK(std::count_if(first.pieces.begin(), first.pieces.end(), [](const auto& p) { return p.def->stop; }) == 2);
    REQUIRE(simulation.buildMetro(first));
    REQUIRE(simulation.buildMetro(second));
    const auto end = [&](const MetroLayout::Plan& plan, bool east) {
        Vec3 best{};
        for (const auto& p : plan.pieces)
            if (p.def->name == "mono_deadend") {
                const auto [nx, nz] = MetroLayout::nodeOf(*p.def, p.rotation, p.x, p.z);
                const Vec3 v{(static_cast<float>(nx) + 2) * cs, 0, (static_cast<float>(nz) + 2) * cs};
                if (best.x == 0 || (east ? v.x > best.x : v.x < best.x)) best = v;
            }
        return best;
    };
    const MetroLayout::Plan track = simulation.planMetro(end(first, true), end(second, false), MetroLayout::Kind::Mono);
    INFO(track.refusal);
    REQUIRE(track.refusal.empty());
    for (const auto& p : track.pieces) CHECK(p.def->name.starts_with("mono_"));
    CHECK(track.removed.size() >= 2);
    REQUIRE(simulation.buildMetro(track));

    // Monorail trains are tram-line vehicles (Tokyo's game.script makes their $type 6 into 1).
    const Transit& transit = simulation.transit();
    const std::uint32_t line = simulation.createLine(1);
    std::vector<std::uint32_t> stops;
    for (std::uint32_t s = 0; s < transit.sites().size(); ++s) {
        const auto& site = transit.sites()[s];
        if (site.way != RoadNetwork::Tram || site.removed || !transit.stops()[s].built) continue;
        const float da = std::hypot(site.position.x - a.x, site.position.z - a.z), db = std::hypot(site.position.x - a.x - 300, site.position.z - a.z);
        if (da < 60 || db < 60) stops.push_back(s);
    }
    INFO(stops.size() << " stops");
    REQUIRE(stops.size() >= 2);
    CHECK(simulation.addStop(line, stops.front(), 0));
    CHECK(simulation.addStop(line, stops.back(), 0));
    for (const auto& h : transit.line(line)->hops) CHECK_FALSE(h.route.empty());
    std::uint16_t type = 0;
    while (type < transit.types().size() && (!transit.types()[type].name.starts_with("mono") || !simulation.onSale(type))) ++type;
    REQUIRE(type < transit.types().size());
    CHECK(transit.types()[type].transport == 1);
    REQUIRE(simulation.addVehicle(line, type));
    for (int i = 0; i < 600; ++i) simulation.update(1);
    const Transit::Line* made = transit.line(line);
    REQUIRE(made->vehicles.size() == 1);
    CHECK(made->vehicles[0].metres > 1000);
    MESSAGE(made->carried << " passengers, " << made->vehicles[0].metres << " m");
}
