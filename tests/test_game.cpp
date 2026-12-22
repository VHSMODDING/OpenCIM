// SPDX-License-Identifier: GPL-3.0-or-later
#include "Synthetic.h"
#include "core/Math.h"
#include "game/City.h"
#include "game/Foundation.h"
#include "game/Calendar.h"
#include "game/Lighting.h"
#include "game/MapList.h"
#include "game/ParticleEffect.h"
#include "game/RealisticCity.h"
#include "game/Terrain.h"
#include "game/VehicleAnimation.h"
#include "script/Parser.h"
#include "ui/Clock.h"
#include "ui/UpdateCheck.h"
#include "ui/MainMenu.h"

#include <doctest/doctest.h>

using namespace ocim;

namespace {

std::string asText(const Bytes& b) { return {b.begin(), b.end()}; }

} // namespace

TEST_SUITE("game") {

TEST_CASE("particles live, grow, fade and carry their own emitters as the engine's do") {
    EmitterDef flame;
    flame.direction = {0, 1, 0};
    flame.minSpeed = flame.maxSpeed = 3;
    flame.minAngle = flame.maxAngle = 0;
    flame.minLife = flame.maxLife = 2;
    flame.size = 0.5f;
    flame.growth = 1, flame.growFrom = 0.1f, flame.growUntil = 6;
    flame.airResist = 0;
    flame.gravity = {0, 0, 0};
    flame.density = 10;
    flame.additive = true;
    flame.colors = {{0x30FFFF00, 0x00FF0000}};
    flame.autoemit = true;
    EmitterDef spark = flame;
    spark.density = 20;
    spark.minLife = spark.maxLife = 0.5f;
    EmitterDef carrier = flame;
    carrier.density = 2;
    carrier.carried = {spark};
    ParticleField field;
    field.setEffect({flame, carrier});
    REQUIRE(field.emitters().size() == 3);
    CHECK(field.emitters()[1].carried.size() == 1);
    std::vector<ParticleField::Site> sites{{7, {100, 0, 100}, 0}};
    for (int i = 0; i < 10; ++i) field.update(sites, 0.1f);
    std::size_t flames = 0, sparks = 0;
    for (const Particle& p : field.particles()) {
        if (p.emitter == 0) {
            ++flames;
            CHECK(p.position.y >= 0);
            CHECK(p.position.y <= 3.01f); // 3 m/s, no gravity, at most 1 s old
            CHECK(p.size >= 0.5f * 0.99f);
            CHECK(p.size <= 0.5f * 1.91f);
            CHECK(((p.color >> 24) & 0xFF) <= 0x30); // fading from the first colour
        }
        if (p.emitter == 2) ++sparks;
    }
    CHECK(flames >= 9);
    CHECK(flames <= 11);
    CHECK(sparks > 0); // emitted by the carrier's particles
    // The place goes: no new particle, the others die out.
    for (int i = 0; i < 30; ++i) field.update({}, 0.1f);
    CHECK(field.particles().empty());
}


TEST_CASE("station lighting excludes station wagons and unrelated stations") {
    ObjectDef def;
    def.name = "era3-station-wagon";
    def.meshPath = "metro/objects/vehicles/era3/swagon-01/station-wagon01.object";
    CHECK_FALSE(stationModel(def));
    def.name = "police-station";
    def.meshPath = "metro/objects/buildings/police-station/station.object";
    CHECK_FALSE(stationModel(def));
    def.name = "railway-station";
    def.meshPath = "metro/objects/buildings/railway-station/station.object";
    CHECK(stationModel(def));
    def.name = "metrou-station";
    def.meshPath = "metro/objects/stations/metrou_station.object";
    def.transport = 2;
    def.stop = true;
    CHECK(stationModel(def));
    def.name = "stationpack-platform";
    def.meshPath = "addons/stationpack01/metro/platform.object";
    CHECK(stationModel(def));
}

TEST_CASE("paved decks have walls to the terrain along their exposed perimeter") {
    Mesh deck;
    // The two triangles deliberately duplicate their seam vertices.
    for (const Vec3 p : {Vec3{-1.5f, 0, -1.5f}, Vec3{-1.5f, 0, 1.5f}, Vec3{1.5f, 0, -1.5f},
                         Vec3{1.5f, 0, -1.5f}, Vec3{-1.5f, 0, 1.5f}, Vec3{1.5f, 0, 1.5f}}) {
        Vertex vertex;
        vertex.position = p;
        deck.vertices.push_back(vertex);
        deck.indices.push_back(static_cast<std::uint32_t>(deck.indices.size()));
    }
    const Mesh base = platformFoundation(deck, 3, [](float, float) { return -9.0f; });
    REQUIRE(base.subMeshes.size() == 1);
    CHECK(base.indices.size() == 24); // four sides, no wall on the diagonal
    CHECK(base.vertices.size() == 16);
    for (std::size_t i = 0; i < base.vertices.size(); i += 4) {
        const Vec3 a = base.vertices[i].position, b = base.vertices[i + 3].position;
        CHECK((std::abs(a.x - b.x) < 0.001f || std::abs(a.z - b.z) < 0.001f));
        CHECK(base.vertices[i + 1].position.y == doctest::Approx(-9.03f));
        CHECK(base.vertices[i + 2].position.y == doctest::Approx(-9.03f));
        CHECK(dot(base.vertices[i].normal, (a + b) * 0.5f) > 0); // outward
    }
    CHECK(platformFoundation(deck, 1.5f, [](float, float) { return -9.0f; }).indices.size() == 48);
    CHECK(platformFoundation(deck, 3, [](float, float) { return 0.0f; }).indices.empty());
    CHECK(platformFoundation(deck, 3, [](float, float) { return 2.0f; }).indices.empty());
    const Mesh slope = platformFoundation(deck, 3, [](float x, float) { return -3 * (x + 1.5f); });
    CHECK(slope.indices.size() == 18); // the uphill edge already meets the ground
    deck.vertices[0].position.y = 1;
    CHECK(platformFoundation(deck, 3, [](float, float) { return -9.0f; }).indices.empty());
}

TEST_CASE("script scanner") {
    const auto calls = scanCalls(R"js(// $a.skipped("x");
$a.first("one, (two)", 3, -1.5, true, $variable);
/* $a.skipped(); */ $b.outer($c.inner("z"), 2);)js");
    REQUIRE(calls.size() == 3);
    CHECK(calls[0].function == "first");
    REQUIRE(calls[0].args.size() == 5);
    CHECK(std::get<std::string>(calls[0].args[0]) == "one, (two)");
    CHECK(std::get<double>(calls[0].args[2]) == -1.5);
    CHECK(std::get<double>(calls[0].args[3]) == 1);
    CHECK(std::holds_alternative<std::monostate>(calls[0].args[4]));
    CHECK(calls[1].function == "outer");
    CHECK(calls[2].function == "inner");
    CHECK(stripComments("a \"//b\" // c") == "a \"//b\" ");
    CHECK(scanAssignment("if (x == 1) y; this.x = 2; x = 3;", "x") == "3");
    CHECK(scanAssignment("a = 1", "b").empty());
    (void)scanCalls(".f(\"unterminated");
    (void)scanCalls(".f((((");
}

TEST_CASE("items are anchored on the corner of their rotated footprint") {
    ObjectDef def;
    def.width = 4;
    def.length = 2;
    GridMap::Item item;
    item.x = 10;
    item.z = 20;
    item.height = 512;
    Placement p = placeItem(item, def, 3);
    CHECK(p.position.x == doctest::Approx(36));
    CHECK(p.position.y == doctest::Approx(6));
    CHECK(p.position.z == doctest::Approx(63));
    CHECK(p.yaw == doctest::Approx(kPi));
    item.rotation = 1;
    p = placeItem(item, def, 3);
    CHECK(p.position.x == doctest::Approx(33));
    CHECK(p.position.z == doctest::Approx(66));
    def.generatedDiagonal = true;
    p = placeItem(item, def, 3);
    CHECK(p.position.x == doctest::Approx(39));
    CHECK(p.yaw == doctest::Approx(kPi * 1.75));
}

TEST_CASE("a synthetic city is assembled from its scripts") {
    synthetic::TempDir dir;
    const std::string mesh = asText(synthetic::object());
    dir.write("metro.gs", synthetic::archive({
        {"maps/town.grid", asText(synthetic::grid(16, 16, {"house", "houseb", "sign", "ghost"},
                                                  {{0, 0, 2, 2}, {1, 1, 8, 8}, {2, 0, 1, 1}, {3, 0, 0, 0}}, 512, 0x0F00))},
        {"maps/town.scenario", "$locationSetup = \"metro/places/test\";"},
        {"places/test/location.script", "$envsets = [ \"metro/env/a.script\" ];"},
        {"env/a.script", "$g.loadBuilding(\"homes\", \"house\", \"homes/house\", 4, 4);\n$g.loadGridObject(\"sign\", \"metro/objects/sign.object\");"},
        {"scripts/environment.script", "// empty"},
        {"objects/homes/house.object", mesh},
        {"objects/homes/house.script", "this.width = 4;\nthis.length = 4;\nthis.flags = GRID_ITEM_COVER | GRID_ITEM_ENABLE_BASE;\nthis.colorMap = colormap(\"metro/palette.bmp\");"},
        {"objects/sign.object", mesh},
        {"objects/sign.script", "this.type = GRID_ITEM_MARKER;"},
        {"palette.bmp", asText(synthetic::bmp24(1, 1, {0xFF0000}))},
    }));
    Vfs vfs;
    REQUIRE(vfs.mountGame(dir.path) == 1);
    City city = City::load(vfs, "metro/maps/town.grid");
    CHECK(city.catalog.location() == "metro/places/test");
    CHECK(city.unresolved == 1);          // "ghost"
    REQUIRE(city.placements.size() == 2); // the marker is not drawn
    CHECK(city.placements[0].def->paved);
    CHECK(city.placements[0].tint.x == 1);
    CHECK(city.placements[0].tint.y == 0);
    CHECK(city.placements[1].def->generatedDiagonal);
    CHECK(city.placements[1].def->width == 3); // int(4 / sqrt 2 + 0.5)
    CHECK(city.pavedMask[3 * 16 + 3] == 15);
    CHECK(city.pavedMask[15 * 16 + 15] == 0);
    CHECK(city.map.cell(15, 15).coverMask() == 0); // stale mask without an object
    CHECK(city.map.cell(3, 3).coverMask() == 15);
    // Two objects on the same quarters may share their covered pavement.
    city.cover(city.placements.front(), true);
    city.cover(city.placements.front(), false);
    CHECK(city.map.cell(3, 3).coverMask() == 15);
    CHECK(city.pavedMask[3 * 16 + 3] == 15);
    city.cover(city.placements.front(), false);
    CHECK(city.map.cell(3, 3).coverMask() == 0);
    CHECK(city.pavedMask[3 * 16 + 3] == 0);
    ObjectDef rampDef = *city.placements.front().def;
    rampDef.negHeight = 2;
    Placement ramp = city.placements.front();
    ramp.def = &rampDef;
    city.cover(ramp, true);
    CHECK(city.excavationMask[3 * 16 + 3] == 15);
    city.cover(ramp, false);
    CHECK(city.excavationMask[3 * 16 + 3] == 0);
    CHECK(city.groundHeight(10, 10) == doctest::Approx(6));
}

TEST_CASE("forest trees leave covered construction clear while retaining saved item indices") {
    synthetic::TempDir dir;
    const std::string mesh = asText(synthetic::object());
    dir.write("metro.gs", synthetic::archive({
        {"maps/town.grid", asText(synthetic::grid(16, 16, {"tree", "deck"},
            {{0, 0, 3, 3}, {0, 0, 10, 10}, {0, 0, 8, 3},
             {1, 1, 2, 2}, {1, 0, 8, 2, 4096}}))},
        {"maps/town.scenario", "$locationSetup = \"metro/places/test\";"},
        {"places/test/location.script", "$envsets = [ \"metro/env/a.script\" ];"},
        {"env/a.script", "$g.loadGridObject(\"tree\", \"metro/objects/tree.object\");\n"
                         "$g.loadGridObject(\"deck\", \"metro/objects/deck.object\");"},
        {"scripts/environment.script", "// empty"},
        {"objects/tree.object", mesh},
        {"objects/tree.script", "this.type = GRID_ITEM_TREE; this.height = 5; this.flags = GRID_ITEM_OPTIONAL;"},
        {"objects/deck.object", mesh},
        {"objects/deck.script", "this.type = GRID_ITEM_BUILDING; this.width = 2; this.length = 4; "
                                "this.flags = GRID_ITEM_COVER | GRID_ITEM_ENABLE_BASE;"},
    }));
    Vfs vfs;
    REQUIRE(vfs.mountGame(dir.path) == 1);
    const City city = City::load(vfs, "metro/maps/town.grid");
    REQUIRE(city.map.items.size() == 5);
    REQUIRE(city.placements.size() == 4);
    // The rotated deck displaces the first tree. Clear land and the tree
    // beneath the elevated deck remain; references still name saved items.
    CHECK(city.placements[0].item == 1);
    CHECK(city.placements[1].item == 2);
    CHECK(city.placements[2].item == 3);
    CHECK(city.placements[3].item == 4);
}

TEST_CASE("maps get their names from the game texts") {
    synthetic::TempDir dir;
    dir.write("metro.gs", synthetic::archive({
        {"maps/plain.grid", "x"},
        {"maps/town.grid", "x"},
        {"maps/town.scenario", "$cityName = MAIN.$strings.$cityname_town;"},
        {"maps/scenario01/map.grid", "x"},
        {"strings/en_US.strings", "$cityname_town = \"Z\xFCrich\";\n$s01_location_text = \"Town 1900\";"},
    }));
    Vfs vfs;
    vfs.mountGame(dir.path);
    const auto maps = listMaps(vfs);
    REQUIRE(maps.size() == 3);
    CHECK(maps[0].title == "Z\xC3\xBCrich");
    CHECK(maps[1].title == "plain");
    CHECK(maps[2].title == "Town 1900");
    CHECK(maps[2].scenario);
}

TEST_CASE("frustum") {
    const Frustum f(Mat4::perspective(1, 1, 0.1f, 100) * Mat4::lookAt({0, 0, 0}, {0, 0, -1}, {0, 1, 0}));
    CHECK(f.sphereVisible({0, 0, -10}, 1));
    CHECK_FALSE(f.sphereVisible({0, 0, 10}, 1));
    CHECK_FALSE(f.sphereVisible({0, 0, -200}, 1));
}

}

TEST_CASE("the script parser reads the game's syntax") {
    using script::Node;
    const script::Program p = script::parse(R"(
$x = map ["a", 1, "b", [2, 3.5]];
with ($c = new_control($parent)) {
  .setRect(0, 0, $w-5, 32);
  .visible = ($corners & 1) ? 21 : 0;
  event .onMouseOver::() { $hoverSound.play(); }
}
event $desktop.keyDown::["Esc"]() if (!$inDialog) MAIN.$main.perform("back");
function f($a, $b = 2) { local $y = #$a + @$b.count; return MAIN.$player : false; }
$t = thread "gameUI" :: loop { $d = skip_frame * 2; if ($d > 1) break; };
foreach_reverse ($list) delete current;
$m = macro($bg, $i++) :: selectCategory($0, $1);
$s = load "loading" :: $name;
$list[] = 'a';
pause "game";
)", "test.script");
    REQUIRE(p.statements.size() == 10);
    CHECK(p.statements[0]->kid(0)->kind == Node::Kind::Assign);
    CHECK(p.statements[0]->kid(0)->kid(1)->kind == Node::Kind::Map);
    CHECK(p.statements[1]->kind == Node::Kind::With);
    const Node* event = p.statements[2].get();
    CHECK(event->kind == Node::Kind::Event);
    CHECK(event->text == "keyDown");
    CHECK(event->kid(1)->text == "Esc");
    CHECK(p.statements[3]->kind == Node::Kind::Function);
    CHECK(p.statements[3]->params.size() == 2);
    CHECK(p.statements[4]->kid(0)->kid(1)->kind == Node::Kind::Thread);
    CHECK(p.statements[4]->kid(0)->kid(1)->text == "gameUI");
    CHECK(p.statements[5]->text == "reverse");
    CHECK(p.statements[6]->kid(0)->kid(1)->kind == Node::Kind::Macro);
    CHECK(p.statements[7]->kid(0)->kid(1)->text == "loading");
    CHECK(p.statements[8]->kid(0)->kid(0)->kind == Node::Kind::AppendSlot);
    CHECK(p.statements[8]->kid(0)->kid(1)->integer == 'a');
    CHECK(p.statements[9]->kind == Node::Kind::Pause);
    CHECK_THROWS_AS(script::parse("$a = (1;", "bad.script"), script::ParseError);
}

TEST_CASE("the realistic city gives a building the places its floors hold, keeping its mix") {
    // A garden of 30 x 30 m at the ground, a roof of 20 x 15 m at 16.5 m: five storeys of 3.3 m.
    Mesh lot;
    const auto quad = [&](float x0, float z0, float x1, float z1, float y) {
        const auto first = static_cast<std::uint32_t>(lot.vertices.size());
        for (const Vec3 p : {Vec3{x0, y, z0}, Vec3{x1, y, z0}, Vec3{x1, y, z1}, Vec3{x0, y, z1}}) {
            Vertex v;
            v.position = p;
            lot.vertices.push_back(v);
        }
        for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) lot.indices.push_back(first + i);
    };
    quad(-15, -15, 15, 15, 0);
    quad(-10, -8, 10, 7, 16.5f);
    CHECK(RealisticCity::floorArea(lot, false) == doctest::Approx(300 * 5 * 0.85));
    CHECK(RealisticCity::floorArea(lot, true) == doctest::Approx(300 * 0.85)); // a hall: one floor
    Places block;
    block.homes[0] = 10; // blue collar homes: 450 m2
    block.homes[1] = 5;  // white collar homes: 225 m2
    const Places real = RealisticCity::of(block, 1350); // twice the room
    CHECK(real.homes[0] == 20);
    CHECK(real.homes[1] == 10);
    Places office;
    office.works[1] = 10; // 180 m2 of offices
    CHECK(RealisticCity::of(office, 90).works[1] == 10); // never fewer than the original
    CHECK(RealisticCity::of(office, 1800).works[1] == 100);
    CHECK(RealisticCity::of(Places{}, 1800).works[1] == 0);
}

TEST_CASE("the calendar knows weekdays, holidays and their years in each country") {
    const auto day = [](int y, int m, int d) { return ui::dayOfDate(y, m, d); };
    int month = 0, date = 0;
    easter(2024, month, date);
    CHECK(month == 3);
    CHECK(date == 31);
    easter(1980, month, date);
    CHECK(month == 4);
    CHECK(date == 6);

    const DayInfo newYear = dayInfo(day(1980, 1, 1), "finland");
    CHECK(newYear.weekday == 1); // a Tuesday
    CHECK(newYear.kind == DayInfo::Kind::Holiday);
    CHECK(newYear.holiday == "newYear");
    CHECK(holidayName(newYear.holiday, "fr") == "Jour de l'An");
    CHECK(dayInfo(day(2024, 6, 21), "finland").holiday == "midsummerEve");
    CHECK(dayInfo(day(2024, 6, 22), "finland").holiday == "midsummer");
    CHECK(dayInfo(day(2000, 7, 14), "france").kind == DayInfo::Kind::Holiday);
    CHECK(dayInfo(day(2023, 11, 23), "newyork").holiday == "thanksgiving");
    CHECK(dayInfo(day(2023, 11, 24), "newyork").shopping > 1.5f); // Black Friday
    CHECK(dayInfo(day(1985, 10, 3), "germany").kind == DayInfo::Kind::Workday);
    CHECK(dayInfo(day(1995, 10, 3), "germany").holiday == "germanUnity");
    CHECK(dayInfo(day(1980, 3, 8), "russia").holiday == "womensDay");
    CHECK(dayInfo(day(1980, 11, 7), "russia").kind == DayInfo::Kind::Holiday);
    CHECK(dayInfo(day(2010, 11, 7), "russia").kind != DayInfo::Kind::Holiday);

    // The week: Saturdays worked before the five-day week, shops shut on Sundays in Europe.
    CHECK(dayInfo(day(1950, 1, 7), "germany").saturdayWork);
    CHECK_FALSE(dayInfo(day(1980, 1, 5), "germany").saturdayWork);
    CHECK(dayInfo(day(1980, 1, 5), "germany").dayOff());
    CHECK_FALSE(dayInfo(day(1980, 1, 6), "germany").shopsOpen);
    CHECK(dayInfo(day(1980, 1, 6), "newyork").shopsOpen);
    // Lessons on working days outside the school holidays.
    CHECK(dayInfo(day(1980, 1, 15), "finland").school);
    CHECK_FALSE(dayInfo(day(1980, 7, 15), "finland").school);
    CHECK_FALSE(dayInfo(day(1980, 12, 27), "france").school);
    // Christmas shopping, Christmas Eve's short day, Christmas Day closed.
    CHECK(dayInfo(day(1980, 12, 10), "germany").shopping > 1);
    CHECK(dayInfo(day(1980, 12, 24), "germany").shopsClose == 14);
    CHECK_FALSE(dayInfo(day(1980, 12, 25), "germany").shopsOpen);
}

TEST_CASE("the editor's ground tools follow the engine's rules") {
    GridMap map;
    map.width = map.depth = 32;
    map.cells.assign(32 * 32, GridMap::Cell{});
    const auto h = [&](int x, int z) { return map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).height; };
    const auto a = [&](int x, int z) { return map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).attributes; };

    // The brush: full in the middle, nothing at its edge.
    CHECK(terrain::weight(0, 4) == doctest::Approx(1.0f));
    CHECK(terrain::weight(16, 4) == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(terrain::weight(8, 4) == doctest::Approx(0.5f));
    // Dragging 39 pixels up raises by 640 units (5 steps of 1.5 m); a few pixels do nothing.
    CHECK(terrain::dragStrength(500, 461) == 640);
    CHECK(terrain::dragStrength(500, 498) == 0);
    CHECK(terrain::dragStrength(500, 520) == -384); // -263.7, cut towards zero, then to the step below

    // Raised around the middle of cell (10, 10): its four corners alike.
    terrain::shift(map, 10, 10, 3, 640);
    CHECK(h(10, 10) == 512 + 640);
    CHECK(h(11, 11) == 512 + 640);
    CHECK(h(10, 13) == 512 + static_cast<int>(640 * terrain::weight(4, 3)));
    CHECK(h(10, 14) == 512); // outside
    // Never deeper than -0x600.
    terrain::shift(map, 20, 20, 0, -5000);
    CHECK(h(20, 20) == terrain::kLowest);

    // Levelled to the step under the pointer.
    CHECK(terrain::levelOf(map, 10, 10) == ((512 + 640 + 64) & ~127));
    terrain::level(map, 10, 10, 2, 512);
    CHECK(h(10, 10) == 512);

    // Softened: the mean of a corner and its four neighbours, as they were.
    GridMap flat = map;
    flat.cells.assign(32 * 32, GridMap::Cell{});
    flat.cells[5 * 32 + 5].height = 1012;
    terrain::soften(flat, 5, 5, 0, 1);
    CHECK(flat.cell(5, 5).height == (1012 + 4 * 512) / 5);

    // Paving and fields with the square brush, taken away by the right button.
    terrain::pave(map, 3, 3, 1, 5);
    CHECK((a(3, 3) & 0x2f) == (0x08 | 5));
    CHECK((a(4, 4) & 0x2f) == (0x08 | 5));
    terrain::sow(map, 3, 3, 0, 2);
    CHECK((a(3, 3) & 0x2f) == (0x20 | 2));
    terrain::sow(map, 3, 3, 0, -1);
    CHECK((a(3, 3) & 0x2f) == 0);
    terrain::pave(map, 3, 3, 1, -1);
    CHECK((a(4, 4) & 0x2f) == 0);

    // Ruin wears the grass, up to 7.
    terrain::ruin(map, 25, 5, 2, 1280, [] { return 31u; });
    CHECK((a(25, 5) & 7) == 7); // 99 * 1280 / 10000: 12, at most 7
    terrain::ruin(map, 5, 25, 0, 128, [] { return 0u; });
    CHECK((a(5, 25) & 7) == 0); // 68 * 128 / 10000: less than one

    // Water: toggled only on a cell with a corner deep enough, drained when the ground rises.
    CHECK_FALSE(terrain::toggleWater(map, 15, 25));
    for (int z = 24; z <= 27; ++z)
        for (int x = 14; x <= 17; ++x) map.cells[std::size_t(z) * 32 + static_cast<std::size_t>(x)].height = -400;
    CHECK(terrain::toggleWater(map, 15, 25));
    CHECK((a(15, 25) & terrain::kWater) != 0);
    CHECK(terrain::toggleWater(map, 14, 24));
    terrain::shift(map, 15, 25, 0, 128); // the four corners of cell (15, 25) at -272
    CHECK((a(15, 25) & terrain::kWater) == 0);
    CHECK((a(14, 24) & terrain::kWater) != 0); // its own corner is still deep
}

TEST_CASE("window occupancy falls overnight and rises again before dawn") {
    const DayInfo monday = dayInfo(ui::dayOfDate(2024, 1, 8), "france");
    const auto share = [&](float hour) { return windowActivityAt(hour, monday).share; };
    CHECK(share(20) > .8f);
    CHECK(share(20) > share(22));
    CHECK(share(22) > share(0));
    CHECK(share(0) > share(2));
    CHECK(share(2) > share(4));
    CHECK(share(4) < .05f);
    CHECK(share(7) > share(5));
    CHECK(share(7) > .5f);
    CHECK(share(24) == doctest::Approx(share(0)));
    CHECK(share(-1) == doctest::Approx(share(23)));
}

TEST_CASE("weekend windows stay lit later and party nights survive midnight") {
    const long fridayDate = ui::dayOfDate(2024, 1, 5);
    const auto activity = [&](int offset, float hour) {
        const long date = fridayDate + offset;
        return windowActivityAt(hour, dayInfo(date, "france"), date);
    };
    CHECK(activity(0, 23).share > activity(3, 23).share);
    CHECK(activity(1, 1).share > activity(3, 1).share);
    CHECK(activity(2, 1).share > activity(3, 1).share);
    CHECK(activity(1, 7).share < activity(3, 7).share);
    CHECK(activity(1, 9).share > activity(1, 7).share);
    for (int offset : {0, 1}) {
        CHECK(activity(offset, 23.9999f).share == doctest::Approx(activity(offset + 1, 0).share));
        CHECK(activity(offset, 23.9999f).night == activity(offset + 1, 0).night);
        CHECK(activity(offset, 22).party == 1);
        CHECK(activity(offset + 1, 1).party == 1);
        CHECK(activity(offset + 1, 3).party > 0);
        CHECK(activity(offset + 1, 4).party == 0);
    }
    CHECK(activity(0, 19).party == 0);
    CHECK(activity(2, 22).party == 0); // Sunday evening precedes a workday.
    CHECK(activity(3, 1).party == 0);
    CHECK(activity(2, 23.9999f).share == doctest::Approx(activity(3, 0).share));
}

TEST_CASE("window schedules remain bounded through the week and respect the New Year date") {
    for (int weekday = 0; weekday < 7; ++weekday) {
        DayInfo day;
        day.weekday = weekday;
        for (int minute = 0; minute < 1440; ++minute) {
            const auto activity = windowActivityAt(static_cast<float>(minute) / 60, day);
            CHECK(activity.share >= 0);
            CHECK(activity.share <= 1);
            CHECK(activity.party >= 0);
            CHECK(activity.party <= 1);
        }
    }
    const long eve = ui::dayOfDate(2024, 12, 31);
    CHECK(windowActivityAt(1, dayInfo(eve, "france")).share < .2f);
    CHECK(windowActivityAt(23, dayInfo(eve, "france")).share >= .85f);
    CHECK(windowActivityAt(1, dayInfo(eve + 1, "france")).share >= .85f);
}

TEST_CASE("animated signs exclude residential windows and unrelated glowing objects") {
    CHECK(signProfile("addons/tokyo/ad-props/wall_ad01.object", true) == SignProfile::Billboard);
    CHECK(signProfile("metro/objects/ad-props/roofad01.object", true) == SignProfile::Billboard);
    CHECK(signProfile("metro/objects/ad-props/billboard01.object", false) == SignProfile::None);
    CHECK(signProfile("addons/tokyo/buildings/cinema/cinema.object", true) == SignProfile::AuthoredShop);
    CHECK(signProfile("addons/london/buildings/theatre/theatre.object", false) == SignProfile::Theatre);
    CHECK(signProfile("addons/paris/buildings/restaurant/restaurant.object", false) == SignProfile::ParisRestaurant);
    CHECK(signProfile("metro/objects/vehicles/era3/car01.object", true) == SignProfile::None);
    CHECK(signProfile("metro/objects/buildings/blockhouse01.object", true) == SignProfile::None);
    const Vec3 white{1, 1, 1}, black{};
    CHECK(signMask(SignProfile::AuthoredShop, {}, white, {0.9f, 0.75f, 0.55f}) == 0); // warm room
    CHECK(signMask(SignProfile::AuthoredShop, {}, white, white) == 0); // white window
    CHECK(signMask(SignProfile::AuthoredShop, {}, white, {0.95f, 0.02f, 0.1f}) > 0); // red neon
    CHECK(signMask(SignProfile::Billboard, {}, white, black) == 0); // unlit frame
    CHECK(signMask(SignProfile::Billboard, {}, white, white) == 1);
}

TEST_CASE("fallback theatre and restaurant lights stay inside their sign atlas islands") {
    const Vec3 white{1, 1, 1}, black{}, gold{0.8f, 0.65f, 0.3f};
    CHECK(signMask(SignProfile::Theatre, {0.1f, 0.55f}, gold, black) > 0);
    CHECK(signMask(SignProfile::Theatre, {0.6f, 0.412f}, white, black) > 0);
    CHECK(signMask(SignProfile::Theatre, {0.1f, 0.3f}, gold, black) == 0); // roof
    CHECK(signMask(SignProfile::Restaurant, {0.03f, 0.60f}, white, black) > 0);
    CHECK(signMask(SignProfile::Restaurant, {0.03f, 0.60f}, {0.35f, 0.12f, 0.12f}, black) == 0); // sign backing
    CHECK(signMask(SignProfile::Restaurant, {0.7f, 0.3f}, white, black) == 0); // masonry
    CHECK(signMask(SignProfile::ParisRestaurant, {0.93f, 0.96f}, white, black) > 0);
    CHECK(signMask(SignProfile::ParisRestaurant, {0.2f, 0.2f}, white, black) == 0);
}

TEST_CASE("Louvre lighting distinguishes the palace windows from the pyramid") {
    ObjectDef def;
    for (const char* path : {"addons/paris/buildings/louvre/louvre_middle01.object", "addons/paris/buildings/louvre/louvre_side.object"}) {
        def.meshPath = path;
        CHECK(louvreModel(def) == LouvreModel::Palace);
    }
    def.meshPath = "addons/paris/buildings/louvre/Louvre_pyramid.object";
    CHECK(louvreModel(def) == LouvreModel::Pyramid);
    def.name = "Louvre";
    def.meshPath = "metro/objects/res-props/bicycleholder01.object";
    CHECK(louvreModel(def) == LouvreModel::None);
}

TEST_CASE("architectural lighting recognizes London landmarks and their separate meshes") {
    ObjectDef def;
    for (const auto& [path, expected] : std::initializer_list<std::pair<const char*, LandmarkModel>>{
             {"addons/paris/buildings/eiffel-tower/eiffel_tower.object", LandmarkModel::Eiffel},
             {"addons/london/buildings/bigben-westminster/westminster.object", LandmarkModel::Westminster},
             {"addons/london/buildings/bigben-westminster/big_ben.object", LandmarkModel::Westminster},
             {"addons/london/buildings/buckingham-palace/buckingham_palace.object", LandmarkModel::Buckingham},
             {"addons/london/buildings/towerbridge/towerbridge.object", LandmarkModel::TowerBridge},
             {"addons/london/buildings/tower-of-london/toweroflondon.object", LandmarkModel::None},
             {"addons/rychu_skyscrapers/objects/misc/rychu_tower/rychu_tower_bridge.object", LandmarkModel::None},
             {"metro/objects/buildings/officebuilding01.object", LandmarkModel::None}}) {
        INFO(path);
        def.meshPath = path;
        CHECK(landmarkModel(def) == expected);
    }
    def.meshPath.clear();
    def.name = "Tower Bridge";
    CHECK(landmarkModel(def) == LandmarkModel::TowerBridge);
    def.name = "BUCKINGHAM_PALACE";
    CHECK(landmarkModel(def) == LandmarkModel::Buckingham);
}

TEST_CASE("landmark shows stay visible with accelerated game time") {
    // Normal 24-minute day: ten real seconds, rather than an easily missed
    // five-second show. The steady gold has a clear interval between shows.
    CHECK(landmarkShowAt(23.0f, 180, 1440).sparkle == 1);
    CHECK(landmarkShowAt(23.0f + 8.0f / 60.0f, 180, 1440).sparkle == 1);
    CHECK(landmarkShowAt(23.0f + 11.0f / 60.0f, 180, 1440).sparkle == 0);
    for (float speed : {4.0f, 10.0f}) {
        CHECK(landmarkShowAt(23.0f, 180, 1440 / speed).sparkle == 1);
        CHECK(landmarkShowAt(23.39f, 180, 1440 / speed).sparkle == 1);
        CHECK(landmarkShowAt(23.41f, 180, 1440 / speed).sparkle == 0);
    }
    // Without time compression the original five-minute schedule applies.
    CHECK(landmarkShowAt(23.0f + 4.9f / 60.0f, 180, 86400).sparkle == 1);
    CHECK(landmarkShowAt(23.0f + 5.1f / 60.0f, 180, 86400).sparkle == 0);
}

TEST_CASE("New Year landmark celebration follows calendar midnight exactly") {
    CHECK_FALSE(landmarkShowAt(23.999f, 364).newYear);
    CHECK(landmarkShowAt(0, 0).newYear);
    CHECK(landmarkShowAt(0.5f, 0).newYear);
    CHECK(landmarkShowAt(0.999f, 0).newYear);
    CHECK(landmarkShowAt(0.999f, 0).sparkle == 1);
    CHECK_FALSE(landmarkShowAt(1, 0).newYear);
    CHECK_FALSE(landmarkShowAt(0.5f, 1).newYear);
    for (float speed : {1.0f, 4.0f, 10.0f}) {
        CHECK(landmarkShowAt(0.9f, 0, 1440 / speed).newYear);
        CHECK_FALSE(landmarkShowAt(1.0f, 0, 1440 / speed).newYear);
    }
}

TEST_CASE("the main menu's update bar compares versions and speaks the player's language") {
    using namespace ocim::ui;
    CHECK(update::clean("v1.0") == "1.0");
    CHECK(update::clean("V.0.8") == "0.8");
    CHECK(update::clean("v.0.8.0") == "0.8");
    CHECK(update::compare("1.0", "0.8") == 1);
    CHECK(update::compare("0.8", "0.8.0") == 0);
    CHECK(update::compare("0.9", "0.10") == -1);
    CHECK(update::compare("0.8", "1") == -1);
    CHECK(update::current() == update::clean(OPENCIM_VERSION));
    // Not started in the tests: only this build's version, no network.
    CHECK(update::state() == update::State::Idle);
    CHECK(update::text("fr") == "V" + update::current());
    const std::string menu = extendMainMenuScript("with ($menuArea = new_control($background)) {\n}\nfunction buttonClick($text, $actionName) {\n}\n");
    CHECK(menu.find("opencim_update_label($updateText, MAIN.$language, $updateButton, $updateCredit);") != std::string::npos);
    CHECK(menu.find("Open Cities In Motion by VHSModding") != std::string::npos);
    CHECK(menu.find("$updateBar") < menu.find("$menuArea = new_control"));
}

TEST_CASE("rotor metadata keeps two independent shafts in model space") {
    const std::string source = R"(
        this.getMaterial("test assembly");
        m.setShader("effects/propeller.shader");
        m.setShaderParams(0, quat(1, 2, 3, 4));
        m.setShaderParams(1, quat(-2, 0, 0, 1));
        m.setShaderParams(2, quat(0, 4, -2, 1));
        // m.setShaderParams(3, quat(0, 0, 1, 0));
    )";
    CHECK_FALSE(RotorRig::parse(source));
    CHECK_FALSE(RotorRig::parse(source + "m.setShaderParams(3, quat(0,0,0,1));"));
    CHECK_FALSE(RotorRig::parse(source + "m.setShaderParams(3, quat(0,nan,0,1));"));
    CHECK_FALSE(RotorRig::parse(source + "this.getMaterial(0); m.setShaderParams(3, quat(0,1,0,1));"));
    const auto rig = RotorRig::parse(source + "m.setShaderParams(3, quat(0, 1, 1, 1));");
    REQUIRE(rig);
    CHECK(rig->material == "test assembly");
    CHECK(rig->shafts[0].pivot.x == -1);
    CHECK(rig->shafts[0].axis.x == 1);
    CHECK(length(rig->shafts[1].axis) == doctest::Approx(1));
    CHECK(rig->shafts[0].radiansPerSecond > rig->shafts[1].radiansPerSecond);
}
