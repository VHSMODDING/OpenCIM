// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Paths.h"
#include "game/City.h"
#include "game/TramRoads.h"
#include "formats/Material.h"
#include "formats/Dds.h"
#include "sim/Metro.h"
#include "sim/Simulation.h"
#include "sim/Pedestrians.h"
#include "steam/SteamLocator.h"
#include "vfs/Vfs.h"
#include <doctest/doctest.h>
#include <memory>
#include <cstdio>

using namespace ocim;
namespace {
const Vfs* streetFiles() {
    static auto files = [] {
        auto vfs = std::make_unique<Vfs>();
        const auto game = locateGame();
        if (!game) return std::unique_ptr<Vfs>{};
        vfs->mountGame(game->dataDir, contentDir());
        return vfs;
    }();
    if (!files) std::puts("SKIPPED: game not installed");
    return files.get();
}
City streetCity(const Vfs& vfs) {
    return City::empty(vfs, 128, 128, "metro/locations/berlin");
}
void addPlan(City& city, const MetroLayout& layout, const MetroLayout::Plan& plan) {
    for (const auto& piece : plan.pieces) {
        const Placement p = layout.place(piece);
        city.cover(p, true);
        city.placements.push_back(p);
    }
}
}
TEST_SUITE("installation") {
TEST_CASE("integrated tram streets build directed lanes and the correct boarding sides") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    for (int profile : {kGrassTramRoad, kLeftTramStreet, kRightTramStreet}) {
        for (bool reverse : {false, true}) {
            CAPTURE(profile); CAPTURE(reverse);
            City city = streetCity(*vfs);
            MetroLayout layout(city, vfs);
            MetroLayout::RoadTool tool;
            tool.road = profile == kGrassTramRoad ? MetroLayout::Road::Large : MetroLayout::Road::Small;
            tool.variation = profile;
            const Vec3 a{102, 0, 102}, b{222, 0, 102};
            const auto plan = layout.planRoad(reverse ? b : a, reverse ? a : b, tool);
            INFO(plan.refusal);
            REQUIRE(plan.refusal.empty());
            REQUIRE(plan.pieces.size() > 8);
            std::size_t roads = 0, tracks = 0;
            for (const auto& piece : plan.pieces) {
                REQUIRE(piece.def);
                CHECK(piece.def->variation == profile);
                roads += isCarRoad(*piece.def);
                if (isTramTrack(*piece.def)) {
                    ++tracks;
                    REQUIRE(piece.parent < plan.pieces.size());
                    CHECK(isCarRoad(*plan.pieces[piece.parent].def));
                }
            }
            CHECK(roads == tracks);
            addPlan(city, layout, plan);
            const RoadNetwork network = RoadNetwork::build(*vfs, city);
            std::array<int, 2> count{};
            for (const auto& site : network.stopSites()) {
                ++count[site.way == RoadNetwork::Tram];
                if (isOneWayTramRoad(profile)) {
                    const float desired = reverse ? -1.0f : 1.0f;

                    const auto& segment = network.segments()[site.segment];
                    CHECK((segment.to.x - segment.from.x)*desired > 0);
                    const float trackSide = profile == kLeftTramStreet ? -desired : desired;
                    CHECK((site.position.z - 102) * (site.way == RoadNetwork::Tram ? trackSide : -trackSide) > 0);
                }
            }
            CHECK(count[0] > 4);
            CHECK(count[0] == count[1]);
            if (profile == kGrassTramRoad) {
                const auto pavements = Pavements::build(city, network);
                for (const auto& site : network.stopSites()) {
                    if (site.way != RoadNetwork::Tram || site.position.x < 130 || site.position.x > 190) continue;
                    const float side = site.position.z < 102 ? -1.0f : 1.0f;
                    const auto from = pavements.closest({site.position.x, 0, 102 + side * 13.5f}, 2);
                    const auto to = pavements.closest(site.position, 2);
                    REQUIRE(from >= 0); REQUIRE(to >= 0);
                    CHECK_FALSE(pavements.path(static_cast<std::uint32_t>(from), static_cast<std::uint32_t>(to)).empty());
                }
            }
            // Every interior track must join the next one in its direction.
            for (std::uint32_t i = 0; i < network.segments().size(); ++i) {
                const auto& seg = network.segments()[i];
                if (seg.way != RoadNetwork::Tram || seg.to.x < 130 || seg.to.x > 190) continue;
                CHECK(seg.nextCount > 0);
            }
        }
    }
}
}

TEST_SUITE("installation") {
TEST_CASE("tram street crossings retain connected tracks and survive a save") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    for (int profile : {kGrassTramRoad, kLeftTramStreet, kRightTramStreet}) {
        CAPTURE(profile);
        City city = streetCity(*vfs);
        Simulation sim(*vfs, city);
        sim.company().setMoney(1000000000);
        MetroLayout::RoadTool custom;
        custom.road = profile == kGrassTramRoad ? MetroLayout::Road::Large : MetroLayout::Road::Small;
        custom.variation = profile;
        auto first = sim.planRoad({78, 0, 102}, {294, 0, 102}, custom);
        INFO(first.refusal);
        REQUIRE(sim.buildMetro(first));
        const auto findSite = [&](float x) {
            return sim.transit().nearestSite({x, 0, 102}, 20, RoadNetwork::Tram);
        };
        const auto a = findSite(126), b = findSite(246);
        REQUIRE(a != Transit::kNone); REQUIRE(b != Transit::kNone);
        CHECK_FALSE(sim.network().route(sim.transit().sites()[a].segment, sim.transit().sites()[b].segment).empty());
        MetroLayout::RoadTool ordinary;
        const auto cross = sim.planRoad({198, 0, 54}, {198, 0, 162}, ordinary);
        INFO(cross.refusal);

        REQUIRE(sim.buildMetro(cross));
        const auto c = findSite(126), d = findSite(246);
        REQUIRE(c != Transit::kNone); REQUIRE(d != Transit::kNone);
        CHECK_FALSE(sim.network().route(sim.transit().sites()[c].segment, sim.transit().sites()[d].segment).empty());
        auto saved = sim.saveMap();
        auto catalog = ObjectCatalog::forLocation(*vfs, "metro/locations/germany");
        City restored = City::fromMap(*vfs, std::move(saved), std::move(catalog), "memory/tram-streets.grid");
        Simulation resumed(*vfs, restored);
        std::size_t active = 0;
        for (const auto& segment : sim.network().segments()) active += !sim.network().lanes()[segment.lane].removed;
        CHECK(resumed.network().segments().size() == active);
    }
}
}

TEST_SUITE("installation") {
TEST_CASE("one way tram streets join classic tracks and close a loop through bends") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    for (int profile : {kLeftTramStreet, kRightTramStreet}) {
        CAPTURE(profile);
        SUBCASE("a classic approach connects to either lateral tram lane") {
            City city = streetCity(*vfs);
            Simulation sim(*vfs, city);
            sim.company().setMoney(1000000000);
            MetroLayout::RoadTool road;
            REQUIRE(sim.buildMetro(sim.planRoad({78, 0, 102}, {150, 0, 102}, road)));
            REQUIRE(sim.layRails({78, 0, 102}, {150, 0, 102}));
            road.variation = profile;
            const auto joined = sim.planRoad({150, 0, 102}, {294, 0, 102}, road);
            INFO(joined.refusal);
            REQUIRE(sim.buildMetro(joined));
            for (auto way : {RoadNetwork::Road, RoadNetwork::Tram}) {
                const auto a = sim.transit().nearestSite({102, 0, 103.5f}, 20, way);
                const auto b = sim.transit().nearestSite({246, 0, 102}, 20, way);
                REQUIRE(a != Transit::kNone); REQUIRE(b != Transit::kNone);
                const auto& sites = sim.transit().sites();
                CHECK_FALSE(sim.network().route(sites[a].segment, sites[b].segment).empty());
            }
        }
        SUBCASE("four bends form a working one way loop") {
            City city = streetCity(*vfs);
            Simulation sim(*vfs, city);
            sim.company().setMoney(1000000000);
            MetroLayout::RoadTool road;
            road.variation = profile;
            const Vec3 corners[] = {{102,0,102}, {246,0,102}, {246,0,246}, {102,0,246}, {102,0,102}};
            for (int i = 0; i < 4; ++i) {
                const auto plan = sim.planRoad(corners[i], corners[i+1], road);
                INFO(plan.refusal);
                REQUIRE(sim.buildMetro(plan));
            }
            for (auto way : {RoadNetwork::Road, RoadNetwork::Tram}) {
                std::vector<std::uint32_t> stops;
                for (Vec3 near : {Vec3{174,0,102}, Vec3{246,0,174}, Vec3{174,0,246}, Vec3{102,0,174}}) {
                    const auto site = sim.transit().nearestSite(near, 20, way);
                    REQUIRE(site != Transit::kNone);
                    stops.push_back(sim.transit().sites()[site].segment);
                }
                for (std::size_t i = 0; i < stops.size(); ++i)
                    CHECK_FALSE(sim.network().route(stops[i], stops[(i+1)%stops.size()]).empty());
            }
        }
    }
}
}

TEST_SUITE("installation") {
TEST_CASE("tram rail variants convert existing compatible roads through the rail tool") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    for (int profile : {kGrassTramRoad, kLeftTramStreet, kRightTramStreet}) {
        CAPTURE(profile);
        City city = streetCity(*vfs);
        Simulation sim(*vfs, city);
        sim.company().setMoney(1000000000);
        MetroLayout::RoadTool road;
        road.road = profile == kGrassTramRoad ? MetroLayout::Road::Large : MetroLayout::Road::Small;
        REQUIRE(sim.buildMetro(sim.planRoad({78,0,102}, {294,0,102}, road)));
        REQUIRE(sim.layRails({78,0,102}, {294,0,102}));
        MetroLayout::RoadTool rails;
        rails.road = MetroLayout::Road::Tram;
        rails.variation = profile;
        const auto plan = sim.planRoad({126,0,102}, {246,0,102}, rails);
        INFO(plan.refusal);
        REQUIRE(plan.refusal.empty());
        REQUIRE(sim.buildMetro(plan));
        // A conversion replaces lanes without moving the original mesh,
        // including the kerbs and pavements that constrain its width.
        const std::string kind = profile == kGrassTramRoad ? "large" : "small";
        const auto native = ObjectMesh::parse(vfs->read("metro/objects/roads/" + kind + "_basic.object"));
        const auto* converted = city.catalog.find("ocim" + std::to_string(profile) + "_road_" + kind + "_basic");
        REQUIRE(converted);
        const auto mesh = ObjectMesh::parse(vfs->read(converted->meshPath));
        REQUIRE(mesh.mesh.vertices.size() >= native.mesh.vertices.size());
        for (std::size_t n = 0; n < native.mesh.vertices.size(); ++n)
            CHECK(length(mesh.mesh.vertices[n].position - native.mesh.vertices[n].position) < 0.0001f);
        const std::string material = profile == kGrassTramRoad ? "tramgrass" : "tramreserve";
        bool bed = false;
        for (const auto& sub : mesh.mesh.subMeshes) {
            if (sub.material != material) continue;
            bed = true;
            for (std::size_t v = sub.firstVertex; v < sub.firstVertex + sub.vertexCount; ++v)
                CHECK(std::abs(mesh.mesh.vertices[v].position.z) <= 3.0001f);
        }
        CHECK(bed);
        const auto surface = Material::parse(vfs->read("addons/opencim/streets/" + material + ".material"));
        CHECK_FALSE(surface.diffuse.empty());
        const auto texture = DdsImage::parse(vfs->read("addons/opencim/streets/" + surface.diffuse)).toRgba();
        REQUIRE(texture.size() >= 4);
        if (profile == kGrassTramRoad) CHECK(texture[1] > texture[0]);
        int cars = 0, trams = 0;
        for (auto thing : sim.builtThings()) {
            const auto p = sim.standing(thing);
            if (!p || p->position.x < 140 || p->position.x > 220) continue;
            CHECK(p->def->variation == profile);
            cars += isCarRoad(*p->def);
            trams += isTramTrack(*p->def);
            if (isTramTrack(*p->def)) CHECK(sim.wholeOf(thing) != thing);
        }
        CHECK(cars > 0); CHECK(trams == cars);
        for (auto way : {RoadNetwork::Road, RoadNetwork::Tram}) {
            const auto a = sim.transit().nearestSite({150,0,102}, 20, way);
            const auto b = sim.transit().nearestSite({222,0,102}, 20, way);
            REQUIRE(a != Transit::kNone); REQUIRE(b != Transit::kNone);
            CHECK_FALSE(sim.network().route(sim.transit().sites()[a].segment, sim.transit().sites()[b].segment).empty());
        }
        if (profile == kGrassTramRoad) {
            bool middle = false;
            for (const auto& segment : sim.network().segments()) {
                if (segment.way != RoadNetwork::Tram || sim.network().lanes()[segment.lane].removed || segment.from.x < 160 || segment.from.x > 200) continue;
                middle = true;
                CHECK(std::abs(segment.from.z - 102) < 2);
            }
            CHECK(middle);
        }
        if (isOneWayTramRoad(profile)) {
            // Both tracks of the classic double track connect through the
            // one physical reserved lane; the boarding site stays on one side.
            const auto a = sim.transit().nearestSite({102,0,99}, 8, RoadNetwork::Tram);
            const auto b = sim.transit().nearestSite({270,0,99}, 8, RoadNetwork::Tram);
            REQUIRE(a != Transit::kNone); REQUIRE(b != Transit::kNone);
            CHECK_FALSE(sim.network().route(sim.transit().sites()[b].segment, sim.transit().sites()[a].segment).empty());
            bool exclusive = false;
            for (const auto& segment : sim.network().segments()) {
                if (segment.way != RoadNetwork::Tram || sim.network().lanes()[segment.lane].removed || segment.from.x < 160 || segment.from.x > 200) continue;
                const auto& lane = sim.network().lanes()[segment.lane];
                CHECK(lane.intersection);
                exclusive = exclusive || lane.crossingCount > 0;
            }
            CHECK(exclusive);
        }
        if (profile == kLeftTramStreet) {
            rails.variation = kRightTramStreet;
            const auto changed = sim.planRoad({126,0,102}, {246,0,102}, rails);
            INFO(changed.refusal);
            REQUIRE(sim.buildMetro(changed));
        }
    }
}
}

TEST_SUITE("installation") {
TEST_CASE("tram variants keep game surfaces and remove existing cars from reserved lanes") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    CHECK(vfs->read("addons/opencim/streets/tramgrass.dds") == vfs->read("metro/graphics/terrain.dds"));
    CHECK(vfs->read("addons/opencim/streets/tramreserve.dds") == vfs->read("metro/graphics/ind_concrete.dds"));
    City city = streetCity(*vfs);
    Simulation sim(*vfs, city);
    sim.company().setMoney(1000000000);
    MetroLayout::RoadTool road;
    road.road = MetroLayout::Road::Large;
    REQUIRE(sim.buildMetro(sim.planRoad({78,0,102}, {294,0,102}, road)));
    std::uint32_t from = RoadNetwork::kNone, to = RoadNetwork::kNone;
    for (std::uint32_t i = 0; i < sim.network().segments().size(); ++i) {
        const auto& s = sim.network().segments()[i];
        if (s.way != RoadNetwork::Road || s.to.x <= s.from.x || sim.network().lanes()[s.lane].laneChange) continue;
        if (s.from.x >= 162 && s.from.x <= 174 && std::abs(s.from.z - 103.5f) < 0.1f) from = i;
        if (s.from.x >= 258 && s.from.x <= 270 && std::abs(s.from.z - 106.5f) < 0.1f) to = i;
    }
    REQUIRE(from != RoadNetwork::kNone); REQUIRE(to != RoadNetwork::kNone);
    Traffic::Model model;
    model.units.push_back({0, 2, 2});
    const auto carModel = sim.traffic().addModel(model);
    REQUIRE(sim.traffic().depart(42, carModel, from, to, {1,1,1}));
    const auto id = sim.traffic().cars().back().id;
    MetroLayout::RoadTool rails;
    rails.road = MetroLayout::Road::Tram; rails.variation = kGrassTramRoad;
    const auto plan = sim.planRoad({126,0,102}, {246,0,102}, rails);
    INFO(plan.refusal);
    REQUIRE(sim.buildMetro(plan));
    const auto* car = sim.traffic().find(id);
    REQUIRE(car);
    for (auto s : car->path) CHECK_FALSE(sim.network().lanes()[sim.network().segments()[s].lane].removed);
    for (auto s : car->route) CHECK_FALSE(sim.network().lanes()[sim.network().segments()[s].lane].removed);
    const Vec3 position = sim.network().position(car->path[car->at], car->s);
    CHECK(std::abs(position.z - 102) == doctest::Approx(4.5));
    CHECK_FALSE(sim.traffic().depart(43, carModel, from, to, {1,1,1}));
    for (int profile : {kLeftTramStreet, kRightTramStreet}) {
        const auto* curve = city.catalog.find("ocim" + std::to_string(profile) + "_rail_small_turn");
        REQUIRE(curve);
        const auto converted = ObjectMesh::parse(vfs->read(curve->meshPath));
        const auto lanes = RoadNetwork::tileLanes(converted.nodes, "");
        REQUIRE(lanes.size() == 2);
        REQUIRE(lanes[0].points.size() == lanes[1].points.size());
        for (std::size_t n = 0; n < lanes[0].points.size(); ++n)
            CHECK(length(lanes[0].points[n].position-lanes[1].points[lanes[1].points.size()-1-n].position) < 0.0001f);
        CHECK(converted.mesh.subMeshes.size() == 2*(lanes[0].points.size()-1));
    }
}

TEST_CASE("reserved single-track shuttle alternates trams without a passing place") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    for (int profile : {kLeftTramStreet, kRightTramStreet}) {
        CAPTURE(profile);
        City city = streetCity(*vfs);
        Simulation sim(*vfs, city);
        sim.company().setMoney(1000000000);
        const Vec3 first{78, 0, 78}, last{294, 0, 78};
        MetroLayout::RoadTool road;
        road.road = MetroLayout::Road::Small;
        REQUIRE(sim.buildMetro(sim.planRoad(first, last, road)));
        road.road = MetroLayout::Road::Tram;
        road.variation = profile;
        REQUIRE(sim.buildMetro(sim.planRoad(first, last, road)));
        auto& transit = sim.transit();
        const auto id = sim.createLine(1);
        for (float f : {0.22f, 0.78f}) {
            const auto site = transit.nearestSite(first + (last - first) * f, 20, RoadNetwork::Tram);
            REQUIRE(site != Transit::kNone);
            REQUIRE(sim.addStop(id, site, 0));
        }
        std::uint16_t type = 0;
        while (type < transit.types().size() && (transit.types()[type].transport != 1 || !sim.onSale(type))) ++type;
        REQUIRE(type < transit.types().size());
        REQUIRE(sim.addVehicle(id, type));
        REQUIRE(sim.addVehicle(id, type));
        const auto& fleet = transit.line(id)->vehicles;
        for (int period = 0; period < 2; ++period) {
            const double a = fleet[0].metres, b = fleet[1].metres;
            for (int second = 0; second < 300; ++second) {
                sim.update(1);
                REQUIRE_FALSE((fleet[0].car != Transit::kNone && fleet[1].car != Transit::kNone));
            }
            CHECK(fleet[0].metres > a + 216);
            CHECK(fleet[1].metres > b + 216);
        }
    }
}

TEST_CASE("reserved single tracks connect through crossings without adding unused branches") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    for (int profile : {kLeftTramStreet, kRightTramStreet}) {
        CAPTURE(profile);
        City city = streetCity(*vfs);
        Simulation sim(*vfs, city);
        sim.company().setMoney(1000000000);
        MetroLayout::RoadTool road;
        REQUIRE(sim.buildMetro(sim.planRoad({78,0,174}, {294,0,174}, road)));
        REQUIRE(sim.buildMetro(sim.planRoad({174,0,78}, {174,0,294}, road)));
        MetroLayout::RoadTool rails;
        rails.road = MetroLayout::Road::Tram; rails.variation = profile;
        const auto across = sim.planRoad({78,0,174}, {294,0,174}, rails);
        INFO(across.refusal);
        REQUIRE(sim.buildMetro(across));
        // Laying the horizontal track does not invent the vertical branch.
        const auto horizontalMap = sim.saveMap();
        for (const auto& item : horizontalMap.items) {
            const auto* def = city.catalog.find(horizontalMap.names[item.name]);
            if (!def || !isTramTrack(*def)) continue;
            const auto p = placeItem(item, *def, horizontalMap.cellSize);
            CHECK(std::abs(p.position.z-174) < 20);
        }
        const auto west = sim.transit().nearestSite({114,0,174}, 20, RoadNetwork::Tram);
        const auto east = sim.transit().nearestSite({234,0,174}, 20, RoadNetwork::Tram);
        REQUIRE(west != Transit::kNone); REQUIRE(east != Transit::kNone);
        CHECK_FALSE(sim.network().route(sim.transit().sites()[west].segment, sim.transit().sites()[east].segment).empty());
        CHECK_FALSE(sim.network().route(sim.transit().sites()[east].segment, sim.transit().sites()[west].segment).empty());
        const auto vertical = sim.planRoad({174,0,78}, {174,0,294}, rails);
        INFO(vertical.refusal);
        REQUIRE(sim.buildMetro(vertical));
        std::vector<std::uint32_t> stops;
        for (Vec3 near : {Vec3{114,0,174}, Vec3{234,0,174}, Vec3{174,0,114}, Vec3{174,0,234}}) {
            const auto site = sim.transit().nearestSite(near, 20, RoadNetwork::Tram);
            REQUIRE(site != Transit::kNone);
            stops.push_back(sim.transit().sites()[site].segment);
        }
        for (auto a : stops) for (auto b : stops)
            if (a != b) CHECK_FALSE(sim.network().route(a,b).empty());
        const auto saved = sim.saveMap();
        City restored = City::fromMap(*vfs, saved, ObjectCatalog::forLocation(*vfs, "metro/locations/germany"), "memory/tram-crossing.grid");
        CHECK(restored.map.items.size() == saved.items.size());
        Simulation resumed(*vfs, restored);
        const auto a = resumed.transit().nearestSite({114,0,174}, 20, RoadNetwork::Tram);
        const auto b = resumed.transit().nearestSite({174,0,234}, 20, RoadNetwork::Tram);
        REQUIRE(a != Transit::kNone); REQUIRE(b != Transit::kNone);
        CHECK_FALSE(resumed.network().route(resumed.transit().sites()[a].segment, resumed.transit().sites()[b].segment).empty());
        const auto* crossing = city.catalog.find("ocim" + std::to_string(profile) + "_road_small_basic_crossing");
        REQUIRE(crossing);
        CHECK(crossing->variation == profile);
    }
}

TEST_CASE("lateral rail selection follows the drag and stays above its concrete bed") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    for (int profile : {kLeftTramStreet, kRightTramStreet}) {
        CAPTURE(profile);
        City city = streetCity(*vfs);
        Simulation sim(*vfs, city);
        sim.company().setMoney(1000000000);
        MetroLayout::RoadTool road;
        REQUIRE(sim.buildMetro(sim.planRoad({78,0,102}, {294,0,102}, road)));
        MetroLayout::RoadTool rails;
        rails.road = MetroLayout::Road::Tram; rails.variation = profile;
        for (bool reverse : {false, true}) {
            CAPTURE(reverse);
            const auto plan = sim.planRoad(reverse ? Vec3{294,0,102} : Vec3{78,0,102}, reverse ? Vec3{78,0,102} : Vec3{294,0,102}, rails);
            INFO(plan.refusal);
            REQUIRE(sim.buildMetro(plan));
            const float side = (profile == kRightTramStreet ? 1.0f : -1.0f)*(reverse ? -1.0f : 1.0f);
            bool found = false;
            for (const auto& segment : sim.network().segments()) {
                if (segment.way != RoadNetwork::Tram || sim.network().lanes()[segment.lane].removed || segment.from.x < 78 || segment.from.x > 294) continue;
                found = true;
                CHECK((segment.from.z-102)*side > 1);
            }
            CHECK(found);
            for (const auto& rail : plan.pieces) {
                if (!isTramTrack(*rail.def) || rail.parent >= plan.pieces.size()) continue;
                const auto& roadPiece = plan.pieces[rail.parent];
                const auto roadMesh = ObjectMesh::parse(vfs->read(roadPiece.def->meshPath));
                const auto railMesh = ObjectMesh::parse(vfs->read(rail.def->meshPath));
                float bed = -1000;
                for (const auto& sub : roadMesh.mesh.subMeshes)
                    if (sub.material == "tramreserve")
                        for (auto v = sub.firstVertex; v < sub.firstVertex+sub.vertexCount; ++v) bed = std::max(bed, roadMesh.mesh.vertices[v].position.y);
                if (bed < -999) continue;
                for (const auto& v : railMesh.mesh.vertices) CHECK(v.position.y > bed);
            }
        }
        // Reversing the drag on half the street moves its reserved side;
        // the adjacent single tracks still meet through one shared port.
        const auto half = sim.planRoad({78,0,102}, {186,0,102}, rails);
        INFO(half.refusal);
        REQUIRE(sim.buildMetro(half));
        const auto a = sim.transit().nearestSite({126,0,102}, 20, RoadNetwork::Tram);
        const auto b = sim.transit().nearestSite({246,0,102}, 20, RoadNetwork::Tram);
        REQUIRE(a != Transit::kNone); REQUIRE(b != Transit::kNone);
        CHECK_FALSE(sim.network().route(sim.transit().sites()[a].segment, sim.transit().sites()[b].segment).empty());
        CHECK_FALSE(sim.network().route(sim.transit().sites()[b].segment, sim.transit().sites()[a].segment).empty());
    }
}

TEST_CASE("grass rails stay centred through an existing avenue branch") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    City city = streetCity(*vfs);
    MetroLayout layout(city, vfs);
    MetroLayout::Plan existing;
    for (int z = 16; z <= 48; z += 8) {
        const auto arms = z == 32 ? 0x401100u : 0x1100u;
        for (int type : {z == 32 ? 6 : 5, z == 32 ? 12 : 11}) {
            const auto model = layout.roadModel(type, 0, arms, 0, 0);
            REQUIRE(model);
            const auto [x0,z0] = MetroLayout::wayCornerOf(*model->def, model->rotation, 32, z);
            existing.pieces.push_back({model->def,x0,z0,0,model->rotation});
        }
    }
    layout.apply(existing);
    MetroLayout::RoadTool tool;
    tool.road = MetroLayout::Road::Tram;
    tool.variation = kGrassTramRoad;
    const auto plan = layout.planRoad({102,0,54},{102,0,150},tool);
    INFO(plan.refusal);
    REQUIRE(plan.refusal.empty());
    bool junction = false;
    for (const auto& p : plan.pieces) {
        if (!isTramTrack(*p.def)) continue;
        const auto placement = layout.place(p);
        junction |= p.def->type == "GRID_ITEM_AVENUE_TRAM";
        const auto paths = RoadNetwork::tileLanes(ObjectMesh::parse(vfs->read(p.def->meshPath)).nodes, "");
        REQUIRE_FALSE(paths.empty());
        for (const auto& lane : paths)
            for (const auto& point : lane.points) {
                const float c = std::cos(placement.yaw), s = std::sin(placement.yaw);
                if (std::abs(point.forward.z*c-point.forward.x*s) < 0.99f) continue;
                CHECK(std::abs(placement.position.x + point.position.x*c + point.position.z*s - 102) == doctest::Approx(1.5).epsilon(0.001));
            }
    }
    CHECK(junction);
}

TEST_CASE("grass double tracks join a reserved side track on an existing large-road junction") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    City city = streetCity(*vfs);
    Simulation sim(*vfs, city);
    sim.company().setMoney(1000000000);
    MetroLayout::RoadTool road;
    road.road = MetroLayout::Road::Large;
    road.variation = kGrassTramRoad;
    REQUIRE(sim.buildMetro(sim.planRoad({78,0,102}, {294,0,102}, road)));
    road.road = MetroLayout::Road::Small;
    road.variation = 0;
    const auto crossingRoad = sim.planRoad({198,0,54}, {198,0,162}, road);
    INFO(crossingRoad.refusal);
    REQUIRE(sim.buildMetro(crossingRoad));
    MetroLayout::RoadTool rails;
    rails.road = MetroLayout::Road::Tram; rails.variation = kGrassTramRoad;
    const auto across = sim.planRoad({78,0,102}, {294,0,102}, rails);
    INFO(across.refusal);
    REQUIRE(sim.buildMetro(across));
    rails.variation = kLeftTramStreet;
    const auto branch = sim.planRoad({198,0,54}, {198,0,102}, rails);
    INFO(branch.refusal);
    REQUIRE(sim.buildMetro(branch));
    std::vector<std::uint32_t> stops;
    for (Vec3 near : {Vec3{114,0,102}, Vec3{246,0,102}, Vec3{198,0,66}}) {
        const auto site = sim.transit().nearestSite(near, 20, RoadNetwork::Tram);
        REQUIRE(site != Transit::kNone);
        stops.push_back(sim.transit().sites()[site].segment);
    }
    for (auto a : stops) for (auto b : stops) {
        CAPTURE(a); CAPTURE(b);
        if (a != b) CHECK_FALSE(sim.network().route(a,b).empty());
    }

}

TEST_CASE("tram variants use the same compatible bridges as ordinary rails") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    for (int profile : {kGrassTramRoad, kLeftTramStreet, kRightTramStreet}) {
        CAPTURE(profile);
        int compatible = 0;
        for (int look : {0, 1, 2, 3}) {
        CAPTURE(look);
        City city = streetCity(*vfs);
        Simulation sim(*vfs, city);
        sim.company().setMoney(1000000000);
        MetroLayout::RoadTool bridge;
        bridge.road = profile == kGrassTramRoad ? MetroLayout::Road::Large : MetroLayout::Road::Small;
        bridge.way = MetroLayout::Way::Bridge;
        bridge.variation = look;
        const auto built = sim.planRoad({78,0,102}, {294,0,102}, bridge);
        INFO(built.refusal);
        if (!built.refusal.empty()) continue;
        REQUIRE(sim.buildMetro(built));
        MetroLayout::RoadTool rail;
        rail.road = MetroLayout::Road::Tram;
        const auto ordinary = sim.planRoad({78,0,102}, {294,0,102}, rail);
        INFO(ordinary.refusal);
        if (!ordinary.refusal.empty()) continue;
        ++compatible;
        rail.variation = profile;
        const auto typed = sim.planRoad({78,0,102}, {294,0,102}, rail);
        INFO(typed.refusal);
        REQUIRE(sim.buildMetro(typed));
        int spans = 0;
        for (const auto& p : typed.pieces) {
            if (!isCarRoad(*p.def)) continue;
            CHECK(p.def->variation == profile);
            spans += p.def->bridge;
        }
        CHECK(spans > 0);
        std::uint32_t a = RoadNetwork::kNone, b = RoadNetwork::kNone;
        float left = 1e9f, right = -1e9f;
        for (std::uint32_t n = 0; n < sim.network().segments().size(); ++n) {
            const auto& segment = sim.network().segments()[n];
            if (segment.way != RoadNetwork::Tram || sim.network().lanes()[segment.lane].removed || segment.toTangent.x < 0.8f) continue;
            if (segment.from.x < left) { left = segment.from.x; a = n; }
            if (segment.to.x > right) { right = segment.to.x; b = n; }
        }
        REQUIRE(a != RoadNetwork::kNone); REQUIRE(b != RoadNetwork::kNone);
        CHECK_FALSE(sim.network().route(a, b).empty());
        }
        CHECK(compatible > 0);
    }
}
}

TEST_SUITE("installation") {
TEST_CASE("a saved double-track siding joins both directions of a reserved tram street") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    auto map = streetCity(*vfs).map;
    // A rail T on a straight street, a short stub to the north, and
    // an ordinary two-track platform to the east. Older saves have
    // a centred adapter on the south approach and no junction variant.
    const auto add = [&](const char* name, int x, int z, int rotation) {
        GridMap::Item item;
        item.name = static_cast<std::uint16_t>(map.names.size());
        map.names.emplace_back(name);
        item.x = static_cast<std::uint16_t>(x);
        item.z = static_cast<std::uint16_t>(z);
        item.rotation = static_cast<std::uint8_t>(rotation);
        map.items.push_back(item);
    };
    add("ocim22_road_small_basic", 48, 48, 3);
    add("ocim22_road_small_junction3", 48, 44, 1);
    add("ocim22_rail_small_basic_adapt6", 49, 52, 3);
    add("ocim22_rail_small_deadend_reverse", 49, 46, 1);
    add("ocim22_road_small_basic_exit", 48, 52, 3);
    add("ocim22_rail_small_junction3", 49, 48, 1);
    add("tram_small_basic", 52, 49, 0);
    add("tram_small_deadend", 56, 49, 0);
    for (int pass = 0; pass < 2; ++pass) {
        CAPTURE(pass);
        auto city = City::fromMap(*vfs, std::move(map), ObjectCatalog::forLocation(*vfs, "metro/locations/germany"), "memory/siding.grid");
        const auto network = RoadNetwork::build(*vfs, city);
        int arms = 0;
        for (const auto& segment : network.segments()) {
            if (segment.way != RoadNetwork::Tram) continue;
            if (segment.from.x > 156.01f || segment.to.x > 156.01f) continue;
            if (segment.from.z < 143.99f || segment.from.z > 156.01f || segment.to.z < 143.99f || segment.to.z > 156.01f) continue;
            ++arms;
            CHECK(segment.previousCount > 0);
            CHECK(segment.nextCount > 0);
            if (segment.from.x < 155.99f) CHECK(segment.from.x == doctest::Approx(151.5f));
            if (segment.to.x < 155.99f) CHECK(segment.to.x == doctest::Approx(151.5f));
        }
        CHECK(arms == 6);
        map = std::move(city.map);
    }
}

TEST_CASE("central tram tracks stay on their side through changes of street width") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    for (const char* model : {"large_small_basic", "large_small_turnr"}) {
        CAPTURE(model);
        const auto mesh = ObjectMesh::parse(vfs->read(std::string("addons/opencim/streets/ocim20_rail_") + model + ".object"));
        const auto lanes = RoadNetwork::tileLanes(mesh.nodes, "");
        REQUIRE(lanes.size() == 2);
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& a = lanes[i].points.front();
            const auto& b = lanes[1-i].points.back();
            CHECK(dot(a.position-b.position, Vec3{-a.forward.z, 0, a.forward.x}) == doctest::Approx(3.0f));
        }
    }
}
}

TEST_SUITE("installation") {
TEST_CASE("a conventional branch added to a reserved street connects before and after reload") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    auto city = streetCity(*vfs);
    for (int profile : {kLeftTramStreet, kRightTramStreet}) {
        for (bool cross : {false, true}) {
            CAPTURE(profile);
            CAPTURE(cross);
            Simulation sim(*vfs, city);
            sim.company().setMoney(1000000000);
            MetroLayout::RoadTool tool;
            const Vec3 west{78,0,174}, east{270,0,174}, north{174,0,78}, south{174,0,270}, centre{174,0,174};
            REQUIRE(sim.buildMetro(sim.planRoad(west, east, tool)));
            REQUIRE(sim.buildMetro(sim.planRoad(north, south, tool)));
            tool.road = MetroLayout::Road::Tram;
            tool.variation = profile;
            REQUIRE(sim.buildMetro(sim.planRoad(west, east, tool)));
            tool.variation = 0;
            REQUIRE(sim.buildMetro(sim.planRoad(north, cross ? south : centre, tool)));

            std::vector<Vec3> points{{114,0,174}, {234,0,174}, {174,0,114}};
            if (cross) points.push_back({174,0,234});
            const auto connected = [&](Simulation& world) {
                std::vector<std::uint32_t> segments;
                for (auto point : points) {
                    const auto site = world.transit().nearestSite(point, 18, RoadNetwork::Tram);
                    REQUIRE(site != Transit::kNone);
                    segments.push_back(world.transit().sites()[site].segment);
                }
                for (auto a : segments) for (auto b : segments)
                    if (a != b) CHECK_FALSE(world.network().route(a, b).empty());
            };
            connected(sim);
            auto saved = GridMap::parse(sim.saveMap().write());
            auto restored = City::fromMap(*vfs, std::move(saved), city.catalog, "memory/branch.grid");
            Simulation resumed(*vfs, restored);
            connected(resumed);
            if (cross) continue;

            resumed.company().setMoney(1000000000);
            const auto id = resumed.createLine(1);
            auto& transit = resumed.transit();
            for (auto point : points) REQUIRE(resumed.addStop(id, transit.nearestSite(point, 18, RoadNetwork::Tram), 0));
            std::uint16_t type = 0;
            while (type < transit.types().size() && (transit.types()[type].transport != 1 || !resumed.onSale(type))) ++type;
            REQUIRE(type < transit.types().size());
            REQUIRE(resumed.addVehicle(id, type));
            REQUIRE(resumed.addVehicle(id, type));
            const auto& fleet = transit.line(id)->vehicles;
            // Both used to stop permanently at the junction after launch.
            for (int period = 0; period < 2; ++period) {
                const double a = fleet[0].metres, b = fleet[1].metres;
                for (int i = 0; i < 360; ++i) resumed.update(1);
                CHECK(fleet[0].metres > a + 150);
                CHECK(fleet[1].metres > b + 150);
            }
        }
    }
}
}

TEST_SUITE("installation") {
TEST_CASE("a long tram can occupy its own approach without admitting an opposing tram") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    auto city = streetCity(*vfs);
    Simulation sim(*vfs, city);
    sim.company().setMoney(1000000000);
    MetroLayout::RoadTool tool;
    const Vec3 a{78,0,174}, b{270,0,174};
    REQUIRE(sim.buildMetro(sim.planRoad(a, b, tool)));
    tool.road = MetroLayout::Road::Tram;
    tool.variation = kLeftTramStreet;
    REQUIRE(sim.buildMetro(sim.planRoad(a, b, tool)));
    const auto west = sim.transit().nearestSite({114,0,174}, 18, RoadNetwork::Tram);
    const auto east = sim.transit().nearestSite({234,0,174}, 18, RoadNetwork::Tram);
    REQUIRE(west != Transit::kNone);
    REQUIRE(east != Transit::kNone);
    const auto& start = sim.transit().sites()[west];
    const auto& end = sim.transit().sites()[east];
    REQUIRE(end.alternative != RoadNetwork::kNone);
    Traffic::Model tram;
    tram.units = {{0, 7, 7}, {0, 5, 5}, {0, 7, 7}};
    Traffic traffic(sim.network(), {tram}, 1);
    const auto first = traffic.launch(0, start.segment, start.halt, {1,1,1});
    REQUIRE(first != Traffic::kNone);
    CHECK(traffic.launch(0, end.alternative, end.alternativeHalt, {1,1,1}) == Traffic::kNone);
    traffic.remove(first);
    CHECK(traffic.launch(0, end.alternative, end.alternativeHalt, {1,1,1}) != Traffic::kNone);
}
}

TEST_SUITE("installation") {
TEST_CASE("Amsterdam car park bends meet when short strokes are dragged in opposite directions") {
    const Vfs* vfs = streetFiles();
    if (!vfs) return;
    auto city = City::load(*vfs, "metro/maps/amsterdam.grid");
    for (int profile : {kLeftTramStreet, kRightTramStreet}) {
        CAPTURE(profile);
        Simulation sim(*vfs, city);
        sim.company().setMoney(1000000000);
        MetroLayout::RoadTool tool;
        tool.road = MetroLayout::Road::Tram;
        tool.variation = profile;
        const Vec3 north{1350,6,618}, east{1362,6,618}, south{1350,6,666}, bend{1362,6,666}, canal{1362,6,690};
        for (auto [from, to] : {std::pair{north,east}, {north,south}, {bend,south}, {bend,canal}}) {
            const auto plan = sim.planRoad(from, to, tool);
            INFO(plan.refusal);
            REQUIRE(sim.buildMetro(plan));
        }
        // A route alone misses broken portions if the network makes
        // an automatic turn at the gap. Check every rail joint instead.
        const auto check = [](const RoadNetwork& network) {
            int buffers = 0, count = 0;
            for (const auto& segment : network.segments()) {
                if (segment.way != RoadNetwork::Tram || network.lanes()[segment.lane].removed) continue;
                if (length(segment.from - Vec3{1356,6,648}) > 50) continue;
                ++count;
                REQUIRE(segment.nextCount == 1);
                const auto& next = network.segments()[network.next(segment, 0)];
                CHECK(length(segment.to - next.from) < 0.01f);
                if (dot(segment.toTangent, next.fromTangent) < 0) ++buffers;
            }
            CHECK(count > 16);
            CHECK(buffers == 2);
        };
        check(sim.network());
        auto restored = City::fromMap(*vfs, GridMap::parse(sim.saveMap().write()), city.catalog, city.path);
        Simulation resumed(*vfs, restored);
        check(resumed.network());
        resumed.company().setMoney(1000000000);
        auto& transit = resumed.transit();
        const auto line = resumed.createLine(1);
        for (Vec3 near : {Vec3{1350,6,630}, Vec3{1362,6,678}}) {
            const auto site = transit.nearestSite(near, 8, RoadNetwork::Tram);
            REQUIRE(site != Transit::kNone);
            REQUIRE(resumed.addStop(line, site, 0));
        }
        std::uint16_t type = 0;
        while (type < transit.types().size() && (transit.types()[type].transport != 1 || !resumed.onSale(type))) ++type;
        REQUIRE(type < transit.types().size());
        REQUIRE(resumed.addVehicle(line, type));
        for (int i = 0; i < 120; ++i) resumed.update(1);
        CHECK(transit.line(line)->vehicles.front().metres > 150);
    }
}
}
