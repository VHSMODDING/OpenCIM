// SPDX-License-Identifier: GPL-3.0-or-later
// Controls of the game's interface, without the game's files.
#include "game/GraphicsSettings.h"
#include "game/Weather.h"
#include "ui/GraphicsMenu.h"
#include "ui/Clock.h"
#include "ui/MainMenu.h"
#include "ui/UiEngine.h"
#include "ui/UpdateCheck.h"

#include <doctest/doctest.h>
#include <fstream>

using namespace ocim;
using namespace ocim::ui;

TEST_CASE("the menu identifies the running build and opens updates only on request") {
    const auto dir = std::filesystem::temp_directory_path() / "opencim-test-update-action";
    std::filesystem::create_directories(dir / "metro/scripts");
    std::ofstream(dir / "metro/scripts/init.script") << "// Minimal interface, without game files.\n";
    Vfs vfs;
    vfs.mountDirectory(dir / "metro", "metro/");
    UiEngine engine(vfs, dir / "user");
    engine.start(1024, 768);
    auto& in = engine.interpreter();
    CHECK(in.evaluate("return opencim_installed_version(\"fr\");", "test#installed", nullptr).toString() ==
          "Version installée : " + std::string(OPENCIM_VERSION));
    CHECK(update::buildVersion() == OPENCIM_VERSION);
    auto button = std::make_shared<Control>(engine);
    in.constant("UPDATE_BUTTON", Value(std::static_pointer_cast<script::Object>(button)));
    in.evaluate("opencim_update_label(new_control(null), \"fr\", UPDATE_BUTTON, null);", "test#update-control", nullptr);
    CHECK_FALSE(button->visible);
    CHECK_FALSE(button->enabled);
    engine.update(1);
    CHECK_FALSE(engine.takeUrl());
    in.evaluate("opencim_download_update();", "test#download", nullptr);
    const auto url = engine.takeUrl();
    REQUIRE(url);
    CHECK(*url == "https://github.com/VHSMODDING/OpenCIM/releases/latest");
    CHECK_FALSE(engine.takeUrl());
    CHECK(in.errors().empty());
    std::filesystem::remove_all(dir);
}

TEST_CASE("Build Mod follows the saved setting when the next game loads") {
    const auto dir = std::filesystem::temp_directory_path() / "opencim-test-buildmod-setting";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "addons/buildmod/scripts");
    std::ofstream(dir / "addons/buildmod/scripts/game.script") << "$loaded = true;";
    Vfs vfs;
    vfs.mountDirectory(dir / "addons", "addons/");
    UiEngine engine(vfs, dir / "user");
    auto& in = engine.interpreter();
    in.reader = [&](const std::string& path) { return engine.readFile(path); };
    auto first = in.load("/addons/buildmod/scripts/game.script");
    CHECK(first->variables.contains("loaded"));
    REQUIRE(engine.writeFile("userdata/settings.script", "$buildMod = false;", false));
    auto disabled = in.load("/addons/buildmod/scripts/game.script");
    CHECK_FALSE(disabled->variables.contains("loaded"));
    REQUIRE(engine.writeFile("userdata/settings.script", "$buildMod = true;", false));
    auto enabled = in.load("/addons/buildmod/scripts/game.script");
    CHECK(enabled->variables.contains("loaded"));
    std::filesystem::remove_all(dir);
}

TEST_CASE("Line Statistics Plus is opt-in and follows settings after a city reload") {
    const auto dir = std::filesystem::temp_directory_path() / "opencim-test-line-statistics-setting";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "addons/lineStatisticsPlus/scripts");
    std::filesystem::create_directories(dir / "metro/ui/linepanel");
    std::ofstream(dir / "addons/lineStatisticsPlus/scripts/game.script") << "$loaded = true;";
    std::ofstream(dir / "metro/ui/linepanel/linepanel.script") << "$originalPanel = true;";
    Vfs vfs;
    vfs.mountDirectory(dir / "addons", "addons/");
    vfs.mountDirectory(dir / "metro", "metro/");
    UiEngine engine(vfs, dir / "user");
    auto& in = engine.interpreter();
    in.reader = [&](const std::string& path) { return engine.readFile(path); };
    CHECK_FALSE(RemasteredSettings{}.lineStatisticsPlus);
    const std::string path = "/addons/lineStatisticsPlus/scripts/game.script";
    const auto first = in.load(path);
    CHECK_FALSE(first->variables.contains("loaded"));
    in.call(first->get(in, "updateERA"), {Value(1980)});
    REQUIRE(engine.writeFile("userdata/settings.script", "$lineStatisticsPlus = true;", false));
    const auto enabled = in.load(path);
    CHECK(enabled->variables.contains("loaded"));
    REQUIRE(engine.writeFile("userdata/settings.script", "$lineStatisticsPlus = false;", false));
    const auto disabled = in.load(path);
    CHECK_FALSE(disabled->variables.contains("loaded"));
    CHECK(enabled->variables.contains("loaded")); // existing city remains untouched
    CHECK(in.load("/metro/ui/linepanel/linepanel.script")->variables.contains("originalPanel"));
    RemasteredSettings settings;
    settings.read("$lineStatisticsPlus = true;");
    CHECK(settings.lineStatisticsPlus);
    settings.read("$lineStatisticsPlus = false;");
    CHECK_FALSE(settings.lineStatisticsPlus);
    CHECK(in.errors().empty());
    std::filesystem::remove_all(dir);
}

TEST_CASE("a locked clock repeats the current year and can be unlocked") {
    Vfs vfs;
    UiEngine engine(vfs, std::filesystem::temp_directory_path() / "opencim-test-clock-lock");
    installClocks(engine);
    auto& in = engine.interpreter();
    const auto clock = in.evaluate("return clock(mktime(23,59,59), mkdate(31,12,2000));", "test#clock", nullptr).object();
    REQUIRE(clock);
    clock->set(in, "lockYear", Value(true));
    engine.update(2);
    CHECK(clock->get(in, "date").toInt() == dayOfDate(2000, 1, 1));
    clock->set(in, "date", Value(static_cast<std::int64_t>(dayOfDate(2000, 12, 31))));
    clock->set(in, "time", Value(86399000.0));
    engine.update(2);
    CHECK(clock->get(in, "date").toInt() == dayOfDate(2000, 1, 1));
    clock->set(in, "lockYear", Value(false));
    clock->set(in, "date", Value(static_cast<std::int64_t>(dayOfDate(2000, 12, 31))));
    clock->set(in, "time", Value(86399000.0));
    engine.update(2);
    CHECK(clock->get(in, "date").toInt() == dayOfDate(2001, 1, 1));
}

TEST_CASE("a graph keeps its newest values and scales to them") {
    Vfs vfs;
    UiEngine engine(vfs, std::filesystem::temp_directory_path() / "opencim-test-ui");
    script::Interpreter& in = engine.interpreter();
    const auto graph = std::make_shared<GraphControl>(engine);
    GraphControl& g = *graph;
    g.setRect(0, 0, 100, 100);
    Value r;
    const auto add = [&](double v) {
        g.call(in, "setArg", {Value(std::int64_t{0}), Value(v)}, r);
        g.call(in, "update", {}, r);
    };
    g.set(in, "segmentCount", Value(std::int64_t{5}));
    g.set(in, "viewOffset", Value(std::int64_t{9})); // two points stay in view
    CHECK(g.get(in, "viewOffset").toInt() == 3);
    g.set(in, "viewOffset", Value(std::int64_t{0}));
    g.set(in, "textFormat", Value("%i0"));
    for (const double v : {1.0, 2.0, 3.0, 4.0, 5.0, 10.0}) add(v);
    CHECK(g.get(in, "maxValue").toFloat() == doctest::Approx(10));

    const auto d = g.drawing();
    REQUIRE(d.lines.size() == 4); // five points, no grid
    // 80 % of the height above the last tenth: 0 at 90, 10 at 10.
    CHECK(d.lines.front().x0 == doctest::Approx(0));
    CHECK(d.lines.front().y0 == doctest::Approx(74)); // the 1 has left
    CHECK(d.lines.back().x1 == doctest::Approx(100));
    CHECK(d.lines.back().y1 == doctest::Approx(10));
    REQUIRE(d.labels.size() == 3); // zero, the maximum, the newest value
    CHECK(d.labels[0].text == "0");
    CHECK(d.labels[1].text == "10");
    CHECK(d.labels[2].right);

    g.call(in, "reset", {}, r);
    CHECK(g.drawing().lines.empty());
    CHECK(g.get(in, "maxValue").toFloat() == doctest::Approx(0));
}

TEST_CASE("graphics settings are read from the game's settings file and written back") {
    const std::string file = "// graphics\r\n$antialiasing = 2;\r\n\t$shadows = 9;\n$shadowsOfOthers = 5;\n$vsync = false;\n$language = \"fr\";\n";
    GraphicsSettings g;
    g.read(file);
    CHECK(g.antialiasing == 2);
    CHECK(g.shadows == 2); // limited
    CHECK(g.anisotropy == 8); // not there: the default
    CHECK_FALSE(g.vsync);
    CHECK(g.lightModels);

    g.shadows = 1;
    g.lightModels = false;
    g.renderScale = 75;
    g.adaptiveResolution = false;
    g.agentDistance = 250;
    const std::string written = g.writeTo(file);
    CHECK(written.find("$agentDistance = 250;") != std::string::npos);
    CHECK(written.find("$shadows = 1;\n$shadowsOfOthers = 5;") != std::string::npos);
    CHECK(written.find("$language = \"fr\";") != std::string::npos);
    CHECK(written.find("$lightModels = false;\n") != std::string::npos);
    CHECK(written.find("$adaptiveResolution = false;\n") != std::string::npos);
    CHECK(written.find("$renderScale = 75;\n") != std::string::npos);
    GraphicsSettings again;
    again.read(written);
    CHECK(again == g);
    CHECK(g.writeTo(written) == written);
}

TEST_CASE("only the expected graphics menu is extended") {
    CHECK(extendGraphicsMenu("$x = 1;") == "$x = 1;");
    const std::string menu = extendGraphicsMenu("with ($okButton = 1) {}\nfunction save() { $settings.exportVariables(\"vsync\"); }");
    CHECK(menu.find("function setLightModels") < menu.find("with ($okButton"));
    CHECK(menu.find("exportVariables(\"lightModels\"") < menu.find("exportVariables(\"vsync\""));
}

TEST_CASE("the original main menu gets a localized Ko-fi support link") {
    const std::string menu = R"(
event this.enter::["MainMenu"]() {
  $menu.createButton($strings.$menu_exit_button, "exit");
}
)";
    const std::string extended = extendMainMenuActions(menu);
    CHECK(extended.find("$menu.createButton($supportText, \"support\")") < extended.find("$menu.createButton($strings.$menu_exit_button"));
    CHECK(extended.find("Soutenez-moi") != std::string::npos);
    CHECK(extended.find("Unterstütze mich") != std::string::npos);
    CHECK(extended.find("Apóyame") != std::string::npos);
    CHECK(extended.find("Ko-fiで支援する") != std::string::npos);
    CHECK(extendMainMenuActions(extended) == extended);
    CHECK(extendMainMenuActions("not a main menu") == "not a main menu");
    const auto button = extendMainMenuScript("function buttonClick($text, $actionName) {}\nif ($icon && file_exists(\"test\")) {}");
    CHECK(button.find("https://ko-fi.com/vhsmodding") != std::string::npos);
    CHECK(button.find("new_kofi_icon()") != std::string::npos);
    CHECK(extendMainMenuScript(button) == button);
    CHECK(extendMainMenuScript("not a main menu") == "not a main menu");
    const auto texture = supportIcon();
    CHECK(texture->width == 64);
    CHECK(texture->height == 52);
    CHECK(texture->pixels.size() == 64 * 52);
}
