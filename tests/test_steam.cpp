// SPDX-License-Identifier: GPL-3.0-or-later
#include "Synthetic.h"
#include "core/Paths.h"
#include "steam/SteamLocator.h"
#include "steam/Vdf.h"

#include <doctest/doctest.h>

#include <algorithm>

using namespace ocim;
namespace fs = std::filesystem;

namespace {

constexpr const char* kManifest = R"("AppState"
{
    "appid" "73010"
    "installdir" "Some Folder"
    "buildid" "42"
    "InstalledDepots"
    {
        "1" { "manifest" "9" }
        "2" { "manifest" "9" "dlcappid" "77" }
    }
})";

void writeArchives(const synthetic::TempDir& dir, const std::string& folder, std::initializer_list<const char*> names) {
    for (const char* n : names) dir.write(folder + "/" + n, "synthetic");
}

std::string forwardSlashes(const fs::path& p) { return p.generic_string(); }

} // namespace

TEST_SUITE("steam") {

TEST_CASE("VDF") {
    const VdfNode root = VdfNode::parse("// comment\n\"Root\" { \"Key\" \"a \\\"b\\\" c:\\\\d\" \"child\" { \"x\" \"1\" } }");
    const VdfNode* node = root.find("root");
    REQUIRE(node);
    CHECK(node->text("KEY") == "a \"b\" c:\\d");
    REQUIRE(node->find("child"));
    CHECK(node->find("child")->text("x") == "1");
    CHECK(node->text("absent").empty());
    CHECK_THROWS_AS(VdfNode::parse("\"a\" {"), FormatError);
    CHECK_THROWS_AS(VdfNode::parse("\"a"), FormatError);
    CHECK_THROWS_AS(VdfNode::parse(std::string(100000, '{')), FormatError);
}

TEST_CASE("the game is found in a secondary library") {
    synthetic::TempDir dir;
    const std::string data = "library/steamapps/common/Some Folder/Game.app/Contents/MacOS";
    writeArchives(dir, data, {"data.gs", "location-data.gs", "maps.gs", "metro.gs", "music.gs", "objects.gs", "sounds.gs"});
    dir.write("library/steamapps/appmanifest_73010.acf", kManifest);
    const std::string library = forwardSlashes(dir.path / "library");
    dir.write("steam/steamapps/libraryfolders.vdf", "\"libraryfolders\" { \"contentstatsid\" \"5\" \"1\" { \"path\" \"" + library + "\" } }");

    const auto libraries = steamLibraries(dir.path / "steam");
    REQUIRE(libraries.size() == 2);
    const auto game = findInLibrary(libraries[1]);
    REQUIRE(game);
    CHECK(fs::equivalent(game->dataDir, dir.path / data));
    CHECK(game->buildId == "42");
    CHECK(game->dlcAppIds == std::vector<unsigned>{77});
    CHECK(validate(*game).ok());
    CHECK_FALSE(findInLibrary(libraries[0]));
}

TEST_CASE("the older library list is understood") {
    synthetic::TempDir dir;
    fs::create_directories(dir.path / "old");
    dir.write("steam/steamapps/libraryfolders.vdf", "\"LibraryFolders\" { \"1\" \"" + forwardSlashes(dir.path / "old") + "\" }");
    CHECK(steamLibraries(dir.path / "steam").size() == 2);
}

TEST_CASE("a manifest cannot point outside the library") {
    synthetic::TempDir dir;
    writeArchives(dir, "outside", {"metro.gs"});
    fs::create_directories(dir.path / "lib/steamapps/common");
    for (const char* name : {"../../../outside", "..", ""}) {
        dir.write("lib/steamapps/appmanifest_73010.acf", "\"AppState\" { \"installdir\" \"" + std::string(name) + "\" }");
        CHECK_FALSE(findInLibrary(dir.path / "lib"));
    }
}

TEST_CASE("missing archives are reported, wrong folders refused") {
    synthetic::TempDir dir;
    CHECK_FALSE(inspectFolder(dir.path));
    CHECK_FALSE(inspectFolder(dir.path / "does-not-exist"));
    writeArchives(dir, ".", {"metro.gs", "data.gs"});
    const auto game = inspectFolder(dir.path);
    REQUIRE(game);
    const auto report = validate(*game);
    CHECK_FALSE(report.ok());
    CHECK(report.missing.size() == 5);
    CHECK(std::find(report.missing.begin(), report.missing.end(), "maps.gs") != report.missing.end());
}

}
