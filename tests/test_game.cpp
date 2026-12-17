// SPDX-License-Identifier: GPL-3.0-or-later
#include "Synthetic.h"
#include "core/Math.h"
#include "game/City.h"
#include "game/MapList.h"
#include "script/Parser.h"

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
