// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/WindowMask.h"
#include "Synthetic.h"
#include "formats/Bmp.h"
#include "formats/Dds.h"
#include "formats/GridMap.h"
#include "formats/Timeline.h"
#include "formats/PassengerCodec.h"
#include "formats/Material.h"
#include "formats/ObjectMesh.h"
#include "formats/Skeleton.h"
#include "game/WalkCycle.h"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>

using namespace ocim;
using synthetic::Writer;

namespace {

/// Feeds every prefix and every single-byte corruption to a parser.
template <class Parser>
void abuse(const Bytes& good, Parser parse) {
    const auto attempt = [&](const Bytes& b) {
        try {
            parse(b);
        } catch (const FormatError&) {
        }
    };
    for (std::size_t n = 0; n < good.size(); ++n) attempt(Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n)));
    for (std::size_t i = 0; i < good.size(); ++i) {
        Bytes bad = good;
        bad[i] ^= 0xFF;
        attempt(bad);
    }
}

} // namespace

TEST_SUITE("formats") {

TEST_CASE("reader is little-endian and bounds-checked") {
    const Bytes b{1, 2, 3, 4, 0xFF, 0xFF};
    ByteReader r(b);
    CHECK(r.u32() == 0x04030201u);
    CHECK(r.i16() == -1);
    CHECK(r.atEnd());
    CHECK_THROWS_AS(r.u8(), FormatError);
}

TEST_CASE("object") {
    const ObjectMesh o = ObjectMesh::parse(synthetic::object());
    CHECK(o.name == "shape");
    REQUIRE(o.mesh.vertices.size() == 3);
    CHECK(o.mesh.vertices[2].position.y == 4);
    CHECK(o.mesh.vertices[1].uv.y == 0.5f);
    CHECK(o.mesh.hasUv2);
    CHECK(o.mesh.vertices[2].uv2.x == 1);
    CHECK(o.mesh.indices == std::vector<std::uint32_t>{0, 1, 2});
    REQUIRE(o.mesh.subMeshes.size() == 1);
    CHECK(o.mesh.subMeshes[0].material == "paint");
    CHECK(o.mesh.subMeshes[0].indexCount == 3);
    CHECK(o.secondary.vertices.empty());
    REQUIRE(o.nodes.size() == 1);
    CHECK(o.nodes[0].name == "s-1");
    CHECK(o.nodes[0].position.z == 3);
    CHECK(o.boundsMin.x == -1);
    CHECK(o.boundsMax.x == 2);
    CHECK_THROWS_AS(ObjectMesh::parse(synthetic::object(3)), FormatError); // index out of range
    abuse(synthetic::object(), ObjectMesh::parse);
}

TEST_CASE("material alpha modes and flags") {
    CHECK(Material::parse(synthetic::material(0, false)).alpha == Material::Alpha::None);
    CHECK(Material::parse(synthetic::material(1, false)).alpha == Material::Alpha::Test);
    CHECK(Material::parse(synthetic::material(8, true)).alpha == Material::Alpha::Test);
    CHECK(Material::parse(synthetic::material(8, false)).alpha == Material::Alpha::Blend);
    const Material m = Material::parse(synthetic::material(0, false, 0x600));
    CHECK(m.name == "paint");
    CHECK(m.diffuse == "paint.dds");
    CHECK(m.normal == "paint_n.dds");
    CHECK(m.specular.empty());
    CHECK(m.opacity == 1);
    CHECK(m.swapUv());
    CHECK(m.decal());
    abuse(synthetic::material(8, true), Material::parse);
}

TEST_CASE("palette tinting preserves binary cutouts but keeps continuous paint masks opaque") {
    const Material cutout = Material::parse(synthetic::material(1, false));
    CHECK(cutout.cutsOut());
    CHECK_FALSE(cutout.cutsOut(true, false)); // continuous alpha is paint
    CHECK(cutout.cutsOut(true, true));        // binary holes survive a palette
    const Material marked = Material::parse(synthetic::material(8, true));
    CHECK(marked.cutsOut(true, true));
    CHECK_FALSE(Material::parse(synthetic::material(0, false)).cutsOut(true, true));
    CHECK_FALSE(Material::parse(synthetic::material(8, false)).cutsOut(false, true));
}

TEST_CASE("grid") {
    const Bytes data = synthetic::grid(4, 3, {"house", "tree"}, {{0, 3, 1, 2, -300}, {1, 0, 3, 1, 512, 1, 2}}, 768, 0x2F09);
    const GridMap g = GridMap::parse(data);
    CHECK(g.width == 4);
    CHECK(g.depth == 3);
    CHECK(g.cellSize == 3);
    CHECK(g.names == std::vector<std::string>{"house", "tree"});
    CHECK(g.labels == std::vector<std::string>{"Elm", "Oak Road"});
    CHECK(g.cell(3, 2).height == 768);
    CHECK(g.cell(0, 0).water());
    CHECK(g.cell(0, 0).coverMask() == 15);
    CHECK(g.cell(0, 0).yard());
    CHECK(g.cell(0, 0).surface() == 1);
    REQUIRE(g.items.size() == 2);
    CHECK(g.items[0].rotation == 3);
    CHECK(g.items[0].height == -300);
    CHECK(g.items[1].name == 1);
    CHECK(g.items[1].parent == 1);
    CHECK(g.items[1].textureVariation() == 2);
    CHECK_THROWS_AS(GridMap::parse(synthetic::grid(2, 2, {"a"}, {{1, 0, 0, 0}})), FormatError);            // unknown name
    CHECK_THROWS_AS(GridMap::parse(synthetic::grid(2, 2, {"a"}, {{0, 0, 0, 0, 512, 1}})), FormatError);    // own parent
    abuse(data, GridMap::parse);
}

TEST_CASE("native walking routes decode repeats and retain a partially consumed run") {
    const auto sample = [](std::uint32_t count, std::uint32_t cursor) {
        GridMap map; map.width = map.depth = 32; map.cells.resize(1024);
        for (auto& cell : map.cells) cell.height = 512;
        const auto base = map.write();
        Writer route; route.u32(count).u32(5).f32(0).u32(cursor).u32(0).u32(0x000281a0);
        Writer record;
        record.u16(0).u16(0).zeros(32).u32(12).u32(512).u32(12);
        record.floats({-40,6,-40,1,0,0,0}).u32(1).chunk(0x07030100,route);
        Writer table; table.u32(1).u32(1).chunk(0x07050100,Writer().text("cow").u8(0)).chunk(0x07050200,record);
        Writer body; body.data.assign(base.begin()+8,base.end()); body.chunk(0x07050000,table);
        return Writer().chunk(0x07000000,body).data;
    };
    // Codes 0,10,1,8,2: east, repeat east three times, south,
    // repeat south once, west. Cursor 15 leaves one east repeat.
    const auto data=sample(7,15);
    const auto map=GridMap::parse(data);
    REQUIRE(map.nativeWalkers.size()==1);
    const auto& route=map.nativeWalkers.front().route;
    REQUIRE(route.size()==5);
    CHECK(route.back().x==doctest::Approx(9.375));
    CHECK(route.back().z==doctest::Approx(9.375));
    CHECK(route.front().x==doctest::Approx(9.375));
    CHECK(route.front().z==doctest::Approx(10.875));
    CHECK(route.front().y==6);
    CHECK_THROWS_AS(GridMap::parse(sample(8,15)),FormatError);
    CHECK_THROWS_AS(GridMap::parse(sample(7,9)),FormatError);
    CHECK_THROWS_AS(GridMap::parse(sample(7,41)),FormatError);
    abuse(data,GridMap::parse);
}

TEST_CASE("animal poses survive map serialization and reject invalid coordinates") {
    GridMap map;
    map.width = map.depth = 2;
    map.cells.resize(4);
    CHECK_FALSE(GridMap::parse(map.write()).animals.has_value());
    map.animals.emplace();
    REQUIRE(GridMap::parse(map.write()).animals.has_value());
    map.animals->push_back({"seagull", {12.5f, 53.75f, -32.25f}, -1.25f});
    const auto restored = GridMap::parse(map.write());
    REQUIRE(restored.animals);
    REQUIRE(restored.animals->size() == 1);
    CHECK(restored.animals->front().model == "seagull");
    CHECK(restored.animals->front().position.y == 53.75f);
    CHECK(restored.animals->front().yaw == -1.25f);
    map.animals->front().route = {{14,53.75f,-30},{13,53.75f,-31}};
    const auto routed = GridMap::parse(map.write());
    REQUIRE(routed.animals->front().route.size() == 2);
    CHECK(routed.animals->front().route.back().x == 13);
    map.animals->front().route.front().y = std::numeric_limits<float>::quiet_NaN();
    CHECK_THROWS_AS(GridMap::parse(map.write()), FormatError);
    map.animals->front().route.clear();
    map.animals->front().position.x = std::numeric_limits<float>::quiet_NaN();
    CHECK_THROWS_AS(GridMap::parse(map.write()), FormatError);
    map.animals->front().position.x = 12.5f;
    map.animals->front().pause = -1;
    CHECK_THROWS_AS(GridMap::parse(map.write()), FormatError);
    map.animals->front().pause = 0;
    map.animals->front().random = 0;
    CHECK_THROWS_AS(GridMap::parse(map.write()), FormatError);
    map.animals.reset();
    const auto base = map.write();
    Writer legacyPose;
    legacyPose.u32(1).u32(1).u32(3).text("cow").floats({1, 6, 2, 0.5f});
    Writer body;
    body.data.assign(base.begin() + 8, base.end());
    body.chunk(0x4f43570c, legacyPose);
    const auto legacy = GridMap::parse(Writer().chunk(0x07000000, body).data);
    REQUIRE(legacy.animals);
    REQUIRE(legacy.animals->size() == 1);
    CHECK_FALSE(legacy.animals->front().runtime);
    CHECK(legacy.animals->front().model == "cow");
    CHECK(legacy.animals->front().position.y == 6);
}

TEST_CASE("a map written by OpenCiM reads back") {
    GridMap map;
    map.width = 3;
    map.depth = 2;
    map.cells.resize(6);
    map.cells[4] = {-302, 0x2000};
    map.names = {"road", "rails", "stop_tram01_small", "tram01"};
    GridMap::Item road;
    road.x = 1;
    road.height = 512;
    GridMap::Item rails = road;
    rails.name = 1;
    rails.parent = 1;
    rails.rotation = 3;
    rails.flags = GridMap::Item::kPart | 2;
    GridMap::Item stop = road;
    stop.name = 2;
    stop.z = 1;
    map.items = {road, rails, stop};
    map.labels = {"", "", "Dam"};
    GridMap::SavedLine line;
    line.type = 1;
    line.active = true;
    line.ticket = 380;
    line.stops = {2, 2};
    line.vehicles.push_back({1, {"tram01", "tram01"}, 0.6f, 1200});
    VehicleHistory history;
    history.condition = 0.37125f; history.metres = 16777217.125;
    history.monthStart = 16777000.25; history.worn = 12345.125;
    history.upkeep = 73; history.breakdowns = 9; history.carried = 54321;
    history.earned = -1234567890123LL; history.earnedLastMonth = 9876543210123LL;
    line.vehicles.back().history = history;
    map.lines = {line};

    const GridMap back = GridMap::parse(map.write());
    CHECK(back.width == 3);
    CHECK(back.cells[4].height == -302);
    CHECK(back.cells[4].water());
    CHECK(back.names == map.names);
    REQUIRE(back.items.size() == 3);
    CHECK(back.items[1].rotation == 3);
    CHECK(back.items[1].parent == 1);
    CHECK(back.items[1].part());
    CHECK(back.items[1].textureVariation() == 2);
    CHECK(back.items[2].z == 1);
    CHECK(back.labels == map.labels);
    REQUIRE(back.lines.size() == 1);
    CHECK(back.lines[0].type == 1);
    CHECK(back.lines[0].active);
    CHECK(back.lines[0].ticket == 380);
    CHECK(back.lines[0].stops == line.stops);
    REQUIRE(back.lines[0].vehicles.size() == 1);
    CHECK(back.lines[0].vehicles[0].lastStop == 1);
    CHECK(back.lines[0].vehicles[0].units == line.vehicles[0].units);
    CHECK(back.lines[0].vehicles[0].distance == 1200);
    REQUIRE(back.lines[0].vehicles[0].history);
    const auto& h = *back.lines[0].vehicles[0].history;
    CHECK(h.condition == history.condition); CHECK(h.metres == history.metres);
    CHECK(h.monthStart == history.monthStart); CHECK(h.worn == history.worn);
    CHECK(h.upkeep == 73); CHECK(h.breakdowns == 9); CHECK(h.carried == 54321);
    CHECK(h.earned == history.earned); CHECK(h.earnedLastMonth == history.earnedLastMonth);
    map.lines[0].vehicles[0].history->condition = std::numeric_limits<float>::quiet_NaN();
    CHECK_THROWS_AS(GridMap::parse(map.write()), FormatError);
    map.lines[0].vehicles[0].history.reset();
    const auto legacy = GridMap::parse(map.write());
    CHECK_FALSE(legacy.lines[0].vehicles[0].history);
    VehicleMotion motion;
    motion.path.resize(1); motion.route.resize(1); motion.planned=1;
    motion.s=3.25f; motion.speed=7.5f; motion.reversed=true; motion.timer=12.5f;
    map.lines[0].vehicles[0].motion=motion;
    const auto travelling=GridMap::parse(map.write());
    REQUIRE(travelling.lines[0].vehicles[0].motion);
    CHECK(travelling.lines[0].vehicles[0].motion->s==3.25f);
    CHECK(travelling.lines[0].vehicles[0].motion->speed==7.5f);
    CHECK(travelling.lines[0].vehicles[0].motion->reversed);
    CHECK(travelling.lines[0].vehicles[0].motion->timer==12.5f);
    map.lines[0].vehicles[0].motion->at=1;
    CHECK_THROWS_AS(GridMap::parse(map.write()), FormatError);
    CHECK(legacy.lines[0].vehicles[0].distance == 1200);
}

TEST_CASE("accidents under way survive saving, and invalid ones are refused") {
    GridMap map = GridMap::parse(synthetic::grid(1, 1, {}, {}));
    CHECK_FALSE(GridMap::parse(map.write()).accidents);
    GridMap::SavedLine line;
    line.vehicles.emplace_back();
    line.vehicles[0].units = {"bus"};
    VehicleMotion motion;
    motion.path.resize(1); motion.route.resize(1); motion.planned = 1;
    motion.crashed = true;
    motion.aside = 0.5f; motion.asideRear = -0.25f;
    motion.slide = {1, 0, 2}; motion.slideWay = {0, 0, 1};
    line.vehicles[0].motion = motion;
    map.lines = {line};
    using Saved = SavedAccidents;
    Saved state;
    state.next = 8;
    state.random = 0x123456789abcdefull;
    state.trafficRandom = 42;
    Saved::Accident accident;
    accident.id = 7;
    accident.position = {10, 1, 20};
    accident.segment[2] = 4;
    accident.halt = 3; accident.age = 55; accident.cleared = true;
    accident.wrecks = {{Saved::Vehicle::Driver, 12, 0}, {Saved::Vehicle::Line, 0, 0}};
    accident.units.push_back({9, 77, 5, 2, 1.5f, 8});
    state.accidents.push_back(accident);
    state.debris = {{{1, 2, 3}, 40, 77, 7}, {{4, 5, 6}, 20, Saved::kNone, 3}};
    state.crashes.push_back({{Saved::Vehicle::Driver, 3, 0}, 11, {{Saved::Vehicle::Service, 77, 0}}});
    state.rests.push_back({{Saved::Vehicle::Driver, 4, 0}, {7, 8, 9}});
    map.accidents = state;
    const GridMap back = GridMap::parse(map.write());
    REQUIRE(back.accidents);
    const Saved& b = *back.accidents;
    CHECK(b.next == 8); CHECK(b.random == state.random); CHECK(b.trafficRandom == 42);
    REQUIRE(b.accidents.size() == 1);
    CHECK(b.accidents[0].segment == accident.segment);
    CHECK(b.accidents[0].age == 55); CHECK(b.accidents[0].cleared);
    REQUIRE(b.accidents[0].wrecks.size() == 2);
    CHECK(b.accidents[0].wrecks[1].kind == Saved::Vehicle::Line);
    REQUIRE(b.accidents[0].units.size() == 1);
    CHECK(b.accidents[0].units[0].car == 77); CHECK(b.accidents[0].units[0].phase == 2); CHECK(b.accidents[0].units[0].work == 8);
    REQUIRE(b.debris.size() == 2);
    CHECK(b.debris[0].accident == 7);
    CHECK(b.debris[1].accident == 0); // of an accident that is not there: its time clears it
    REQUIRE(b.crashes.size() == 1); CHECK(b.crashes[0].wrecks.size() == 1);
    REQUIRE(b.rests.size() == 1); CHECK(b.rests[0].position.z == 9);
    REQUIRE(back.lines[0].vehicles[0].motion);
    const VehicleMotion& m = *back.lines[0].vehicles[0].motion;
    CHECK(m.crashed); CHECK_FALSE(m.reckless);
    CHECK(m.aside == 0.5f); CHECK(m.asideRear == -0.25f);
    CHECK(m.slide == motion.slide); CHECK(m.slideWay == motion.slideWay);
    const auto refused = [&](auto change) {
        GridMap bad = map;
        change(bad);
        CHECK_THROWS_AS(GridMap::parse(bad.write()), FormatError);
    };
    refused([](GridMap& g) { g.accidents->accidents[0].id = 8; }); // not given yet
    refused([](GridMap& g) { g.accidents->accidents[0].units[0].phase = 9; });
    refused([](GridMap& g) { g.accidents->accidents[0].wrecks[0].kind = 5; });
    refused([](GridMap& g) { g.accidents->debris[0].left = std::numeric_limits<float>::quiet_NaN(); });
    refused([](GridMap& g) { g.lines[0].vehicles[0].motion->slide[1] = std::numeric_limits<float>::infinity(); });
}

TEST_CASE("line operating hours survive saving, with old maps defaulting to 24 hours") {
    GridMap map = GridMap::parse(synthetic::grid(1, 1, {}, {}));
    GridMap::SavedLine line;
    map.lines = {line};
    auto back = GridMap::parse(map.write());
    REQUIRE(back.lines.size() == 1);
    CHECK(back.lines[0].serviceStart == back.lines[0].serviceEnd);
    map.lines[0].serviceStart = 300;
    map.lines[0].serviceEnd = 180;
    back = GridMap::parse(map.write());
    CHECK(back.lines[0].serviceStart == 300);
    CHECK(back.lines[0].serviceEnd == 180);
}

TEST_CASE("the population is read from a saved map") {
    CHECK(GridMap::parse(synthetic::grid(1, 1, {}, {})).citizens == 0);
    Bytes data = synthetic::grid(1, 1, {}, {});
    Writer w;
    w.chunk(0x07070000, Writer().u32(1234).zeros(28));
    data.insert(data.end(), w.data.begin(), w.data.end());
    const std::uint32_t size = static_cast<std::uint32_t>(data.size()) - 8;
    for (std::size_t i = 0; i < 4; ++i) data[4 + i] = static_cast<std::uint8_t>(size >> (8 * i));
    CHECK(GridMap::parse(data).citizens == 1234);
}

TEST_CASE("the lines are read from a saved map") {
    const auto saved = [](std::uint32_t item, std::uint32_t name) {
        Writer stops, line, w;
        for (const std::uint32_t i : {2u, item}) stops.chunk(0x07060220, Writer().u32(i).zeros(16));
        line.f32(40).u32(0).f32(0.3f).u32(1).u32(2).f32(60).f32(380).u32(7).u32(1).raw(stops.data);
        line.chunk(0x07060210, Writer().u32(9).u32(2).zeros(40).u32(2).u32(0).u32(3).u32(1).u32(0x10000 | name));
        w.chunk(0x07060000, Writer().u32(3).u32(1).u32(1).u32(2).chunk(0x07060100, Writer().text(std::string_view("a\0bus\0cart\0", 11)).zeros(1)).chunk(0x07060200, line));
        Bytes data = synthetic::grid(2, 2, {"stop"}, {{0, 0, 0, 0}, {0, 0, 1, 0}, {0, 0, 1, 1}});
        data.insert(data.end(), w.data.begin(), w.data.end());
        const std::uint32_t size = static_cast<std::uint32_t>(data.size()) - 8;
        for (std::size_t i = 0; i < 4; ++i) data[4 + i] = static_cast<std::uint8_t>(size >> (8 * i));
        return data;
    };
    const GridMap g = GridMap::parse(saved(3, 2));
    REQUIRE(g.lines.size() == 1);
    CHECK(g.lines[0].type == 0);
    CHECK(g.lines[0].active);
    CHECK(g.lines[0].stops == std::vector<std::uint32_t>{1, 2});
    REQUIRE(g.lines[0].vehicles.size() == 1);
    CHECK(g.lines[0].vehicles[0].lastStop == 1);
    CHECK(g.lines[0].vehicles[0].units == std::vector<std::string>{"bus", "cart"});
    CHECK_THROWS_AS(GridMap::parse(saved(4, 2)), FormatError); // unknown item
    CHECK_THROWS_AS(GridMap::parse(saved(3, 3)), FormatError); // unknown vehicle
    abuse(saved(3, 2), GridMap::parse);
}

TEST_CASE("skeleton and animation") {
    // A quarter turn about y. Files hold the conjugate rotation.
    const float q = std::sqrt(0.5f);
    const auto bone = [](const char* name, std::uint32_t parent, std::initializer_list<float> pose) {
        return Writer().fixed(name, 32).u32(parent).floats(pose);
    };
    Writer body;
    body.fixed("figure", 32).u32(2);
    body.chunk(0x02201000, bone("root", 0xFFFFFFFF, {0, 1, 0, 1, 1, 1, 0, -q, 0, q}));
    body.chunk(0x02201000, bone("arm", 0, {0, 0, 2, 1, 1, 1, 0, 0, 0, 1}));
    const Bytes data = Writer().chunk(0x02200000, body).data;
    const Skeleton s = Skeleton::parse(data);
    REQUIRE(s.bones.size() == 2);
    CHECK(s.bones[1].parent == 0);
    const auto world = s.worldMatrices({s.bones[0].rest, s.bones[1].rest});
    const Vec3 tip = world[1].point({0, 0, 0}); // 2 m along z, turned to x
    CHECK(tip.x == doctest::Approx(2));
    CHECK(tip.y == doctest::Approx(1));
    CHECK(tip.z == doctest::Approx(0));
    abuse(data, Skeleton::parse);

    const auto key = [](float x) { return Writer().floats({x, 0, 0, 1, 1, 1, 0, 0, 0, 1}); };
    Writer track;
    track.fixed("arm", 32).u32(3).chunk(0x02301010, key(0)).chunk(0x02301010, key(4)).chunk(0x02301010, key(0));
    const Bytes walk = Writer().chunk(0x02300000, Writer().fixed("walk", 32).u32(1).f32(2).chunk(0x02301000, track)).data;
    const Animation a = Animation::parse(walk);
    CHECK(a.duration == 2);
    const auto poses = a.sample(s, 0.5f);
    CHECK(poses[1].position.x == doctest::Approx(2));
    CHECK(poses[0].position.y == doctest::Approx(1)); // no track: rest pose
    abuse(walk, Animation::parse);
}

TEST_CASE("a cropped walk uses a duration and keeps its complete loop above ground") {
    synthetic::TempDir dir;
    Writer vertices;
    vertices.u32(1).floats({0, -0.03f, 0, 0, 1, 0}).u32(0xFFFFFFFF).floats({0, 0});
    vertices.chunk(0x02011100, Writer().u32(4).u32(0).f32(1).u32(0).f32(0).u32(0).f32(0).u32(0).f32(0));
    dir.write("person.object", Writer().chunk(0x02000000, Writer().fixed("person", 32).zeros(28)
        .chunk(0x02010000, Writer().chunk(0x02011000, vertices))).data);
    dir.write("person.skeleton", Writer().chunk(0x02200000, Writer().fixed("person", 32).u32(1)
        .chunk(0x02201000, Writer().fixed("root", 32).u32(0xFFFFFFFF).floats({0, 0, 0, 1, 1, 1, 0, 0, 0, 1}))).data);
    Writer track;
    track.fixed("root", 32).u32(5);
    for (float x : {0.0f, 5.0f, 0.0f, 5.0f, 0.0f})
        track.chunk(0x02301010, Writer().floats({x, 0, 0, 1, 1, 1, 0, 0, 0, 1}));
    dir.write("person.animation", Writer().chunk(0x02300000, Writer().fixed("walk", 32).u32(1).f32(4)
        .chunk(0x02301000, track)).data);
    dir.write("person.script", "this.loadSkeleton(\"person.skeleton\"); this.loadAnimation(\"walk\", \"person.animation\", 0); this.cropAnimation(\"walk\", 1, 2);");
    Vfs vfs;
    vfs.mountDirectory(dir.path);
    const WalkCycle dense = WalkCycle::load(vfs, "person.object", "walk", 25);
    REQUIRE(dense.frames.size() == 50);
    CHECK(dense.seconds == doctest::Approx(2));
    CHECK(dense.frames.front()[0].position.x == doctest::Approx(5));
    CHECK(dense.frames[25][0].position.x == doctest::Approx(0));
    const WalkCycle cycle = WalkCycle::load(vfs, "person.object");
    REQUIRE(cycle.frames.size() == WalkCycle::kFrames);
    CHECK(cycle.seconds == doctest::Approx(2));
    CHECK(cycle.frames.front()[0].position.x == doctest::Approx(5));
    CHECK(cycle.frames[WalkCycle::kFrames / 2][0].position.x == doctest::Approx(0));
    for (const auto& frame : cycle.frames) {
        CHECK(frame[0].position.y >= 0);
        CHECK(frame[0].position.x <= cycle.mesh.boundsMax.x);
    }
}

TEST_CASE("DDS") {
    SUBCASE("DXT1 with mips") {
        // Red and blue end points; row 0 uses the four palette entries.
        const Bytes data = synthetic::ddsHeader(4, 4, 3, "DXT1").u16(0xF800).u16(0x001F).u32(0xE4).zeros(16).data;
        const DdsImage img = DdsImage::parse(data);
        CHECK(img.levels.size() == 3);
        const Bytes px = img.toRgba();
        CHECK(Bytes(px.begin(), px.begin() + 16) == Bytes{255, 0, 0, 255, 0, 0, 255, 255, 170, 0, 85, 255, 85, 0, 170, 255});
        CHECK(img.toRgba(2).size() == 4);
        abuse(data, [](ByteView b) { (void)DdsImage::parse(b).toRgba(); });
    }
    SUBCASE("DXT1 transparent entry") {
        const Bytes px = DdsImage::parse(synthetic::ddsHeader(4, 4, 1, "DXT1").u16(0).u16(0xFFFF).u32(3).data).toRgba();
        CHECK(px[3] == 0);
        CHECK(px[7] == 255);
    }
    SUBCASE("DXT5 alpha") {
        const Bytes px = DdsImage::parse(synthetic::ddsHeader(4, 4, 1, "DXT5").u8(200).u8(60).u8(1).zeros(5).u16(0xFFFF).zeros(6).data).toRgba();
        CHECK(px[3] == 60);
        CHECK(px[7] == 200);
        CHECK(px[0] == 255);
    }
    SUBCASE("uncompressed") {
        const Bytes px = DdsImage::parse(synthetic::ddsHeader(1, 1, 1, "", 32).u32(0x80FF4020).data).toRgba();
        CHECK(px == Bytes{0xFF, 0x40, 0x20, 0x80});
    }
    CHECK_THROWS_AS(DdsImage::parse(synthetic::ddsHeader(4, 4, 1, "ABCD").zeros(16).data), FormatError);
}

TEST_CASE("BMP rows are padded and stored bottom up") {
    const BmpImage img = BmpImage::parse(synthetic::bmp24(1, 2, {0x112233, 0x445566}));
    CHECK(img.rgba == Bytes{0x44, 0x55, 0x66, 255, 0x11, 0x22, 0x33, 255});
    const BmpImage flipped = BmpImage::parse(synthetic::bmp24(1, -2, {0x112233, 0x445566}));
    CHECK(flipped.rgba[0] == 0x11);
    abuse(synthetic::bmp24(2, 2, {1, 2, 3, 4}), BmpImage::parse);
}

}

TEST_CASE("station window corners soften without erasing thin mullions") {
    Bytes mask(7 * 7 * 4, 0);
    const auto pixel = [](int x, int y) { return (y * 7 + x) * 4; };
    for (int y = 1; y < 6; ++y) for (int x = 1; x < 6; ++x) {
        if (x == 3 || (x == 1 && y == 1)) continue;
        mask[pixel(x, y)] = 255;
        mask[pixel(x, y) + 2] = 128;
    }
    smoothStationWindows(mask, 7, 7);
    CHECK(mask[pixel(1, 1)] == 64);
    CHECK(mask[pixel(1, 1) + 2] == 32);
    CHECK(mask[pixel(1, 3)] == 255);
    CHECK(mask[pixel(3, 3)] == 0);
    CHECK(mask[pixel(0, 3)] == 0);
}

TEST_CASE("grain fallback preserves authored window interiors") {
    constexpr unsigned w = 32, h = 32;
    Bytes rgba(w * h * 4, 100); // grey facade causes the grain fallback
    for (unsigned y = 10; y < 20; ++y) for (unsigned x = 10; x < 16; ++x) {
        const auto p = (y * w + x) * 4;
        rgba[p] = rgba[p + 1] = rgba[p + 2] = 220;
    }
    const auto mask = buildingWindowCandidates(rgba, w, h);
    CHECK(mask.grains);
    CHECK(mask.attenuatesDiffuse(0));
    for (unsigned y = 10; y < 20; ++y) for (unsigned x = 10; x < 16; ++x) {
        CHECK(mask.coverage[y * w + x] != 0);
        CHECK(mask.crisp[y * w + x] != 0);
        CHECK_FALSE(mask.attenuatesDiffuse(y * w + x));
    }
    const auto dark = buildingWindowCandidates(Bytes(w * h * 4, 0), w, h);
    CHECK_FALSE(dark.grains);
    CHECK(std::count(dark.coverage.begin(), dark.coverage.end(), 1) == 0);
}

TEST_CASE("DXT3 explicit alpha and opaque colour interpolation") {
    const auto image = DdsImage::parse(synthetic::ddsHeader(4, 4, 1, "DXT3")
        .u8(0xF0).zeros(7).u16(0).u16(0xFFFF).u32(0xFFFFFFFF).data);
    const auto px = image.toRgba();
    CHECK(px[3] == 0);
    CHECK(px[7] == 255);
    CHECK(px[0] == 170);
    CHECK(px[1] == 170);
    CHECK(px[2] == 170);
}

TEST_CASE("citizen identities survive map serialization and reject invalid references") {
    GridMap map; map.width=map.depth=1; map.cells.resize(1);
    map.names={"house"}; map.items.resize(2);
    map.citizenIdentities={{0,1,6,7},{1,0xffffffffu,0,0}};
    const auto loaded=GridMap::parse(map.write());
    REQUIRE(loaded.citizenIdentities.size()==2);
    CHECK(loaded.citizens==2);
    CHECK(loaded.citizenIdentities[0].home==0);
    CHECK(loaded.citizenIdentities[0].work==1);
    CHECK(loaded.citizenIdentities[0].kind==6);
    CHECK(loaded.citizenIdentities[0].duty==7);
    CHECK(loaded.citizenIdentities[0].identifier==0xffffffffu);
    map.citizenIdentities[0].identifier=1073000123;
    map.citizenIdentities[1].identifier=1234;
    const auto identified=GridMap::parse(map.write());
    CHECK(identified.citizenIdentities[0].identifier==1073000123);
    CHECK(identified.citizenIdentities[1].identifier==1234);
    map.citizenIdentities[1].identifier=1073000123;
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
    map.citizenIdentities[1].identifier=1234;
    map.citizenIdentities[0].home=2;
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
    map.citizenIdentities[0].home=0; map.citizenIdentities[0].kind=7;
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
    map.citizenIdentities.clear();
    CHECK(GridMap::parse(map.write()).citizenIdentities.empty());
}

TEST_CASE("saved passengers retain queues fares and transfers and reject duplicate identities") {
    GridMap map; map.width=map.depth=1; map.cells.resize(1);
    map.names={"house","tram"}; map.items.resize(2);
    map.citizenIdentities={{0,1,1,0},{1,0,2,0}};
    GridMap::SavedLine line; line.type=1; line.active=true; line.stops={0,1};
    line.vehicles.push_back({0,{"tram"},1,0}); map.lines={line};
    SavedPassenger waiting; waiting.ride={0,0,1,100,1,0,0,{0,0,0,0,0,0,0,0}};
    waiting.line=0; waiting.stop=0; waiting.destination=1; waiting.kind=1;
    waiting.since=137.25f; waiting.paid=waiting.restPaid=2; waiting.rest={{0,1,0}};
    auto aboard=waiting; aboard.ride.citizen=1; aboard.kind=2; aboard.vehicle=0; aboard.stop=0xffffffffu;
    map.passengers={waiting,aboard};
    const auto loaded=GridMap::parse(map.write());
    REQUIRE(loaded.passengers.size()==2);
    CHECK(loaded.passengers[0].since==137.25f);
    CHECK(loaded.passengers[0].paid==2); CHECK(loaded.passengers[0].restPaid==2);
    REQUIRE(loaded.passengers[0].rest.size()==1); CHECK(loaded.passengers[0].rest[0].to==0);
    CHECK(loaded.passengers[1].vehicle==0);
    map.passengers[1].ride.citizen=0;
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
    map.passengers[1]=aboard; map.passengers[0].rest[0].to=99;
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
    map.passengers[0]=waiting; map.passengers[0].since=std::numeric_limits<float>::quiet_NaN();
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
}

TEST_CASE("passenger transition codec preserves walks and reads version one") {
    SavedPassenger p; p.ride={0,0,1,100,0,0,0,{}};
    p.line=0xffffffffu; p.pendingArrival=true; p.stop=p.destination=0;
    p.arrivalHeld=true; p.arrivalDelay=2.5f; p.arrivalFrom=std::array<float,3>{1,2,3};
    SavedPassenger::Walk walk; walk.points={{{0,0,0}},{{2,0,0}}};
    walk.walked=0.5f; walk.length=2; walk.speed=1.4f; walk.delay=0.25f;
    p.walks.push_back(walk);
    Writer current; writePassenger(current,p);
    ByteReader reader(current.data); const auto loaded=readPassenger(reader,2);
    CHECK(loaded.pendingArrival); CHECK(loaded.arrivalDelay==2.5f);
    CHECK(loaded.arrivalFrom==p.arrivalFrom);
    REQUIRE(loaded.walks.size()==1);
    CHECK(loaded.walks[0].points==walk.points);
    CHECK(loaded.walks[0].walked==0.5f); CHECK(loaded.walks[0].delay==0.25f);
    CHECK(reader.atEnd());
    Writer legacy; writePassenger(legacy,p,1);
    ByteReader oldReader(legacy.data); const auto old=readPassenger(oldReader,1);
    CHECK_FALSE(old.pendingArrival); CHECK(old.walks.empty()); CHECK(oldReader.atEnd());
    p.walks[0].speed=0;
    Writer bad; writePassenger(bad,p);
    ByteReader invalid(bad.data);
    CHECK_THROWS_AS(readPassenger(invalid,2),FormatError);
}

TEST_CASE("saved walkers validate identity route cells and state") {
    GridMap map; map.width=map.depth=2; map.cells.resize(4);
    map.names={"house"}; map.items.resize(2); map.citizenIdentities={{0,1,0,0}};
    SavedWalker w; w.trip={0,0,1,100,0,0,0,{}}; w.model="walker";
    w.person.citizen=0; w.person.path={3,2}; w.person.phase=0.375f;
    map.walkers={w};
    const auto loaded=GridMap::parse(map.write()); REQUIRE(loaded.walkers.size()==1);
    CHECK(loaded.walkers[0].person.path==w.person.path);
    CHECK(loaded.walkers[0].person.phase==0.375f);
    CHECK(loaded.walkers[0].model=="walker");
    map.walkers[0].person.path[0]=4;
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
    map.walkers={w,w}; CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
    map.walkers={w}; map.walkers[0].state=2;
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
}

TEST_CASE("retained native walking routes survive citizen and stroller map extensions") {
    GridMap map; map.width=map.depth=8; map.cells.resize(64);
    map.names={"house"}; map.items.resize(2); map.citizenIdentities={{0,1,0,0}};
    SavedWalker walker; walker.trip={0,0,1,100,0,0,0,{}}; walker.model="walker";
    walker.person.citizen=0; walker.person.nativeRoute=true;
    walker.person.nativePath={{12,6,12},{11.25f,6,12}};
    map.walkers={walker};
    map.strollers.emplace();
    walker.trip.citizen=walker.person.citizen=0xffffffffu;
    map.strollers->push_back(walker);
    const auto loaded=GridMap::parse(map.write());
    REQUIRE(loaded.walkers.size()==1); REQUIRE(loaded.strollers); REQUIRE(loaded.strollers->size()==1);
    for(const auto* saved:{&loaded.walkers.front(),&loaded.strollers->front()}) {
        CHECK(saved->person.nativeRoute);
        REQUIRE(saved->person.nativePath.size()==2);
        CHECK(saved->person.nativePath.back().x==11.25f);
        CHECK(saved->person.nativePath.back().y==6);
    }
    map.walkers.front().person.nativePath.front().x=std::numeric_limits<float>::infinity();
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
}

TEST_CASE("citizen schedules preserve parked vehicles and idle plans") {
    GridMap map;
    map.width=map.depth=1; map.cells.resize(1);
    map.names={"house"}; map.items.resize(1);
    map.citizenIdentities={{0,0xffffffffu,0,0}};
    CitizenSchedule state;
    state.trip.start=0; state.trip.timer=23.75f; state.trip.planned=2;
    state.trip.plan[1]=2; state.eagerness=0.625f;
    state.ownedModel=state.vehicleModel="car";
    state.parking=std::array<float,4>{1,2,3,0.5f};
    map.citizenSchedules={state}; map.citizenDrivers=1;
    const auto loaded=GridMap::parse(map.write());
    REQUIRE(loaded.citizenSchedules.size()==1);
    CHECK(loaded.citizenSchedules[0].trip.timer==23.75f);
    CHECK(loaded.citizenSchedules[0].trip.plan==state.trip.plan);
    CHECK(loaded.citizenSchedules[0].parking==state.parking);
    CHECK(loaded.citizenSchedules[0].ownedModel=="car");
    CHECK(loaded.citizenDrivers==1);
    map.citizenSchedules[0].trip.start=1;
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
}

TEST_CASE("the road access mode is independent of saved drivers") {
    GridMap map;
    map.width = map.depth = 1;
    map.cells.resize(1);
    const auto legacy = GridMap::parse(map.write());
    CHECK_FALSE(legacy.roadAccess.has_value());
    CHECK_FALSE(legacy.usesRoadAccess());
    for (const bool enabled : {false, true}) {
        map.roadAccess = enabled;
        const auto loaded = GridMap::parse(map.write());
        REQUIRE(loaded.roadAccess.has_value());
        CHECK(loaded.usesRoadAccess() == enabled);
    }
    map.drivers.emplace_back();
    map.roadAccess = false;
    CHECK_FALSE(map.usesRoadAccess());
    map.roadAccess.reset();
    CHECK(map.usesRoadAccess());
    map.drivers.clear();
    map.nativeVehicles.emplace_back();
    CHECK(map.usesRoadAccess());
}

TEST_CASE("line and simulation runtime extensions retain history and read earlier saves") {
    GridMap map; map.width=map.depth=1; map.cells.resize(1);
    map.names={"stop"}; map.items.resize(1);
    GridMap::SavedLine line; line.type=1; line.active=true; line.stops={0};
    line.history.emplace();
    line.history->closed=false; line.history->serviceOpen=false; line.history->customTicket=true;
    line.history->carried=4294967297ULL; line.history->changed=3; line.history->waited=16777217.125;
    line.history->use.push_back({0,4294967297ULL,16777217.125});
    map.lines.push_back(line);
    map.services.emplace();
    map.services->clock=123.125;
    auto legacy=GridMap::parse(map.write());
    REQUIRE(legacy.services);
    CHECK_FALSE(legacy.services->runtime);
    map.services->runtime=SavedServices::Runtime{23.75f,123456789012ULL,2,3};
    const auto loaded=GridMap::parse(map.write());
    REQUIRE(loaded.services);
    REQUIRE(loaded.services->runtime);
    CHECK(loaded.services->clock==123.125);
    CHECK(loaded.services->runtime->hour==23.75f);
    CHECK(loaded.services->runtime->citizensRandom==123456789012ULL);
    REQUIRE(loaded.lines[0].history);
    const auto& history=*loaded.lines[0].history;
    CHECK_FALSE(history.closed);
    CHECK_FALSE(history.serviceOpen);
    CHECK(history.customTicket);
    CHECK(history.carried==4294967297ULL);
    CHECK(history.changed==3);
    CHECK(history.waited==16777217.125);
    REQUIRE(history.use.size()==1);
    CHECK(history.use[0].carried==4294967297ULL);
    map.services->runtime->hour=24;
    CHECK_THROWS_AS(GridMap::parse(map.write()),FormatError);
}

TEST_CASE("a prop settled by a timeline must still clear its neighbours") {
    GridMap map;
    map.width = map.depth = 48;
    map.cells.resize(48 * 48);
    map.names = {"bridge", "tree", "road"};
    map.items.resize(2);
    map.labels.resize(2);
    map.items[0].x = map.items[1].x = 15;
    map.items[0].z = map.items[1].z = 12;
    map.items[0].height = 50;
    map.items[1].name = 1;
    Timeline timeline;
    Timeline::Action road;
    road.type = Timeline::Add;
    road.item = {"road", 16, 0, 12};
    Timeline::Changes changes;
    changes.lone = true;
    changes.actions.push_back(road);
    Timeline::Day day;
    day.day = 1;
    day.groups.push_back(changes);
    timeline.days.push_back(day);
    Timeline::Rules rules;
    rules.extent = [](const auto&, int) { return std::pair{1, 1}; };
    rules.clears = [](GridMap& grid, auto, auto other) {
        if (other == 1) grid.items[other].height = 50;
        return false;
    };
    rules.meet = [](const GridMap& grid, auto existing, auto added) {
        return existing == 0 && added == 1 && grid.items[existing].height == grid.items[added].height
            ? Timeline::Meeting::LeftOut : Timeline::Meeting::Clear;
    };
    CHECK(timeline.apply(map, 1, 1, rules).added == 1);
    REQUIRE(map.items.size() == 2);
    CHECK(map.items[0].name == 0);
    CHECK(map.items[1].name == 2);
}
