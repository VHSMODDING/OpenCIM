// SPDX-License-Identifier: GPL-3.0-or-later
#include "Synthetic.h"
#include "vfs/GsWriter.h"
#include "vfs/Vfs.h"

#include <doctest/doctest.h>

using namespace ocim;
using synthetic::Mount;

TEST_SUITE("archive") {

TEST_CASE("entries are listed and decompressed") {
    synthetic::TempDir dir;
    const std::string large(100000, 'x');
    const GsArchive a(dir.write("pack.gs", synthetic::archive({{"a/one.txt", "hello"}, {"empty.txt", ""}, {"large.bin", large}})));
    REQUIRE(a.entries().size() == 3);
    CHECK(a.mountPoint() == "pack/");
    CHECK(a.entries()[0].name == "a/one.txt");
    CHECK(a.read(a.entries()[0]) == Bytes{'h', 'e', 'l', 'l', 'o'});
    CHECK(a.read(a.entries()[1]).empty());
    CHECK(a.read(a.entries()[2]) == Bytes(large.begin(), large.end()));
}

TEST_CASE("an archive written as the game's writePackage reads back") {
    synthetic::TempDir dir;
    const std::string large(100000, 'y');
    const auto path = dir.write("save.gs", writeGsArchive({{"map.grid", Bytes(large.begin(), large.end())}, {"empty.txt", {}}, {"game.campaign", Bytes{'$', 'a'}}}));
    const GsArchive a(path);
    REQUIRE(a.entries().size() == 3);
    CHECK(a.mountPoint() == "save/");
    CHECK(a.read(a.entries()[0]) == Bytes(large.begin(), large.end()));
    CHECK(a.read(a.entries()[1]).empty());
    CHECK(a.entries()[2].name == "game.campaign");
    // A saved game shows as the folder the scripts read it from.
    Vfs vfs;
    vfs.mountArchive(path, "userdata/saves/save/");
    CHECK(vfs.readText("userdata/saves/save/game.campaign") == "$a");
}

TEST_CASE("mount point comes from the location chunk") {
    synthetic::TempDir dir;
    CHECK(GsArchive(dir.write("p.gs", synthetic::archive({{"f", "x"}}, Mount::Parent, "metro/"))).mountPoint() == "metro/p/");
    CHECK(GsArchive(dir.write("q.gs", synthetic::archive({{"f", "x"}}, Mount::Complete, "addons/q/"))).mountPoint() == "addons/q/");
    CHECK(GsArchive(dir.write("r.gs", synthetic::archive({{"f", "x"}}, Mount::Complete, ""))).mountPoint().empty());
}

TEST_CASE("every truncation is rejected") {
    synthetic::TempDir dir;
    const Bytes good = synthetic::archive({{"one.txt", "hello"}, {"two.txt", "world"}});
    for (std::size_t n = 0; n < good.size(); n += 3) {
        CAPTURE(n);
        const auto path = dir.write("cut.gs", Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n)));
        CHECK_THROWS_AS(GsArchive{path}, FormatError);
    }
}

TEST_CASE("any damaged byte gives an error or data, never a crash") {
    synthetic::TempDir dir;
    const Bytes good = synthetic::archive({{"one.txt", "hello hello hello"}});
    for (std::size_t i = 0; i < good.size(); ++i) {
        Bytes bad = good;
        bad[i] ^= 0xFF;
        try {
            const GsArchive a(dir.write("bad.gs", bad));
            for (const auto& e : a.entries()) (void)a.read(e);
        } catch (const FormatError&) {
        }
    }
}

TEST_CASE("paths are normalised and cannot escape") {
    CHECK(Vfs::normalise("/Metro\\Maps//Berlin.GRID") == "metro/maps/berlin.grid");
    CHECK(Vfs::normalise("./a/./b") == "a/b");
    CHECK(Vfs::normalise("a/../../etc/passwd").empty());

    synthetic::TempDir dir;
    Vfs vfs;
    vfs.mountArchive(dir.write("p.gs", synthetic::archive({{"../../evil", "x"}, {"fine", "y"}})));
    CHECK(vfs.files().size() == 1);
}

TEST_CASE("loose files and generated content reject invalid mount paths") {
    synthetic::TempDir dir;
    dir.write("value.txt", "hidden");
    Vfs vfs;
    vfs.mountDirectory(dir.path, "mods/../");
    CHECK(vfs.files().empty());
    CHECK_FALSE(vfs.exists("../different"));
    CHECK_FALSE(vfs.exists("/"));
    CHECK_THROWS_AS(vfs.mountMemory("../file", Bytes{}), FormatError);
}

TEST_CASE("content API v1 resolves overrides in filename and layer order") {
    synthetic::TempDir dir;
    const auto layer = [&](const char* path, const char* value) {
        dir.write(path, synthetic::archive({{"city/value.txt", value}}, Mount::Complete, "addons/"));
    };
    layer("data/z.gs", "last base");
    layer("data/a.gs", "first base");
    const auto check = [&](const char* expected) {
        Vfs vfs;
        vfs.mountGame(dir.path / "data", dir.path / "content");
        CHECK(vfs.readText("/Addons/City/Value.txt") == expected);
    };
    check("last base");
    layer("data/addons/b.gs", "addon");
    check("addon");
    dir.write("data/addons/city/value.txt", "loose");
    check("loose");
    layer("content/a.gs", "bundled");
    check("bundled");
    dir.write("content/city/patch.txt", "");
    dir.write("content/city/value.txt", "patch");
    check("patch");
}

TEST_CASE("the last mount wins and loose add-ons are read") {
    synthetic::TempDir dir;
    dir.write("base.gs", synthetic::archive({{"mod/value.txt", "original"}, {"mod/kept.txt", "kept"}}, Mount::Complete, "addons/"));
    dir.write("broken.gs", "not an archive");
    dir.write("addons/mod/VALUE.txt", "replaced");
    Vfs vfs;
    CHECK(vfs.mountGame(dir.path) == 1);
    CHECK(vfs.readText("addons/mod/value.txt") == "replaced");
    CHECK(vfs.readText("/ADDONS/mod/kept.txt") == "kept");
    CHECK_FALSE(vfs.exists("addons/mod/none.txt"));
    CHECK_THROWS_AS(vfs.read("addons/mod/none.txt"), FormatError);
}


TEST_CASE("add-on archives without a folder go to addons, and OpenCiM's content comes last") {
    synthetic::TempDir dir;
    dir.write("data/addons/Schwebebahn.gs", synthetic::archive({{"scripts/environment.script", "game"}, {"track.object", "x"}}));
    dir.write("data/addons/located.gs", synthetic::archive({{"a.txt", "a"}}, Mount::Parent, "addons/"));
    dir.write("content/extra.gs", synthetic::archive({{"scripts/environment.script", "mod"}}));
    dir.write("content/Schwebebahn/scripts/environment.script", "replaced");
    dir.write("content/Schwebebahn/patch.txt", "");
    dir.write("content/missing/patch.txt", "");
    dir.write("content/missing/scripts/environment.script", "must not load");
    Vfs vfs;
    CHECK(vfs.mountGame(dir.path / "data", dir.path / "content") == 3);
    CHECK(vfs.readText("addons/schwebebahn/track.object") == "x");
    CHECK(vfs.readText("addons/located/a.txt") == "a");
    CHECK(vfs.readText("addons/extra/scripts/environment.script") == "mod");
    CHECK(vfs.readText("addons/Schwebebahn/scripts/environment.script") == "replaced");
    CHECK_FALSE(vfs.exists("Schwebebahn/track.object"));
    CHECK_FALSE(vfs.exists("addons/missing/scripts/environment.script"));
}

TEST_CASE("only the top scripts of an add-on are its own") {
    CHECK(Vfs::isAddonFile("addons/tokyo/scripts/environment.script", "scripts/environment.script"));
    CHECK_FALSE(Vfs::isAddonFile("addons/metro-mainline/footbridges/scripts/environment.script", "scripts/environment.script"));
    CHECK_FALSE(Vfs::isAddonFile("addons/scripts/environment.script", "scripts/environment.script"));
    CHECK_FALSE(Vfs::isAddonFile("metro/scripts/environment.script", "scripts/environment.script"));
}

}
