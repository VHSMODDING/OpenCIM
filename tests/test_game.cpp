// SPDX-License-Identifier: GPL-3.0-or-later
#include "Synthetic.h"
#include "core/Math.h"
#include "game/City.h"
#include "game/Calendar.h"
#include "game/MapList.h"
#include "game/RealisticCity.h"
#include "script/Parser.h"
#include "ui/Clock.h"

#include <doctest/doctest.h>

using namespace ocim;

namespace {

std::string asText(const Bytes& b) { return {b.begin(), b.end()}; }

} // namespace

TEST_SUITE("game") {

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
    const City city = City::load(vfs, "metro/maps/town.grid");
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
    CHECK(city.groundHeight(10, 10) == doctest::Approx(6));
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
