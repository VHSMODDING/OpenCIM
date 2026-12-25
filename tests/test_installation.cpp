// SPDX-License-Identifier: GPL-3.0-or-later
// Checks against a real, legally installed copy of the game. Nothing is copied
// from it. Set OPENCIM_GAME_DIR when Steam is not in its usual place.
#include "Synthetic.h"
#include "CampaignFixture.h"
#include "audio/Mixer.h"
#include "audio/SpatialSound.h"
#include "core/Paths.h"
#include "core/Text.h"
#include "formats/ObjectMesh.h"
#include "formats/Skeleton.h"
#include "game/WalkCycle.h"
#include "game/City.h"
#include "game/IntegrityCheck.h"
#include "game/Terrain.h"
#include "game/MapList.h"
#include "game/VehicleCapacity.h"
#include "script/Interpreter.h"
#include "script/Library.h"
#include "script/Parser.h"
#include "script/StateMachine.h"
#include "sim/Simulation.h"
#include "sim/MapPicture.h"
#include "game/FirefighterModel.h"
#include "render/ClassicHeadlamps.h"
#include "steam/SteamLocator.h"
#include "ui/FreeCamera.h"
#include "ui/Clock.h"
#include "ui/Grid.h"
#include "ui/Sound.h"
#include "game/GraphicsSettings.h"
#include "game/Weather.h"
#include "game/VehicleAnimation.h"
#include "ui/UiEngine.h"
#include "vfs/GsWriter.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <array>
#include <regex>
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

TEST_SUITE_BEGIN("installation");

TEST_CASE("Paris terrain coverage follows the buildings and roads of its timeline") {
    const Vfs* vfs = game();
    if (!vfs || !vfs->exists("addons/paris/maps/paris.grid")) return;
    const std::string path = "addons/paris/maps/paris.grid";
    const GridMap original = GridMap::parse(vfs->read(path));
    const City base = City::load(*vfs, path);
    REQUIRE(base.map.cells.size() == original.cells.size());
    std::size_t changed = 0;
    for (std::size_t i = 0; i < original.cells.size(); ++i)
        changed += base.map.cells[i].coverMask() != original.cells[i].coverMask();
    CHECK(changed == 0);
    const City modern = City::load(*vfs, path, 21915); // 1980
    // The north-east district has demolished buildings next to the avenue.
    CHECK(original.cell(752, 306).coverMask() == 15);
    CHECK(modern.map.cell(752, 306).coverMask() == 0);
    CHECK(original.cell(830, 18).coverMask() == 0);
    CHECK(modern.map.cell(830, 18).coverMask() == 15);
    // The repaired ground also survives a save and re-open.
    const GridMap saved = GridMap::parse(modern.map.write());
    CHECK(saved.cell(752, 306).coverMask() == 0);
    CHECK(saved.cell(830, 18).coverMask() == 15);
}

TEST_CASE("helicopter rotor groups are distinct from the passenger doors") {
    const auto* vfs = game();
    if (!vfs) return;
    int count = 0;
    for (const auto& [key, file] : vfs->files()) {
        if (!key.ends_with(".script") || key.find("heli") == std::string::npos) continue;
        const auto path = stripExtension(file.path) + ".object";
        if (!vfs->exists(path)) continue;
        const auto script = vfs->readText(key);
        if (script.find("propeller.shader") == std::string::npos) continue;
        CAPTURE(key);
        const auto rig = RotorRig::parse(script);
        REQUIRE(rig);
        const auto model = ObjectMesh::parse(vfs->read(path));
        std::array<float, 2> radius{};
        for (const auto& part : model.mesh.subMeshes) {
            if (part.material != rig->material) continue;
            for (auto i = part.firstIndex; i < part.firstIndex + part.indexCount; ++i) {
                const auto& vertex = model.mesh.vertices.at(model.mesh.indices.at(i));
                const auto group = (vertex.color & 255) > 127 ? 1u : 0u;
                const auto& shaft = rig->shafts[group];
                radius[group] = std::max(radius[group], length(cross(vertex.position - shaft.pivot, shaft.axis)));
            }
        }
        CHECK(radius[0] > 0.1f);
        CHECK(radius[1] > 0.1f);
        ++count;
    }
    MESSAGE(count << " helicopter rotor assemblies");
    CHECK(count >= 3);
}

TEST_CASE("live water profiles survive a timeline and a map save") {
    const auto* vfs = game();
    if (!vfs) return;
    auto city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation sim(*vfs, city, Simulation::Options{1, 0, false});
    const auto& cells = city.map.cells;
    const auto it = std::find_if(cells.begin(), cells.end(), [](const auto& cell) { return cell.water(); });
    REQUIRE(it != cells.end());
    const auto index = static_cast<std::size_t>(it - cells.begin());
    const auto kind = city.map.waterKind(index) == GridMap::WaterKind::Lake ? GridMap::WaterKind::Sea : GridMap::WaterKind::Lake;
    Timeline::Action action;
    action.type = Timeline::WaterProfile;
    action.item.x = static_cast<std::int16_t>(index % city.map.width);
    action.item.z = static_cast<std::int16_t>(index / city.map.width);
    action.value = static_cast<std::uint32_t>(kind);
    Timeline timeline;
    const auto day = city.day + 1;
    timeline.days.push_back({day, {{true, {}, {action}}}});
    const auto report = sim.applyTimeline(Timeline::parse(timeline.write()), day, &city);
    CHECK(report.skipped == 0);
    CHECK(report.strokes == 1);
    CHECK_FALSE(city.changedCells.empty());
    CHECK(city.map.waterKind(index) == kind);
    const auto saved = GridMap::parse(sim.saveMap().write());
    CHECK(saved.waterKind(index) == kind);
}

TEST_CASE("building loops use spatial audio and survive a city save") {
    const auto* vfs = game();
    if (!vfs) return;
    const auto city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation sim(*vfs, city, Simulation::Options{1, 0, false});
    std::unordered_set<std::uint32_t> ids;
    std::unordered_set<std::string> paths;
    for (const auto& emitter : sim.buildingSounds()) {
        REQUIRE(emitter.sound);
        CHECK(ids.insert(emitter.item).second);
        const auto& sound = *emitter.sound;
        const auto gains = spatialGains(sound, emitter.position, emitter.position, 0);
        REQUIRE(gains);
        CHECK(gains->left == doctest::Approx(gains->right));
        CHECK_FALSE(spatialGains(sound, emitter.position, emitter.position + Vec3{400, 0, 0}, 0));
        if (paths.insert(sound.path).second) {
            CAPTURE(sound.path);
            REQUIRE(vfs->exists(sound.path));
            const auto pcm = Mixer::decode(vfs->read(sound.path));
            REQUIRE(pcm);
            CHECK(pcm->frames > 0);
        }
    }
    REQUIRE(paths.size() >= 2);
    const auto saved = GridMap::parse(sim.saveMap().write());
    const auto restoredCity = City::fromMap(*vfs, saved, ObjectCatalog::forMap(*vfs, city.path), city.path);
    Simulation restored(*vfs, restoredCity, Simulation::Options{1, 0, false});
    CHECK(restored.buildingSounds().size() == ids.size());
    for (const auto& emitter : restored.buildingSounds()) CHECK(paths.contains(emitter.sound->path));
    MESSAGE(ids.size() << " building sources, " << paths.size() << " different sounds");
}

TEST_CASE("amusement rides contain continuously animated geometry") {
    const Vfs* vfs = game();
    if (!vfs) return;
    for (const std::string name : {"ferris-wheel", "merry-go-round", "roller-coaster"}) {
        const std::string folder = "addons/tokyo/buildings/amusement-park/" + (name == "merry-go-round" ? "" : name + "/");
        const std::string meshPath = folder + name + ".object";
        if (!vfs->exists(meshPath)) continue;
        const ObjectMesh object = ObjectMesh::parse(vfs->read(meshPath));
        const Skeleton skeleton = Skeleton::parse(vfs->read(folder + name + "_scene.skeleton"));
        const Animation animation = Animation::parse(vfs->read(folder + name + (name == "merry-go-round" ? ".animation" : "_anim.animation")));
        REQUIRE(animation.duration > 0);
        std::vector<Pose> rest;
        for (const auto& bone : skeleton.bones) rest.push_back(bone.rest);
        const auto matrices = skeleton.worldMatrices(rest);
        const auto a = skinVertices(object.mesh, matrices, skeleton.worldMatrices(animation.sample(skeleton, 0)));
        const auto b = skinVertices(object.mesh, matrices, skeleton.worldMatrices(animation.sample(skeleton, animation.duration * 0.37f)));
        bool moved = false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (length(a[i].position - b[i].position) > 0.01f) { moved = true; break; }
        CHECK_MESSAGE(moved, name);
    }
}

TEST_CASE("realistic time lets visible pedestrians finish long walks") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/helsinki.grid");
    Simulation::Options options;
    options.presimulate = false;
    options.realisticCity = true;
    Simulation simulation(*vfs, city, options);
    simulation.citizens().setDate(719529, 1440);
    simulation.citizens().setClock(12, DayInfo{});
    std::size_t premature = 0, longWalks = 0, completed = 0;
    for (int second = 0; second < 180; ++second) {
        std::set<std::uint32_t> before, unfinished, after;
        for (const auto& person : simulation.pedestrians().people()) {
            if (person.citizen == Pedestrians::kStroller) continue;
            before.insert(person.serial);
            // Three grid cells cannot be crossed in the next second. Their
            // disappearance would be a forced arrival, not a completed walk.
            if (person.path.size() >= 3) unfinished.insert(person.serial);
        }
        simulation.update(1);
        for (const auto& person : simulation.pedestrians().people()) {
            after.insert(person.serial);
            if (person.citizen != Pedestrians::kStroller && person.age > 91) ++longWalks;
        }
        for (auto serial : unfinished) premature += !after.contains(serial);
        for (auto serial : before) completed += !after.contains(serial);
    }
    CHECK(premature == 0);
    CHECK(longWalks > 0);
    CHECK(completed > 0); // actual arrivals still remove the visible person
}

TEST_CASE("character walks loop continuously without their shoes sinking below ground") {
    const Vfs* vfs = game();
    if (!vfs) return;
    std::size_t checked = 0;
    for (const auto& [path, file] : vfs->files()) {
        if (path.find("/characters/") == std::string::npos || !path.ends_with(".object")) continue;
        const std::string script = stripExtension(path) + ".script";
        if (!vfs->exists(script)) continue;
        bool walking = false;
        for (const auto& call : scanCalls(vfs->readText(script)))
            if (call.function == "loadAnimation" && !call.args.empty())
                if (const auto* name = std::get_if<std::string>(&call.args[0]); name && *name == "walk") walking = true;
        if (!walking) continue;
        INFO(path);
        const WalkCycle cycle = WalkCycle::load(*vfs, path);
        REQUIRE(cycle.frames.size() == WalkCycle::kFrames);
        float largestStep = 0, seam = 0, lowest = 0;
        for (std::size_t f = 0; f < cycle.frames.size(); ++f)
            for (std::size_t v = 0; v < cycle.frames[f].size(); ++v) {
                const Vec3 p = cycle.frames[f][v].position;
                lowest = std::min(lowest, p.y);
                const float delta = length(p - cycle.frames[(f + 1) % cycle.frames.size()][v].position);
                if (f + 1 == cycle.frames.size()) seam = std::max(seam, delta);
                else largestStep = std::max(largestStep, delta);
            }
        CHECK(lowest >= -0.00001f);
        CHECK(seam <= largestStep * 2.0f + 0.02f);
        ++checked;
    }
    CHECK(checked >= 14);
}

TEST_CASE("installed character idle clips contain animated waiting poses") {
    const auto* vfs=game();if(!vfs)return;
    std::size_t checked=0,moving=0,bytes=0;
    for(const auto& [path,file]:vfs->files()) {
        if(path.find("/characters/")==std::string::npos || !path.ends_with(".object"))continue;
        const auto script=stripExtension(path)+".script";if(!vfs->exists(script))continue;
        bool idle=false;
        for(const auto& call:scanCalls(vfs->readText(script)))
            if(call.function=="loadAnimation" && !call.args.empty())
                if(const auto* name=std::get_if<std::string>(&call.args[0]);name && *name=="idle")idle=true;
        if(!idle)continue;
        CAPTURE(path);
        const auto cycle=WalkCycle::load(*vfs,path,"idle",25);
        REQUIRE(cycle.frames.size()>=WalkCycle::kFrames);REQUIRE(cycle.frames.size()<=600);
        CHECK(cycle.animation=="idle");CHECK(cycle.seconds>0);
        bool animated=false;float lowest=0;
        for(const auto& frame:cycle.frames) {
            REQUIRE(frame.size()==cycle.frames.front().size());
            bytes+=frame.size()*sizeof(Vertex);
            for(std::size_t vertex=0;vertex<frame.size();++vertex) {
                lowest=std::min(lowest,frame[vertex].position.y);
                animated|=length(frame[vertex].position-cycle.frames.front()[vertex].position)>0.001f;
            }
        }
        CHECK(lowest>=-0.00001f);moving+=animated;++checked;
    }
    MESSAGE(checked<<" idle clips, "<<moving<<" visibly animated, "<<bytes/1048576<<" MiB of sampled vertices across all installed eras and cities");
    CHECK(checked>=14);CHECK(moving>=14);
}

TEST_CASE("passengers waiting at stops animate independently and retain their pose on save reload") {
    const auto* vfs=game();if(!vfs)return;
    const std::string path="metro/maps/scenario01/map.grid";
    const auto city=City::load(*vfs,path);
    Simulation simulation(*vfs,city,Simulation::Options{1,0,false});
    std::set<int> activeModels;
    for(const auto& stop:simulation.transit().stops())for(const auto& passenger:stop.queue)
        activeModels.insert(simulation.pedestrians().kindOf(passenger.citizen,passenger.kind));
    const auto loadedIdles=std::count_if(simulation.kinds().begin(),simulation.kinds().end(),[](const auto& kind) {
        return kind.walk && kind.walk->animation=="idle" && kind.def->meshPath.find("/characters/")!=std::string::npos;
    });
    CHECK(static_cast<std::size_t>(loadedIdles)==activeModels.size());
    simulation.update(0.5f);
    const auto idleAgent=[](const Simulation& sim,std::uint32_t citizen)->std::optional<Agent> {
        const auto waited=sim.waiting(citizen);if(!waited)return std::nullopt;
        const auto kind=sim.pedestrians().standing(citizen,sim.citizens().info(citizen).kind,{},0).kind;
        const auto found=std::find_if(sim.agents().begin(),sim.agents().end(),[&](const auto& agent) {
            return agent.kind==kind && length(agent.position-waited->position)<0.001f;
        });
        if(found==sim.agents().end())return std::nullopt;
        return *found;
    };
    std::map<std::uint32_t,Agent> waiting;
    for(const auto& stop:simulation.transit().stops())for(const auto& passenger:stop.queue) {
        const auto agent=idleAgent(simulation,passenger.citizen);REQUIRE(agent);
        REQUIRE(simulation.kinds()[agent->kind].walk);
        CHECK(simulation.kinds()[agent->kind].walk->animation=="idle");
        waiting.emplace(passenger.citizen,*agent);
    }
    REQUIRE_FALSE(waiting.empty());
    simulation.update(0);
    for(const auto& [citizen,agent]:waiting) {
        const auto paused=idleAgent(simulation,citizen);REQUIRE(paused);CHECK(paused->frame==agent.frame);
    }
    const auto checkpoint=GridMap::parse(simulation.saveMap().write());
    const auto restoredCity=City::fromMap(*vfs,checkpoint,ObjectCatalog::forMap(*vfs,path),path);
    Simulation restored(*vfs,restoredCity,Simulation::Options{1,0,false});
    for(const auto& [citizen,agent]:waiting) {
        const auto reloaded=idleAgent(restored,citizen);REQUIRE(reloaded);
        CHECK(restored.kinds()[reloaded->kind].walk->animation=="idle");
        CHECK(reloaded->frame==agent.frame);CHECK(length(reloaded->position-agent.position)<0.001f);
    }
    simulation.update(0.5f);
    std::size_t changed=0;
    for(const auto& [citizen,agent]:waiting)
        if(const auto next=idleAgent(simulation,citizen))changed+=next->frame!=agent.frame;
    CHECK(changed>0);
    MESSAGE(waiting.size()<<" actual queued passengers use idle poses, "<<changed<<" advance after half a simulated second");
}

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

TEST_CASE("every timeline of the game is written back as it was read") {
    Vfs* vfs = game();
    if (!vfs) return;
    std::size_t files = 0, same = 0;
    for (const auto& [path, file] : vfs->files()) {
        if (!path.ends_with(".timeline")) continue;
        const Bytes bytes = vfs->read(file);
        const Bytes again = Timeline::parse(bytes).write();
        ++files;
        if (again == bytes) ++same;
        else MESSAGE(path << ": " << bytes.size() << " bytes, " << again.size() << " written");
    }
    MESSAGE(same << " of " << files << " timelines written back unchanged");
    CHECK(files > 0);
    CHECK(same == files);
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

TEST_CASE("native campaign citizen identities and idle schedules are loaded from the original records") {
    const Vfs* vfs = game();
    if (!vfs) return;
    for (const char* path : {"metro/maps/scenario01/map.grid", "addons/london/maps/london02/map.grid"}) {
        if (!vfs->exists(path)) continue;
        const City city = City::load(*vfs, path);
        REQUIRE(city.map.nativeCitizens.size() == city.map.citizens);
        Simulation simulation(*vfs, city, Simulation::Options{1, 0, false});
        const auto saved = simulation.saveMap();
        REQUIRE(saved.citizenIdentities.size() == city.map.nativeCitizens.size());
        REQUIRE(saved.citizenSchedules.size() == city.map.nativeCitizens.size());
        std::array<std::vector<std::string>, kCitizenKinds> ownedChoices;
        std::array<std::vector<CitizenRules::Character>, kCitizenKinds> characterChoices;
        const auto rules = CitizenRules::load(*vfs);
        for (const auto& choice : rules.cars)
            if (visitKind(choice.visit) == Visit::None)
                ownedChoices[choice.citizen].push_back(choice.models.empty() ? std::string() : choice.models.front());
        for (const auto& choice : rules.characters) characterChoices[choice.citizen].push_back(choice);
        std::size_t compared = 0, nativeParked = 0, restoredParked = 0, nativeDriving = 0;
        for (std::size_t i = 0; i < city.map.nativeCitizens.size(); ++i) {
            const auto& native = city.map.nativeCitizens[i];
            const auto& actual = simulation.citizens().info(static_cast<std::uint32_t>(i));
            CHECK(actual.kind == (native.flags & 7));
            CHECK(simulation.citizens().identifier(static_cast<std::uint32_t>(i)) == native.id);
            CHECK(saved.citizenIdentities[i].identifier == native.id);
            CHECK(saved.citizenIdentities[i].characterChoice == native.characterChoice);
            REQUIRE(native.characterChoice < characterChoices[actual.kind].size());
            const auto& character = characterChoices[actual.kind][native.characterChoice];
            if ((character.eras & vehicleEraMask(city.location.year)) && city.catalog.find(character.model))
                CHECK(simulation.personModel(static_cast<std::uint32_t>(i)) == character.model);
            if (native.ownedChoice == 0xffffffffu) CHECK(saved.citizenSchedules[i].ownedModel.empty());
            else {
                REQUIRE(native.ownedChoice < ownedChoices[actual.kind].size());
                CHECK(saved.citizenSchedules[i].ownedModel == ownedChoices[actual.kind][native.ownedChoice]);
            }
            REQUIRE(actual.home != Citizens::kNowhere);
            CHECK(city.placements[actual.home].item == native.home);
            if (native.work == Citizens::kNowhere) CHECK(actual.work == Citizens::kNowhere);
            else {
                REQUIRE(actual.work != Citizens::kNowhere);
                CHECK(city.placements[actual.work].item == native.work);
            }
            if ((native.flags & 0xf0) == 0) {
                CHECK(saved.citizenSchedules[i].trip.timer == native.timer);
                ++compared;
            }
            if ((native.flags & 0x3f0) == 0x20 && native.vehicle) ++nativeDriving;
            if ((native.flags & 0x100000) && native.vehicle) {
                ++nativeParked;
                const auto& schedule = saved.citizenSchedules[i];
                if (schedule.parking) {
                    ++restoredParked;
                    const auto& vehicle = city.map.nativeVehicles[native.vehicle - 1];
                    CHECK((schedule.vehicleModel == vehicle.model || schedule.vehicleModel + "b" == vehicle.model));
                    const auto item = (vehicle.current >> 8) - 1;
                    REQUIRE(item < city.map.items.size());
                    const auto& tile = city.map.items[item];
                    CHECK(std::abs((*schedule.parking)[0] - tile.x * city.map.cellSize) < 70);
                    CHECK(std::abs((*schedule.parking)[2] - tile.z * city.map.cellSize) < 70);
                }
            }
        }
        MESSAGE(std::string(path) << ": " << compared << " idle schedules checked, "
                << simulation.traffic().stats().cars << " vehicles, " << simulation.transit().stats().aboard
                << " aboard, " << simulation.transit().stats().waiting << " waiting");
        REQUIRE_FALSE(saved.drivers.empty());
        REQUIRE_FALSE(saved.passengers.empty());
        CHECK(saved.drivers.size() * 100 >= nativeDriving * 99);
        REQUIRE(saved.world);
        CHECK(saved.world->vehicles.size() >= 10);
        const auto trains = simulation.world().count(WorldVehicles::Kind::PassengerTrain);
        CHECK(trains >= (std::string_view(path).starts_with("addons/london/") ? 27 : 13));
        CHECK(simulation.world().count(WorldVehicles::Kind::Boat) > 0);
        CHECK(simulation.world().count(WorldVehicles::Kind::Airplane) > 0);
        const auto roundTrip = GridMap::parse(saved.write());
        REQUIRE(roundTrip.roadAccess.has_value());
        CHECK(*roundTrip.roadAccess);
        CHECK(roundTrip.citizenIdentities.front().identifier == city.map.nativeCitizens.front().id);
        CHECK(roundTrip.citizenIdentities.front().characterChoice == city.map.nativeCitizens.front().characterChoice);
        REQUIRE(roundTrip.walkers.size() == saved.walkers.size());
        std::size_t carWalks = 0;
        for (std::size_t i = 0; i < saved.walkers.size(); ++i) {
            const auto& walker = saved.walkers[i];
            CHECK(roundTrip.walkers[i].state == walker.state);
            if (walker.state == 6 || walker.state == 7) {
                ++carWalks;
                const auto& record = city.map.nativeCitizens[walker.trip.citizen];
                const auto nativeState = record.flags & 0x3f0;
                CHECK((nativeState == (walker.state == 6 ? 0x120 : 0x220) ||
                       (walker.state == 7 && nativeState == 0x20 && (record.flags & 0x100000))));
                CHECK(roundTrip.citizenSchedules[walker.trip.citizen].state == walker.state);
            }
        }
        CHECK(carWalks > 0);
        REQUIRE(roundTrip.world);
        const City resumedCity = City::fromMap(*vfs, roundTrip, ObjectCatalog::forMap(*vfs, path), path);
        Simulation resumed(*vfs, resumedCity, Simulation::Options{1, 0, false});
        CHECK(resumed.network().segments().size() == simulation.network().segments().size());
        std::size_t flights = 0;
        for (const auto& vehicle : roundTrip.world->vehicles) {
            if (!vehicle.dynamicRoute.empty()) ++flights;
            const auto* before = simulation.world().find(vehicle.id);
            const auto* after = resumed.world().find(vehicle.id);
            REQUIRE(before);
            REQUIRE(after);
            CHECK(after->s == doctest::Approx(before->s));
            CHECK(after->speed == doctest::Approx(before->speed));
            CHECK(after->units.size() == before->units.size());
            CHECK(after->phase == before->phase);
            CHECK(length(resumed.world().middle(*after) - simulation.world().middle(*before)) < 0.01f);
        }
        CHECK(flights > 0);
        const auto resumedMap = resumed.saveMap();
        REQUIRE(resumedMap.drivers.size() == saved.drivers.size());
        std::unordered_map<std::uint32_t, const SavedDriver*> resumedDrivers;
        for (const auto& driver : resumedMap.drivers) resumedDrivers.emplace(driver.trip.citizen, &driver);
        for (const auto& driver : saved.drivers) {
            const auto restored = resumedDrivers.find(driver.trip.citizen);
            REQUIRE(restored != resumedDrivers.end());
            REQUIRE(restored->second->motion);
            REQUIRE(driver.motion);
            CHECK(restored->second->model == driver.model);
            CHECK(restored->second->motion->path == driver.motion->path);
            CHECK(restored->second->motion->route == driver.motion->route);
            CHECK(restored->second->motion->at == driver.motion->at);
            CHECK(restored->second->motion->s == doctest::Approx(driver.motion->s));
            CHECK(restored->second->motion->speed == doctest::Approx(driver.motion->speed));
            const auto& record = city.map.nativeCitizens[driver.trip.citizen];
            REQUIRE(record.vehicle > 0);
            CHECK(driver.model == city.map.nativeVehicles[record.vehicle - 1].model);
            const auto composition = city.map.nativeComposition(record.vehicle);
            if (composition.size() > 1) CHECK(driver.units == composition);
            REQUIRE(driver.motion);
            CHECK(driver.motion->speed == doctest::Approx(city.map.nativeVehicles[record.vehicle - 1].speed * city.map.cellSize));
        }
        REQUIRE(resumedMap.passengers.size() == saved.passengers.size());
        std::unordered_map<std::uint32_t, const SavedPassenger*> resumedRiders;
        for (const auto& rider : resumedMap.passengers) REQUIRE(resumedRiders.emplace(rider.ride.citizen, &rider).second);
        for (const auto& passenger : saved.passengers) {
            const auto found = resumedRiders.find(passenger.ride.citizen);
            REQUIRE(found != resumedRiders.end());
            const auto& rider = *found->second;
            CHECK(rider.vehicle == passenger.vehicle);
            CHECK(rider.line == passenger.line);
            CHECK(rider.stop == passenger.stop);
            CHECK(rider.destination == passenger.destination);
            CHECK(rider.pendingArrival == passenger.pendingArrival);
            CHECK(rider.since == doctest::Approx(passenger.since));
            CHECK(rider.ride.plan == passenger.ride.plan);
            REQUIRE(rider.rest.size() == passenger.rest.size());
            for (std::size_t leg = 0; leg < passenger.rest.size(); ++leg) {
                CHECK(rider.rest[leg].line == passenger.rest[leg].line);
                CHECK(rider.rest[leg].from == passenger.rest[leg].from);
                CHECK(rider.rest[leg].to == passenger.rest[leg].to);
            }
            const auto& record = city.map.nativeCitizens[passenger.ride.citizen];
            CHECK((record.flags & 0xf0) == 0x30);
            CHECK((passenger.vehicle != Transit::kNone) == (record.lineVehicle != 0));
            if (!passenger.pendingArrival && passenger.vehicle == Transit::kNone) CHECK(passenger.since == record.waited);
        }
        CHECK(compared > 1000);
        CHECK(restoredParked == nativeParked);
        CHECK(simulation.citizens().parked() == restoredParked);
    }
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
        MESSAGE(map << ": " << s.cars << " cars, " << s.standing << " standing, " << s.stuck << " stuck, " << s.meanSpeed << " m/s");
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

TEST_CASE("passengers walk through the doors of the vehicles and the stations' entrances") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/scenario01/map.grid");
    // The doors' paths of the models: from the kerb into the bus, and back.
    const ObjectDef* bus = city.catalog.find("bus01");
    REQUIRE(bus);
    REQUIRE_FALSE(bus->doorPaths.empty());
    for (const ObjectDef::DoorPath& d : bus->doorPaths) CHECK(std::abs(d.from.x - d.to.x) > 1); // across the side
    Simulation simulation(*vfs, city);
    std::size_t most = 0, beside = 0;
    std::optional<GridMap> doorSnapshot;
    bool capturedFromStop=false;
    for (int i = 0; i < 600 && (i<200 || !capturedFromStop); ++i) {
        simulation.update(1);
        most = std::max(most, simulation.throughDoors());
        if (!simulation.throughDoors()) continue;
        if(!doorSnapshot) doorSnapshot=GridMap::parse(simulation.saveMap().write());
        if(!capturedFromStop)
            for(const auto& person:simulation.pedestrians().people())
                if(person.citizen!=Pedestrians::kStroller && simulation.citizens().info(person.citizen).state==Citizens::State::FromStop) {
                    doorSnapshot=GridMap::parse(simulation.saveMap().write()); capturedFromStop=true; break;
                }
        // Someone on foot right beside a bus of a line.
        for (const Agent& a : simulation.agents()) {
            if (!simulation.kinds()[a.kind].walk) continue;
            for (const auto& l : simulation.transit().lines())
                for (const auto& v : l.vehicles)
                    if (const Traffic::Car* car = simulation.traffic().find(v.car); car && v.standing) {
                        std::vector<Agent> units;
                        simulation.traffic().appendAgents(*car, units);
                        for (const Agent& u : units) beside += Transit::distance(u.position, a.position) < 7;
                    }
        }
    }
    MESSAGE(most << " at most through the doors at once, " << beside << " seen beside a bus");
    CHECK(most > 0);
    CHECK(beside > 0);
    REQUIRE(doorSnapshot);
    std::size_t savedWalks=0;
    for(const auto& passenger:doorSnapshot->passengers) savedWalks+=passenger.walks.size();
    REQUIRE(savedWalks>0);
    const auto directory=std::filesystem::temp_directory_path()/"opencim-test-door-save";
    std::filesystem::create_directories(directory);
    const auto bytes=doorSnapshot->write();
    std::ofstream(directory/"map.grid",std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    std::ofstream(directory/"map.scenario")<<vfs->readText("metro/maps/scenario01/map.scenario");
    auto* files=game(); files->mountDirectory(directory,"userdata/saves/doors/");
    const auto loaded=City::load(*files,"userdata/saves/doors/map.grid");
    Simulation resumed(*files,loaded,Simulation::Options{1,0,false});
    REQUIRE(resumed.throughDoors()==savedWalks);
    const auto restored=resumed.saveMap();
    std::array<std::size_t,6> walkingStates{};
    for(const auto& walker:doorSnapshot->walkers) {
        ++walkingStates[walker.state];
        const auto found=std::find_if(restored.walkers.begin(),restored.walkers.end(),[&](const auto& w){return w.trip.citizen==walker.trip.citizen;});
        REQUIRE(found!=restored.walkers.end());
        CHECK(found->state==walker.state); CHECK(found->used==walker.used);
        CHECK(found->journeyPaid==walker.journeyPaid);
        REQUIRE(found->journey.size()==walker.journey.size());
        for(std::size_t i=0;i<walker.journey.size();++i) {
            CHECK(found->journey[i].line==walker.journey[i].line);
            CHECK(found->journey[i].from==walker.journey[i].from);
            CHECK(found->journey[i].to==walker.journey[i].to);
        }
    }
    MESSAGE("saved walkers: ordinary "<<walkingStates[1]<<", to stop "<<walkingStates[3]<<", from stop "<<walkingStates[5]);
    CHECK(walkingStates[3]>0);
    CHECK(walkingStates[5]>0);
    for(const auto& passenger:doorSnapshot->passengers) {
        const auto found=std::find_if(restored.passengers.begin(),restored.passengers.end(),[&](const auto& p){return p.ride.citizen==passenger.ride.citizen;});
        REQUIRE(found!=restored.passengers.end());
        REQUIRE(found->walks.size()==passenger.walks.size());
        for(std::size_t i=0;i<passenger.walks.size();++i) {
            CHECK(found->walks[i].points==passenger.walks[i].points);
            CHECK(found->walks[i].walked==passenger.walks[i].walked);
            CHECK(found->walks[i].delay==passenger.walks[i].delay);
        }
    }
    for(int i=0;i<10;++i) resumed.update(1);

    // Under the ground, people walk to the platform from an entrance of the station.
    const City metro = City::load(*vfs, "metro/maps/scenario04/map.grid");
    Simulation underground(*vfs, metro);
    std::size_t platforms = 0, entered = 0;
    for (std::uint32_t i = 0; i < underground.transit().sites().size(); ++i) {
        const RoadNetwork::StopSite& site = underground.transit().sites()[i];
        if (site.way != RoadNetwork::Metro) continue;
        ++platforms;
        const Vec3 p = underground.transit().walkPoint(i, site.position + Vec3{500, 0, 0});
        if (Transit::distance(p, site.position) > 1) {
            ++entered;
            CHECK(Transit::distance(p, site.position) < 75);
        }
    }
    MESSAGE(platforms << " platforms, " << entered << " reached by an entrance");
    CHECK(entered > 0);
}

TEST_CASE("running costs are those of the saved companies") {
    const Vfs* vfs = game();
    if (!vfs) return;
    std::size_t accounts = 0, vehicles = 0, stops = 0, changed = 0;
    for (const MapInfo& m : listMaps(*vfs)) {
        if (!m.scenario) continue;
        const City city = City::load(*vfs, m.path);
        const auto saved = SavedAccounts::compare(*vfs, city);
        if (!saved || saved->game.expenses() == 0) continue; // no month closed yet
        ++accounts;
        INFO(m.path);
        CHECK(saved->unknown.empty());
        vehicles += saved->sameVehicleCosts();
        if (saved->game.stopUpkeep == saved->computed.stopUpkeep) ++stops;
        else if (saved->changedSince) ++changed; // stops built or taken away after the month was closed
    }
    MESSAGE(accounts << " saved companies, vehicle costs equal in " << vehicles << ", stop costs in " << stops << ", others changed since " << changed);
    CHECK(accounts >= 14);
    CHECK(vehicles == accounts);
    CHECK(stops + changed == accounts);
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
    bool paid = false; // in the month of the repair, whenever that is
    for (int i = 0; i < 600; ++i) {
        simulation.update(1);
        paid |= simulation.company().thisMonth().purchases < before;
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
    CHECK(paid);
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
    simulation.setCompanyColor({0.13f, 0.37f, 0.79f});
    // Otherwise people take the saved lines, which have more trams.
    std::vector<std::uint32_t> others;
    for (const auto& l : transit.lines()) if (l.id != tram) others.push_back(l.id);
    for (const std::uint32_t id : others) simulation.setLineActive(id, false);
    for (int i = 0; i < 300; ++i) simulation.update(1);
    const Transit::Line* made = transit.line(tram);
    for (const auto& h : made->hops) CHECK_FALSE(h.route.empty());
    REQUIRE(made->vehicles.size() == 1);
    CHECK(made->vehicles[0].car != Transit::kNone);
    CHECK(std::any_of(simulation.agents().begin(), simulation.agents().end(), [](const Agent& a) {
        return a.companyPaint && a.tint.x == doctest::Approx(0.13f) && a.tint.y == doctest::Approx(0.37f) && a.tint.z == doctest::Approx(0.79f);
    }));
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
        const MetroLayout::Plan plan = simulation.planRails(corners[i], corners[(i + 1) % 4]);
        INFO(i << ": " << plan.refusal);
        REQUIRE(plan.refusal.empty());
        pieces += plan.pieces.size();
        spent += simulation.metroPrice(plan);
        // FUN_100f5520: the rails of the road under each node (small, large or
        // avenue); the roads stay, only rails already there are replaced.
        for (const auto& piece : plan.pieces) CHECK(isTramTrack(*piece.def));
        for (const std::uint32_t id : plan.removed) { // rails joined, and props in the way (GRID_ITEM_OPTIONAL, FUN_100ba2e0)
            const ObjectDef& gone = *simulation.standing(id)->def;
            CHECK((isTramTrack(gone) || gone.optional));
        }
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
    for (int i=0; i<100; ++i) {
        const auto* car=simulation.traffic().find(made->vehicles[0].car);
        if(car && car->speed>1) break;
        simulation.update(1);
    }
    const auto* moving=simulation.traffic().find(made->vehicles[0].car);
    REQUIRE(moving); REQUIRE(moving->speed>1);
    const float savedSpeed=moving->speed;
    std::vector<Agent> beforeSave;
    simulation.traffic().appendAgents(*moving,beforeSave);
    VehicleHistory history = static_cast<const VehicleHistory&>(made->vehicles[0]);
    history.upkeep = 73; history.worn = 12345.125; history.condition = 0.37125f;
    history.earned = -123456789; history.earnedLastMonth = 987654321;
    history.breakdowns = 9; history.carried = 1234;
    simulation.transit().restoreVehicleHistory(line, 0, history);
    // Cover waiting, aboard/transfer, a ready arrival and a delayed arrival.
    std::vector<std::pair<std::uint32_t,Vec3>> savedRiders;
    for(std::uint32_t id=0;id<simulation.citizens().count() && savedRiders.size()<4;++id) {
        const auto info=simulation.citizens().info(id);
        if(info.state!=Citizens::State::Idle || info.home==Citizens::kNowhere || info.work==Citizens::kNowhere || info.home==info.work) continue;
        CitizenRide ride; ride.citizen=id; ride.start=info.home; ride.target=info.work; ride.timer=10000;
        SavedPassenger passenger; passenger.ride=ride; passenger.line=made->id;
        passenger.kind=info.kind; passenger.destination=made->stops[1];
        if(savedRiders.size()>=2) {
            passenger.pendingArrival=true; passenger.line=Transit::kNone;
            passenger.stop=passenger.destination=made->stops[0]; passenger.paid=2;
            const auto position=transit.sites()[made->stops[0]].position;
            passenger.arrivalFrom=std::array<float,3>{position.x,position.y,position.z};
            if(savedRiders.size()==3) passenger.arrivalDelay=2.5f;
        }
        else if(savedRiders.empty()) { passenger.stop=made->stops[0]; passenger.since=137.25f; }
        else {
            passenger.vehicle=0; passenger.paid=passenger.restPaid=2;
            passenger.rest.push_back({made->id,made->stops[1],made->stops[0]});
        }
        REQUIRE(simulation.transit().restorePassenger(passenger,false));
        REQUIRE(simulation.citizens().restoreRide(ride));
        REQUIRE(simulation.transit().restorePassenger(passenger));
        savedRiders.push_back({id,city.placements[info.work].position});
    }
    REQUIRE(savedRiders.size()==4);
    simulation.transit().setTicket(line, 425);
    const auto checkpoint=simulation.saveMap();
    const auto savedPassengers=checkpoint.passengers;
    const auto savedWalkers=checkpoint.walkers;
    REQUIRE_FALSE(checkpoint.drivers.empty());
    REQUIRE(savedPassengers.size()>=4);
    REQUIRE(savedWalkers.size()>0);
    const Bytes grid = checkpoint.write();
    std::ofstream(dir / "map.grid", std::ios::binary).write(reinterpret_cast<const char*>(grid.data()), static_cast<std::streamsize>(grid.size()));
    std::ofstream(dir / "map.scenario") << vfs->readText("metro/maps/berlin.scenario");
    Vfs* files = game();
    files->mountDirectory(dir, "userdata/saves/test/");
    const City saved = City::load(*files, "userdata/saves/test/map.grid");
    CHECK(saved.map.items.size() == city.map.items.size() - simulation.removedItems().size() + simulation.railPieces() + 2);
    Simulation again(*files, saved, Simulation::Options{1, 0, false}); // as the game loads it: no time goes by
    REQUIRE(again.citizens().count()==simulation.citizens().count());
    for(std::uint32_t i=0;i<simulation.citizens().count();++i) {
        const auto citizenBefore=simulation.citizens().info(i), after=again.citizens().info(i);
        CHECK(citizenBefore.kind==after.kind);
        if(citizenBefore.home!=Citizens::kNowhere) {
            REQUIRE(after.home!=Citizens::kNowhere);
            CHECK(length(city.placements[citizenBefore.home].position-saved.placements[after.home].position)<0.001f);
        }
        if(citizenBefore.work!=Citizens::kNowhere) {
            REQUIRE(after.work!=Citizens::kNowhere);
            CHECK(length(city.placements[citizenBefore.work].position-saved.placements[after.work].position)<0.001f);
        }
    }
    REQUIRE(again.transit().lines().size() == 1);
    const Transit::Line& loaded = again.transit().lines()[0];
    CHECK(loaded.transport == 1);
    CHECK(loaded.ticket == made->ticket);
    CHECK(loaded.carried == made->carried);
    CHECK(loaded.changed == made->changed);
    CHECK(loaded.waited == made->waited);
    CHECK(loaded.closed == made->closed);
    CHECK(loaded.serviceOpen == made->serviceOpen);
    CHECK(again.hour() == simulation.hour());
    CHECK(again.citizens().randomState() == simulation.citizens().randomState());
    CHECK(again.traffic().randomState() == simulation.traffic().randomState());
    CHECK(again.transit().randomState() == simulation.transit().randomState());
    REQUIRE(loaded.stops.size() == 2);
    for (std::size_t i = 0; i < 2; ++i)
        CHECK(length(again.transit().sites()[loaded.stops[i]].position - transit.sites()[made->stops[i]].position) < 3);
    REQUIRE(loaded.vehicles.size() == 1);
    CHECK(loaded.vehicles[0].type == type);
    REQUIRE(saved.map.lines[0].vehicles[0].motion);
    const auto* resumed=again.traffic().find(loaded.vehicles[0].car);
    REQUIRE(resumed);
    CHECK(resumed->speed == savedSpeed);
    std::vector<Agent> afterSave;
    again.traffic().appendAgents(*resumed,afterSave);
    REQUIRE(afterSave.size()==beforeSave.size());
    for(std::size_t i=0; i<afterSave.size(); ++i) {
        CHECK(length(afterSave[i].position-beforeSave[i].position)<0.001f);
        CHECK(afterSave[i].yaw==doctest::Approx(beforeSave[i].yaw));
    }
    CHECK(loaded.vehicles[0].condition == history.condition);
    CHECK(loaded.vehicles[0].upkeep == history.upkeep);
    CHECK(loaded.vehicles[0].worn == history.worn);
    CHECK(loaded.vehicles[0].earned == history.earned);
    CHECK(loaded.vehicles[0].earnedLastMonth == history.earnedLastMonth);
    CHECK(loaded.vehicles[0].breakdowns == history.breakdowns);
    CHECK(loaded.vehicles[0].carried == history.carried);
    CHECK(loaded.vehicles[0].metres == doctest::Approx(made->vehicles[0].metres).epsilon(0.01));
    const auto restoredCheckpoint=again.saveMap();
    REQUIRE(restoredCheckpoint.citizenSchedules.size()==checkpoint.citizenSchedules.size());
    CHECK(restoredCheckpoint.citizenDrivers==checkpoint.citizenDrivers);
    CHECK(again.citizens().owners()==simulation.citizens().owners());
    CHECK(again.citizens().parked()==simulation.citizens().parked());
    for(std::size_t i=0;i<checkpoint.citizenSchedules.size();++i) {
        const auto& oldSchedule=checkpoint.citizenSchedules[i];
        const auto& restoredSchedule=restoredCheckpoint.citizenSchedules[i];
        CHECK(restoredSchedule.ownedModel==oldSchedule.ownedModel);
        CHECK(restoredSchedule.vehicleModel==oldSchedule.vehicleModel);
        CHECK(restoredSchedule.eagerness==oldSchedule.eagerness);
        CHECK(restoredSchedule.parking==oldSchedule.parking);
        if(oldSchedule.state==0) {
            CHECK(restoredSchedule.state==0);
            CHECK(restoredSchedule.trip.start==oldSchedule.trip.start);
            CHECK(restoredSchedule.trip.target==oldSchedule.trip.target);
            CHECK(restoredSchedule.trip.timer==oldSchedule.trip.timer);
            CHECK(restoredSchedule.trip.planned==oldSchedule.trip.planned);
            CHECK(restoredSchedule.trip.plan==oldSchedule.trip.plan);
        }
    }

    REQUIRE(restoredCheckpoint.drivers.size()==checkpoint.drivers.size());
    for(const auto& driver:checkpoint.drivers) {
        const auto found=std::find_if(restoredCheckpoint.drivers.begin(),restoredCheckpoint.drivers.end(),
            [&](const auto& d){return d.trip.citizen==driver.trip.citizen;});
        REQUIRE(found!=restoredCheckpoint.drivers.end());
        CHECK(found->model==driver.model);
        CHECK(found->ownedModel==driver.ownedModel);
        CHECK(again.citizens().info(driver.trip.citizen).state==Citizens::State::Driving);
        REQUIRE(found->motion.has_value()==driver.motion.has_value());
        if(driver.motion) {
            CHECK(found->motion->path==driver.motion->path);
            CHECK(found->motion->route==driver.motion->route);
            CHECK(found->motion->s==driver.motion->s);
            CHECK(found->motion->speed==driver.motion->speed);
            CHECK(found->tint.x==driver.tint.x);
        }
    }

    REQUIRE(restoredCheckpoint.walkers.size()==savedWalkers.size());
    for(const auto& walker:savedWalkers) {
        const auto found=std::find_if(restoredCheckpoint.walkers.begin(),restoredCheckpoint.walkers.end(),[&](const auto& w){return w.trip.citizen==walker.trip.citizen;});
        REQUIRE(found!=restoredCheckpoint.walkers.end());
        CHECK(found->state==walker.state); CHECK(found->phase==walker.phase);
        CHECK(found->model==walker.model); CHECK(found->used==walker.used);
        CHECK(found->person.path==walker.person.path);
        CHECK(length(found->person.position-walker.person.position)<0.0001f);
        CHECK(found->person.phase==walker.person.phase);
        CHECK(found->journey.size()==walker.journey.size());
        CHECK(static_cast<unsigned>(again.citizens().info(walker.trip.citizen).state)==walker.state);
    }
    const auto restoredPassengers=restoredCheckpoint.passengers;
    REQUIRE(restoredPassengers.size()==savedPassengers.size());
    for(const auto& passenger:savedPassengers) {
        const auto found=std::find_if(restoredPassengers.begin(),restoredPassengers.end(),[&](const auto& p){return p.ride.citizen==passenger.ride.citizen;});
        REQUIRE(found!=restoredPassengers.end());
        CHECK(found->vehicle==passenger.vehicle); CHECK(found->since==passenger.since);
        CHECK(found->paid==passenger.paid); CHECK(found->restPaid==passenger.restPaid);
        CHECK(found->rest.size()==passenger.rest.size());
        CHECK(found->pendingArrival==passenger.pendingArrival);
        CHECK(found->arrivalDelay==passenger.arrivalDelay);
        CHECK(found->arrivalFrom==passenger.arrivalFrom);
        CHECK(again.citizens().info(passenger.ride.citizen).state==Citizens::State::Riding);
    }
    const double driven = loaded.vehicles[0].metres;
    for (int i = 0; i < 400; ++i) again.update(1);
    CHECK(again.transit().lines()[0].vehicles[0].metres > driven + 200);
    for(const auto& [id,target]:savedRiders) {
        const auto info=again.citizens().info(id);
        CHECK(info.state==Citizens::State::Idle);
        REQUIRE(info.start!=Citizens::kNowhere);
        CHECK(length(saved.placements[info.start].position-target)<0.001f);
    }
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
    // The same positional call linepanel.script uses when a passenger pays.
    ui::installSounds(engine);
    engine.enableSounds(true);
    const auto ticket = in.run(R"(
$bus = $line.getVehicles()[0];
$tone = new_sound(this);
$tone.load("/metro/sounds/2. Menu button click positive1 (long).wav");
$tone.volume = 0.6;
$tone.minDistance = 50;
$tone.maxDistance = 300;
$bus.playSound($tone);
$bus.playSound($tone);
)", "ticket-sound.script");
    for (const auto& e : in.errors()) MESSAGE(e);
    REQUIRE(in.errors().empty());
    const auto paidBus = std::dynamic_pointer_cast<ui::GridVehicle>(ticket->variables.at("bus").object());
    REQUIRE(paidBus);
    REQUIRE(paidBus->place());
    auto sounds = grid->simulation()->takeScriptSounds();
    REQUIRE(sounds.size() == 1);
    CHECK(sounds.front().source == paidBus->soundSource());
    CHECK(length(sounds.front().position - *paidBus->place()) < 0.01f);
    CHECK(sounds.front().sound.volume == doctest::Approx(0.6f));
    CHECK(sounds.front().sound.minDistance == 50);
    CHECK(sounds.front().sound.maxDistance == 300);
    CHECK_FALSE(sounds.front().focused);
    paidBus->set(in, "forceSounds", script::Value(true));
    CHECK(grid->focusedSoundVehicle() == paidBus->soundSource());
    script::Value ignored;
    REQUIRE(paidBus->call(in, "playSound", {ticket->variables.at("tone")}, ignored));
    sounds = grid->simulation()->takeScriptSounds();
    REQUIRE(sounds.size() == 1);
    CHECK(sounds.front().focused);
    paidBus->set(in, "forceSounds", script::Value(false));
    CHECK(grid->focusedSoundVehicle() == Traffic::kNone);
    engine.enableSounds(false);
    REQUIRE(paidBus->call(in, "playSound", {ticket->variables.at("tone")}, ignored));
    CHECK(grid->simulation()->takeScriptSounds().empty());
    const auto bus = in.run("$bus = $line.getVehicles()[0]; $bus.condition = 0.001;", "worn.script")->variables.at("bus");
    for (int i = 0; i < 120 && !seen("fixed"); ++i) grid->advance(1);
    CHECK(seen("broken") >= 1);
    CHECK(seen("fixed") >= 1);
    CHECK(in.member(bus, "travelDistance").toFloat() > 1000);
    // The realistic wear option, as player.script and linepanel.script call it.
    const auto month = in.run("$bus = $line.getVehicles()[0]; $bus.opencimUpkeep = 80; $bus.condition = 0.9; $wear = $bus.opencimWear(0.5, 80, 1.0);", "wear.script");
    CHECK(in.errors().empty());
    const Transit::Vehicle& worn = grid->simulation()->transit().lines()[0].vehicles[0];
    CHECK(worn.upkeep == 80);
    CHECK(month->variables.at("wear").toFloat() == doctest::Approx(worn.condition));
    CHECK(worn.condition < 0.9f);
    CHECK(worn.worn > 0);
    // The scripts own the vehicles: they do not go to OpenCiM's depot.
    in.run("delete $bus; delete $line;", "end.script");
    CHECK(in.errors().empty());
    CHECK(grid->simulation()->transit().lines().empty());
    CHECK(grid->simulation()->transit().depot().empty());
}

TEST_CASE("text width is that of the whole line, as the news ticker needs") {
    Vfs* vfs = game();
    if (!vfs) return;
    ui::UiEngine engine(*vfs, std::filesystem::temp_directory_path() / "opencim-test-ticker");
    engine.start(1440, 900);
    script::Interpreter& in = engine.interpreter();
    // As petitionbar.script: a control 100 wide, then widened to its text.
    const auto made = in.run(R"(
with ($text = new_control(null)) {
  .setRect(0, 0, 100, 20);
  .textAlign = ALIGN_MIDDLE;
  .setFont("metro/fonts/tahoma-8", 0xFFCCCCCC, 15, 15, -2, 3, "fr");
  .text = "Un incendie fait rage ! Les pompiers sont en route.";
}
$narrowHeight = $text.getTextHeight();
$width = $text.getTextWidth();
$text.width = $width + 2;
$wideHeight = $text.getTextHeight();
)", "ticker.script");
    for (const auto& e : in.errors()) MESSAGE(e);
    REQUIRE(in.errors().empty());
    const double width = made->variables.at("width").toFloat();
    CHECK(width > 200);
    // Laid out in the control's width, the height still counts wrapped lines
    // (the petition panel sizes its text with it).
    CHECK(made->variables.at("narrowHeight").toFloat() > made->variables.at("wideHeight").toFloat());
}

TEST_CASE("realistic economy closes current fares and ages the saved fleet once per accounting month") {
    Vfs* vfs = game();
    if (!vfs) return;
    campaign::Fixture f(*vfs, 9, "$realisticEconomy = true;\n$realisticCapacity = true;\n$realisticWear = true;\n");
    auto& in = f.engine.interpreter();
    const auto clock = f.eval("MAIN.$mainClock").object();
    REQUIRE(clock);
    REQUIRE(f.engine.act(R"(run:$fleet = values MAIN.$gameData.$ownVehicles; $first = $fleet[0];)"));
    REQUIRE(f.eval("#$fleet").toInt() > 0);
    const auto close = [&](int sales) {
        REQUIRE(f.engine.act("run:MAIN.$gameData.$currentProfit = [" + std::to_string(sales) +
            ",0,0,0,0]; MAIN.$gameData.$currentPenalties = 17; MAIN.$gameData.$currentSales = 0;"));
        const auto cash = f.eval("MAIN.$playerData.$scenarioData.$money").toInt();
        in.fire(clock, "onAccountsMonth");
        CHECK(f.eval("MAIN.$gameData.$monthlyProfit").toInt() == sales + 17);
        CHECK(f.eval("MAIN.$gameData.$currentProfit[0]").toInt() == 0);
        CHECK(f.eval("MAIN.$gameData.$totalMonthlyProfitHistory[#MAIN.$gameData.$totalMonthlyProfitHistory-1] - MAIN.$gameData.$monthlyExpenses").toInt() == sales + 17);
        CHECK(f.eval("MAIN.$playerData.$scenarioData.$money - MAIN.$gameData.$monthlyExpenses + MAIN.$gameData.$purchaseExpenses").toInt() == cash);
        CHECK(f.eval("MAIN.$gameData.$vMaintenanceExpenses").toInt() < 0);
        CHECK(f.eval("MAIN.$gameData.$energyExpenses").toInt() < 0);
    };
    close(17000);
    REQUIRE(f.engine.act("run:$base = 0; foreach (MAIN.$grid.lines.children()) { foreach (.getVehicles()) { "
                         "$o = .getModel(); $base += int(MAIN.$gameData.$maintenanceLevel[$o.$type] * $o.$price * 0.0005); } }"));
    CHECK(f.eval("$base").toInt() > 0);
    CHECK(f.eval("-MAIN.$gameData.$vMaintenanceExpenses").toInt() > f.eval("$base").toInt());
    const auto age = f.eval(R"($first["opencimAgeMonths"])").toInt();
    REQUIRE(age > 0);
    close(23000);
    CHECK(f.eval(R"($first["opencimAgeMonths"])").toInt() == age + 1);
    clock->set(in, "accountingPhase", script::Value(std::int64_t{31234567890LL}));
    REQUIRE(f.engine.act(R"(run:MAIN.$playerData.saveData("memory/economy.script"); $saved = load "/memory/economy.script"; $savedFleet = values $saved.$ownVehicles;)"));
    CHECK(f.eval(R"($savedFleet[0]["opencimAgeMonths"])").toInt() == age + 1);
    CHECK(f.eval("$saved.$opencimAccountingPhase").toInt() == 31234567890LL);
    // Exercise the actual controls and their deferred macros, including the
    // line list's whole units and the inspector's cents.
    REQUIRE(f.engine.act("run:MAIN.$hqpanel.selectTab(3); MAIN.$hqpanel.$tabs[3].calculateMaintenanceCosts(); "
                         "foreach (MAIN.$grid.lines.children()) { if (#.getVehicles() > 0) { MAIN.$linepanel.$selectedType = .type; MAIN.$linepanel.$selectedLine = current; MAIN.$linepanel.show(); break; } } "
                         "MAIN.$linevehicles.show(); $row = MAIN.$linevehicles.$items[0]; $bus = $row.$vehicle; "
                         "MAIN.$secondaryView.updateInfoItems(null, $bus);"));
    const auto bus = f.eval("$bus").object();
    REQUIRE(bus);
    const auto checkAmount = [&](const char* path, Money expected) {
        INFO(path);
        const auto label = std::dynamic_pointer_cast<ui::Control>(f.eval(path).object());
        REQUIRE(label);
        REQUIRE_FALSE(label->args.empty());
        const auto& amount = label->args.front();
        CHECK((amount.callable() ? in.call(amount) : amount).toInt() == expected);
        CHECK(label->shownText(in) == ui::expandPattern(label->text, {script::Value(expected)}));
    };
    checkAmount("MAIN.$hqpanel.$tabs[3].$totalMaintenanceCostTitle",
                f.eval("-MAIN.$gameData.$vMaintenanceExpenses - MAIN.$gameData.$sMaintenanceExpenses").toInt());
    const Money expenses = f.eval(R"(MAIN.$gameData.$ownVehicles[$bus.$id]["fuelExpenses"] - $bus.opencimOperatingCost(int($bus.getModel().$price * MAIN.$gameData.$maintenanceLevel[$bus.getModel().$type] * 0.0005)))").toInt();
    REQUIRE(expenses < 0);
    checkAmount("$row.$expensesItem", expenses / 100);
    checkAmount(R"(MAIN.$secondaryView.$infoItemMap["expenses"].$text)", expenses);

    REQUIRE(f.engine.act("run:MAIN.$playerData.$scenarioData.$money = 2000000000;"));
    in.fire(bus, "onBroken");
    CHECK(f.eval("MAIN.$gameData.$currentPurchases").toInt() < 0);
    CHECK(f.eval("MAIN.$playerData.$scenarioData.$money").toInt() == Company::kUnlimited);
    in.fire(clock, "onAccountsMonth");
    CHECK(f.eval("MAIN.$playerData.$scenarioData.$money").toInt() == Company::kUnlimited);
    CHECK(f.eval("MAIN.$gameData.$monthlyExpenses").toInt() < 0);
    for (const auto& error : in.errors()) MESSAGE(error);
    CHECK(in.errors().empty());
}

TEST_CASE("the realistic wear option changes the game's month end and line panels") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-wear";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    {
        ui::UiEngine original(*vfs, user);
        CHECK(original.readFile("metro/scripts/player.script")->find("opencimWear") == std::string::npos);
        CHECK(original.readFile("metro/scripts/player.script")->find("opencimOperatingCost") == std::string::npos);
    }
    std::ofstream(user / "settings.script", std::ios::binary) << "$realisticWear = true;\r\n";
    ui::UiEngine engine(*vfs, user);
    const std::string player = engine.readFile("metro/scripts/player.script").value_or("");
    CHECK(player.find("$transportVehicle.opencimWear(") != std::string::npos);
    CHECK(player.find("$targetCondition") == std::string::npos);
    CHECK(player.find("onAccountsMonth") != std::string::npos); // the realistic time change stays
    for (const char* panel : {"metro/ui/linepanel/linepanel.script", "addons/lineStatisticsPlus/scripts/linepanel.script"})
        if (vfs->exists(panel)) CHECK(engine.readFile(panel).value_or("").find("$bus.opencimUpkeep") != std::string::npos);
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

TEST_CASE("the subway tool lays a tunnel from a station's end pointed at another depth") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-subway-tool";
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
    int n = 0;
    const auto eval = [&](const std::string& e) {
        return engine.interpreter().evaluate("return (" + e + ");", "test#subway" + std::to_string(++n), nullptr);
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
    auto grid = engine.grid();
    REQUIRE(grid);
    Simulation& sim = *grid->simulation();
    sim.company().setMoney(100000000);
    const float cs = grid->city()->map.cellSize;
    const auto centre = grid->ground(720, 450);
    REQUIRE(centre);
    // A station at the default depth (-3) near the middle of the view.
    MetroLayout::Plan station;
    // The closest free place to the middle of the view, going round it.
    for (int ring = 0; ring < 12 && !station.refusal.empty() == !station.pieces.empty(); ++ring)
        for (int i = -ring; i <= ring && (station.pieces.empty() || !station.refusal.empty()); ++i)
            for (int j = -ring; j <= ring; ++j) {
                if (std::max(std::abs(i), std::abs(j)) != ring) continue;
                station = sim.planStation("station_metrou0", *centre + Vec3{static_cast<float>(i) * 12.0f, 0, static_cast<float>(j) * 12.0f}, 0);
                if (station.refusal.empty() && !station.pieces.empty()) break;
            }
    REQUIRE(station.refusal.empty());
    REQUIRE(sim.buildMetro(station));
    run(0.5);
    int ex = 0, ez = 0, depth = 0;
    std::uint32_t deadEnd = MetroLayout::kNone;
    for (const auto& p : station.pieces)
        if (p.def->name == "metro_subway_deadend") {
            const auto [nx, nz] = MetroLayout::nodeOf(*p.def, p.rotation, p.x, p.z);
            if (deadEnd == MetroLayout::kNone || nx > ex) {
                ex = nx;
                ez = nz;
                depth = p.height;
                deadEnd = 0;
            }
        }
    REQUIRE(deadEnd == 0);
    // The subway tool one level above the station: the underground view opens.
    eval("MAIN.$toolbar.selectTool(GRIDMODE_LAY_TRACK, GRIDMETRO_SUBWAY, 0, false, true)");
    run(0.5);
    eval("MAIN.$player.toolSize = -2");
    run(0.5);
    REQUIRE(grid->underground());
    const auto screen = [&](float x, float z, int height) {
        const auto p = grid->project({(x + 2) * cs, static_cast<float>(height) * GridMap::kHeightUnit, (z + 2) * cs});
        REQUIRE(p);
        return *p;
    };
    // From the station's east end, seen where it lies, towards the north: the
    // track leaves the dead end turning by 45 degrees (FUN_100f4790).
    const auto a = screen(static_cast<float>(ex), static_cast<float>(ez), depth);
    const auto b = screen(static_cast<float>(ex + 8), static_cast<float>(ez - 24), -2 * MetroLayout::kLevel);
    const std::size_t before = sim.metroPieces();
    engine.mouseMove(a.first + 3, a.second);
    run(0.05);
    engine.mouseMove(a.first, a.second);
    run(0.05);
    engine.mouseButton(0, true);
    run(0.1);
    for (int i = 1; i <= 12; ++i) {
        engine.mouseMove(a.first + (b.first - a.first) * static_cast<float>(i) / 12, a.second + (b.second - a.second) * static_cast<float>(i) / 12);
        run(0.05);
    }
    engine.mouseButton(0, false);
    run(0.5);
    CHECK(sim.metroPieces() > before + 5);
    // The station's end is now a track that goes on: no dead end left there.
    bool stillDeadEnd = false;
    for (const Simulation::Thing t : sim.builtThings())
        if (const auto p = sim.standing(t); p && p->def->name == "metro_subway_deadend") {
            const int cx = static_cast<int>(std::floor(p->position.x / cs)), cz = static_cast<int>(std::floor(p->position.z / cs));
            if (cx >= ex && cx < ex + 4 && cz >= ez && cz < ez + 4 && std::abs(p->position.y - static_cast<float>(depth) * GridMap::kHeightUnit) < 0.5f) stillDeadEnd = true;
        }
    CHECK_FALSE(stillDeadEnd);
}

TEST_CASE("tunnels leave an underground station towards another depth in every direction away from it") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const float cs = city.map.cellSize;
    MetroLayout::Plan station;
    for (int tries = 0; tries < 400 && (station.pieces.empty() || !station.refusal.empty()); ++tries)
        station = simulation.planStation("station_metrou0", city.center() + Vec3{static_cast<float>(tries % 20) * 36.0f - 360, 0, static_cast<float>(tries / 20) * 36.0f - 360}, 0);
    REQUIRE(station.refusal.empty());
    REQUIRE(simulation.buildMetro(station));
    // The west end: its dead end goes east, into the station.
    int ex = 1 << 20, ez = 0;
    for (const auto& p : station.pieces)
        if (p.def->name == "metro_subway_deadend")
            if (const auto [nx, nz] = MetroLayout::nodeOf(*p.def, p.rotation, p.x, p.z); nx < ex) std::tie(ex, ez) = std::pair{nx, nz};
    const int depth = station.pieces.front().height;
    const auto at = [&](int x, int z) { return Vec3{(static_cast<float>(x) + 2) * cs, 0, (static_cast<float>(z) + 2) * cs}; };
    // Towards north-west, west, south-west and straight north or south: the
    // first step turns 45 degrees off the dead end at most (FUN_100f4790),
    // then the track climbs to the tool's depth by slopes of 0x80, the
    // pieces without a slope keeping the height reached (FUN_100f2550).
    for (const auto& [dx, dz] : std::vector<std::pair<int, int>>{{-24, -16}, {-24, 0}, {-24, 16}, {-4, -32}, {-4, 32}})
        for (const int level : {-2, -3, -4}) {
            const MetroLayout::Plan track = simulation.planMetro(at(ex, ez), at(ex + dx, ez + dz), MetroLayout::Kind::Subway, level);
            INFO(dx << "," << dz << " level " << level << ": " << track.refusal);
            CHECK(track.refusal.empty());
            CHECK(track.removed.size() == 1);
            REQUIRE_FALSE(track.pieces.empty());
            CHECK(track.pieces.front().height == depth);
            const int far = track.pieces[track.way.size() - 1].height;
            if (level * MetroLayout::kLevel > depth) CHECK(far > depth);
            if (level * MetroLayout::kLevel == depth) CHECK(far == depth);
            for (std::size_t i = 1; i < track.way.size(); ++i) CHECK(std::abs(track.pieces[i].height - track.pieces[i - 1].height) <= MetroLayout::kRise);
        }
}

TEST_CASE("two new underground stations joined by a new track carry a metro line") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    const float cs = city.map.cellSize;
    const Vec3 middle = city.center();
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
    // Two stations along x, 600 m apart, wherever both fit near the middle
    // and the track between them stays under the ground (not under the river).
    MetroLayout::Plan first, second;
    Vec3 a;
    for (int tries = 0; tries < 400; ++tries) {
        a = middle + Vec3{static_cast<float>(tries % 20) * 36.0f - 360, 0, static_cast<float>(tries / 20) * 36.0f - 360};
        first = simulation.planStation("station_metrou0", a, 0);
        second = simulation.planStation("station_metrou0", a + Vec3{600, 0, 0}, 0);
        if (first.refusal.empty() && second.refusal.empty()
            && simulation.planMetro(end(first, true), end(second, false), MetroLayout::Kind::Subway).refusal.empty()) break;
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
    // A served platform protects its entire station from the bulldozer.
    const auto platform = simulation.thingOf(stops.front());
    const auto station = simulation.wholeOf(platform, true);
    REQUIRE(simulation.standing(station));
    CHECK_FALSE(simulation.demolish(platform));
    CHECK_FALSE(simulation.demolish(station));
    REQUIRE(simulation.standing(platform));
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

    // A newly built subway must survive a save during a moving train's
    // journey, including its station connections and its active cab.
    for (int i = 0; i < 100; ++i) {
        const auto* car = simulation.traffic().find(made->vehicles.front().car);
        if (car && car->speed > 1) break;
        simulation.update(1);
    }
    const auto* moving = simulation.traffic().find(made->vehicles.front().car);
    REQUIRE(moving);
    REQUIRE(moving->speed > 1);
    std::vector<Agent> beforeSave;
    simulation.traffic().appendAgents(*moving, beforeSave);
    const float speed = moving->speed;
    const bool reversed = moving->reversed;
    const City saved = City::fromMap(*vfs, GridMap::parse(simulation.saveMap().write()),
                                    ObjectCatalog::forMap(*vfs, city.path), city.path);
    Simulation resumed(*vfs, saved, Simulation::Options{1, 0, false});
    REQUIRE(resumed.transit().lines().size() == 1);
    const auto& restored = resumed.transit().lines().front();
    REQUIRE(restored.vehicles.size() == 1);
    for (const auto& hop : restored.hops) CHECK_FALSE(hop.route.empty());
    const auto* train = resumed.traffic().find(restored.vehicles.front().car);
    REQUIRE(train);
    CHECK(train->speed == speed);
    CHECK(train->reversed == reversed);
    std::vector<Agent> afterLoad;
    resumed.traffic().appendAgents(*train, afterLoad);
    REQUIRE(beforeSave.size() == afterLoad.size());
    for (std::size_t i = 0; i < beforeSave.size(); ++i)
        CHECK(length(beforeSave[i].position - afterLoad[i].position) < 0.001f);
    const double metres = restored.vehicles.front().metres;
    bool turnedAfterLoad = false;
    for (int i = 0; i < 240; ++i) {
        resumed.update(1);
        if (const auto* current = resumed.traffic().find(restored.vehicles.front().car))
            turnedAfterLoad |= current->reversed != reversed;
    }
    CHECK(turnedAfterLoad);
    CHECK(restored.vehicles.front().metres > metres + 600);
}

TEST_CASE("saved helicopter lines fly between their heliports") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/scenario06/map.grid");
    Simulation simulation(*vfs, city, Simulation::Options{1, 0, false});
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
        const auto index = static_cast<std::size_t>(l - transit.lines().data());
        const auto& native = city.map.nativeVehicles.at(city.map.lines[index].vehicles.front().nativeVehicle - 1);
        REQUIRE(native.current >= 0x80000000u);
        const auto* helicopter = simulation.traffic().find(l->vehicles.front().car);
        REQUIRE(helicopter);
        CHECK_FALSE(helicopter->halted);
        CHECK_FALSE(l->vehicles.front().standing);
        CHECK(helicopter->speed == doctest::Approx(native.speed * city.map.cellSize));
        const auto& flight = native.flight.at(native.current & 0x7fffffffu);
        const Vec3 origin{city.map.width * city.map.cellSize * 0.5f, 0, city.map.depth * city.map.cellSize * 0.5f};
        const auto at = simulation.network().position(helicopter->path[helicopter->at], helicopter->s);
        const auto reference = origin + flight.from + (flight.to - flight.from) * (native.distance / flight.length);
        MESSAGE("Native helicopter position error " << length(at - reference) << " m");
        CHECK(length(at - reference) < 0.2f);
    }
    const auto saved = GridMap::parse(simulation.saveMap().write());
    const City reloaded = City::fromMap(*vfs, saved, city.catalog, city.path);
    Simulation resumed(*vfs, reloaded, Simulation::Options{1, 0, false});
    for (const auto id : lines) {
        const auto* original = simulation.traffic().find(transit.line(id)->vehicles.front().car);
        const auto* restored = resumed.traffic().find(resumed.transit().line(id)->vehicles.front().car);
        REQUIRE(original);
        REQUIRE(restored);
        CHECK(restored->speed == original->speed);
        CHECK_FALSE(restored->halted);
        const auto before = simulation.network().position(original->path[original->at], original->s);
        const auto after = resumed.network().position(restored->path[restored->at], restored->s);
        CHECK(length(before - after) < 0.001f);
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
    // Both buses start together from the first stop (linepanel.script only
    // calls $line.addVehicle), so the second follows the first and finds the
    // stops empty: about 5 passengers every 50 s, all in the first bus.
    CHECK(transit.line(line)->carried >= 15);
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
    options.realisticEconomy = true;
    options.realisticCity = true;
    Simulation open(*vfs, city, options);
    for (const float cars : {60.0f, 80.0f, 100.0f}) {
        const float reduced = CitizenRules::carMultiplier(open.citizens().count(), cars);
        CHECK(open.driverShare(reduced) == doctest::Approx((reduced + cars * 0.01f) / 2));
    }
    Simulation original(*vfs, city, Simulation::Options{1, 0, false});
    for (std::size_t t = 0; t < open.transit().types().size(); ++t) {
        CHECK(original.transit().types()[t].doors == 1);
        CHECK(original.transit().types()[t].operatingPremium == 0);
        const auto& type = open.transit().types()[t];
        if (type.name == "bus07") CHECK(type.operatingPremium == 1075);
        if (type.name == "tram-06") CHECK(type.operatingPremium == 2500);
        if (type.name == "helicopter-01") CHECK(type.operatingPremium == 0);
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
            CHECK(engine.interpreter().evaluate("return MAIN.$language;", "active-language-setting", nullptr).toString() == "fr");
            CHECK(strings->variables.at("menu_graphics_button").toString() == "Graphismes");
            REQUIRE(engine.act("click:GÉNÉRAL"));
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
            const auto& sounds = simulation.vehicleSounds();
            const auto sound = std::find_if(sounds.begin(), sounds.end(), [&](const auto& v) { return v.id == car.id; });
            REQUIRE(sound != sounds.end());
            if (car.emergency && !car.halted) CHECK(sound->siren != Visit::None);
            else CHECK(sound->siren == Visit::None);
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

TEST_CASE("fires burn on buildings with fire engines of the era standing in the streets for 120 s") {
    Vfs* vfs = game();
    if (!vfs) return;
    City city = City::load(*vfs, "metro/maps/berlin.grid");
    city.map.citizens = 80;
    Simulation simulation(*vfs, city, Simulation::Options{4, 4, false});
    simulation.setDrivers(0);
    REQUIRE(simulation.fireObject());
    CHECK(simulation.fireObject()->engineSound.any());
    simulation.update(1);
    CHECK(simulation.fires().empty()); // one in 2^20 a building and a second: hardly ever in a second
    simulation.startFire();
    simulation.update(1.5f);
    REQUIRE(simulation.fires().size() == 1);
    const Simulation::Fire fire = simulation.fires().front();
    const Placement& building = city.placements[fire.placement];
    CHECK(building.def->type == "GRID_ITEM_BUILDING");
    CHECK(std::hypot(fire.position.x - building.position.x, fire.position.z - building.position.z) < 60);
    CHECK_FALSE(fire.engines.empty());
    CHECK(fire.engines.size() <= 3);
    for (const std::uint32_t id : fire.engines) {
        const Traffic::Car* car = simulation.traffic().find(id);
        REQUIRE(car);
        CHECK(car->halted);
        CHECK(car->emergency);
        const std::string name = simulation.kinds()[simulation.traffic().models()[car->model].units.front().kind].def->name;
        CHECK(name == "era3-fire-engine");
        const auto place = simulation.vehiclePlace(id);
        REQUIRE(place);
        CHECK(length(place->first - fire.position) < 150); // the nearest streets
    }
    bool heard = false;
    for (const auto& v : simulation.vehicleSounds()) heard |= v.steady && v.def == simulation.fireObject();
    CHECK(heard);
    // Berlin has some 2800 buildings that may burn, ten fires an hour: others may start meanwhile.
    const auto burning = [&] {
        return std::any_of(simulation.fires().begin(), simulation.fires().end(), [&](const auto& f) { return f.id == fire.id; });
    };
    for (int second = 0; second < 117; ++second) simulation.update(1);
    CHECK(burning());
    simulation.update(3);
    CHECK_FALSE(burning());
    for (const std::uint32_t id : fire.engines) CHECK_FALSE(simulation.traffic().find(id));
    // No fire while the events are off.
    simulation.setFires(false);
    simulation.startFire();
    for (int second = 0; second < 130; ++second) simulation.update(1);
    CHECK(simulation.fires().empty());
}

TEST_CASE("with services traffic the fire engines drive from the nearest station, put the fire out and go back") {
    Vfs* vfs = game();
    if (!vfs) return;
    City city = City::load(*vfs, "metro/maps/berlin.grid");
    city.map.citizens = 80;
    Simulation::Options options{4, 4, false};
    options.servicesTraffic = true;
    Simulation simulation(*vfs, city, options);
    simulation.setDrivers(0);
    simulation.startFire();
    simulation.update(1.5f);
    REQUIRE_FALSE(simulation.fires().empty());
    const std::uint32_t id = simulation.fires().front().id;
    const Vec3 at = simulation.fires().front().position;
    CHECK(simulation.fires().front().dispatched);
    const auto checkpoint=simulation.saveMap();
    REQUIRE(checkpoint.services);
    REQUIRE_FALSE(checkpoint.services->fires.empty());
    const auto directory=std::filesystem::temp_directory_path()/"opencim-test-service-save";
    std::filesystem::create_directories(directory);
    const auto bytes=checkpoint.write();
    std::ofstream(directory/"map.grid",std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    std::ofstream(directory/"map.scenario")<<vfs->readText("metro/maps/berlin.scenario");
    vfs->mountDirectory(directory,"userdata/saves/services/");
    const auto loaded=City::load(*vfs,"userdata/saves/services/map.grid");
    Simulation resumed(*vfs,loaded,options);
    REQUIRE(resumed.fires().size()==simulation.fires().size());
    const auto restored=resumed.saveMap();
    REQUIRE(restored.services);
    CHECK(restored.services->fireRandom==checkpoint.services->fireRandom);
    CHECK(restored.services->serviceRandom==checkpoint.services->serviceRandom);
    CHECK(restored.services->clock==checkpoint.services->clock);
    CHECK(resumed.fires().front().id==id);
    CHECK(resumed.fires().front().left==simulation.fires().front().left);
    CHECK(resumed.fires().front().waiting.size()==simulation.fires().front().waiting.size());
    REQUIRE(restored.services->cars.size()==checkpoint.services->cars.size());
    for(std::size_t i=0;i<restored.services->cars.size();++i) {
        CHECK(restored.services->cars[i].motion.route==checkpoint.services->cars[i].motion.route);
        CHECK(restored.services->cars[i].motion.s==checkpoint.services->cars[i].motion.s);
        CHECK(restored.services->cars[i].emergency==checkpoint.services->cars[i].emergency);
    }
    for(int second=0;second<700 && std::any_of(resumed.fires().begin(),resumed.fires().end(),[&](const auto& f){return f.id==id;});++second)
        resumed.update(1);
    CHECK(std::none_of(resumed.fires().begin(),resumed.fires().end(),[&](const auto& f){return f.id==id;}));
    const auto fire = [&]() -> const Simulation::Fire* {
        for (const auto& f : simulation.fires())
            if (f.id == id) return &f;
        return nullptr;
    };
    float arrived = -1, out = -1, nearest = 1e9f;
    std::set<std::uint32_t> engines;
    for (int second = 2; second < 700 && fire(); ++second) {
        simulation.update(1);
        const Simulation::Fire* f = fire();
        if (!f) {
            out = static_cast<float>(second);
            break;
        }
        for (const std::uint32_t e : f->engines) {
            engines.insert(e);
            const Traffic::Car* car = simulation.traffic().find(e);
            REQUIRE(car);
            CHECK(car->emergency);
            const auto& sounds = simulation.vehicleSounds();
            const auto sound = std::find_if(sounds.begin(), sounds.end(), [&](const auto& v) { return v.id == e; });
            REQUIRE(sound != sounds.end());
            CHECK(sound->siren == (car->halted ? Visit::None : Visit::Fire));
            if (car->halted) {
                if (arrived < 0) arrived = static_cast<float>(second);
                if (const auto place = simulation.vehiclePlace(e)) nearest = std::min(nearest, length(place->first - at));
            }
        }
    }
    MESSAGE("engines " << engines.size() << ", first there after " << arrived << " s, fire out after " << out << " s");
    CHECK_FALSE(engines.empty());
    REQUIRE(arrived > 2); // they drove there
    CHECK(nearest < 150);
    REQUIRE(out > 0);
    CHECK(out >= Simulation::kFireSeconds);
    CHECK(out >= arrived + Simulation::kFightSeconds);
    // Back to the station, without warning lights.
    bool back = false;
    for (const std::uint32_t e : simulation.returningEngines()) {
        const Traffic::Car* car = simulation.traffic().find(e);
        if (car) CHECK_FALSE(car->emergency);
        back = true;
    }
    CHECK(back);
    for (int second = 0; second < 900 && !simulation.returningEngines().empty(); ++second) simulation.update(1);
    CHECK(simulation.returningEngines().empty());
    for (const std::uint32_t e : engines) CHECK_FALSE(simulation.traffic().find(e));
}

TEST_CASE("a fire in a sandbox game shows the script's flames and puts the news in the ticker") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-fire";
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
    int n = 0;
    const auto eval = [&](const std::string& e) {
        return engine.interpreter().evaluate("return (" + e + ");", "test#fire" + std::to_string(++n), nullptr);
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
    REQUIRE(engine.grid());
    // fire-medium.script: 16 flame emitters, the sparks (carrying their
    // trails) and the smoke.
    const std::vector<EmitterDef> effect = engine.grid()->fireEffect();
    REQUIRE(effect.size() == 18);
    CHECK(effect[0].additive);
    CHECK(effect[0].density == doctest::Approx(40));
    CHECK(effect[0].texture == "effects/particles/lightsmoke.dds");
    CHECK(effect[0].growth == doctest::Approx(1));
    CHECK(effect[0].growUntil == doctest::Approx(6));
    REQUIRE(effect[0].colors.size() == 1);
    CHECK(effect[0].colors[0].first == 0x30FFFF00u);
    CHECK(effect[16].carried.size() == 1);
    CHECK_FALSE(effect[17].additive);
    CHECK(effect[17].gravity.y == doctest::Approx(3));
    const auto fires = eval("MAIN.$gameData.$yearlyFires").toInt();
    eval("MAIN.$grid.startFire = true");
    run(3);
    REQUIRE(engine.grid()->simulation()->fires().size() == 1);
    CHECK(eval("MAIN.$gameData.$yearlyFires").toInt() == fires + 1);
    // The fire engines can be picked: no citizen drives them, the view shows their model.
    const auto& burning = engine.grid()->simulation()->fires().front();
    REQUIRE_FALSE(burning.engines.empty());
    const auto truck = engine.grid()->car(burning.engines.front());
    REQUIRE(truck);
    CHECK(truck->model().ends_with("fire-engine"));
    CHECK(truck->place());
    engine.interpreter().globals["soundTruck"] = script::Value(std::static_pointer_cast<script::Object>(truck));
    eval("MAIN.$secondaryView.setCameraTarget($soundTruck)");
    eval("MAIN.$secondaryView.showCamera()");
    CHECK(engine.grid()->focusedSoundVehicle() == truck->id);
    eval("MAIN.$secondaryView.showData()");
    CHECK(engine.grid()->focusedSoundVehicle() == Traffic::kNone);
    script::Value citizen;
    REQUIRE(truck->call(engine.interpreter(), "getCitizen", {}, citizen));
    CHECK(citizen.isNull());
    for (const std::string& error : engine.interpreter().errors()) FAIL_CHECK(error);
    std::filesystem::remove_all(user);
}

TEST_CASE("accidents: wrecks, debris that close the street, at times the police, and line vehicles back in service") {
    Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city, Simulation::Options{4, 4, false});
    simulation.setFires(false);
    for (int i = 0; i < 60 * 20; ++i) simulation.update(0.05f);
    int crashes = 0, police = 0, debris = 0;
    float longest = 0;
    std::unordered_set<std::uint32_t> wrecks;
    // One reckless driver every 5 s for 4 min.
    for (int i = 0; i < 240 * 20; ++i) {
        if (i % 100 == 0) {
            const auto& cars = simulation.traffic().cars();
            for (std::size_t k = 0; k < cars.size(); ++k)
                if (const auto& c = cars[(k * 7 + static_cast<std::size_t>(i)) % cars.size()]; !c.service && !c.crashed && c.speed > 5) {
                    simulation.traffic().setReckless(c.id);
                    break;
                }
        }
        simulation.update(0.05f);
        for (const auto& c : simulation.traffic().cars())
            if (c.crashed) {
                crashes += wrecks.insert(c.id).second;
                longest = std::max(longest, c.waiting);
                CHECK(length(c.slide) < 10);
            }
        debris = std::max(debris, static_cast<int>(simulation.debris().size()));
        police += std::any_of(simulation.debris().begin(), simulation.debris().end(), [&](const auto& d) { return d.police != Traffic::kNone && simulation.traffic().find(d.police); });
    }
    MESSAGE(crashes << " wrecks, " << debris << " debris at most at once, police there for " << police * 0.05 << " s");
    CHECK(crashes >= 10);
    CHECK(debris > 0);
    CHECK(police > 0);
    CHECK(longest <= Traffic::kLineWreckSeconds + 1);
    // All cleared away in the end, the traffic running again.
    for (int i = 0; i < 130 * 20; ++i) simulation.update(0.05f);
    CHECK(simulation.debris().empty());
    CHECK(simulation.wrecks().empty());
    const auto stats = simulation.traffic().stats();
    MESSAGE(stats.cars << " cars, " << stats.standing << " standing, " << stats.stuck << " stuck");
    CHECK(stats.stuck * 20 < stats.cars);
}

TEST_CASE("with services traffic the emergency services come to an accident and clear it, the injured go to hospital") {
    Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation::Options options{4, 4, false};
    options.servicesTraffic = true;
    Simulation simulation(*vfs, city, options);
    simulation.setFires(false);
    for (int i = 0; i < 40 * 20; ++i) simulation.update(0.05f);
    struct Seen { float arrived = -1; bool ambulance = false, brigade = false, toHospital = false, cleared = false; };
    std::map<std::uint32_t, Seen> seen;
    std::map<std::uint32_t, std::uint32_t> coming; // car, accident
    float passing = 0, longest = 0;
    const auto look = [&] {
        for (const auto& a : simulation.accidents()) {
            Seen& s = seen[a.id];
            longest = std::max(longest, a.age);
            s.cleared |= a.cleared;
            if (a.cleared) CHECK(s.arrived >= 0);
            for (const auto& u : a.units) {
                using Unit = Simulation::Accident::Unit;
                s.ambulance |= u.duty == Visit::Injury;
                s.brigade |= u.duty == Visit::Fire;
                if (u.phase == Unit::Working && s.arrived < 0) s.arrived = a.age;
                const auto* car = u.car == Traffic::kNone ? nullptr : simulation.traffic().find(u.car);
                if (car) passing = std::max(passing, std::abs(car->aside));
                if (car && u.phase == Unit::Leaving) {
                    CHECK(car->emergency == (u.duty == Visit::Injury));
                    s.toHospital |= u.duty == Visit::Injury && !car->halted;
                }
            }
            if (!a.cleared) CHECK(std::any_of(a.wrecks.begin(), a.wrecks.end(), [&](std::uint32_t c) { return simulation.traffic().find(c); }));
        }
    };
    for (int i = 0; i < 300 * 20; ++i) {
        if (i % 500 == 0 && simulation.accidents().size() < 3) {
            int n = 0;
            for (const auto& c : simulation.traffic().cars())
                if (!c.service && !c.crashed && c.speed > 8 && ++n <= 3) simulation.traffic().setReckless(c.id);
        }
        simulation.update(0.05f);
        look();
    }
    for (int i = 0; i < 400 * 20 && !simulation.accidents().empty(); ++i) {
        simulation.update(0.05f);
        look();
    }
    int reached = 0, ambulances = 0, brigades = 0, hospital = 0;
    float mean = 0;
    for (const auto& [id, s] : seen) {
        reached += s.arrived >= 0;
        mean += std::max(0.0f, s.arrived);
        ambulances += s.ambulance;
        brigades += s.brigade;
        hospital += s.toHospital;
    }
    MESSAGE(seen.size() << " accidents, " << reached << " reached, after " << mean / static_cast<float>(std::max(1, reached)) << " s on average; " << ambulances << " with an ambulance, " << hospital
                        << " to hospital, " << brigades << " with the fire brigade; the longest " << longest << " s; at most " << passing << " m aside");
    CHECK(seen.size() >= 4);
    CHECK(reached * 10 >= static_cast<int>(seen.size()) * 7);
    CHECK(ambulances > 0);
    CHECK(ambulances < static_cast<int>(seen.size())); // not every time
    CHECK(hospital > 0);
    CHECK(passing > 1.4f);
    CHECK(simulation.accidents().empty());
    CHECK(simulation.debris().empty());
}

TEST_CASE("a saved game takes its accidents up again: wrecks, debris and the services on their way") {
    Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    for (const bool services : {false, true}) {
        CAPTURE(services);
        Simulation::Options options{4, 4, false};
        options.servicesTraffic = services;
        Simulation simulation(*vfs, city, options);
        simulation.setFires(false);
        for (int i = 0; i < 30 * 20; ++i) simulation.update(0.05f);
        const auto crashed = [](const Simulation& s) {
            std::vector<Vec3> at;
            for (const auto& c : s.traffic().cars())
                if (c.crashed) at.push_back(s.network().position(c.path[c.at], c.s) + c.slide);
            std::sort(at.begin(), at.end(), [](Vec3 a, Vec3 b) { return std::tie(a.x, a.z) < std::tie(b.x, b.z); });
            return at;
        };
        using Unit = Simulation::Accident::Unit;
        const auto busy = [](const Simulation& s) {
            std::size_t n = 0;
            for (const auto& a : s.accidents())
                for (const auto& u : a.units) n += u.car != Traffic::kNone && u.phase != Unit::Done;
            return n;
        };
        bool ready = false;
        for (int i = 0; i < 200 * 20 && !ready; ++i) {
            if (i % 200 == 0) {
                int n = 0;
                for (const auto& c : simulation.traffic().cars())
                    if (!c.service && !c.crashed && c.speed > 8 && ++n <= 3) simulation.traffic().setReckless(c.id);
            }
            simulation.update(0.05f);
            ready = crashed(simulation).size() >= 2 && !simulation.debris().empty() && (!services || busy(simulation) >= 2);
        }
        REQUIRE(ready);
        GridMap map = GridMap::parse(simulation.saveMap().write());
        REQUIRE(map.accidents);
        if (services) {
            // A delayed response must not clear a crash, including after reload.
            for (const bool waiting : {false, true}) {
                GridMap delayed = map;
                for (auto& a : delayed.accidents->accidents) {
                    a.age = 600;
                    if (waiting) {
                        for (auto& u : a.units) {
                            u.car = SavedAccidents::kNone;
                            u.phase = Unit::Waiting;
                            u.after = 10;
                        }
                    }
                }
                const City delayedCity = City::fromMap(*vfs, std::move(delayed), ObjectCatalog::forMap(*vfs, city.path), city.path);
                Simulation late(*vfs, delayedCity, options);
                late.setFires(false);
                for (int i = 0; i < 20; ++i) late.update(0.05f);
                REQUIRE(late.accidents().size() == simulation.accidents().size());
                for (const auto& a : late.accidents()) {
                    CHECK_FALSE(a.cleared);
                    for (const auto id : a.wrecks) {
                        REQUIRE(late.traffic().find(id));
                        CHECK(late.traffic().find(id)->kept);
                    }
                }
            }
        }
        const City again = City::fromMap(*vfs, std::move(map), ObjectCatalog::forMap(*vfs, city.path), city.path);
        Simulation resumed(*vfs, again, options);
        resumed.setFires(false);
        const auto before = crashed(simulation), after = crashed(resumed);
        REQUIRE(after.size() == before.size());
        for (std::size_t i = 0; i < before.size(); ++i) CHECK(length(before[i] - after[i]) < 0.1f);
        REQUIRE(resumed.debris().size() == simulation.debris().size());
        for (std::size_t i = 0; i < resumed.debris().size(); ++i) {
            CHECK(resumed.debris()[i].left == simulation.debris()[i].left);
            CHECK((resumed.debris()[i].closed != 0) == (simulation.debris()[i].closed != 0));
            CHECK((resumed.debris()[i].police == Traffic::kNone) == (simulation.debris()[i].police == Traffic::kNone));
        }
        REQUIRE(resumed.accidents().size() == simulation.accidents().size());
        for (std::size_t i = 0; i < resumed.accidents().size(); ++i) {
            const auto &a = simulation.accidents()[i], &b = resumed.accidents()[i];
            CHECK(a.id == b.id); CHECK(a.age == b.age); CHECK(a.cleared == b.cleared);
            CHECK(a.units.size() == b.units.size());
            for (const std::uint32_t car : b.wrecks) {
                REQUIRE(resumed.traffic().find(car));
                CHECK(resumed.traffic().find(car)->kept == !b.cleared);
            }
        }
        CHECK(busy(resumed) == busy(simulation));
        MESSAGE(before.size() << " wrecks, " << resumed.debris().size() << " debris, " << resumed.accidents().size() << " accidents, " << busy(resumed) << " services out");
        // It goes on to its end: the street is clear again.
        for (int i = 0; i < 420 * 20 && !(resumed.accidents().empty() && resumed.debris().empty() && resumed.wrecks().empty()); ++i) resumed.update(0.05f);
        CHECK(resumed.accidents().empty());
        CHECK(resumed.debris().empty());
        CHECK(resumed.wrecks().empty());
        CHECK_FALSE(resumed.saveMap().accidents);
        if (!services) continue;
        // Taken up without the option, there are no services: time clears the street.
        Simulation without(*vfs, again, Simulation::Options{4, 4, false});
        without.setFires(false);
        CHECK(without.accidents().empty());
        for (int i = 0; i < 150 * 20; ++i) without.update(0.05f);
        CHECK(without.debris().empty());
        CHECK(without.wrecks().empty());
    }
}

TEST_CASE("a line's wreck is saved where it lies, and its line takes it away after its minute") {
    Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/scenario01/map.grid");
    Simulation simulation(*vfs, city, Simulation::Options{4, 4, false});
    simulation.setFires(false);
    const auto wrecked = [](const Simulation& s) {
        std::vector<std::tuple<std::size_t, std::size_t, std::uint32_t>> found;
        const auto& lines = s.transit().lines();
        for (std::size_t l = 0; l < lines.size(); ++l)
            for (std::size_t v = 0; v < lines[l].vehicles.size(); ++v)
                if (const auto* car = s.traffic().find(lines[l].vehicles[v].car); car && car->crashed && car->speed == 0) found.emplace_back(l, v, car->id);
        return found;
    };
    for (int i = 0; i < 300 * 20 && wrecked(simulation).empty(); ++i) {
        if (i % 100 == 0)
            for (const auto& line : simulation.transit().lines())
                for (const auto& v : line.vehicles)
                    if (const auto* car = simulation.traffic().find(v.car); car && car->speed > 5) simulation.traffic().setReckless(car->id);
        simulation.update(0.05f);
    }
    const auto before = wrecked(simulation);
    REQUIRE_FALSE(before.empty());
    const City again = City::fromMap(*vfs, GridMap::parse(simulation.saveMap().write()), ObjectCatalog::forMap(*vfs, city.path), city.path);
    Simulation resumed(*vfs, again, Simulation::Options{4, 4, false});
    resumed.setFires(false);
    const auto after = wrecked(resumed);
    REQUIRE(after.size() == before.size());
    std::vector<std::uint32_t> ids;
    for (std::size_t i = 0; i < before.size(); ++i) {
        CHECK(std::get<0>(before[i]) == std::get<0>(after[i]));
        CHECK(std::get<1>(before[i]) == std::get<1>(after[i]));
        const auto &a = *simulation.traffic().find(std::get<2>(before[i])), &b = *resumed.traffic().find(std::get<2>(after[i]));
        CHECK(length(a.slide - b.slide) < 0.001f);
        CHECK(length(simulation.network().position(a.path[a.at], a.s) - resumed.network().position(b.path[b.at], b.s)) < 0.1f);
        ids.push_back(b.id);
    }
    for (int i = 0; i < 62 * 20; ++i) resumed.update(0.05f);
    for (const std::uint32_t id : ids) CHECK_FALSE(resumed.traffic().find(id));
}

TEST_CASE("the city's trains and the cars take the level crossings in turn, behind their gates") {
    Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/helsinki.grid");
    Simulation simulation(*vfs, city, Simulation::Options{4, 4, false});
    simulation.setFires(false);
    simulation.setWorldVehicles(WorldVehicles::Kind::PassengerTrain, {{"diesel-locomotive", "passenger-carriage", "passenger-carriage"}});
    simulation.setWorldVehicles(WorldVehicles::Kind::CargoTrain, {{"diesel-locomotive", "open-carriage-02", "box-carriage"}});
    simulation.world().setEnabled(true);
    REQUIRE(simulation.levelCrossings().size() == 7);
    CHECK(simulation.animatedItems().size() == 7);
    std::unordered_set<std::uint32_t> over;
    int closings = 0, trains = 0, hits = 0, open = 0, bells = 0;
    std::vector<bool> closed(7);
    for (int i = 0; i < 300 * 4; ++i) {
        simulation.update(0.25f);
        std::vector<Agent> all, rails;
        simulation.world().appendAgents(all);
        std::size_t k = 0;
        for (const auto& v : simulation.world().vehicles())
            for (std::size_t u = 0; u < v.units.size(); ++u, ++k)
                if (v.kind == WorldVehicles::Kind::PassengerTrain || v.kind == WorldVehicles::Kind::CargoTrain) rails.push_back(all[k]);
        for (std::size_t n = 0; n < 7; ++n) {
            const auto& c = simulation.levelCrossings()[n];
            const Vec3 at = city.placements[c.placement].position;
            closings += c.closed && !closed[n];
            closed[n] = c.closed;
            const bool there = std::any_of(rails.begin(), rails.end(), [&](const Agent& r) { return std::hypot(r.position.x - at.x, r.position.z - at.z) < 5; });
            trains += there;
            open += there && c.gates < 1;
            for (const auto& car : simulation.traffic().cars()) {
                std::vector<Agent> units;
                simulation.traffic().appendAgents(car, units);
                for (const Agent& u : units) {
                    if (std::hypot(u.position.x - at.x, u.position.z - at.z) > 12 || std::abs(u.position.y - at.y) > 3) continue;
                    over.insert(car.id);
                    for (const Agent& r : rails) {
                        const Vec3 d = u.position - r.position;
                        const float along = -d.x * std::sin(r.yaw) - d.z * std::cos(r.yaw), across = d.z * std::sin(r.yaw) - d.x * std::cos(r.yaw);
                        hits += std::abs(d.y) < 2.5f && along < r.front && along > -r.rear && std::abs(across) < 2.3f;
                    }
                }
            }
        }
        const std::size_t ringing = static_cast<std::size_t>(std::count(closed.begin(), closed.end(), true));
        bells += static_cast<std::size_t>(std::count_if(simulation.vehicleSounds().begin(), simulation.vehicleSounds().end(),
                                                        [](const auto& s) { return (s.id & 0xf0000000u) == 0x20000000u; })) == ringing;
    }
    MESSAGE(over.size() << " cars over the crossings, closed " << closings << " times, a train there for " << trains * 0.25 << " s");
    CHECK(over.size() > 100);
    CHECK(closings >= 2);
    CHECK(trains > 0);
    CHECK(hits == 0);
    CHECK(open == 0); // the gates are down before the train comes
    CHECK(bells == 300 * 4);
}

TEST_CASE("an accident in a sandbox game is counted and put in the news by the game's script, the wrecks smoke") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-accident";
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
    int n = 0;
    const auto eval = [&](const std::string& e) {
        return engine.interpreter().evaluate("return (" + e + ");", "test#accident" + std::to_string(++n), nullptr);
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
    REQUIRE(engine.grid());
    Simulation& simulation = *engine.grid()->simulation();
    const auto before = eval("MAIN.$gameData.$yearlyCollisions").toInt();
    for (int second = 0; second < 120 && simulation.wrecks().empty(); ++second) {
        for (const auto& c : simulation.traffic().cars())
            if (!c.service && c.speed > 5) {
                simulation.traffic().setReckless(c.id);
                break;
            }
        run(1);
    }
    const auto wrecks = simulation.wrecks();
    REQUIRE(wrecks.size() >= 2);
    CHECK(eval("MAIN.$gameData.$yearlyCollisions").toInt() > before);
    const auto smoke = engine.grid()->wreckEffect(simulation.kinds()[wrecks.front().kind].def->name);
    REQUIRE(smoke.size() == 1);
    CHECK(smoke[0].density == doctest::Approx(20));
    CHECK(smoke[0].autoemit);
    for (const std::string& error : engine.interpreter().errors()) FAIL_CHECK(error);
    std::filesystem::remove_all(user);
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

TEST_CASE("fullscreen applies without a restart dialog and back leaves the settings") {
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
    REQUIRE(engine.act("click:@768,240")); // full screen
    REQUIRE(engine.act("click:OK"));
    run(2);
    CHECK_FALSE(engine.interpreter().evaluate("return MAIN.$settings.$fullscreen;", "fullscreen", nullptr).truthy());
    REQUIRE(engine.act("click:Graphics")); // the settings again
    REQUIRE(engine.act("click:Cancel"));
    run(2);
    REQUIRE(engine.act("run:MAIN.$settings.$audiodevice = \"Legacy device\""));
    REQUIRE(engine.act("click:Audio"));
    run(2);
    REQUIRE(engine.act("run:MAIN.$main.$submenu.selectDevice(\"Default\")"));
    REQUIRE(engine.act("click:OK"));
    run(2);
    CHECK(engine.interpreter().evaluate("return MAIN.$settings.$audiodevice;", "audio-device", nullptr).toString() == "Default");
    REQUIRE(engine.act("key:Esc"));
    run(2);
    CHECK(engine.act("click:New game"));
    for (const std::string& e : engine.interpreter().errors()) FAIL_CHECK(e);
    std::filesystem::remove_all(user);
}


TEST_CASE("realistic time locks the day duration and preserves the custom cycle") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-realistic-time";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string file = vfs->readText("metro/defaults/settings.script");
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary)
        << file << "\n$dayMinutes = 48;\n$realisticTime = true;\n";

    ui::UiEngine engine(*vfs, user);
    engine.start(1440, 900);
    const auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
    };
    int evaluated = 0;
    const auto eval = [&](const std::string& expression) {
        return engine.interpreter().evaluate("return " + expression + ";", "test#time" + std::to_string(++evaluated), nullptr);
    };
    const std::string menu = "MAIN.$main.$submenu";
    const auto open = [&] {
        REQUIRE(engine.act("click:GENERAL"));
        run(2);
    };
    const auto checkLocked = [&] {
        CHECK_FALSE(eval(menu + ".$dayMinutesSlider.enabled").truthy());
        CHECK_FALSE(eval(menu + ".$dayMinutesSlider.$handle.enabled").truthy());
        CHECK(eval(menu + ".$dayMinutesSlider.$value").toInt() == 24);
        CHECK(eval(menu + ".$dayMinutesItem.text").toString() == "Length of a day: 24 min (realistic time)");
    };
    run(12);
    REQUIRE(engine.act("click:Settings"));
    run(2);
    open();
    checkLocked();
    CHECK(eval("#" + menu + ".$weatherNames").toInt() == RemasteredSettings::WeatherCount);
    eval(menu + ".selectWeather(9)");
    CHECK_FALSE(eval(menu + ".$realisticEconomy").truthy());
    REQUIRE(engine.act("click:@272,626")); // Realistic economy checkbox
    CHECK(eval(menu + ".$realisticEconomy").truthy());
    CHECK_FALSE(eval(menu + ".$lineStatisticsPlus").truthy());
    REQUIRE(engine.act("click:@272,426")); // Line Statistics Plus checkbox
    CHECK(eval(menu + ".$lineStatisticsPlus").truthy());
    eval(menu + ".setRealisticTime(false)");
    CHECK(eval(menu + ".$dayMinutesSlider.enabled").truthy());
    CHECK(eval(menu + ".$dayMinutesSlider.$handle.enabled").truthy());
    CHECK(eval(menu + ".$dayMinutesSlider.$value").toInt() == 48);
    eval(menu + ".setRealisticTime(true)");
    eval(menu + ".setLockYear(true)");
    // Even a callback already queued before the option changed cannot alter it.
    eval(menu + ".setDayMinutes()");
    checkLocked();
    REQUIRE(engine.act("click:OK"));
    run(2);
    std::ifstream in(user / "settings.script", std::ios::binary);
    RemasteredSettings settings;
    settings.read(std::string(std::istreambuf_iterator<char>(in), {}));
    CHECK(settings.realisticTime);
    CHECK(settings.realisticEconomy);
    CHECK(settings.weather == RemasteredSettings::WeatherOvercast);
    CHECK(settings.lockYear);
    CHECK(settings.lineStatisticsPlus);
    CHECK(settings.dayMinutes == 48);
    CHECK(settings.effectiveDayMinutes() == 24);
    settings.realisticTime = false;
    CHECK(settings.effectiveDayMinutes() == 48);
    open();
    checkLocked();
    CHECK(eval(menu + ".$lockYear").truthy());
    CHECK(eval(menu + ".$lineStatisticsPlus").truthy());
    eval(menu + ".setLineStatisticsPlus(false)");
    REQUIRE(engine.act("click:Cancel"));
    run(2);
    open();
    CHECK(eval(menu + ".$lineStatisticsPlus").truthy()); // cancelling did not save
    for (const std::string& error : engine.interpreter().errors()) FAIL_CHECK(error);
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
        const auto previousZoom = eval("MAIN.$gameUI.$cameraZoom").toFloat();
        engine.mouseMove(730, 600);
        for (int i = 0; i < 30; ++i) { engine.mouseWheel(1); engine.update(1.0 / 30); }
        CHECK(eval("MAIN.$gameUI.$cameraZoom").toFloat() == doctest::Approx(12.0));
        const auto camera = std::dynamic_pointer_cast<ui::Stub>(eval("MAIN.$camera").object());
        REQUIRE(camera);
        const auto view = engine.grid()->cameraView(*camera);
        REQUIRE(view);
        CHECK(view->distance == doctest::Approx(12.0));
        engine.mouseWheel(-1);
        run(0.2);
        CHECK(eval("MAIN.$gameUI.$cameraZoom").toFloat() > 12.0);
        REQUIRE(engine.act("run:MAIN.$gameUI.setCameraZoom(" + std::to_string(previousZoom) + ")"));
        run(0.2);
        // The toolbar's default tool, before any button is pressed.
        CHECK(eval("MAIN.$player.editMode").toInt() == 1);
        CHECK(eval("MAIN.$grid.citizens.getCharacter(GRID_CITIZEN_BLUE_COLLAR).$portraitNames").truthy());
        // game.script's updateERA gave the city's trains and planes their models and let them come.
        CHECK(eval("MAIN.$grid.vehicles.enabled").truthy());
        CHECK(eval("MAIN.$grid.vehicles.count").toInt() > 0);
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


TEST_CASE("sandbox applies the saved year lock to the main clock") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-lock-year";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string file = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    file.replace(file.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << file << "\n$lockYear = true;\n";
    ui::UiEngine engine(*vfs, user);
    engine.start(1440, 900);
    const auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
    };
    int n = 0;
    const auto eval = [&](const std::string& e) {
        return engine.interpreter().evaluate("return (" + e + ");", "test#lockyear" + std::to_string(++n), nullptr);
    };
    run(12);
    REQUIRE(engine.act("click:New game"));
    run(2);
    REQUIRE(engine.act("click:Sandbox"));
    run(3);
    eval("MAIN.$main.$submenu.selectColor(0xFF257EE1)");
    REQUIRE(engine.act("click:Helsinki"));
    REQUIRE(engine.act("click:START"));
    run(40);
    REQUIRE(engine.act("click:Play"));
    run(3);
    CHECK(eval("MAIN.$mainClock.lockYear").truthy());
    REQUIRE(engine.grid());
    CHECK(engine.grid()->simulation()->companyColor().x == doctest::Approx(37.0 / 255));
    CHECK(engine.grid()->simulation()->companyColor().y == doctest::Approx(126.0 / 255));
    CHECK(engine.grid()->simulation()->companyColor().z == doctest::Approx(225.0 / 255));
    CHECK(engine.grid()->simulation()->company().day() == eval("MAIN.$mainClock.date").toInt());
    REQUIRE(engine.act("key:Esc"));
    run(2);
    REQUIRE(engine.act("click:Settings"));
    run(2);
    REQUIRE(engine.act("click:GENERAL"));
    run(2);
    eval("MAIN.$main.$submenu.setLockYear(false)");
    REQUIRE(engine.act("click:OK"));
    run(2);
    CHECK_FALSE(eval("MAIN.$mainClock.lockYear").truthy());
    for (const std::string& error : engine.interpreter().errors()) FAIL_CHECK(error);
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

        // A click on the secondary view's picture: the main camera goes along
        // with the car until the right button.
        const auto picture = std::dynamic_pointer_cast<ui::Control>(eval("MAIN.$secondaryView.$secondaryViewport").object());
        REQUIRE(picture);
        if (!eval("MAIN.$secondaryView.$cameraView").truthy()) {
            eval("MAIN.$secondaryView.showCamera()");
            run(0.2);
        }
        click({static_cast<float>(picture->screenLeft() + picture->width / 2), static_cast<float>(picture->screenTop() + picture->height / 2)});
        CHECK(eval("MAIN.$gameUI.$followThread != null").truthy());
        const auto distanceToCar = [&] {
            const auto at = target->place();
            const auto view = grid->view();
            return at && view ? std::hypot(view->target.x - at->x, view->target.z - at->z) : 1e9f;
        };
        run(3);
        if (!target->place()) {
            MESSAGE("car " << target->id << " gone; following " << eval("MAIN.$gameUI.$followThread != null").truthy() << ", view " << distanceToCar());
            run(1);
            continue; // the trip ended meanwhile
        }
        const auto carFrom = *target->place();
        run(3);
        if (const auto carTo = target->place()) {
            MESSAGE("followed the car over " << length(*carTo - carFrom) << " m, the view " << distanceToCar() << " m from it");
            CHECK(distanceToCar() < 15);
        }
        // Dragging with the right button turns the view and keeps following.
        engine.mouseMove(400, 300);
        engine.mouseButton(2, true);
        engine.mouseMove(460, 320);
        engine.mouseButton(2, false);
        CHECK(eval("MAIN.$gameUI.$followThread != null").truthy());
        // A right click without moving lets go.
        engine.mouseButton(2, true);
        engine.mouseButton(2, false);
        CHECK(eval("MAIN.$gameUI.$followThread == null").truthy());
        const auto still = grid->view()->target;
        run(2);
        CHECK(length(grid->view()->target - still) < 1);
        picked = true;
    }
    CHECK(picked);

    // A train, plane or ship of the city's own: a vehicle without passengers,
    // whose view gives its model's name (secondaryview.script).
    picked = false;
    for (int tries = 0; tries < 60 && !picked; ++tries) {
        const auto& all = sim.world().vehicles();
        const auto v = std::find_if(all.begin(), all.end(), [](const WorldVehicles::Vehicle& w) {
            return w.phase == WorldVehicles::Phase::Running && w.kind != WorldVehicles::Kind::Airplane && w.s > w.length() && w.s < w.total;
        });
        if (v == all.end()) {
            run(5);
            continue;
        }
        const std::uint32_t id = v->id;
        look(sim.world().middle(*v));
        const auto* now = sim.world().find(id);
        if (!now) continue;
        const auto at = onScreen(sim.world().middle(*now) + Vec3{0, 2, 0});
        if (!at) {
            run(1);
            continue;
        }
        click(*at);
        const auto target = std::dynamic_pointer_cast<ui::GridWorldVehicle>(eval("MAIN.$secondaryView.$secondaryCamera.target").object());
        if (!target) {
            run(1);
            continue;
        }
        const std::string name = eval("MAIN.$secondaryView.$infoItemMap[\"name\"].$text.text").toString();
        MESSAGE("city vehicle " << target->id << " (" << target->model() << "): " << name);
        CHECK(target->id == id);
        CHECK(!name.empty());
        CHECK(name != "-");
        picked = true;
    }
    CHECK(picked);
    for (const auto& error : engine.interpreter().errors()) MESSAGE(error);
    CHECK(engine.interpreter().errors().empty());
}

TEST_CASE("building tabs group countries and search only the selected country and category") {
    if (!game()) return;
    Vfs vfs;
    vfs.mountGame(locateGame()->dataDir, contentDir());
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-building-search";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string settings = GraphicsSettings{}.writeTo(vfs.readText("metro/defaults/settings.script"));
    settings.replace(settings.find("$language = \"\""), 14, "$language = \"en_US\"");
    std::ofstream(user / "settings.script", std::ios::binary) << settings;
    ui::UiEngine engine(vfs, user);
    engine.start(1440, 900);
    const auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
    };
    int evaluated = 0;
    const auto eval = [&](const std::string& e) {
        return engine.interpreter().evaluate("return (" + e + ");", "test#building-search" + std::to_string(++evaluated), nullptr);
    };
    run(12);
    REQUIRE(engine.act("click:MAP EDITOR"));
    run(2);
    REQUIRE(engine.act("click:NEW MAP"));
    run(2);
    REQUIRE(engine.act("click:OK"));
    run(45);
    eval("MAIN.$toolbar.openBuildingMenu()");
    run(1);
    const std::string menu = "MAIN.$toolbar.$list", addon = "MAIN.$opencimBuildings";
    CHECK(eval(menu + ".$currentCategory == " + addon + ".$allTitle").truthy());
    CHECK(eval(menu + ".$search.left > " + menu + ".$categoryList.left + " + menu + ".$categoryList.width").truthy());
    CHECK(eval(menu + ".$search.top == " + menu + ".$categoryList.top").truthy());
    CHECK(eval(addon + ".sectionTitle(\"germany2\") == " + addon + ".sectionTitle(\"germany\")").truthy());
    CHECK(eval(addon + ".sectionTitle(\"ulm\") == " + addon + ".sectionTitle(\"germany\")").truthy());
    CHECK(eval(addon + ".sectionTitle(\"newyork\") == " + addon + ".sectionTitle(\"california\")").truthy());
    const auto allItems = eval(menu + ".$items[" + addon + ".$allTitle]").list();
    REQUIRE(allItems);
    std::set<std::string> names;
    for (const auto& entry : allItems->items) names.insert(entry.list()->items[0].toString());
    CHECK(names.size() == allItems->items.size());
    CHECK(names.size() > 100);
    const auto buildings = eval("MAIN.$grid.locationBuildings()").list();
    REQUIRE(buildings);
    std::string german, american;
    for (const auto& entry : buildings->items) {
        const auto b = entry.list();
        if (b->items[0].toString() == "germany2") german = b->items[2].toString();
        if (b->items[0].toString() == "newyork") american = b->items[2].toString();
    }
    REQUIRE_FALSE(german.empty());
    REQUIRE_FALSE(american.empty());
    const auto search = [&](const std::string& query) {
        engine.interpreter().globals["buildingQuery"] = script::Value(query);
        eval(menu + ".$search.text = $buildingQuery");
        run(0.2);
    };
    search(american);
    CHECK(eval(menu + ".$itemCount").toInt() > 0);
    REQUIRE(engine.act("click:Germany"));
    run(0.2);
    CHECK(eval(menu + ".$itemCount").toInt() == 0);
    search(german);
    CHECK(eval(menu + ".$itemCount").toInt() > 0);
    REQUIRE(engine.act("click:United States"));
    run(0.2);
    CHECK(eval(menu + ".$itemCount").toInt() == 0);
    search(american);
    CHECK(eval(menu + ".$itemCount").toInt() > 0);
    eval(addon + ".showSection(" + menu + ", " + addon + ".$allTitle)");
    run(0.2);
    CHECK(eval(menu + ".$itemCount").toInt() > 0);
    // A category stays selected while its search is edited, even with no match.
    const auto categories = eval("keys " + addon + ".$sections[" + addon + ".$allTitle]").list();
    REQUIRE(categories);
    REQUIRE_FALSE(categories->items.empty());
    engine.interpreter().globals["buildingCategory"] = categories->items[0];
    eval(menu + ".selectCategory($buildingCategory)");
    search("no-building-matches-this-query-90731");
    CHECK(eval(menu + ".$currentCategory == $buildingCategory").truthy());
    CHECK(eval(menu + ".$itemCount").toInt() == 0);
    for (const auto& error : engine.interpreter().errors()) FAIL_CHECK(error);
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

    CHECK(eval("#keys MAIN.$level.$buildings").toInt() > 0);
    eval("MAIN.$toolbar.openBuildingMenu()");
    CHECK(eval("MAIN.$toolbar.$list.$itemCount").toInt() > 0);
    eval("MAIN.$toolbar.$list.close()");
    run(0.2);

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

TEST_CASE("the map editor's ground tools raise, level, soften, pave, sow, wear, flood and plant") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-terrain";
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
        return engine.interpreter().evaluate("return (" + e + ");", "test#terrain" + std::to_string(++evaluated), nullptr);
    };
    const auto hover = [&](float x, float y) {
        engine.mouseMove(x + 2, y + 2);
        run(0.1);
        engine.mouseMove(x, y);
        run(0.1);
    };
    // The left button goes down at (x, y), the pointer goes up by `rise` pixels in steps, the button comes up.
    const auto drag = [&](float x, float y, float rise, int button = 0) {
        hover(x, y);
        engine.mouseButton(button, true);
        run(0.1);
        for (int i = 1; i <= 10; ++i) {
            engine.mouseMove(x, y - rise * static_cast<float>(i) / 10);
            run(0.05);
        }
        engine.mouseButton(button, false);
        run(0.3);
    };
    const std::size_t errors = engine.interpreter().errors().size();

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
    GridMap& map = grid->city()->map;
    const auto at = grid->ground(700, 450);
    REQUIRE(at);
    const int cx = static_cast<int>(at->x / map.cellSize), cz = static_cast<int>(at->z / map.cellSize);
    const auto cell = [&](int dx, int dz) { return map.cell(static_cast<std::uint32_t>(cx + dx), static_cast<std::uint32_t>(cz + dz)); };
    REQUIRE(cell(0, 0).height == GridMap::kGroundLevel);

    // Raise: 39 pixels up, five steps of 1.5 m in the middle of the brush (size 5, toolbar.script's default).
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SHIFT_TERRAIN, 0, 0, true)");
    CHECK(eval("MAIN.$player.toolSize").toInt() == 5);
    hover(700, 450);
    CHECK((cell(0, 0).attributes & terrain::kBrush) != 0); // the brush shows under the pointer
    drag(700, 450, 39);
    CHECK(cell(0, 0).height == GridMap::kGroundLevel + 640);
    CHECK(cell(1, 1).height == GridMap::kGroundLevel + 640);
    CHECK(cell(0, 6).height < GridMap::kGroundLevel + 640);
    CHECK(cell(0, 7).height == GridMap::kGroundLevel);

    // Soften rounds the hill; level brings it back to the height first pointed at (flat ground, away from it).
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SOFTEN_TERRAIN, 0, 0, true)");
    hover(700, 450);
    drag(700, 450, 0);
    CHECK(cell(0, 6).height > GridMap::kGroundLevel); // the edge rose a little
    eval("MAIN.$toolbar.selectTool(GRIDMODE_LEVEL_TERRAIN, 0, 0, true)");
    hover(400, 700); // the level is taken from flat ground
    engine.mouseButton(0, true);
    run(0.1);
    for (int i = 0; i <= 10; ++i) {
        engine.mouseMove(400 + 30.0f * static_cast<float>(i), 700 - 25.0f * static_cast<float>(i));
        run(0.05);
    }
    for (int i = 0; i < 6; ++i) {
        engine.mouseMove(700 + static_cast<float>(i % 2), 450);
        run(0.05);
    }
    engine.mouseButton(0, false);
    run(0.3);
    CHECK(cell(0, 0).height < GridMap::kGroundLevel + 640);

    // Paving 2 and field 1 with the square brush; the right button takes the field away.
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SET_PAVEMENT, 2, 0, true)");
    drag(300, 300, 0);
    const auto paved = grid->ground(300, 300);
    REQUIRE(paved);
    const auto& pavedCell = map.cell(static_cast<std::uint32_t>(paved->x / map.cellSize), static_cast<std::uint32_t>(paved->z / map.cellSize));
    CHECK((pavedCell.attributes & 0x2f) == (terrain::kYard | 2));
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SET_FIELD, 1, 0, true)");
    drag(300, 300, 0);
    CHECK((pavedCell.attributes & 0x2f) == (terrain::kField | 1));
    drag(300, 300, 0, 2);
    CHECK((pavedCell.attributes & 0x2f) == 0);

    // Ruin wears the grass.
    eval("MAIN.$toolbar.selectTool(GRIDMODE_RUIN, 0, 0, true)");
    drag(1000, 300, 80);
    const auto worn = grid->ground(1000, 300);
    REQUIRE(worn);
    CHECK((map.cell(static_cast<std::uint32_t>(worn->x / map.cellSize), static_cast<std::uint32_t>(worn->z / map.cellSize)).attributes & 7) > 0);

    // A pit, flooded; filled again, the water goes.
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SHIFT_TERRAIN, 0, 0, true)");
    drag(1000, 650, -120);
    const auto pit = grid->ground(1000, 650);
    REQUIRE(pit);
    const auto px = static_cast<std::uint32_t>(pit->x / map.cellSize), pz = static_cast<std::uint32_t>(pit->z / map.cellSize);
    CHECK(map.cell(px, pz).height < terrain::kWaterDepth);
    eval("MAIN.$toolbar.selectTool(GRIDMODE_TOGGLE_WATER)");
    hover(1000, 650);
    engine.mouseButton(0, true);
    run(0.1);
    engine.mouseButton(0, false);
    run(0.3);
    const auto flooded = grid->ground(1000, 650);
    REQUIRE(flooded);
    const auto fx = static_cast<std::uint32_t>(flooded->x / map.cellSize), fz = static_cast<std::uint32_t>(flooded->z / map.cellSize);
    CHECK((map.cell(fx, fz).attributes & terrain::kWater) != 0);

    // Native water-tool panel: profile selection classifies without draining.
    REQUIRE(engine.act("click:Lake"));
    hover(1000, 650);
    engine.mouseButton(0, true); run(0.1); engine.mouseButton(0, false); run(0.3);
    CHECK(map.cell(fx, fz).water());
    CHECK(map.waterKind(std::size_t(fz) * map.width + fx) == GridMap::WaterKind::Lake);
    REQUIRE(engine.act("click:Sea"));
    hover(1000, 650);
    engine.mouseButton(0, true); run(0.1); engine.mouseButton(0, false); run(0.3);
    CHECK(map.waterKind(std::size_t(fz) * map.width + fx) == GridMap::WaterKind::Sea);

    // Trees of the location, planted by dragging up.
    const std::string tree = eval("MAIN.$level.$trees[0]").toString();
    REQUIRE_FALSE(tree.empty());
    eval("MAIN.$toolbar.selectTree(\"" + tree + "\", true)");
    drag(300, 600, 300);
    const auto planted = grid->simulation()->builtThings().size();
    CHECK(planted > 0);
    MESSAGE(tree << ": " << planted << " trees");

    // Saved: the heights and surfaces, without the brush.
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SELECT_OBJECT)");
    eval("MAIN.$main.saveMapData(\"opencim-terrain\")");
    run(2);
    std::ifstream in(user / "maps" / "opencim-terrain.grid", std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});
    const GridMap saved = GridMap::parse(ByteView(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()));
    CHECK(saved.cell(fx, fz).water());
    CHECK(saved.waterKind(std::size_t(fz) * saved.width + fx) == GridMap::WaterKind::Sea);
    CHECK(saved.cell(px, pz).height < terrain::kWaterDepth);
    CHECK(std::none_of(saved.cells.begin(), saved.cells.end(), [](const GridMap::Cell& c) { return c.attributes & terrain::kBrush; }));
    CHECK(std::none_of(map.cells.begin(), map.cells.end(), [](const GridMap::Cell& c) { return c.attributes & terrain::kBrush; }));
    CHECK(saved.items.size() == planted);
    CHECK(engine.interpreter().errors().size() == errors);
    for (std::size_t i = errors; i < engine.interpreter().errors().size(); ++i) MESSAGE(engine.interpreter().errors()[i]);
}

TEST_CASE("the map editor lays roads, alleys, railways, bridges and tunnels, and the bulldozer takes them") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-roads";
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
        return engine.interpreter().evaluate("return (" + e + ");", "test#roads" + std::to_string(++evaluated), nullptr);
    };
    const std::size_t errors = engine.interpreter().errors().size();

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
    Simulation& sim = *grid->simulation();
    GridMap& map = grid->city()->map;
    const float cs = map.cellSize;
    const auto centre = grid->ground(720, 450);
    REQUIRE(centre);
    // A node of the wide roads' lattice (x / 4 + z / 4 even) in the middle of the view.
    const int bx = static_cast<int>(centre->x / cs) & ~7, bz = static_cast<int>(centre->z / cs) & ~7;
    const auto screen = [&](int x, int z) {
        const auto p = grid->project({(static_cast<float>(x) + 2) * cs, static_cast<float>(map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).height) * GridMap::kHeightUnit,
                                      (static_cast<float>(z) + 2) * cs});
        REQUIRE(p);
        return *p;
    };
    const auto move = [&](std::pair<float, float> p) {
        engine.mouseMove(p.first, p.second);
        run(0.05);
    };
    // Drags with the tool chosen from node (x0, z0) to node (x1, z1).
    const auto lay = [&](const std::string& tool, int x0, int z0, int x1, int z1) {
        eval("MAIN.$toolbar.selectTool(" + tool + ")");
        const auto a = screen(x0, z0), b = screen(x1, z1);
        move({a.first + 3, a.second});
        move(a);
        engine.mouseButton(0, true);
        run(0.1);
        for (int i = 1; i <= 12; ++i) move({a.first + (b.first - a.first) * static_cast<float>(i) / 12, a.second + (b.second - a.second) * static_cast<float>(i) / 12});
        engine.mouseButton(0, false);
        run(0.4);
    };
    const auto nameAt = [&](int nx, int nz) -> std::string {
        const std::uint32_t id = sim.layout().roadAt(nx, nz);
        const ObjectDef* def = id == MetroLayout::kNone ? nullptr : sim.layout().defOf(id);
        return def ? def->name : std::string();
    };
    const auto count = [&](const std::string& prefix) {
        int n = 0;
        for (const Simulation::Thing t : sim.builtThings())
            if (const auto p = sim.standing(t); p && p->def->name.starts_with(prefix)) ++n;
        return n;
    };

    // A small road: dead ends and straight pieces.
    lay("GRIDMODE_LAY_ROAD, GRIDROAD_SMALL, 0, false, false, 0", bx - 12, bz, bx + 12, bz);
    CHECK(nameAt(bx - 12, bz) == "road_small_deadend");
    CHECK(nameAt(bx, bz) == "road_small_basic");
    CHECK(nameAt(bx + 12, bz) == "road_small_deadend");
    CHECK(count("road_small_") == 7);
    // Another one ending on it: a junction.
    lay("GRIDMODE_LAY_ROAD, GRIDROAD_SMALL, 0, false, false, 0", bx, bz - 12, bx, bz);
    CHECK(nameAt(bx, bz) == "road_small_junction3");
    // Crossing an existing road in the middle of a drag makes one junction.
    lay("GRIDMODE_LAY_ROAD, GRIDROAD_SMALL, 0, false, false, 0", bx, bz - 12, bx, bz + 12);
    CHECK(nameAt(bx, bz) == "road_small_junction4");
    CHECK(sim.layout().roadsAt(bx, bz).size() == 1);
    // The crossing tool on a straight piece.
    lay("GRIDMODE_LAY_ROAD, GRIDROAD_SMALL, 1", bx + 8, bz, bx + 8, bz);
    CHECK(nameAt(bx + 8, bz) == "road_small_basic_crossing");
    // A railway across the road: a level crossing.
    lay("GRIDMODE_LAY_TRACK, GRIDTRACK_DOUBLE", bx - 8, bz - 8, bx - 8, bz + 8);
    CHECK(nameAt(bx - 8, bz) == "track_double_cross_small");
    CHECK(nameAt(bx - 8, bz + 4) == "track_double_basic");
    // Wide roads and an alley, the large road with its second look (past the
    // end of the avenue: its 8 cells across and the avenue's 10 would overlap).
    lay("GRIDMODE_LAY_ROAD, GRIDROAD_LARGE, 0, false, false, 1", bx + 32, bz - 24, bx + 48, bz - 24);
    CHECK(nameAt(bx + 40, bz - 24) == "road_large_basic");
    CHECK(count("road_large_") == 3);
    lay("GRIDMODE_LAY_ROAD, GRIDROAD_AVENUE, 0, false, false, 0", bx + 8, bz - 16, bx + 24, bz - 16);
    CHECK(nameAt(bx + 16, bz - 16) == "road_avenue_basic");
    lay("GRIDMODE_LAY_ROAD, GRIDROAD_EXPRESS", bx + 8, bz + 8, bx + 24, bz + 8);
    CHECK(nameAt(bx + 16, bz + 8) == "road_express_basic");
    // An alley node is one cell: the pointer goes 2 cells before them (screen() aims at the middle of a road node).
    // (clear of the avenue, whose pavement reaches 8 cells from its node)
    lay("GRIDMODE_LAY_ALLEY, 0, 0, false, false, 2", bx + 22, bz - 8, bx + 22, bz);
    CHECK(nameAt(bx + 24, bz - 4) == "alley_footpath_basic");
    CHECK(count("alley_footpath_deadend") == 2);
    // A bridge.
    lay("GRIDMODE_LAY_BRIDGE, GRIDROAD_SMALL", bx + 8, bz - 8, bx + 20, bz - 8);
    CHECK(nameAt(bx + 12, bz - 8) == "bridge_rsmall_gap");
    CHECK(nameAt(bx + 8, bz - 8) == "bridge_rsmall_end2");
    // A tunnel on flat ground is too close to the surface; through a hill it is laid
    // (its east end clear of the large road's end, whose pavement it would otherwise share)
    // (the hill only under its middle pieces, 0x200 over them, so that it hides no end from the pointer).
    const auto before = sim.builtThings().size();
    lay("GRIDMODE_LAY_TUNNEL, GRIDROAD_SMALL", bx - 24, bz - 20, bx - 8, bz - 20);
    CHECK(sim.builtThings().size() == before);
    for (int z = bz - 20; z < bz - 16; ++z)
        for (int x = bx - 20; x < bx - 8; ++x) map.cells[static_cast<std::size_t>(z) * map.width + static_cast<std::size_t>(x)].height += 0x300;
    lay("GRIDMODE_LAY_TUNNEL, GRIDROAD_SMALL", bx - 24, bz - 20, bx - 8, bz - 20);
    CHECK(nameAt(bx - 16, bz - 20) == "tunnel_rsmall_gap");
    CHECK(count("tunnel_rsmall_") == 5);

    // The bulldozer on the junction: the three roads around become dead ends.
    eval("MAIN.$toolbar.selectTool(GRIDMODE_REMOVE_OBJECTS, 0)");
    move({screen(bx, bz).first + 2, screen(bx, bz).second});
    move(screen(bx, bz));
    engine.mouseButton(0, true);
    run(0.2);
    engine.mouseButton(0, false);
    run(0.4);
    CHECK(nameAt(bx, bz).empty());
    CHECK(nameAt(bx - 4, bz) == "road_small_deadend");
    CHECK(nameAt(bx + 4, bz) == "road_small_deadend");
    CHECK(nameAt(bx, bz - 4) == "road_small_deadend");
    CHECK(nameAt(bx, bz + 4) == "road_small_deadend");

    // Roads are selectable in both modes. Keep the editor drag check below.
    REQUIRE_FALSE(nameAt(bx - 4, bz).empty());
    REQUIRE_FALSE(nameAt(bx + 4, bz).empty());
    eval("MAIN.$toolbar.selectTool(GRIDMODE_REMOVE_OBJECTS, 1)");
    move(screen(bx - 4, bz));
    CHECK(eval("#MAIN.$player.getReplacedObjects()").toInt() > 0);
    eval("MAIN.$toolbar.selectTool(GRIDMODE_REMOVE_OBJECTS, 0)");
    move(screen(bx - 4, bz));
    REQUIRE(eval("#MAIN.$player.getReplacedObjects()").toInt() > 0);
    engine.mouseButton(0, true);
    run(0.2);
    CHECK(nameAt(bx - 4, bz).empty());
    move(screen(bx + 4, bz));
    CHECK(nameAt(bx + 4, bz).empty());
    engine.mouseButton(0, false);
    const std::string keptRoad = nameAt(bx, bz + 4);
    REQUIRE_FALSE(keptRoad.empty());
    move(screen(bx, bz + 4));
    CHECK(nameAt(bx, bz + 4) == keptRoad);

    // Saved and read back: every piece, the large road's look.
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SELECT_OBJECT)");
    const std::size_t laid = sim.builtThings().size();
    eval("MAIN.$main.saveMapData(\"opencim-roads\")");
    run(2);
    std::ifstream in(user / "maps" / "opencim-roads.grid", std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});
    const GridMap saved = GridMap::parse(ByteView(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()));
    CHECK(saved.items.size() == laid);
    int large = 0, largeLook = 0;
    for (const GridMap::Item& item : saved.items)
        if (saved.names[item.name].starts_with("road_large_")) {
            ++large;
            largeLook += item.textureVariation() == 1;
        }
    CHECK(large == 3);
    CHECK(largeLook == large);

    // Check the actual removal of every other way built above, including
    // the buried part of the tunnel independently of camera depth.
    for (const auto& [dx, dz] : {std::pair{40,-24}, {16,-16}, {16,8}, {24,-4}, {-8,4}, {12,-8}, {-16,-20}}) {
        CAPTURE(dx);
        CAPTURE(dz);
        const auto id = sim.layout().roadAt(bx+dx, bz+dz);
        REQUIRE(id != MetroLayout::kNone);
        REQUIRE(sim.demolish(id));
        CHECK_FALSE(sim.standing(id));
        CHECK(nameAt(bx+dx, bz+dz).empty());
    }
    CHECK(engine.interpreter().errors().size() == errors);
    for (std::size_t i = errors; i < engine.interpreter().errors().size(); ++i) MESSAGE(engine.interpreter().errors()[i]);
}

TEST_CASE("the map editor's time bar records what the tools do, and undo takes it back") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-timeline";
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
        return engine.interpreter().evaluate("return (" + e + ");", "test#timeline" + std::to_string(++evaluated), nullptr);
    };
    const std::size_t errors = engine.interpreter().errors().size();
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
    const float cs = grid->city()->map.cellSize;
    const auto centre = grid->ground(720, 450);
    REQUIRE(centre);
    const int bx = static_cast<int>(centre->x / cs) & ~7, bz = static_cast<int>(centre->z / cs) & ~7;
    const auto screen = [&](int x, int z) {
        const auto p = grid->project({(static_cast<float>(x) + 2) * cs, static_cast<float>(grid->city()->map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).height) * GridMap::kHeightUnit,
                                      (static_cast<float>(z) + 2) * cs});
        REQUIRE(p);
        return *p;
    };
    const auto move = [&](std::pair<float, float> p) {
        engine.mouseMove(p.first, p.second);
        run(0.05);
    };
    const auto road = [&](int x0, int z0, int x1, int z1) {
        eval("MAIN.$toolbar.selectTool(GRIDMODE_LAY_ROAD, GRIDROAD_SMALL)");
        const auto a = screen(x0, z0), b = screen(x1, z1);
        move({a.first + 3, a.second});
        move(a);
        engine.mouseButton(0, true);
        run(0.1);
        for (int i = 1; i <= 12; ++i) move({a.first + (b.first - a.first) * static_cast<float>(i) / 12, a.second + (b.second - a.second) * static_cast<float>(i) / 12});
        engine.mouseButton(0, false);
        run(0.4);
        eval("MAIN.$toolbar.selectTool(GRIDMODE_SELECT_OBJECT)");
    };
    const auto roadAt = [&](int x, int z) {
        Simulation& sim = *grid->simulation();
        const std::uint32_t id = sim.layout().roadAt(x, z);
        return id != MetroLayout::kNone;
    };
    const auto title = [&](int i) {
        return eval("expandPattern(MAIN.$timeline.getActions()[" + std::to_string(i) + "], MAIN.$strings.$action_remove_title, MAIN.$strings.$action_growTrees_title, "
                    "MAIN.$strings.$action_renameObjects_title, MAIN.$strings.$action_layTrack_title, MAIN.$strings.$action_layBridge_title, MAIN.$strings.$action_layTunnel_title, "
                    "MAIN.$strings.$action_layTram_title, MAIN.$strings.$action_layAlley_title, MAIN.$strings.$action_layRoad_title, MAIN.$strings.$action_place_title, "
                    "MAIN.$strings.$action_placeStop_title, MAIN.$strings.$action_createObject_title, MAIN.$strings.$action_deleteObject_title, MAIN.$strings.$action_setYard_title, "
                    "MAIN.$strings.$action_unsetYard_title, MAIN.$strings.$action_setField_title, MAIN.$strings.$action_unsetField_title, MAIN.$strings.$action_levelTerrain_title, "
                    "MAIN.$strings.$action_shiftTerrain_title, MAIN.$strings.$action_softenTerrain_title, MAIN.$strings.$action_ruinTerrain_title, MAIN.$strings.$action_brush_title, "
                    "MAIN.$strings.$action_waterOn_title, MAIN.$strings.$action_waterOff_title)").toString();
    };
    const auto undo = [&] {
        // editor.script's undo(), the toolbar's button.
        eval("MAIN.$timeline.removeLastAction()");
        eval("MAIN.$grid.loadFromFile(\"memory/base.grid\")");
        eval("MAIN.$timeline.applyChanges(0, MAIN.$mainClock.date - mkdate(1,1,1920), 182)");
        run(0.5);
        grid = engine.grid();
    };

    // level.script brought the time bar to the first day: the map as it was
    // opened is the base, and the player records in the timeline.
    REQUIRE(!eval("MAIN.$player.timeline").isNull());
    CHECK(eval("file_exists(\"memory/base.grid\")").truthy());
    CHECK(eval("MAIN.$timeline.currentDay").toInt() == 0);
    road(bx - 8, bz, bx + 8, bz);
    CHECK(roadAt(bx, bz));
    CHECK(eval("#MAIN.$timeline.getActions()").toInt() == 1);
    CHECK(title(0) == "Lay road");
    road(bx, bz - 8, bx, bz);
    CHECK(roadAt(bx, bz - 4));
    CHECK(eval("#MAIN.$timeline.getActions()").toInt() == 2);
    // Undo takes the newest away: the map is loaded again and the others done again.
    undo();
    CHECK(!roadAt(bx, bz - 4));
    CHECK(roadAt(bx, bz));
    CHECK(eval("#MAIN.$timeline.getActions()").toInt() == 1);
    // A hill raised, a pit dug and flooded come again when undo takes a later road away.
    const auto height = [&](int x, int z) { return grid->city()->map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).height; };
    const auto water = [&](int x, int z) { return (grid->city()->map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).attributes & terrain::kWater) != 0; };
    const auto stroke = [&](int x, int z, float rise) {
        const auto p = screen(x, z);
        const auto g = grid->ground(p.first, p.second); // the cell, before the ground moves
        REQUIRE(g);
        move({p.first + 2, p.second});
        move(p);
        engine.mouseButton(0, true);
        run(0.1);
        for (int i = 1; i <= 10; ++i) move({p.first, p.second - rise * static_cast<float>(i) / 10});
        engine.mouseButton(0, false);
        run(0.3);
        return std::pair{static_cast<int>(g->x / cs), static_cast<int>(g->z / cs)};
    };
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SHIFT_TERRAIN, 0, 0, true)");
    const auto [hx, hz] = stroke(bx - 12, bz + 8, 39);
    const int raised = height(hx, hz);
    CHECK(raised > GridMap::kGroundLevel);
    CHECK(title(0) == "Shift terrain");
    const auto dug = screen(bx + 16, bz - 14);
    const auto [px, pz] = stroke(bx + 16, bz - 14, -120);
    CHECK(height(px, pz) < terrain::kWaterDepth);
    eval("MAIN.$toolbar.selectTool(GRIDMODE_TOGGLE_WATER)");
    move({dug.first + 2, dug.second});
    move(dug);
    engine.mouseButton(0, true);
    run(0.1);
    engine.mouseButton(0, false);
    run(0.3);
    // The cell that got the water: the pointer meets the pit's side first.
    int wx = -1, wz = -1;
    for (int z = pz - 12; z <= pz + 12; ++z)
        for (int x = px - 12; x <= px + 12; ++x)
            if (water(x, z)) wx = x, wz = z;
    REQUIRE(wx >= 0);
    CHECK(title(0) == "Toggle water on");
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SELECT_OBJECT)");
    road(bx, bz + 16, bx + 8, bz + 16);
    CHECK(roadAt(bx + 4, bz + 16));
    undo();
    CHECK(!roadAt(bx + 4, bz + 16));
    CHECK(height(hx, hz) == raised);
    CHECK(water(wx, wz));
    CHECK(eval("#MAIN.$timeline.getActions()").toInt() == 4);
    // A profile change is one undoable action, including after reloading the
    // base grid and replaying the other actions.
    eval("MAIN.$toolbar.selectTool(GRIDMODE_TOGGLE_WATER)");
    REQUIRE(engine.act("click:Sea"));
    move({dug.first + 2, dug.second}); move(dug);
    engine.mouseButton(0, true); run(0.1); engine.mouseButton(0, false); run(0.3);
    CHECK(grid->city()->map.waterKind(std::size_t(wz) * grid->city()->map.width + wx) == GridMap::WaterKind::Sea);
    CHECK(eval("#MAIN.$timeline.getActions()").toInt() == 5);
    undo();
    CHECK(water(wx, wz));
    CHECK(grid->city()->map.waterKind(std::size_t(wz) * grid->city()->map.width + wx) == GridMap::WaterKind::River);
    CHECK(eval("#MAIN.$timeline.getActions()").toInt() == 4);
    // Saving on the first day makes what was done part of the base.
    eval("MAIN.$main.saveMapData(\"opencim-timeline\")");
    run(1);
    CHECK(eval("#MAIN.$timeline.getActions()").toInt() == 0);
    undo();
    CHECK(roadAt(bx, bz));

    // Another day (the time bar): the day before is the base, the tools record.
    eval("MAIN.$mainClock.date = mkdate(2, 1, 1920)");
    run(0.5);
    grid = engine.grid();
    CHECK(eval("MAIN.$timeline.currentDay").toInt() == 1);
    road(bx, bz + 8, bx + 16, bz + 8);
    road(bx - 16, bz - 8, bx - 8, bz - 8);
    CHECK(roadAt(bx + 8, bz + 8));
    CHECK(roadAt(bx - 12, bz - 8));
    CHECK(eval("#MAIN.$timeline.getActions()").toInt() == 2);
    CHECK(eval("MAIN.$timeline.checkDay(1)").truthy());
    CHECK(!eval("MAIN.$timeline.checkDay(2, 300)").truthy());
    // Undo takes the newest away.
    undo();
    CHECK(roadAt(bx + 8, bz + 8));
    CHECK(!roadAt(bx - 12, bz - 8));
    CHECK(eval("#MAIN.$timeline.getActions()").toInt() == 1);
    // The bulldozer is recorded too; the time bar's cross takes the road away again.
    road(bx - 16, bz - 8, bx - 8, bz - 8);
    eval("MAIN.$toolbar.selectTool(GRIDMODE_REMOVE_OBJECTS, 0)");
    move({screen(bx - 16, bz - 8).first + 2, screen(bx - 16, bz - 8).second});
    move(screen(bx - 16, bz - 8));
    engine.mouseButton(0, true);
    run(0.2);
    engine.mouseButton(0, false);
    run(0.4);
    eval("MAIN.$toolbar.selectTool(GRIDMODE_SELECT_OBJECT)");
    CHECK(!roadAt(bx - 16, bz - 8));
    CHECK(eval("#MAIN.$timeline.getActions()").toInt() == 3);
    CHECK(title(0).starts_with("Remove "));
    eval("MAIN.$timebar.removeAction(2)"); // the first, the oldest
    run(0.5);
    grid = engine.grid();
    CHECK(!roadAt(bx + 8, bz + 8));
    CHECK(!roadAt(bx - 16, bz - 8));
    CHECK(roadAt(bx - 12, bz - 8));

    // Saved: the map of the first day, the actions after it in its timeline.
    eval("MAIN.$main.saveMapData(\"opencim-timeline\")");
    run(1);
    std::ifstream in(user / "maps" / "opencim-timeline.timeline", std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});
    REQUIRE(!bytes.empty());
    const Timeline saved = Timeline::parse(ByteView(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()));
    CHECK(saved.savedDay == 0);
    REQUIRE(saved.days.size() == 1);
    CHECK(saved.days[0].day == 1);
    REQUIRE(saved.days[0].groups.size() == 2);
    CHECK(saved.days[0].groups[0].name.starts_with("%0 "));
    CHECK(saved.days[0].groups[1].name == "%8");
    CHECK(std::count_if(saved.days[0].groups[1].actions.begin(), saved.days[0].groups[1].actions.end(), [](const Timeline::Action& a) { return a.type == Timeline::Add; }) == 3);

    // Back to the first day: the roads of the second are not there yet.
    eval("MAIN.$mainClock.date = mkdate(1, 1, 1920)");
    run(0.5);
    grid = engine.grid();
    CHECK(eval("MAIN.$timeline.currentDay").toInt() == 0);
    CHECK(!roadAt(bx - 12, bz - 8));
    CHECK(roadAt(bx, bz));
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
        const auto placement = grid->project(transit.sites()[first].position);
        REQUIRE(placement);
        engine.mouseMove(placement->first, placement->second);
        run(0.3);
        REQUIRE_FALSE(grid->preview.empty());
        // ui.script shows the planned stop's direction: the game's arrow,
        // turned along the way its vehicles go (a tracer with rotate).
        {
            const auto hud = std::dynamic_pointer_cast<ui::Control>(eval("MAIN.$frontHud").object());
            REQUIRE(hud);
            std::shared_ptr<ui::TracerControl> arrow;
            for (const auto& m : hud->children)
                if (const auto t = std::dynamic_pointer_cast<ui::TracerControl>(m); t && !t->destroyed && t->image.find("stop-direction.dds") != std::string::npos)
                    arrow = t;
            REQUIRE(arrow);
            REQUIRE(arrow->turn());
            const Vec3 at = transit.sites()[first].position;
            const Vec3 way = grid->simulation()->network().direction(transit.sites()[first].segment, transit.sites()[first].halt);
            const auto a = grid->project(at), b = grid->project(at + way * 5.0f);
            REQUIRE(a);
            REQUIRE(b);
            // Its downward side points along the way.
            const float ex = -std::sin(*arrow->turn()), ey = std::cos(*arrow->turn());
            const float dx = b->first - a->first, dy = b->second - a->second;
            CHECK((ex * dx + ey * dy) / std::hypot(dx, dy) > 0.99f);
        }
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
        focus(first);
        for (const auto& error : engine.interpreter().errors()) MESSAGE(error);
        REQUIRE(grid->stop(first)->variables.contains("tracer1"));
        const auto label = std::dynamic_pointer_cast<ui::Control>(grid->stop(first)->variables.at("tracer1").object());
        REQUIRE(label);
        engine.mouseMove(label->screenLeft() + label->width / 2, label->screenTop() + label->height / 2);
        run(0.2); // the label was already hovered when add-stop mode began
        eval("MAIN.$linepanel.toggleAddStop()");
        const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$player.toolLine").object());
        REQUIRE(line);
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
        // The line's way shows from the first stop to the second (not back:
        // the line is open), in its path colour, flashing as it is selected.
        {
            const auto paths = grid->linePaths();
            REQUIRE(paths.size() == 1);
            const LinePath& p = paths.front();
            CHECK(p.pulse == doctest::Approx(1));
            CHECK((p.color >> 24) == 0xC0);
            const auto& net = grid->simulation()->network();
            const auto& a = transit.sites()[first];
            const auto& b = transit.sites()[second];
            const Vec3 start = (p.left.front() + p.right.front()) * 0.5f, end = (p.left.back() + p.right.back()) * 0.5f;
            CHECK(length(start - net.position(a.segment, a.halt)) < 0.5f);
            CHECK(length(end - net.position(b.segment, b.halt)) < 0.5f);
            CHECK(length(p.left.front() - p.right.front()) == doctest::Approx(2).epsilon(0.01));
            CHECK(p.v.back() * 4 == doctest::Approx(line->line()->hops.front().length).epsilon(0.2));
            for (std::size_t i = 1; i < p.v.size(); ++i) CHECK(p.v[i] >= p.v[i - 1]);
        }
        // Pointing at the first stop again tries to close the line: the way
        // back shows in the temporary colour.
        focus(first);
        engine.mouseMove(label->screenLeft() + label->width / 2, label->screenTop() + label->height / 2);
        run(0.3);
        CHECK(line->tentative);
        if (line->tentative) {
            const auto paths = grid->linePaths();
            REQUIRE(paths.size() == 2);
            CHECK((paths[0].color >> 24) == 0xC0);
            CHECK((paths[1].color >> 24) == 0x60);
        }
        for (const auto& error : engine.interpreter().errors()) FAIL_CHECK(error);
    }
    std::filesystem::remove_all(user);
}

TEST_CASE("tram rails are laid off the roads, on open ground") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    simulation.company().setMoney(100000000);
    MetroLayout::RoadTool tool;
    tool.road = MetroLayout::Road::Tram;
    // Somewhere near the middle where the ground is free for 48 cells along x.
    const float cs = city.map.cellSize;
    const Vec3 middle = city.center();
    std::optional<MetroLayout::Plan> found;
    Vec3 from, to;
    for (int r = 0; r < 120 && !found; r += 4)
        for (int a = 0; a < 16 && !found; ++a) {
            const float angle = static_cast<float>(a) * 3.14159f / 8;
            from = middle + Vec3{std::cos(angle) * static_cast<float>(r) * cs * 2, 0, std::sin(angle) * static_cast<float>(r) * cs * 2};
            to = from + Vec3{48 * cs, 0, 0};
            MetroLayout::Plan plan = simulation.planRoad(from, to, tool);
            const bool alone = std::all_of(plan.pieces.begin(), plan.pieces.end(), [&](const MetroLayout::Piece& p) {
                const auto& cell = city.map.cell(static_cast<std::uint32_t>(p.x + 1), static_cast<std::uint32_t>(p.z + 1));
                return cell.coverMask() == 0 && p.def->name.starts_with("tram_small");
            });
            if (plan.refusal.empty() && plan.pieces.size() >= 10 && alone) found = plan;
        }
    REQUIRE(found);
    for (const auto& piece : found->pieces) CHECK(piece.def->type == "GRID_ITEM_SMALL_TRAM");
    // A diagonal way uses the diagonal pieces.
    const MetroLayout::Plan diagonal = simulation.planRoad(from, from + Vec3{24 * cs, 0, 24 * cs}, tool);
    bool diag = false;
    for (const auto& piece : diagonal.pieces) diag = diag || piece.def->name.find("diag") != std::string::npos;
    CHECK(diag);

    const std::size_t lanesBefore = simulation.network().lanes().size();
    REQUIRE(simulation.buildMetro(*found));
    std::size_t tramLanes = 0;
    for (std::size_t i = lanesBefore; i < simulation.network().lanes().size(); ++i)
        tramLanes += simulation.network().lanes()[i].way == RoadNetwork::Tram;
    CHECK(tramLanes >= found->pieces.size());
    // The rails carry places for tram stops (GRID_PATH_STOP on the straight pieces).
    CHECK(simulation.transit().nearestSite((from + to) * 0.5f, 20, RoadNetwork::Tram) != Transit::kNone);
}

TEST_CASE("tram stops can be clicked to make a tram line") {
    Vfs* vfs = game();
    if (!vfs) return;
    Vfs withContent;
    withContent.mountGame(locateGame()->dataDir, contentDir());
    vfs = &withContent;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-tram-stops";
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
            return engine.interpreter().evaluate("return (" + e + ");", "test#tramstop" + std::to_string(++evaluated), nullptr);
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
        sim.company().setMoney(100000000);
        const City& city = *grid->city();
        const auto view = grid->view();
        REQUIRE(view);
        // Rails between two junctions of small roads in a straight line, near the view.
        std::vector<Vec3> junctions;
        for (const Placement& p : city.placements)
            if (p.def->name.starts_with("road_small_junction")) junctions.push_back(p.position);
        std::sort(junctions.begin(), junctions.end(), [&](Vec3 a, Vec3 b) { return Transit::distance(a, view->target) < Transit::distance(b, view->target); });
        std::optional<std::pair<Vec3, Vec3>> ends;
        for (std::size_t i = 0; i < junctions.size() && i < 200 && !ends; ++i)
            for (std::size_t j = 0; j < junctions.size() && j < 200 && !ends; ++j) {
                const Vec3 a = junctions[i], b = junctions[j];
                if (std::abs(a.z - b.z) < 0.5f && b.x - a.x > 60 && b.x - a.x < 200 && sim.planRails(a, b).refusal.empty()) ends = {a, b};
            }
        REQUIRE(ends);
        REQUIRE(sim.layRails(ends->first, ends->second));
        grid->changed({});
        const auto& transit = sim.transit();
        const Vec3 along = ends->second - ends->first;
        const std::uint32_t first = transit.nearestSite(ends->first + along * 0.25f, 30, RoadNetwork::Tram);
        const std::uint32_t second = transit.nearestSite(ends->first + along * 0.75f, 30, RoadNetwork::Tram);
        REQUIRE(first != Transit::kNone);
        REQUIRE(second != Transit::kNone);
        REQUIRE(first != second);
        REQUIRE(grid->buildStop(first, 0, "First"));
        REQUIRE(grid->buildStop(second, 0, "Second"));

        eval("MAIN.$linepanel.selectType(1)");
        eval("MAIN.$linepanel.createNewLine()");
        eval("MAIN.$linepanel.toggleAddStop()");
        const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$player.toolLine").object());
        REQUIRE(line);
        REQUIRE(line->line());
        CHECK(line->line()->transport == RoadNetwork::Tram);
        // A native dropdown sits inside the brown line panel and defaults to 24 h.
        eval("MAIN.$linepanel.show()");
        run(0.2);
        for (const auto& error : engine.interpreter().errors()) FAIL_CHECK(error);
        // A choice with no idle texture must actually clear the pause flag.
        const auto pauseIcon = [&] {
            return std::dynamic_pointer_cast<ui::Control>(eval("MAIN.$linepanel.$selectedLine.$pauseButton").object());
        };
        REQUIRE(pauseIcon());
        CHECK(pauseIcon()->image.ends_with("linepanel/paused.dds"));
        sim.setLineActive(line->id, true);
        eval("MAIN.$linepanel.showLines(1)");
        REQUIRE(pauseIcon());
        CHECK(pauseIcon()->image.empty());
        CHECK_FALSE(pauseIcon()->imageRef);
        eval("MAIN.$linepanel.togglePauseLine(MAIN.$linepanel.$selectedLine)");
        CHECK_FALSE(line->line()->active);
        CHECK(pauseIcon()->image.ends_with("linepanel/paused.dds"));
        REQUIRE(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.visible").truthy());
        CHECK(line->line()->serviceStart == line->line()->serviceEnd);
        CHECK(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.text").toString() == "24 h/24");
        CHECK(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.left + MAIN.$linepanel.$serviceSettings.$serviceDrop.width <= MAIN.$linepanel.$stopElement.left").truthy());
        CHECK(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.top > MAIN.$linepanel.$addStopButton.height").truthy());
        CHECK(engine.act("click:24 h/24"));
        run(0.1);
        CHECK(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.$list.visible").truthy());
        CHECK(engine.act("click:06:00 - 22:00"));
        run(0.1);
        CHECK(line->line()->serviceStart == 360);
        CHECK(line->line()->serviceEnd == 1320);
        CHECK(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.text").toString() == "06:00\n-22:00");
        CHECK_FALSE(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.$list.visible").truthy());
        // Every profile uses the 24-minute clock, including overnight service.
        const int starts[] = {0, 300, 360, 360, 1320};
        const int endsAt[] = {0, 60, 1320, 1140, 360};
        const char* ranges[] = {"24 h/24", "05:00 - 01:00", "06:00 - 22:00", "06:00 - 19:00", "22:00 - 06:00"};
        for (int profile = 0; profile < 5; ++profile) {
            eval("MAIN.$linepanel.$serviceSettings.selectServiceProfile(" + std::to_string(profile) + ")");
            run(0.1);
            CHECK(line->line()->serviceStart == starts[profile]);
            CHECK(line->line()->serviceEnd == endsAt[profile]);
            CHECK(eval("MAIN.$linepanel.$serviceSettings.$serviceItems[" + std::to_string(profile) + "].text").toString() == ranges[profile]);
            CHECK(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.getTextWidth() <= MAIN.$linepanel.$serviceSettings.$serviceDrop.clientWidth").truthy());
            CHECK(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.getTextHeight() <= MAIN.$linepanel.$serviceSettings.$serviceDrop.height").truthy());
        }
        engine.interpreter().globals["scheduledLine"] = script::Value(std::static_pointer_cast<script::Object>(line));
        eval("MAIN.$linepanel.createNewLine()");
        run(0.1);
        CHECK(eval("MAIN.$linepanel.$selectedLine.serviceStart == MAIN.$linepanel.$selectedLine.serviceEnd").truthy());
        CHECK(line->line()->serviceStart == 1320);
        CHECK(line->line()->serviceEnd == 360);
        // Click the actual visible rows, whose 64px backgrounds overlap.
        // Selection must follow the row at the pointer, including its edges.
        std::vector<script::Value> selectable{script::Value(std::static_pointer_cast<script::Object>(line)), eval("MAIN.$linepanel.$selectedLine")};
        for (int extra = 0; extra < 2; ++extra) {
            eval("MAIN.$linepanel.createNewLine()");
            selectable.push_back(eval("MAIN.$linepanel.$selectedLine"));
        }
        for (const int index : {0, 3, 1, 2, 0}) {
            engine.interpreter().globals["pickLine"] = selectable[static_cast<std::size_t>(index)];
            const auto row = std::dynamic_pointer_cast<ui::Control>(eval("$pickLine.$button").object());
            REQUIRE(row);
            for (const float offset : {1.0f, 8.0f, 15.0f}) {
                engine.mouseMove(static_cast<float>(row->screenLeft()) + 60, static_cast<float>(row->screenTop()) + row->marginTop + offset);
                engine.mouseButton(0, true);
                engine.mouseButton(0, false);
                run(0.05);
                CHECK(eval("MAIN.$linepanel.$selectedLine == $pickLine").truthy());
            }
        }
        eval("MAIN.$linepanel.selectLine($scheduledLine)");
        run(0.1);
        CHECK(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.text").toString() == "22:00\n-06:00");
        eval("MAIN.$ui.toggleDropList(MAIN.$linepanel.$serviceSettings.$serviceDrop)");
        run(0.1);
        CHECK(engine.act("click:24 h/24"));
        run(0.1);
        CHECK(line->line()->serviceStart == line->line()->serviceEnd);
        eval("MAIN.$linepanel.hide()");
        run(0.2);
        CHECK_FALSE(eval("MAIN.$linepanel.$serviceSettings.$serviceDrop.visible").truthy());
        for (const auto& error : engine.interpreter().errors()) FAIL_CHECK(error);
        eval("MAIN.$linepanel.toggleAddStop()");

        const auto click = [&](std::uint32_t site) {
            const Vec3 pos = grid->toScript(transit.sites()[site].position);
            eval("MAIN.$gameUI.setCameraPos(" + std::to_string(pos.x) + ", " + std::to_string(pos.z) + ", true)");
            run(1);
            const auto marker = grid->project(transit.sites()[site].position + Vec3{0, 2, 0});
            REQUIRE(marker);
            engine.mouseMove(marker->first, marker->second);
            engine.mouseButton(0, true);
            engine.mouseButton(0, false);
            run(0.5);
        };
        click(first);
        REQUIRE(line->line()->stops.size() == 1);
        // The second by its model, beside the rails, not by its marker.
        {
            const Vec3 pos = grid->toScript(transit.sites()[second].position);
            eval("MAIN.$gameUI.setCameraPos(" + std::to_string(pos.x) + ", " + std::to_string(pos.z) + ", true)");
            run(1);
            const auto a = sim.stopAgent(second, transit.stops()[second].look);
            REQUIRE(a);
            const ObjectDef& def = *sim.kinds()[a->kind].def;
            const float side = std::max(1.5f, static_cast<float>(def.width) * city.map.cellSize / 2 - 0.5f);
            const Vec3 beside = a->position + Vec3{std::cos(a->yaw) * side, 0, -std::sin(a->yaw) * side};
            const auto point = grid->project({beside.x, city.groundHeight(beside.x, beside.z), beside.z});
            REQUIRE(point);
            INFO("model " << def.name << " " << def.width << "x" << def.length << ", " << side << " m from the rails");
            engine.mouseMove(point->first, point->second);
            engine.mouseButton(0, true);
            engine.mouseButton(0, false);
            run(0.5);
            REQUIRE(line->line()->stops.size() == 2);
        }
        CHECK(line->line()->stops.back() == second);
        for (const auto& error : engine.interpreter().errors()) FAIL_CHECK(error);
    }
    std::filesystem::remove_all(user);
}

TEST_CASE("the sandbox bulldozer charges once for an existing city road") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-bulldoze";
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
        eval("MAIN.$toolbar.selectTool(GRIDMODE_REMOVE_OBJECTS, 1)");
        bool removed = false;
        for (const auto& road : city.placements) {
            if (road.def->name != "road_small_basic" || sim.partsOf(road.item).size() != 1) continue;
            const auto at = grid->toScript(road.position);
            eval("MAIN.$gameUI.setCameraPos(" + std::to_string(at.x) + ", " + std::to_string(at.z) + ", true)");
            run(0.5);
            const auto point = grid->project(road.position);
            if (!point || grid->pickThing(point->first, point->second) != road.item) continue;
            // The same stroke must not dig through the track into the road.
            REQUIRE(sim.buildMetro(sim.planRails(road.position, road.position)));
            const auto rail = grid->pickThing(point->first, point->second);
            REQUIRE(sim.standing(rail));
            REQUIRE(isTramTrack(*sim.standing(rail)->def));
            engine.mouseMove(point->first, point->second);
            run(0.2);
            engine.mouseButton(0, true);
            engine.mouseMove(point->first + 2, point->second);
            run(0.2);
            engine.mouseButton(0, false);
            CHECK_FALSE(sim.standing(rail));
            REQUIRE(sim.standing(road.item));
            engine.mouseMove(point->first, point->second);
            run(0.2);
            REQUIRE(eval("#MAIN.$player.getReplacedItems()").toInt() == 1);
            const auto balance = [&] { return eval("MAIN.$playerData.$scenarioData.$money").toFloat(); };
            const auto price = eval("MAIN.$economy.getPrice(2000) / 4").toFloat();
            REQUIRE(price > 0);
            const auto before = balance();
            engine.mouseButton(0, true);
            engine.mouseButton(0, false);
            CHECK_FALSE(sim.standing(road.item));
            CHECK(before - balance() == doctest::Approx(price));
            removed = true;
            break;
        }
        REQUIRE(removed);
        for (const auto& e : engine.interpreter().errors()) FAIL_CHECK(e);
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

        // A click on a platform must also take the rest of the facility.
        for (auto way : {RoadNetwork::Air, RoadNetwork::Water}) {
            CAPTURE(way);
            bool removed = false;
            for (auto id : sim.builtThings()) {
                const auto site = sim.siteOf(id);
                if (site == Transit::kNone || sim.transit().sites()[site].way != way) continue;
                const auto parts = sim.partsOf(id);
                REQUIRE_FALSE(parts.empty());
                REQUIRE(sim.demolish(id));
                for (auto part : parts) CHECK_FALSE(sim.standing(part));
                grid->changed();
                removed = true;
                break;
            }
            REQUIRE(removed);
        }
        CHECK(built(RoadNetwork::Air) == heliports);
        CHECK(built(RoadNetwork::Water) == docks);
        for (const std::string& e : engine.interpreter().errors()) FAIL_CHECK(e);
    }
    std::filesystem::remove_all(user);
}


TEST_CASE("clicking a blinking objective icon opens the current objectives") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-objective-click";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string settings = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    settings.replace(settings.find(R"($language = "")"), 14, R"($language = "en_US")");
    std::ofstream(user / "settings.script") << settings;
    {
        ui::UiEngine engine(*vfs, user);
        engine.start(1440, 900);
        const auto run = [&](double seconds) {
            for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
        };
        int serial = 0;
        const auto eval = [&](const std::string& expression) {
            return engine.interpreter().evaluate("return (" + expression + ");", "objective-click#" + std::to_string(++serial), nullptr);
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
        CHECK(eval("MAIN.$level.getPlayerVehicles()[\"xparis-tram02\"][\"startDate\"]").toInt() == ui::dayOfDate(1980, 1, 1));
        for (const auto& [name, year] : {std::pair{"xparis-metro02", 1969}, {"xstpetersburg-metro01", 2003}}) {
            CAPTURE(name);
            const auto entry = std::string("MAIN.$gameData.$availableVehicles[\"") + name + "\"]";
            if (!vfs->exists(year == 1969 ? "addons/paris/scripts/environment.script" : "addons/stpetersburg/scripts/environment.script")) continue;
            CHECK(eval(entry + "[\"startDate\"]").toInt() == ui::dayOfDate(year, 1, 1));
        }
        engine.setDisplayCutout({630, 810, 38});
        run(0.1);
        CHECK(eval("MAIN.$moneybar.$bg.left + MAIN.$moneybar.$bg.width").toFloat() <= 630);
        CHECK(eval("MAIN.$toolbar.$toolbar.top").toFloat() == 0);
        REQUIRE(engine.act("click:#toolbar/build.dds"));
        run(0.3);
        CHECK(eval("MAIN.$buildMenu.$hidden").truthy() == false);
        CHECK(eval("MAIN.$buildMenu.$bg.top").toFloat() >= 38);
        CHECK(eval("MAIN.$buildMenu.$bg.left + MAIN.$buildMenu.$bg.width").toFloat() <= 1440);
        REQUIRE(engine.act("run:MAIN.$toolbar.closeSubMenu();"));
        // Opening the right-hand lines panel must reflow the tools, rather
        // than covering its transport tabs as in the MacBook screenshot.
        for (int i = 0; i < 5; ++i)
            REQUIRE(engine.act("run:MAIN.$toolbar.addButton(\"query\", macro :: 0);"));
        REQUIRE(engine.act("run:MAIN.$linepanel.show();"));
        run(0.3);
        CHECK(eval("MAIN.$toolbar.$toolbar.height").toFloat() == 60);
        CHECK(eval("MAIN.$toolbar.$toolbar.top").toFloat() == 0);
        const auto toolContent = std::dynamic_pointer_cast<ui::Control>(eval("MAIN.$toolbar.$content").object());
        REQUIRE(toolContent);
        for (const auto& child : toolContent->children) {
            const auto tool = std::dynamic_pointer_cast<ui::Control>(child);
            REQUIRE(tool);
            CHECK(tool->screenTop() == 3);
            CHECK((tool->screenLeft() + tool->width <= 622 || tool->screenLeft() >= 818));
            CHECK(tool->screenLeft() + tool->width <= eval("MAIN.$linepanel.$linepanel.left").toFloat() - 8);
        }
        REQUIRE(engine.act("click:#toolbar/build")); // includes the hovered image
        run(0.3);
        CHECK(eval("MAIN.$buildMenu.$closeButton.left + MAIN.$buildMenu.$closeButton.width").toFloat() <=
              eval("MAIN.$linepanel.$linepanel.left").toFloat() - 8);
        const auto lineClose = std::dynamic_pointer_cast<ui::Control>(eval("MAIN.$linepanel.$closeButton").object());
        REQUIRE(lineClose);
        engine.mouseMove(static_cast<float>(lineClose->screenLeft() + lineClose->width * 0.5),
                         static_cast<float>(lineClose->screenTop() + lineClose->height * 0.5));
        engine.mouseButton(0, true);
        engine.mouseButton(0, false);
        run(0.3);
        CHECK(eval("MAIN.$linepanel.$hidden").truthy());
        CHECK(eval("MAIN.$toolbar.$toolbar.height").toFloat() == 60);
        REQUIRE(engine.act("run:MAIN.$toolbar.closeSubMenu();"));
        engine.setDisplayCutout({});
        run(0.3);
        CHECK(eval("MAIN.$moneybar.$bg.left").toFloat() == 59);
        REQUIRE(engine.act(R"(run:MAIN.$scenario.$scenario.$objectives[98765] = map ["title", "Population objective", "text", "Transport inhabitants", "status", 0, "currentNumber", 3, "rewardCash", 0, "rewardReputation", 0]; MAIN.$petitionbar.addPetition(98765, map ["type", "objective", "blinking", true, "id", 98765]); MAIN.$scenariopanel.hide();)"));
        run(0.5);
        const auto icons = eval("MAIN.$petitionbar.$petitions").list();
        REQUIRE(icons);
        REQUIRE_FALSE(icons->items.empty());
        const auto icon = std::dynamic_pointer_cast<ui::Control>(icons->items.back().object());
        REQUIRE(icon);
        engine.mouseMove(static_cast<float>(icon->screenLeft() + icon->width * 0.5),
                         static_cast<float>(icon->screenTop() + icon->height * 0.5));
        engine.mouseButton(0, true);
        run(0.1);
        engine.mouseButton(0, false);
        run(0.3);
        CHECK_FALSE(eval("MAIN.$scenariopanel.$hidden").truthy());
        CHECK(eval("MAIN.$scenariopanel.$expanded").toInt() == 98765);
        CHECK(eval("#MAIN.$scenariopanel.$objectives").toInt() > 0);
        // The pulsing circles on the city and the minimap should reopen the
        // objective too, after its details panel has been closed.
        REQUIRE(engine.act(R"(run:MAIN.$scenario.$scenario.$objectives[98765]["pos0"] = vector(MAIN.$gameUI.$cameraX, 0.0, MAIN.$gameUI.$cameraZ); MAIN.$scenariopanel.showObjective(98765); MAIN.$scenariopanel.hide();)"));
        for (const int index : {1, 0}) {
            run(0.3);
            const auto pins = eval("MAIN.$scenariopanel.$pins").list();
            REQUIRE(pins);
            REQUIRE(pins->items.size() == 2);
            const auto pin = std::dynamic_pointer_cast<ui::Control>(pins->items[static_cast<std::size_t>(index)].object());
            REQUIRE(pin);
            if (index == 1) {
                const auto grid = engine.grid();
                REQUIRE(grid);
                const auto expected = grid->project(grid->toMap(ui::vectorOf(eval("MAIN.$scenario.$scenario.$objectives[98765][\"pos0\"]"))));
                REQUIRE(expected);
                CHECK(pin->screenLeft() == doctest::Approx(std::round(expected->first - pin->width * 0.5)));
                CHECK(pin->screenTop() == doctest::Approx(std::round(expected->second - pin->height * 0.5)));
            }
            engine.mouseMove(static_cast<float>(pin->screenLeft() + pin->width * 0.5),
                             static_cast<float>(pin->screenTop() + pin->height * 0.5));
            engine.mouseButton(0, true);
            engine.mouseButton(0, false);
            run(0.2);
            CAPTURE(index);
            CHECK_FALSE(eval("MAIN.$scenariopanel.$hidden").truthy());
            REQUIRE(engine.act("run:MAIN.$scenariopanel.hide();"));
        }
        for (const auto& error : engine.interpreter().errors()) FAIL_CHECK(error);
    }
    std::filesystem::remove_all(user);
}

TEST_CASE("a Berlin campaign objective completes after building a working bus line") {
    Vfs* vfs = game();
    if (!vfs) return;
    synthetic::TempDir workspace;
    const auto user = workspace.path / "profile";
    std::filesystem::create_directories(user);
    std::string settings = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    settings.replace(settings.find(R"($language = "")"), 14, R"($language = "en_US")");
    std::ofstream(user / "settings.script", std::ios::binary) << settings;
    ui::UiEngine engine(*vfs, user);
    engine.start(1440, 900);
    const auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
    };
    int evaluated = 0;
    const auto eval = [&](const std::string& expression) {
        return engine.interpreter().evaluate("return (" + expression + ");", "objective#" + std::to_string(++evaluated), nullptr);
    };
    run(12);
    REQUIRE(engine.act("click:New game"));
    run(2);
    REQUIRE(engine.act("click:Campaign"));
    run(3);
    REQUIRE(engine.act("click:START"));
    run(3);
    REQUIRE(engine.act("click:START"));
    bool briefing = false;
    for (int i = 0; i < 120 && !briefing; ++i) { run(1); briefing = engine.act("click:Play"); }
    for (const auto& error : engine.interpreter().errors()) MESSAGE(error);
    REQUIRE(briefing);
    run(3);
    REQUIRE(engine.act("click:START"));
    run(3);
    auto grid = engine.grid();
    REQUIRE(grid);
    REQUIRE(grid->simulation());
    auto& simulation = *grid->simulation();
    auto& transit = simulation.transit();
    // Schedule the actual petition, as its date would do, then fulfil the
    // original condition with a new line serving its building.
    const std::string position = R"(MAIN.$grid.findItem("$boyscout_t02").position)";
    REQUIRE_FALSE(eval("MAIN.$grid.lines.routeExists(TRANSPORTLINE_MASK_ALL, " + position + ")").truthy());
    REQUIRE(engine.act(R"(run:MAIN.$scenario.addThread(MAIN.$scenario.$scenario, "start_s01_task02"); MAIN.$scenario.addThread(MAIN.$scenario.$scenario, "start_s01_task14"); MAIN.$scenario.addThread(MAIN.$scenario.$scenario, "start_s01_task16");)"));
    run(2);
    REQUIRE(engine.act(R"(run:$ids = keys MAIN.$gameData.$activeIcons; foreach ($ids) { if (defined MAIN.$gameData.$activeIcons[current]["task"]) MAIN.$scenario.petitionAccepted(current); })"));
    run(2);
    REQUIRE_FALSE(eval(R"(defined MAIN.$score.$completedTasks["s01_task02"])").truthy());
    REQUIRE_FALSE(eval(R"(defined MAIN.$score.$completedTasks["s01_task14"])").truthy());
    REQUIRE_FALSE(eval(R"(defined MAIN.$score.$completedTasks["s01_task16"])").truthy());
    const auto initialStops = eval("MAIN.$grid.lines.countStops(TRANSPORTLINE_MASK_ALL, false)").toInt();
    const auto initialVehicles = eval("#MAIN.$gameData.$ownVehicles").toInt();
    const auto at = grid->toMap(ui::vectorOf(eval(position)));
    const auto a = transit.nearestSite(at, Transit::catchment(0), RoadNetwork::Road);
    REQUIRE(a != Transit::kNone);
    if (!transit.stops()[a].built) REQUIRE(grid->buildStop(a, 0, "Scout stop"));
    std::uint32_t b = Transit::kNone;
    const auto& graph = simulation.network();
    const auto& first = transit.sites()[a];
    for (std::uint32_t i = 0; i < transit.sites().size(); ++i) {
        const auto& site = transit.sites()[i];
        const float distance = Transit::distance(site.position, first.position);
        if (i == a || site.removed || site.way != RoadNetwork::Road || distance < 100 || distance > 300) continue;
        if (!graph.route(first.segment, site.segment).empty() && !graph.route(site.segment, first.segment).empty()) { b = i; break; }
    }
    REQUIRE(b != Transit::kNone);
    if (!transit.stops()[b].built) REQUIRE(grid->buildStop(b, 0, "Scout connection"));
    const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_BUS)").object());
    REQUIRE(line);
    REQUIRE(transit.extend(line->id, a));
    REQUIRE(transit.extend(line->id, b));
    REQUIRE(transit.extend(line->id, a));
    REQUIRE(transit.line(line->id)->closed);
    engine.interpreter().globals["objectiveLine"] = script::Value(std::static_pointer_cast<script::Object>(line));
    REQUIRE(engine.act(R"(run:MAIN.$vehiclepanel.$selectedObject = "bus01"; $purchased = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($objectiveLine, $purchased);)"));
    REQUIRE(transit.line(line->id)->vehicles.size() == 1);
    const auto cash = eval("MAIN.$playerData.$scenarioData.$money").toInt();
    REQUIRE(engine.act("run:MAIN.$linepanel.togglePauseLine($objectiveLine);"));
    bool completed = false;
    for (int i = 0; i < 15 && !completed; ++i) {
        run(1);
        completed = eval(R"(defined MAIN.$score.$completedTasks["s01_task02"])").truthy();
    }
    CHECK(completed);
    CHECK(eval("MAIN.$playerData.$scenarioData.$money").toInt() > cash);
    // The modernization and fleet petitions must remain pending until both
    // the required number of actual stops and purchased vehicles are present.
    REQUIRE_FALSE(eval(R"(defined MAIN.$score.$completedTasks["s01_task14"])").truthy());
    REQUIRE_FALSE(eval(R"(defined MAIN.$score.$completedTasks["s01_task16"])").truthy());
    for (std::uint32_t i = 0; i < transit.sites().size() &&
         eval("MAIN.$grid.lines.countStops(TRANSPORTLINE_MASK_ALL, false)").toInt() < initialStops + 10; ++i) {
        const auto& site = transit.sites()[i];
        if (site.way == RoadNetwork::Road && !site.removed && !transit.stops()[i].built)
            grid->buildStop(i, 0, "Modernization stop " + std::to_string(i));
    }
    REQUIRE(eval("MAIN.$grid.lines.countStops(TRANSPORTLINE_MASK_ALL, false)").toInt() >= initialStops + 10);
    run(3);
    REQUIRE_FALSE(eval(R"(defined MAIN.$score.$completedTasks["s01_task14"])").truthy());
    for (int i = 0; i < 3; ++i) {
        const auto extra = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_BUS)").object());
        REQUIRE(extra);
        REQUIRE(transit.extend(extra->id, a));
        REQUIRE(transit.extend(extra->id, b));
        REQUIRE(transit.extend(extra->id, a));
        engine.interpreter().globals["objectiveLine"] = script::Value(std::static_pointer_cast<script::Object>(extra));
        REQUIRE(engine.act(R"(run:MAIN.$vehiclepanel.$selectedObject = "bus01"; $purchased = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($objectiveLine, $purchased); MAIN.$linepanel.togglePauseLine($objectiveLine);)"));
        REQUIRE(transit.line(extra->id)->active);
        REQUIRE(transit.line(extra->id)->vehicles.size() == 1);
    }
    REQUIRE(eval("#MAIN.$gameData.$ownVehicles").toInt() >= initialVehicles + 4);
    run(15);
    CHECK(eval(R"(defined MAIN.$score.$completedTasks["s01_task01"])").truthy());
    CHECK(eval(R"(defined MAIN.$score.$completedTasks["s01_task14"])").truthy());
    CHECK(eval(R"(defined MAIN.$score.$completedTasks["s01_task16"])").truthy());
    // Serve the original destination petitions with purchased buses. Arrival
    // counters must be driven by citizens completing their journeys.
    const std::vector<std::string> destinationTasks{
        "s01_task04", "s01_task07", "s01_task10", "s01_task11"};
    for (const auto& task : destinationTasks)
        REQUIRE(engine.act("run:MAIN.$scenario.addThread(MAIN.$scenario.$scenario, \"start_" + task + "\");"));
    run(3);
    REQUIRE(engine.act(R"(run:$ids = keys MAIN.$gameData.$activeIcons; foreach ($ids) { if (defined MAIN.$gameData.$activeIcons[current]["task"]) MAIN.$scenario.petitionAccepted(current); })"));
    run(3);
    for (const auto& task : destinationTasks) {
        CAPTURE(task);
        REQUIRE(engine.act("run:foreach (values MAIN.$scenario.$scenario.$objectives) { if (defined current[\"task\"] && current[\"task\"] == \"" + task + "\") $destinationGoal = current; }"));
        const auto goal = eval("$destinationGoal").map();
        REQUIRE(goal);
        std::vector<std::uint32_t> stops{a, b};
        for (int p = 0; p < 2; ++p) {
            const auto* destinationPosition = goal->find("pos" + std::to_string(p));
            if (!destinationPosition) break;
            const auto site = transit.nearestSite(grid->toMap(ui::vectorOf(*destinationPosition)), Transit::catchment(0), RoadNetwork::Road);
            REQUIRE(site != Transit::kNone);
            if (!transit.stops()[site].built) REQUIRE(grid->buildStop(site, 0, "Campaign destination"));
            if (std::find(stops.begin(), stops.end(), site) == stops.end()) stops.push_back(site);
        }
        const auto service = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_BUS)").object());
        REQUIRE(service);
        for (auto site : stops) REQUIRE(transit.extend(service->id, site));
        REQUIRE(transit.extend(service->id, stops.front()));
        engine.interpreter().globals["destinationLine"] = script::Value(std::static_pointer_cast<script::Object>(service));
        for (int bus = 0; bus < 3; ++bus)
            REQUIRE(engine.act(R"(run:MAIN.$vehiclepanel.$selectedObject = "bus01"; $purchased = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($destinationLine, $purchased);)"));
        REQUIRE(engine.act("run:MAIN.$linepanel.togglePauseLine($destinationLine);"));
        REQUIRE(transit.line(service->id)->active);
        if (task == "s01_task10") {
            // Direct commuter services reach the actual homes of hotel staff.
            // The test builds service; citizens still choose and complete trips.
            for (int p = 0; p < 2; ++p) {
                const auto destination = grid->toMap(ui::vectorOf(goal->at("pos" + std::to_string(p))));
                const auto hotel = transit.nearestSite(destination, Transit::catchment(0), RoadNetwork::Road);
                std::set<std::uint32_t> origins;
                for (std::uint32_t citizen = 0; citizen < simulation.citizens().count() && origins.size() < 12; ++citizen) {
                    const auto info = simulation.citizens().info(citizen);
                    const auto& places = grid->city()->placements;
                    if (info.work >= places.size() || info.home >= places.size() ||
                        Transit::distance(places[info.work].position, destination) > 10) continue;
                    const auto home = transit.nearestSite(places[info.home].position, Transit::catchment(0), RoadNetwork::Road);
                    if (home == Transit::kNone || home == hotel || origins.contains(home)) continue;
                    const auto from = transit.sites()[home].segment, to = transit.sites()[hotel].segment;
                    if (graph.route(from, to).empty() || graph.route(to, from).empty()) continue;
                    origins.insert(home);
                    if (!transit.stops()[home].built) REQUIRE(grid->buildStop(home, 0, "Hotel staff service"));
                    const auto feeder = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_BUS)").object());
                    REQUIRE(feeder);
                    REQUIRE(transit.extend(feeder->id, home));
                    REQUIRE(transit.extend(feeder->id, hotel));
                    REQUIRE(transit.extend(feeder->id, home));
                    engine.interpreter().globals["destinationLine"] = script::Value(std::static_pointer_cast<script::Object>(feeder));
                    for (int bus = 0; bus < 2; ++bus)
                        REQUIRE(engine.act(R"(run:MAIN.$vehiclepanel.$selectedObject = "bus01"; $purchased = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($destinationLine, $purchased);)"));
                    REQUIRE(engine.act("run:MAIN.$linepanel.togglePauseLine($destinationLine);"));
                    REQUIRE(transit.line(feeder->id)->active);
                }
                REQUIRE_FALSE(origins.empty());
            }
        }
    }
    REQUIRE(engine.act("run:MAIN.$grid.timeSpeed = 10;"));
    for (int tick = 0; tick < 4320; ++tick) {
        engine.update(0.25);
        if (tick % 600 == 0) {
            REQUIRE(engine.act(R"(run:foreach (values MAIN.$scenario.$scenario.$objectives) { if (defined current["task"] && current["task"] == "s01_task10") $hotelGoal = current; })"));
            std::fprintf(stderr, "Berlin hotels tick %d: arrivals %lld, service %d/%d\n", tick,
                static_cast<long long>(eval(R"($hotelGoal["arrived"])").toInt()),
                eval(R"(MAIN.$grid.lines.routeExists(TRANSPORTLINE_MASK_ALL, $hotelGoal["pos0"]))").truthy(),
                eval(R"(MAIN.$grid.lines.routeExists(TRANSPORTLINE_MASK_ALL, $hotelGoal["pos1"]))").truthy());
        }
        if (tick % 20 == 0 && std::all_of(destinationTasks.begin(), destinationTasks.end(), [&](const auto& task) {
            return eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy();
        })) break;
    }
    for (const auto& task : destinationTasks) {
        CAPTURE(task);
        CHECK(eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy());
    }
    REQUIRE(engine.act("run:MAIN.$grid.timeSpeed = 1;"));
    // Start the original final objective and verify passenger arrivals
    // through the real player.script event while the lines operate.
    REQUIRE(engine.act(R"(run:MAIN.$scenario.addThread(MAIN.$scenario.$scenario, "start_s01_task15");)"));
    run(3);
    REQUIRE(engine.act(R"(run:$ids = keys MAIN.$gameData.$activeIcons; foreach ($ids) { if (MAIN.$gameData.$activeIcons[current]["task"] == "s01_task15") MAIN.$scenario.petitionAccepted(current); })"));
    run(2);
    REQUIRE(engine.act(R"(run:foreach (values MAIN.$scenario.$scenario.$objectives) { if (defined current["task"] && current["task"] == "s01_task15") $finalObjective = current; })"));
    REQUIRE(eval("defined $finalObjective").truthy());
    const auto initialArrivals = eval(R"($finalObjective["arrived"])").toInt();
    REQUIRE(engine.act("run:MAIN.$grid.timeSpeed = 10;"));
    simulation.takeScriptSounds();
    bool fareHeard = false;
    for (int i = 0; i < 720; ++i) {
        engine.update(0.25);
        for (const auto& sound : simulation.takeScriptSounds())
            if (sound.sound.path == "metro/sounds/2. Menu button click positive1 (long).wav") {
                CHECK(sound.source != Traffic::kNone);
                CHECK(sound.sound.maxDistance == 300);
                fareHeard = true;
            }
        if (i % 20 == 0 && eval(R"(defined MAIN.$score.$completedTasks["s01_task15"])").truthy()) break;
    }
    CHECK(fareHeard);
    MESSAGE("Berlin final objective: " << eval(R"($finalObjective["arrived"])").toInt()
            << " passenger arrivals, money " << eval("MAIN.$playerData.$scenarioData.$money").toInt());
    CHECK(eval(R"($finalObjective["arrived"])").toInt() > initialArrivals);
    CHECK(eval(R"($finalObjective["arrived"])").toInt() >= 120);
    CHECK(eval("MAIN.$playerData.$scenarioData.$money").toInt() >= 1500000);
    REQUIRE(eval(R"(defined MAIN.$score.$completedTasks["s01_task15"])").truthy());
    REQUIRE(engine.act("run:MAIN.$grid.timeSpeed = 1;"));
    // Save through the original campaign script, including the objective
    // status and the vehicle bought through the original purchase function.
    REQUIRE(engine.act(R"(run:MAIN.$main.saveGameData("objective-route"))"));
    run(2);
    const auto save = user / "saves" / "objective-route.gs";
    REQUIRE(std::filesystem::exists(save));
    Vfs packaged;
    packaged.mountArchive(save, "checkpoint/");
    REQUIRE(packaged.exists("checkpoint/map.grid"));
    const auto checkpoint = GridMap::parse(packaged.read("checkpoint/map.grid"));
    CHECK(checkpoint.lines.size() == simulation.transit().lines().size());
    CHECK(checkpoint.lines.back().active);
    REQUIRE(packaged.exists("checkpoint/level.scenario"));
    CHECK(packaged.readText("checkpoint/level.scenario").find("s01_task02") != std::string::npos);
    // Exercise both script callbacks on isolated objectives after the real checkpoint.
    const auto balance = eval("MAIN.$playerData.$scenarioData.$money").toInt();
    REQUIRE(engine.act(R"(run:MAIN.$scenariopanel.hide();
        MAIN.$scenario.$scenario.$objectives[98761] = map ["status", 0, "rewardCash", 12300, "rewardReputation", 0];
        MAIN.$scenario.$scenario.$objectives[98762] = map ["status", 0, "rewardCash", 12300, "rewardReputation", 0];
        MAIN.$scenario.objectiveFailed(98761);)"));
    CHECK(eval(R"(MAIN.$scenario.$scenario.$objectives[98761]["status"])").toInt() == 2);
    CHECK(eval("MAIN.$playerData.$scenarioData.$money").toInt() == balance);
    REQUIRE(engine.act("run:MAIN.$scenario.objectiveCompleted(98762);"));
    CHECK(eval(R"(MAIN.$scenario.$scenario.$objectives[98762]["status"])").toInt() == 1);
    CHECK(eval("MAIN.$playerData.$scenarioData.$money").toInt() == balance + 12300);
    for (const auto& error : engine.interpreter().errors()) FAIL_CHECK(error);

    ui::UiEngine resumed(*vfs, user);
    resumed.start(1440, 900);
    const auto runResumed = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 30) resumed.update(1.0 / 30);
    };
    runResumed(12);
    REQUIRE(resumed.act("click:Load game"));
    runResumed(2);
    REQUIRE(resumed.act("click:@700,372"));
    runResumed(1);
    REQUIRE(resumed.act("click:OK"));
    runResumed(2);
    REQUIRE(resumed.act("click:OK")); // Continue the campaign's saved scenario.
    bool loaded = false;
    for (int i = 0; i < 120 && !loaded; ++i) {
        runResumed(1);
        resumed.act("click:Play");
        loaded = resumed.grid() && resumed.grid()->simulation() &&
                 resumed.grid()->simulation()->transit().lines().size() == checkpoint.lines.size();
    }
    for (const auto& error : resumed.interpreter().errors()) MESSAGE(error);
    REQUIRE(loaded);
    runResumed(10);
    const auto& restored = resumed.grid()->simulation()->transit().lines().back();
    CHECK(restored.active);
    CHECK(restored.stops.size() == checkpoint.lines.back().stops.size());
    CHECK(restored.vehicles.size() == checkpoint.lines.back().vehicles.size());
    CHECK(resumed.interpreter().evaluate(R"(return (defined MAIN.$score.$completedTasks["s01_task02"]);)", "restored-score", nullptr).truthy());
    CHECK(resumed.interpreter().evaluate(R"(return (defined MAIN.$score.$completedTasks["s01_task14"] && defined MAIN.$score.$completedTasks["s01_task16"]);)", "restored-modernization", nullptr).truthy());
    CHECK(resumed.interpreter().evaluate(R"(return (defined MAIN.$score.$completedTasks["s01_task15"]);)", "restored-final-objective", nullptr).truthy());
    // The real objective completion creates the game's end-of-scenario
    // petition. Accept that petition and enter the next campaign city.
    REQUIRE(resumed.act(R"(run:$ids = keys MAIN.$gameData.$activeIcons; foreach ($ids) { if (MAIN.$gameData.$activeIcons[current]["callback"] == "scenarioCompleted") MAIN.$scenario.petitionAccepted(current); })"));
    runResumed(5);
    REQUIRE(resumed.act("click:START"));
    bool nextBriefing = false;
    for (int i = 0; i < 120 && !nextBriefing; ++i) {
        runResumed(1);
        nextBriefing = resumed.act("click:Play");
    }
    REQUIRE(nextBriefing);
    runResumed(3);
    REQUIRE(resumed.act("click:START"));
    runResumed(3);
    REQUIRE(resumed.grid());
    REQUIRE(resumed.grid()->city());
    CHECK(resumed.grid()->city()->path.find("scenario02") != std::string::npos);
    for (const auto& error : resumed.interpreter().errors()) FAIL_CHECK(error);
    std::filesystem::remove_all(user);
}

TEST_CASE("a native harbour resumes every independent vessel before the first tick") {
    const auto* vfs = game();
    if (!vfs) return;
    for (const auto& [path, expected] : {std::pair{"metro/maps/scenario01/map.grid", 7u},
                                        std::pair{"addons/usa/maps/usa02/map.grid", 10u}}) {
        if (!vfs->exists(path)) continue;
        CAPTURE(std::string(path));
        const auto city = City::load(*vfs, path);
        Simulation simulation(*vfs, city, Simulation::Options{1, 0, false});
        CHECK(simulation.world().count(WorldVehicles::Kind::Boat) == expected);
    }
}

TEST_CASE("native animals move and animate continuously across an OpenCiM save and reload") {
    const auto* vfs = game();
    if (!vfs) return;
    std::size_t animals = 0;
    for (const char* path : {"metro/maps/scenario01/map.grid", "addons/london/maps/london02/map.grid"}) {
        CAPTURE(path);
        const auto city = City::load(*vfs, path);
        Simulation simulation(*vfs, city, Simulation::Options{1, 0, false});
        const auto checkpoint = GridMap::parse(simulation.saveMap().write());
        REQUIRE(checkpoint.animals);
        std::vector<GridMap::NativeWalker> expected;
        for (const auto& walker : city.map.nativeWalkers) {
            const auto* def = city.catalog.find(walker.model);
            if (def && def->meshPath.find("/animals/") != std::string::npos) expected.push_back(walker);
        }
        animals += expected.size();
        REQUIRE(checkpoint.animals->size() == expected.size());
        const auto reloaded = City::fromMap(*vfs, checkpoint, ObjectCatalog::forMap(*vfs, path), path);
        Simulation resumed(*vfs, reloaded, Simulation::Options{1, 0, false});
        resumed.update(0);
        const auto restored = resumed.saveMap();
        REQUIRE(restored.animals);
        REQUIRE(restored.animals->size() == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const auto& animal = (*restored.animals)[i];
            CHECK(animal.model == expected[i].model);
            CHECK(length(animal.position - expected[i].position) < 0.001f);
            CHECK(animal.yaw == expected[i].yaw);
            CHECK(std::any_of(resumed.agents().begin(), resumed.agents().end(), [&](const Agent& agent) {
                return resumed.kinds()[agent.kind].def->name == animal.model &&
                    length(agent.position - animal.position) < 0.001f && agent.yaw == animal.yaw;
            }));
        }
        MESSAGE(path << ": " << expected.size() << " animal poses restored");
        for (int step = 0; step < 120; ++step) simulation.update(0.5f);
        const auto moving = GridMap::parse(simulation.saveMap().write());
        REQUIRE(moving.animals);
        std::size_t changed = 0;
        std::set<std::string> presentSpecies, movingSpecies;
        for (std::size_t i = 0; i < moving.animals->size(); ++i) {
            const auto& animal = (*moving.animals)[i];
            presentSpecies.insert(animal.model);
            if (length(animal.position - expected[i].position) > 0.1f) movingSpecies.insert(animal.model);
            changed += length(animal.position - expected[i].position) > 0.1f;
            const float radius = animal.model == "seagull" ? 40.1f : 6.1f;
            if (animal.route.empty()) {
                CHECK(std::hypot(animal.position.x - animal.origin.x, animal.position.z - animal.origin.z) <= radius);
            } else {
                // The imported route precedes local roaming and can extend
                // beyond its six-metre radius. Its remaining points must be
                // the unchanged suffix of the actual native journey.
                REQUIRE(animal.route.size() <= expected[i].route.size());
                for (std::size_t node = 0; node < animal.route.size(); ++node)
                    CHECK(length(animal.route[node] - expected[i].route[node]) < 0.001f);
            }
        }
        if (!expected.empty()) CHECK(changed > 0);
        for (const auto& species : presentSpecies) {
            CAPTURE(species);
            CHECK(movingSpecies.contains(species));
            const auto cycle = std::find_if(simulation.kinds().begin(), simulation.kinds().end(), [&](const Simulation::Kind& kind) {
                return kind.def->name == species && kind.walk && kind.walk->animation == "walk";
            });
            REQUIRE(cycle != simulation.kinds().end());
            const auto& first = cycle->walk->frames.front();
            const auto& middle = cycle->walk->frames[WalkCycle::kFrames / 2];
            bool animated = false;
            for (std::size_t vertex = 0; vertex < first.size(); ++vertex)
                animated |= length(first[vertex].position - middle[vertex].position) > 0.001f;
            CHECK(animated);
        }
        const auto continuedCity = City::fromMap(*vfs, moving, ObjectCatalog::forMap(*vfs, path), path);
        Simulation continued(*vfs, continuedCity, Simulation::Options{1, 0, false});
        for (int step = 0; step < 40; ++step) { simulation.update(0.25f); continued.update(0.25f); }
        const auto uninterrupted = simulation.saveMap(), checkpointAgain = continued.saveMap();
        REQUIRE(checkpointAgain.animals->size() == uninterrupted.animals->size());
        for (std::size_t i = 0; i < uninterrupted.animals->size(); ++i) {
            const auto& before = (*uninterrupted.animals)[i];
            const auto& after = (*checkpointAgain.animals)[i];
            CHECK(length(before.position - after.position) < 0.001f);
            CHECK(before.phase == doctest::Approx(after.phase));
            CHECK(before.random == after.random);
            const auto visible = std::find_if(continued.agents().begin(), continued.agents().end(), [&](const Agent& agent) {
                return continued.kinds()[agent.kind].def->name == after.model && length(agent.position - after.position) < 0.001f;
            });
            REQUIRE(visible != continued.agents().end());
            REQUIRE(continued.kinds()[visible->kind].walk);
            CHECK(continued.kinds()[visible->kind].walk->frames.size() == WalkCycle::kFrames);
        }
    }
    CHECK(animals > 0);
}

TEST_CASE("native walking stream inventory matches the installed original saves") {
    const auto* vfs=game(); if(!vfs) return;
    std::size_t maps=0,walkers=0,routes=0;
    for(const auto& [key,entry]:vfs->files()) {
        const bool installed=key.starts_with("metro/maps/") || (key.starts_with("addons/") && key.find("/maps/")!=std::string::npos);
        if(!installed || !key.ends_with("/map.grid") || !vfs->exists(entry.path.substr(0,entry.path.size()-8)+"game.campaign")) continue;
        CAPTURE(entry.path);
        const auto map=GridMap::parse(vfs->read(entry.path));
        ++maps; walkers+=map.nativeWalkers.size();
        for(const auto& walker:map.nativeWalkers) {
            if(walker.route.empty()) continue;
            ++routes;
            for(std::size_t i=1;i<walker.route.size();++i) {
                const auto delta=walker.route[i]-walker.route[i-1];
                CHECK(std::abs(delta.x)<=map.cellSize/4+0.001f);
                CHECK(std::abs(delta.z)<=map.cellSize/4+0.001f);
                CHECK(std::abs(delta.x)+std::abs(delta.z)>0.001f);
            }
        }
    }
    MESSAGE(maps<<" maps, "<<walkers<<" walker records, "<<routes<<" resumable original routes");
    CHECK(maps>=12); CHECK(routes>0);
    if(maps==32) {CHECK(walkers==33795);CHECK(routes==31841);}
}

TEST_CASE("original walking routes and animal routes survive import and continued saving") {
    const auto* vfs=game(); if(!vfs) return;
    std::size_t walks=0,strollers=0,animals=0;
    for(const char* path:{"metro/maps/scenario01/map.grid","metro/maps/scenario03/map.grid","addons/london/maps/london02/map.grid"}) {
        CAPTURE(path);
        const auto city=City::load(*vfs,path);
        Simulation simulation(*vfs,city,Simulation::Options{1,0,false});
        const auto snapshot=GridMap::parse(simulation.saveMap().write());
        for(const auto& saved:snapshot.walkers) {
            if(!saved.person.nativeRoute) continue;
            const auto& citizen=city.map.nativeCitizens[saved.trip.citizen];
            REQUIRE(citizen.walker>0); REQUIRE(citizen.walker<=city.map.nativeWalkers.size());
            const auto& original=city.map.nativeWalkers[citizen.walker-1];
            CHECK(length(saved.person.position-original.position)<0.001f);
            REQUIRE(saved.person.nativePath.size()==original.route.size());
            for(std::size_t i=0;i<original.route.size();++i)
                CHECK(length(saved.person.nativePath[i]-original.route[i])<0.001f);
            ++walks;
        }
        REQUIRE(snapshot.strollers);
        for(const auto& saved:*snapshot.strollers) strollers+=saved.person.nativeRoute;
        REQUIRE(snapshot.animals);
        for(const auto& animal:*snapshot.animals) animals+=!animal.route.empty();
        simulation.update(0.25f);
        const auto checkpoint=GridMap::parse(simulation.saveMap().write());
        const auto restoredCity=City::fromMap(*vfs,checkpoint,ObjectCatalog::forMap(*vfs,path),path);
        Simulation restored(*vfs,restoredCity,Simulation::Options{1,0,false});
        // Traffic reservations are reacquired on loading, so two complete
        // simulations need not present identical passing cars. Verify the
        // restored walking state first, then give both paths identical inputs.
        const auto loaded=restored.saveMap();
        std::map<std::uint32_t,const SavedWalker*> resumed;
        for(const auto& saved:loaded.walkers) resumed.emplace(saved.trip.citizen,&saved);
        Pedestrians originalWalks(simulation.pedestrians().pavements(),simulation.pedestrians().models(),{},1);
        Pedestrians loadedWalks(restored.pedestrians().pavements(),restored.pedestrians().models(),{},2);
        for(const auto& saved:checkpoint.walkers) {
            if(!saved.person.nativeRoute) continue;
            const auto found=resumed.find(saved.trip.citizen); REQUIRE(found!=resumed.end());
            const auto& person=found->second->person;
            CHECK(length(saved.person.position-person.position)<0.001f);
            CHECK(saved.person.phase==doctest::Approx(person.phase));
            REQUIRE(saved.person.nativePath.size()==person.nativePath.size());
            for(std::size_t node=0;node<person.nativePath.size();++node)
                CHECK(length(saved.person.nativePath[node]-person.nativePath[node])<0.001f);
            auto originalPerson=saved.person;
            const auto& models=simulation.pedestrians().models();
            const auto model=std::find_if(models.begin(),models.end(),[&](const auto& candidate) {
                return simulation.kinds()[candidate.kind].def->name==saved.model;
            });
            REQUIRE(model!=models.end());
            originalPerson.model=static_cast<std::uint16_t>(model-models.begin());
            CHECK(restored.walkerModel(person.model)==saved.model);
            REQUIRE(originalWalks.restoreWalk(originalPerson,0));
            REQUIRE(loadedWalks.restoreWalk(person,0));
        }
        for(int tick=0;tick<20;++tick) {
            const auto danger=[tick](Vec3 point) {return tick<10 && static_cast<int>(point.x)%2==0;};
            originalWalks.step(0.25f,danger);loadedWalks.step(0.25f,danger);
            REQUIRE(originalWalks.people().size()==loadedWalks.people().size());
            for(std::size_t i=0;i<originalWalks.people().size();++i) {
                const auto& a=originalWalks.people()[i];const auto& b=loadedWalks.people()[i];
                CHECK(length(a.position-b.position)<0.001f);
                CHECK(a.phase==doctest::Approx(b.phase));
                CHECK(a.nativePath.size()==b.nativePath.size());
            }
            CHECK(originalWalks.takeArrivals()==loadedWalks.takeArrivals());
            simulation.update(0.25f);restored.update(0.25f);
        }
        const auto before=simulation.saveMap(),after=restored.saveMap();
        REQUIRE(before.animals); REQUIRE(after.animals);
        REQUIRE(before.animals->size()==after.animals->size());
        for(std::size_t i=0;i<before.animals->size();++i) {
            const auto& a=(*before.animals)[i];const auto& b=(*after.animals)[i];
            CHECK(length(a.position-b.position)<0.001f);
            CHECK(a.route.size()==b.route.size()); CHECK(a.random==b.random);
        }
    }
    MESSAGE(walks<<" native citizen paths, "<<strollers<<" stroller paths, "<<animals<<" animal paths");
    CHECK(walks>0); CHECK(animals>0);
    // These maps have no unreferenced native human walker with a route.
    // Stroller continuation and its extension are covered with synthetic data.
}

TEST_CASE("a new city spawns animals at the map's original animal markers") {
    const auto* vfs = game();
    if (!vfs) return;
    const auto city = City::load(*vfs, "metro/maps/berlin.grid");
    std::size_t markers = 0;
    for (const auto& place : city.placements)
        markers += place.def->meshPath.find("/animals/") != std::string::npos;
    REQUIRE(markers > 0);
    Simulation simulation(*vfs, city, Simulation::Options{1, 0, false});
    const auto checkpoint = simulation.saveMap();
    REQUIRE(checkpoint.animals);
    CHECK(checkpoint.animals->size() == markers);
    for (const auto& place : city.placements) {
        if (place.def->meshPath.find("/animals/") == std::string::npos) continue;
        Vec3 expected = place.position;
        if (place.def->meshPath.find("/birds/") != std::string::npos) expected.y += 20;
        CHECK(std::any_of(checkpoint.animals->begin(), checkpoint.animals->end(), [&](const auto& animal) {
            return animal.model == place.def->name && length(animal.position - expected) < 0.001f && animal.yaw == place.yaw;
        }));
    }
}

TEST_CASE("native autonomous vehicles and private drivers resume across the installed campaign maps") {
    const auto* vfs = game();
    if (!vfs) return;
    std::size_t maps = 0, drivers = 0, parked = 0, trains = 0, boats = 0, aircraft = 0, nativeBoats = 0, nativeDrivers = 0, parkedArrivals = 0, nativeTrains = 0, completeTrainRoutes = 0;
    for (const auto& [key, entry] : vfs->files()) {
        const bool installedMap = key.starts_with("metro/maps/") ||
            (key.starts_with("addons/") && key.find("/maps/") != std::string::npos);
        if (!installedMap || !key.ends_with("/map.grid") || !vfs->exists(entry.path.substr(0, entry.path.size() - 8) + "game.campaign")) continue;
        CAPTURE(entry.path);
        const auto city = City::load(*vfs, entry.path);
        Simulation simulation(*vfs, city, Simulation::Options{1, 0, false});
        const auto checkpoint = simulation.saveMap();
        ++maps;
        drivers += checkpoint.drivers.size();
        std::unordered_set<std::uint32_t> resumedDrivers, resumedArrivals;
        for (const auto& driver : checkpoint.drivers) {
            REQUIRE(driver.trip.citizen < city.map.nativeCitizens.size());
            const auto& citizen = city.map.nativeCitizens[driver.trip.citizen];
            REQUIRE(citizen.vehicle > 0);
            REQUIRE(citizen.vehicle <= city.map.nativeVehicles.size());
            CHECK(resumedDrivers.insert(driver.trip.citizen).second);
            const auto& vehicle = city.map.nativeVehicles[citizen.vehicle - 1];
            CHECK(driver.model == vehicle.model);
            REQUIRE(driver.motion);
            CHECK(driver.motion->speed == doctest::Approx(vehicle.speed * city.map.cellSize));
            const auto& motion = *driver.motion;
            REQUIRE(motion.at < motion.path.size());
            const auto candidates = simulation.network().nativeTileSegments(vehicle.current);
            const auto matches = [&](const auto& segmentKey) {
                return std::any_of(candidates.begin(), candidates.end(), [&](auto segment) {
                    return simulation.traffic().savedSegment(segment) == segmentKey;
                });
            };
            float distance = motion.s;
            std::size_t at = motion.at;
            while (at > 0 && (!matches(motion.path[at]) || distance + 0.11f < vehicle.distance)) {
                --at;
                // Only records whose progress crossed a segment boundary
                // require looking up the length of their preceding paths.
                const auto& segments = simulation.network().segments();
                const auto found = std::find_if(segments.begin(), segments.end(), [&](const auto& segment) {
                    const auto i = static_cast<std::uint32_t>(&segment - segments.data());
                    return simulation.traffic().savedSegment(i) == motion.path[at];
                });
                REQUIRE(found != segments.end());
                distance += found->length;
            }
            CHECK(matches(motion.path[at]));
            CHECK(std::abs(distance - vehicle.distance) < 0.11f);
        }
        for (const auto& walker : checkpoint.walkers)
            if (walker.state == static_cast<std::uint8_t>(Citizens::State::FromCar)) resumedArrivals.insert(walker.trip.citizen);
        for (std::uint32_t id = 0; id < city.map.nativeCitizens.size(); ++id) {
            const auto& citizen = city.map.nativeCitizens[id];
            if ((citizen.flags & 0x3f0) != 0x20 || !citizen.vehicle) continue;
            CAPTURE(entry.path);
            CAPTURE(id);
            if (citizen.flags & 0x100000) {
                ++parkedArrivals;
                CHECK(resumedArrivals.contains(id));
                CHECK(checkpoint.citizenSchedules[id].parking.has_value());
            } else {
                ++nativeDrivers;
                CHECK(resumedDrivers.contains(id));
            }
        }
        parked += simulation.citizens().parked();
        trains += simulation.world().count(WorldVehicles::Kind::PassengerTrain);
        boats += simulation.world().count(WorldVehicles::Kind::Boat);
        aircraft += simulation.world().count(WorldVehicles::Kind::Airplane);
        const auto& world = simulation.world();
        const auto& graph = world.network();
        std::unordered_set<std::uint32_t> trailing, matched, matchedTrains;
        for (const auto& vehicle : city.map.nativeVehicles)
            if (vehicle.nextUnit) trailing.insert(vehicle.nextUnit);
        for (std::uint32_t head = 1; head <= city.map.nativeVehicles.size(); ++head) {
            const auto& boat = city.map.nativeVehicles[head - 1];
            if (trailing.contains(head) || boat.leader || (boat.current >> 24) != 0x7f ||
                (boat.model != "tug-01-a" && !boat.model.starts_with("cargo-ship"))) continue;
            ++nativeBoats;
            CAPTURE(entry.path);
            CAPTURE(head);
            const auto composition = city.map.nativeComposition(head);
            const auto current = graph.nativeSegment(boat.current);
            const auto found = std::find_if(world.vehicles().begin(), world.vehicles().end(), [&](const auto& restored) {
                if (restored.kind != WorldVehicles::Kind::Boat || matched.contains(restored.id) ||
                    restored.units.size() != composition.size() || restored.units.empty() ||
                    std::abs(restored.speed - boat.speed * city.map.cellSize) > 0.01f) return false;
                for (std::size_t i = 0; i < composition.size(); ++i)
                    if (simulation.kinds()[restored.units[i].kind].def->name != composition[i]) return false;
                const float stern = restored.s - restored.units.front().front - restored.units.front().rear;
                for (std::size_t i = 0; i < restored.route.size(); ++i) {
                    if (restored.route[i] != current || std::abs(restored.starts[i] + boat.distance - stern) > 0.11f ||
                        restored.route.size() - i - 1 < boat.routeAhead.size()) continue;
                    bool matches = true;
                    for (std::size_t j = 0; j < boat.routeAhead.size(); ++j)
                        if (restored.route[i + j + 1] != graph.nativeSegment(boat.routeAhead[j])) { matches = false; break; }
                    if (matches) return true;
                }
                return false;
            });
            REQUIRE(found != world.vehicles().end());
            matched.insert(found->id);
            float stern = found->s;
            std::uint32_t unit = head;
            for (const auto& part : found->units) {
                REQUIRE(unit > 0);
                REQUIRE(unit <= city.map.nativeVehicles.size());
                const auto& saved = city.map.nativeVehicles[unit - 1];
                stern -= part.front + part.rear;
                const auto segment = graph.nativeSegment(saved.current);
                float error = std::numeric_limits<float>::max();
                for (std::size_t i = 0; i < found->route.size(); ++i)
                    if (found->route[i] == segment)
                        error = std::min(error, std::abs(found->starts[i] + saved.distance - stern));
                CHECK(error < 2.0f);
                unit = saved.nextUnit;
            }
            CHECK(unit == 0);
        }
        CHECK(matched.size() == world.count(WorldVehicles::Kind::Boat));
        for (std::uint32_t head = 1; head <= city.map.nativeVehicles.size(); ++head) {
            const auto& train = city.map.nativeVehicles[head - 1];
            if (trailing.contains(head) || train.leader ||
                (train.model != "diesel-locomotive" && train.model != "steam-locomotive" && train.model != "eltrain-engine")) continue;
            ++nativeTrains;
            CAPTURE(entry.path);
            CAPTURE(head);
            const auto composition = city.map.nativeComposition(head);
            const auto current = graph.nativeTileSegments(train.current);
            std::size_t progress = 0;
            const auto found = std::find_if(world.vehicles().begin(), world.vehicles().end(), [&](const auto& restored) {
                if ((restored.kind != WorldVehicles::Kind::PassengerTrain && restored.kind != WorldVehicles::Kind::CargoTrain) ||
                    matchedTrains.contains(restored.id) || restored.units.size() != composition.size() ||
                    std::abs(restored.speed - train.speed * city.map.cellSize) > 0.01f) return false;
                for (std::size_t i = 0; i < composition.size(); ++i)
                    if (simulation.kinds()[restored.units[i].kind].def->name != composition[i]) return false;
                for (std::size_t i = 0; i < restored.route.size(); ++i) {
                    if (std::find(current.begin(), current.end(), restored.route[i]) == current.end() ||
                        std::abs(restored.starts[i] + train.distance - restored.s) > 0.11f) continue;
                    progress = 0;
                    std::size_t nextAt = i + 1;
                    while (progress < train.routeAhead.size() && nextAt < restored.route.size()) {
                        const auto next = graph.nativeTileSegments(train.routeAhead[progress]);
                        if (std::find(next.begin(), next.end(), restored.route[nextAt]) == next.end()) {
                            const auto previous = progress ? train.routeAhead[progress - 1] : train.current;
                            const auto item = (previous >> 8) - 1;
                            if (item >= city.map.items.size() || city.map.names[city.map.items[item].name] != "station-track") break;
                            const auto limit = std::min(restored.route.size(), nextAt + 3);
                            while (nextAt < limit && std::find(next.begin(), next.end(), restored.route[nextAt]) == next.end()) ++nextAt;
                            if (nextAt == limit) break;
                        }
                        ++nextAt;
                        ++progress;
                    }
                    if (train.routeAhead.empty() || progress) return true;
                }
                return false;
            });
            REQUIRE(found != world.vehicles().end());
            matchedTrains.insert(found->id);
            completeTrainRoutes += progress == train.routeAhead.size();
            if (progress != train.routeAhead.size()) MESSAGE(entry.path << " train " << head << " matched " << progress << " of " << train.routeAhead.size() << " stored forward segments");
            CHECK((progress > 0 || train.routeAhead.empty()));
        }
        CHECK(matchedTrains.size() == world.count(WorldVehicles::Kind::PassengerTrain));
    }
    MESSAGE(maps << " maps: " << drivers << " drivers, " << parked << " parked, " << trains
            << " trains, " << boats << " boats, " << aircraft << " aircraft restored, " << parkedArrivals << " parked arrivals");
    // The complete installed collection is the regression fixture; smaller
    // installations are covered by the per-package loading checks below.
    if (maps == 32) {
        CHECK(drivers == 25631);
        CHECK(parkedArrivals == 30);
        CHECK(parked == 16411);
        CHECK(trains == 407);
        CHECK(boats == 301);
        CHECK(aircraft == 51);
    }
    CHECK(drivers == nativeDrivers);
    CHECK(boats == nativeBoats);
    CHECK(trains == nativeTrains);
    MESSAGE(completeTrainRoutes << " of " << nativeTrains << " trains matched every recorded forward segment");
    CHECK(completeTrainRoutes == nativeTrains);
    CHECK(maps >= 12);
}

TEST_CASE("original saved campaign packages resume through the load game menu") {
    Vfs* vfs = game();
    if (!vfs) return;
    synthetic::TempDir workspace;
    const auto user = workspace.path / "profile";
    std::size_t loadedPackages = 0, nativeAircraft = 0, restoredAircraft = 0;
    std::vector<std::string> bases;
    for (const auto& [key, entry] : vfs->files())
        if (key.ends_with("/game.campaign") && (key.starts_with("metro/maps/") || (key.starts_with("addons/") && key.find("/maps/") != std::string::npos)))
            bases.push_back(entry.path.substr(0, entry.path.size() - std::string_view("game.campaign").size()));
    const auto install = locateGame();
    REQUIRE(install);
    for (const auto& base : bases) {
        if (!vfs->exists(base + "map.grid")) continue;
        CAPTURE(base);
        std::filesystem::remove_all(user);
        std::filesystem::create_directories(user / "saves");
        auto settings = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
        settings.replace(settings.find(R"($language = "")"), 14, R"($language = "en_US")");
        std::ofstream(user / "settings.script", std::ios::binary) << settings;
        // The installed scenario maps contain complete native save data. Wrap
        // their original files unchanged in a temporary GS save archive.
        const auto name = std::filesystem::path(base).parent_path().filename().string();
        std::vector<std::pair<std::string, Bytes>> files;
        for (const char* file : {"game.campaign", "gamedata.script", "level.scenario", "map.grid", "map.scenario", "map.timeline", "default.scenario"})
            if (vfs->exists(base + file)) files.emplace_back(file, vfs->read(base + file));
        const auto package = writeGsArchive(files);
        std::ofstream output(user / "saves" / (name + ".gs"), std::ios::binary);
        output.write(reinterpret_cast<const char*>(package.data()), static_cast<std::streamsize>(package.size()));
        output.close();
        REQUIRE(output);
        const auto original = GridMap::parse(vfs->read(base + "map.grid"));
        Vfs installed;
        installed.mountGame(install->dataDir);
        ui::UiEngine engine(installed, user);
        engine.start(1440, 900);
        const auto run = [&](double seconds) {
            for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
        };
        run(12);
        REQUIRE(engine.act("click:Load game"));
        run(2);
        REQUIRE(engine.act("click:@700,372"));
        run(1);
        REQUIRE(engine.act("click:OK"));
        bool loaded = false;
        const auto path = "userdata/saves/" + name + "/map.grid";
        for (int i = 0; i < 120 && !loaded; ++i) {
            run(1);
            loaded = engine.grid() && engine.grid()->city() && engine.grid()->city()->path == path && engine.grid()->simulation();
        }
        for (const auto& error : engine.interpreter().errors()) MESSAGE(error);
        REQUIRE(loaded);
        const auto& simulation = *engine.grid()->simulation();
        CHECK(simulation.citizens().count() == original.nativeCitizens.size());
        CHECK(simulation.transit().lines().size() == original.lines.size());
        REQUIRE_FALSE(original.nativeCitizens.empty());
        CHECK(simulation.citizens().identifier(0) == original.nativeCitizens.front().id);
        CHECK(simulation.citizens().identifier(static_cast<std::uint32_t>(original.nativeCitizens.size() - 1)) == original.nativeCitizens.back().id);
        // Stored waterway indices are the reverse of the generated segment
        // list. Every consecutive native reference must be connected.
        const auto& waterGraph = simulation.world().network();
        // Match each original plane to a distinct restored plane, including
        // the geometry of private flight segments in saves taken in mid-air.
        std::unordered_set<std::uint32_t> trailing, matchedPlanes;
        for (const auto& vehicle : original.nativeVehicles)
            if (vehicle.nextUnit) trailing.insert(vehicle.nextUnit);
        const Vec3 origin{original.width * original.cellSize * 0.5f, 0, original.depth * original.cellSize * 0.5f};
        for (std::uint32_t head = 1; head <= original.nativeVehicles.size(); ++head) {
            const auto& aircraft = original.nativeVehicles[head - 1];
            if (!aircraft.model.starts_with("aircraft") || aircraft.leader || trailing.contains(head)) continue;
            ++nativeAircraft;
            const auto found = std::find_if(simulation.world().vehicles().begin(), simulation.world().vehicles().end(), [&](const auto& restored) {
                if (restored.kind != WorldVehicles::Kind::Airplane || restored.units.empty() ||
                    matchedPlanes.contains(restored.id) ||
                    simulation.kinds()[restored.units.front().kind].def->name != aircraft.model) return false;
                if (aircraft.current >= 0x80000000u) {
                    const auto index = aircraft.current & 0x7fffffffu;
                    if (index >= aircraft.flight.size()) return false;
                    const auto& segment = aircraft.flight[index];
                    return std::any_of(restored.route.begin(), restored.route.end(), [&](auto id) {
                        const auto& leg = waterGraph.segments()[id];
                        return length(leg.from - (segment.from + origin)) < 0.01f &&
                               length(leg.to - (segment.to + origin)) < 0.01f &&
                               std::abs(leg.length - segment.length) < 0.01f;
                    });
                }
                const auto candidates = waterGraph.nativeTileSegments(aircraft.current);
                return std::any_of(restored.route.begin(), restored.route.end(), [&](auto id) {
                    return std::find(candidates.begin(), candidates.end(), id) != candidates.end();
                });
            });
            REQUIRE(found != simulation.world().vehicles().end());
            matchedPlanes.insert(found->id);
            ++restoredAircraft;
        }
        for (const auto& vehicle : original.nativeVehicles) {
            if ((vehicle.current >> 24) != 0x7f) continue;
            auto previous = waterGraph.nativeSegment(vehicle.current);
            REQUIRE(previous != RoadNetwork::kNone);
            for (auto reference : vehicle.routeAhead) {
                if ((reference >> 24) != 0x7f) break;
                const auto next = waterGraph.nativeSegment(reference);
                REQUIRE(next != RoadNetwork::kNone);
                const auto& segment = waterGraph.segments()[previous];
                bool connected = false;
                for (std::uint32_t i = 0; i < segment.nextCount; ++i) connected |= waterGraph.next(segment, i) == next;
                CHECK(connected);
                previous = next;
            }
        }
        run(10);
        {
            REQUIRE(engine.act(R"(run:MAIN.$main.saveGameData("native-continued"))"));
            run(2);
            Vfs continued;
            continued.mountArchive(user / "saves" / "native-continued.gs", "continued/");
            const auto checkpoint = GridMap::parse(continued.read("continued/map.grid"));
            REQUIRE(checkpoint.citizenIdentities.size() == original.nativeCitizens.size());
            for (std::size_t i = 0; i < original.nativeCitizens.size(); ++i)
                CHECK(checkpoint.citizenIdentities[i].identifier == original.nativeCitizens[i].id);
            CHECK(checkpoint.citizenSchedules.size() == checkpoint.citizenIdentities.size());
            CHECK(checkpoint.lines.size() == original.lines.size());
            const auto city = City::fromMap(installed, checkpoint,
                ObjectCatalog::forMap(installed, base + "map.grid"), base + "map.grid");
            Simulation resumed(installed, city, Simulation::Options{1, 0, false});
            const auto restored = resumed.saveMap();
            REQUIRE(restored.citizenSchedules.size() == checkpoint.citizenSchedules.size());
            CHECK(restored.drivers.size() == checkpoint.drivers.size());
            CHECK(restored.passengers.size() == checkpoint.passengers.size());
            CHECK(restored.walkers.size() == checkpoint.walkers.size());
            for (std::size_t i = 0; i < checkpoint.citizenSchedules.size(); ++i) {
                const auto& before = checkpoint.citizenSchedules[i];
                const auto& after = restored.citizenSchedules[i];
                CAPTURE(i);
                CHECK(after.state == before.state);
                CHECK(after.ownedModel == before.ownedModel);
                CHECK(after.vehicleModel == before.vehicleModel);
                CHECK(after.parking == before.parking);
            }
            for (int step = 0; step < 300; ++step) resumed.update(1.0f / 30);
            CHECK(resumed.citizens().count() == checkpoint.citizenIdentities.size());
        }
        for (const auto& error : engine.interpreter().errors()) FAIL_CHECK(error);
        ++loadedPackages;
    }
    MESSAGE(loadedPackages << " original saved packages reloaded through the game menu");
    MESSAGE(restoredAircraft << " of " << nativeAircraft << " original autonomous aircraft matched to their recorded routes");
    CHECK(nativeAircraft > 0);
    CHECK(restoredAircraft == nativeAircraft);
    CHECK(loadedPackages >= 12);
    CHECK(loadedPackages == bases.size());
    std::filesystem::remove_all(user);
}

TEST_CASE("metro campaign objectives are fulfilled with newly built stations and operating trains") {
    auto* vfs = game();
    if (!vfs) return;
    for (const auto& [scenario, task] : {std::pair{1, "s01_task08"}, {3, "s03_task01"}, {5, "s05_task01"},
                                       {5, "s05_task02"}, {12, "s12_task14"}, {12, "s12_task03"}}) {
        SUBCASE(task) {
            campaign::Fixture fixture(*vfs, scenario);
            const auto goal = fixture.offer(task);
            std::vector<Vec3> points;
            for (int i = 0; i < 10; ++i) {
                const auto* point = goal->find("pos" + std::to_string(i));
                if (!point) break;
                points.push_back(fixture.engine.grid()->toMap(ui::vectorOf(*point)));
            }
            REQUIRE_FALSE(points.empty());
            fixture.metro(points, std::string(task) == "s12_task03" ? "metro-06" : "");
            CHECK(fixture.completed(task));
            for (const auto& error : fixture.engine.interpreter().errors()) FAIL_CHECK(error);
        }
    }
}

TEST_CASE("additional route and fleet petitions complete with operating services") {
    auto* vfs = game();
    if (!vfs) return;
    for (const auto& [scenario, task] : {std::pair{2, "s02_task11"}, {4, "s04_task03"}, {5, "s05_task03"},
                                       {5, "s05_task04"}, {12, "s12_task16"}}) {
        SUBCASE(task) {
            campaign::Fixture fixture(*vfs, scenario);
            const std::string name = task;
            const auto goal = fixture.offer(task, name == "s05_task04");
            std::vector<Vec3> points;
            for (int i = 0; i < 10; ++i) {
                const auto* point = goal->find("pos" + std::to_string(i));
                if (!point) break;
                points.push_back(fixture.engine.grid()->toMap(ui::vectorOf(*point)));
            }
            auto& sim = *fixture.engine.grid()->simulation();
            if (points.empty()) {
                const auto centre = fixture.engine.grid()->city()->center();
                const auto site = sim.transit().nearestSite(centre, 1000, RoadNetwork::Road);
                REQUIRE(site != Transit::kNone);
                points.push_back(sim.transit().sites()[site].position);
            }
            if (name == "s12_task16") {
                REQUIRE(goal->at("targetNumber").toInt() > 0);
                const auto sites = fixture.roadSites(points);
                REQUIRE(sites.size() >= 2);
                points.clear();
                for (auto site : sites) points.push_back(sim.transit().sites()[site].position);
                fixture.bus(points);
                if (!fixture.completed(task)) fixture.metro(points);
            } else if (name == "s05_task04") {
                fixture.bus(points, static_cast<int>(goal->at("targetNumber").toInt()), "bus12");
            } else if (!fixture.roadSites(points).empty()) {
                fixture.bus(points, name == "s02_task11" ? 3 : 1);
            } else fixture.metro(points);
            fixture.run(5);
            CHECK(fixture.completed(task));
            for (const auto& error : fixture.engine.interpreter().errors()) FAIL_CHECK(error);
        }
    }
}

TEST_CASE("remaining stop and fleet petitions use construction and original purchases") {
    auto* vfs = game();
    if (!vfs) return;
    SUBCASE("s04_task09") {
        campaign::Fixture fixture(*vfs, 4);
        fixture.offer("s04_task09");
        const auto stop = std::dynamic_pointer_cast<ui::GridStop>(fixture.eval(
            "MAIN.$grid.findItem($validationGoal[\"arg0\"], $validationGoal[\"pos0\"])").object());
        REQUIRE(stop);
        auto grid = fixture.engine.grid();
        auto& sim = *grid->simulation();
        REQUIRE(fixture.engine.act("run:foreach (MAIN.$grid.lines.children()) { .active = false; while (.getStopCount() > 0) .deleteStop(0); }"));
        REQUIRE(sim.demolish(sim.thingOf(stop->site)));
        grid->changed();
        fixture.run(6);
        CHECK(fixture.completed("s04_task09"));
        for (const auto& error : fixture.engine.interpreter().errors()) FAIL_CHECK(error);
    }
    SUBCASE("s10_task09") {
        campaign::Fixture fixture(*vfs, 10);
        const auto goal = fixture.offer("s10_task09");
        auto& sim = *fixture.engine.grid()->simulation();
        const auto fleet = fixture.eval("MAIN.$gameData.$ownVehicles").map();
        REQUIRE(fleet);
        std::vector<std::string> worn;
        for (const auto& [key, value] : fleet->items)
            if (value.map()->at("condition").toFloat() < goal->at("minCondition").toFloat()) worn.push_back(script::toSource(key));
        for (const auto& id : worn) {
            REQUIRE(fixture.engine.act("run:foreach (MAIN.$grid.lines.children()) { $line = current; foreach ($line.getVehicles()) { if (.$id == " + id + ") { MAIN.$linepanel.selectLine($line); MAIN.$linepanel.deleteVehicle(" + id + "); break; } } } MAIN.$vehiclepanel.sellVehicle(" + id + ");"));
            CHECK_FALSE(fixture.eval("defined MAIN.$gameData.$ownVehicles[" + id + "]").truthy());
        }
        std::optional<std::uint16_t> type;
        for (std::uint16_t i = 0; i < sim.transit().types().size(); ++i)
            if (sim.transit().types()[i].transport == 0 && sim.onSale(i) &&
                (!type || sim.vehiclePrice(i) < sim.vehiclePrice(*type))) type = i;
        REQUIRE(type);
        const auto purchases = goal->at("targetNumber").toInt() + static_cast<std::int64_t>(worn.size());
        fixture.fund(fixture.vehicleCost(*type) * purchases);
        for (std::int64_t i = 0; i < purchases; ++i) {
            REQUIRE(fixture.engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + sim.transit().types()[*type].name + "\"; $bought = MAIN.$vehiclepanel.purchaseVehicle();"));
            REQUIRE_FALSE(fixture.eval("$bought").toString().empty());
        }
        fixture.run(6);
        CHECK(fixture.completed("s10_task09"));
        for (const auto& error : fixture.engine.interpreter().errors()) FAIL_CHECK(error);
    }
    SUBCASE("s03_task04") {
        campaign::Fixture fixture(*vfs, 3);
        const auto goal = fixture.offer("s03_task04", true);
        auto grid = fixture.engine.grid();
        auto& sim = *grid->simulation();
        int improved = 0;
        for (const auto& line : sim.transit().lines()) {
            if (!line.active || line.transport != RoadNetwork::Tram) continue;
            for (const auto site : line.stops) {
                if (sim.transit().stops()[site].look == 2) continue;
                const auto price = fixture.stopCost(site, 2);
                fixture.pay(price);
                REQUIRE(grid->buildStop(site, 2, "Upgraded tram shelter"));
                if (++improved >= goal->at("targetNumber").toInt()) break;
            }
            if (improved >= goal->at("targetNumber").toInt()) break;
        }
        CHECK(improved >= goal->at("targetNumber").toInt());
        CHECK(fixture.eval("MAIN.$grid.lines.countStops(TRANSPORTLINE_MASK_TRAM, true, MAIN.$strings.$stop_tram3)").toInt() >= goal->at("targetNumber").toInt());
        CHECK(fixture.eval("MAIN.$grid.lines.countStops(TRANSPORTLINE_MASK_BUS, false, MAIN.$strings.$stop_tram3)").toInt() == 0);
        fixture.run(6);
        CHECK(fixture.completed("s03_task04"));
        for (const auto& error : fixture.engine.interpreter().errors()) FAIL_CHECK(error);
    }
}

TEST_CASE("additional tram boat and helicopter services fulfill fleet expansion petitions") {
    auto* vfs = game();
    if (!vfs) return;
    for (const auto& [scenario, task, mode] : {std::tuple{3, "s03_task07", 1}, {5, "s05_task05", 3}, {5, "s05_task12", 1},
        {8, "s08_task12", 4}, {8, "s08_task14", 3}, {8, "s08_task15", 1}}) {
        SUBCASE(task) {
            campaign::Fixture fixture(*vfs, scenario);
            const std::string name = task;
            const auto goal = fixture.offer(task, name == "s03_task07");
            const int copies = name == "s03_task07" ? 1 : static_cast<int>(goal->at(name == "s08_task12" ? "number" : "targetNumber").toInt());
            REQUIRE(copies > 0);
            fixture.service(mode, copies, name == "s03_task07" ? "tram-04" : "");
            fixture.run(6);
            CHECK(fixture.completed(task));
            for (const auto& error : fixture.engine.interpreter().errors()) FAIL_CHECK(error);
        }
    }
}

TEST_CASE("targeted tram services and the original fare policy fulfill campaign petitions") {
    auto* vfs = game();
    if (!vfs) return;
    for (const auto& [scenario, task] : {std::pair{2, "s02_task02"}, {10, "s10_task05"}}) {
        SUBCASE(task) {
            campaign::Fixture fixture(*vfs, scenario);
            const auto goal = fixture.offer(task);
            const auto point = fixture.engine.grid()->toMap(ui::vectorOf(goal->at("pos0")));
            if (std::string(task) == "s02_task02") {
                const auto fare = goal->at("originalPrice").toInt() + goal->at("raiseAmount").toInt();
                REQUIRE(fixture.engine.act("run:MAIN.$hqpanel.selectTab(3); MAIN.$hqpanel.$tabs[3].changeTicketPrice(1, " + std::to_string(fare) + ");"));
                CHECK(fixture.eval("MAIN.$gameData.$ticketPrices[1]").toInt() == fare);
            }
            fixture.service(1, 1, "", point);
            fixture.run(6);
            CHECK(fixture.completed(task));
            for (const auto& error : fixture.engine.interpreter().errors()) FAIL_CHECK(error);
        }
    }
}

TEST_CASE("the original wage policy can fulfill the Berlin reputation petition") {
    auto* vfs = game();
    if (!vfs) return;
    campaign::Fixture fixture(*vfs, 1);
    const auto goal = fixture.offer("s01_task12");
    fixture.fund(1000000);
    REQUIRE(fixture.engine.act("run:MAIN.$hqpanel.selectTab(3);"));
    // The original wage edit accepts 100..9950, in steps of 50.
    for (int type = 0; type < 4; ++type) {
        REQUIRE(fixture.engine.act("run:MAIN.$hqpanel.$tabs[3].changeWageLevel(" + std::to_string(type) + ", 9950);"));
        CHECK(fixture.eval("MAIN.$gameData.$wageLevel[" + std::to_string(type) + "]").toInt() == 9950);
    }
    for (int day = 0; day < 35 && !fixture.completed("s01_task12"); ++day) {
        REQUIRE(fixture.engine.act("run:MAIN.$mainClock.date = MAIN.$mainClock.date + 1;"));
        fixture.run(3);
    }
    CHECK(fixture.eval("MAIN.$gameData.$totalReputation * 100").toFloat() >= goal->at("targetReputation").toFloat());
    CHECK(fixture.completed("s01_task12"));
    for (const auto& error : fixture.engine.interpreter().errors()) FAIL_CHECK(error);
}

TEST_CASE("destination campaign petitions complete through actual passenger arrivals") {
    auto* vfs = game();
    if (!vfs) return;
    for (const auto& [scenario, task] : {std::pair{2, "s02_task15"}, {5, "s05_task06"}, {5, "s05_task07"}, {5, "s05_task11"},
        {7, "s07_task05"}, {7, "s07_task10"}, {8, "s08_task10"}, {9, "s09_task06"}, {9, "s09_task07"}, {9, "s09_task10"}}) {
        SUBCASE(task) {
            campaign::Fixture fixture(*vfs, scenario);
            const std::string name = task;
            const auto goal = fixture.offer(task, name == "s05_task07" || name == "s05_task11");
            fixture.passengers(task, goal);
            for (const auto& error : fixture.engine.interpreter().errors()) FAIL_CHECK(error);
        }
    }
}

TEST_CASE("every task of the scenarios starts and is checked without a script error") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-tasks";
    const char* names[] = {"Berlin Foundations", "A Relic of the Golden Age", "Modernizing Vienna", "A City Divided",
                           "The Heiress of Helsinki", "Vienna Goes Green", "Berlin Reunited", "High Living in Amsterdam",
                           "Financial Crisis", "Helsinki Olympic Games", "Part with Petrol", "The Fair City"};
    std::size_t started = 0, running = 0, objectives = 0, routeObjectives = 0, lineCountObjectives = 0, cashObjectives = 0, fleetObjectives = 0, additionalLineObjectives = 0;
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
        if (n == 4) {
            // The Berlin 1970s scenario has objectives for changing salaries
            // and selling a particular older vehicle. Perform the original
            // company/line panel actions on the captured objective data.
            REQUIRE(engine.act(R"(run:foreach (values MAIN.$scenario.$scenario.$objectives) { if (defined current["task"]) { if (current["task"] == "s04_task10") $oldestObjective = current; if (current["task"] == "s04_task11") $wageObjective = current; } })"));
            REQUIRE(eval("defined $oldestObjective").truthy());
            REQUIRE(eval("defined $wageObjective").truthy());
            REQUIRE_FALSE(eval(R"(defined MAIN.$score.$completedTasks["s04_task10"])").truthy());
            REQUIRE_FALSE(eval(R"(defined MAIN.$score.$completedTasks["s04_task11"])").truthy());
            REQUIRE(engine.act(R"(run:MAIN.$hqpanel.$tabs[3].changeWageLevel(3, $wageObjective["originalWageLevel3"] + $wageObjective["raiseAmount"]);)"));
            REQUIRE(engine.act(R"(run:$old = $oldestObjective["oldestID"]; foreach (MAIN.$grid.lines.children()) { $line = current; foreach ($line.getVehicles()) { if (.$id == $old) { MAIN.$linepanel.selectLine($line); MAIN.$linepanel.deleteVehicle($old); break; } } } MAIN.$vehiclepanel.sellVehicle($old);)"));
            run(15);
            CHECK_FALSE(eval(R"(defined MAIN.$gameData.$ownVehicles[$oldestObjective["oldestID"]])").truthy());
            CHECK(eval(R"(defined MAIN.$score.$completedTasks["s04_task10"])").truthy());
            CHECK(eval(R"(defined MAIN.$score.$completedTasks["s04_task11"])").truthy());
        }
        // Pure route petitions can be achieved with working transport lines.
        // Recognize their original predicates, leaving tasks with additional
        // finance, passenger or timing conditions to their
        // own gameplay tests.
        const std::regex onlyRoutes(R"(\s*return[\s()&|;]*\s*)");
        const auto grid = engine.grid();
        REQUIRE(grid);
        REQUIRE(grid->simulation());
        auto& sim = *grid->simulation();
        auto& transit = sim.transit();
        const auto pending = eval("MAIN.$scenario.$scenario.$objectives").map();
        REQUIRE(pending);
        std::vector<std::string> offeredTasks;
        for (const auto& [key, value] : pending->items) {
            (void)key;
            const auto goal = value.map();
            if (goal && goal->find("task")) offeredTasks.push_back(goal->at("task").toString());
        }
        const char* transportNames[] = {"BUS", "TRAM", "METRO", "BOAT", "HELICOPTER"};
        for (int transport = 0; transport < 5; ++transport) {
            const std::string mask = transport == 0 ? "(?:ALL|BUS)" : transportNames[transport];
            const std::regex routeCall(R"(MAIN\.\$grid\.lines\.routeExists\(\s*TRANSPORTLINE_MASK_)" + mask + R"(\s*,\s*\$task\["pos[0-9]+"\](?:\s*,\s*\$task\["pos[0-9]+"\]\s*,\s*true)?\s*\))");
            std::vector<std::uint32_t> stops;
            std::vector<std::string> goals;
            const auto reachable = [&](std::uint32_t site, std::uint32_t anchor) {
                if (site == anchor) return true;
                const auto a = transit.sites()[site].segment, b = transit.sites()[anchor].segment;
                return !sim.network().route(a, b).empty() && !sim.network().route(b, a).empty();
            };
            for (const auto& [key, value] : pending->items) {
                (void)key;
                const auto goal = value.map();
                if (!goal || !goal->find("task") || goal->at("status").toInt() != 0) continue;
                const auto task = goal->at("task").toString();
                const auto function = text.find("function condition_" + task + "(");
                if (function == std::string::npos) continue;
                const auto begin = text.find('{', function), end = text.find('}', begin);
                if (begin == std::string::npos || end == std::string::npos) continue;
                const auto body = stripComments(text.substr(begin + 1, end - begin - 1));
                // Some original predicates use successive early returns
                // rather than a single conjunction of route checks.
                const std::regex guards(R"(if\s*\(\s*!\s*MAIN\.\$grid\.lines\.routeExists\(\s*TRANSPORTLINE_MASK_)" + mask + R"(\s*,\s*\$task\["pos[0-9]+"\](?:\s*,\s*\$task\["pos[0-9]+"\]\s*,\s*true)?\s*\)\s*\)\s*return\s+false\s*;)");
                const bool guardedRoutes = std::regex_match(std::regex_replace(body, guards, ""), std::regex(R"(\s*return\s+true\s*;\s*)"));
                if (!std::regex_search(body, routeCall) ||
                    (!guardedRoutes && !std::regex_match(std::regex_replace(body, routeCall, ""), onlyRoutes))) continue;
                auto candidateStops = stops;
                bool possible = true;
                for (unsigned p = 0; p < 10; ++p) {
                    const auto* point = goal->find("pos" + std::to_string(p));
                    if (!point) break;
                    const auto at = grid->toMap(ui::vectorOf(*point));
                    std::vector<std::pair<float, std::uint32_t>> nearby;
                    for (std::uint32_t site = 0; site < transit.sites().size(); ++site) {
                        const auto& s = transit.sites()[site];
                        const auto distance = Transit::distance(s.position, at);
                        if (!s.removed && s.way == transport && (transport < 2 || transit.stops()[site].built) && distance <= Transit::catchment(transport)) nearby.emplace_back(distance, site);
                    }
                    std::sort(nearby.begin(), nearby.end());
                    const auto found = std::find_if(nearby.begin(), nearby.end(), [&](const auto& s) {
                        return candidateStops.empty() || reachable(s.second, candidateStops.front());
                    });
                    if (found == nearby.end()) { possible = false; break; }
                    if (std::find(candidateStops.begin(), candidateStops.end(), found->second) == candidateStops.end()) candidateStops.push_back(found->second);
                }
                if (possible && !candidateStops.empty()) { stops = std::move(candidateStops); goals.push_back(task); }
            }
            if (stops.size() == 1) {
                for (std::uint32_t i = 0; i < transit.sites().size(); ++i) {
                    const auto& site = transit.sites()[i];
                    const auto distance = Transit::distance(site.position, transit.sites()[stops.front()].position);
                    if (!site.removed && site.way == transport && (transport < 2 || transit.stops()[i].built) && distance > 100 && distance < (transport < 2 ? 300 : 1200) && reachable(i, stops.front())) {
                        stops.push_back(i); break;
                    }
                }
            }
            if (stops.size() >= 2) {
                std::optional<std::uint16_t> vehicleType;
                for (std::uint16_t i = 0; i < transit.types().size(); ++i)
                    if (transit.types()[i].transport == transport && sim.onSale(i) && (!vehicleType || transit.types()[i].price < transit.types()[*vehicleType].price)) vehicleType = i;
                if (vehicleType) {
                    const auto model = transit.types()[*vehicleType].name;
                    const std::string object = "MAIN.$grid.getGridObject(\"" + model + "\")";
                    const auto price = eval("MAIN.$economy.getPrice(int(" + object + ".$price * MAIN.$gameData.$availableVehicles[\"" + model + "\"][\"priceMultiplier\"] / 100 * MAIN.$gameData.$vehiclePriceMultiplier[" + object + ".$type]))").toInt();
                    if (price > eval("MAIN.$playerData.$scenarioData.$money").toInt()) continue;
                    for (auto site : stops) if (!transit.stops()[site].built) REQUIRE(grid->buildStop(site, 0, "Campaign connection"));
                    const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_" + std::string(transportNames[transport]) + ")").object());
                    REQUIRE(line);
                    for (auto site : stops) REQUIRE(transit.extend(line->id, site));
                    REQUIRE(transit.extend(line->id, stops.front()));
                    engine.interpreter().globals["objectiveLine"] = script::Value(std::static_pointer_cast<script::Object>(line));
                    REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + transit.types()[*vehicleType].name + "\"; $purchased = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($objectiveLine, $purchased); MAIN.$linepanel.togglePauseLine($objectiveLine);"));
                    REQUIRE(transit.line(line->id)->active);
                    std::vector<std::string> lineGoals;
                    if (transport == 0) {
                        // These original predicates require a specified number
                        // of new active bus lines, or lines of any kind.
                        const std::set<std::string> countTasks{"s02_task01", "s04_task06", "s05_task14", "s10_task11", "s10_task21", "s11_task12"};
                        const auto pendingGoals = pending->items;
                        for (const auto& [key, value] : pendingGoals) {
                            (void)key;
                            const auto goal = value.map();
                            if (!goal || !goal->find("task") || goal->at("status").toInt() != 0) continue;
                            const auto task = goal->at("task").toString();
                            if (!countTasks.contains(task)) continue;
                            const auto required = goal->at("originalNumber").toInt() + (goal->find("targetNumber") ? goal->at("targetNumber").toInt() : 1);
                            const std::string expression = task == "s02_task01" ? "MAIN.$grid.lines.countLines(TRANSPORTLINE_MASK_BUS, true)" : "MAIN.$grid.lines.countLines(TRANSPORTLINE_MASK_ALL, true)";
                            const auto needed = required - eval(expression).toInt();
                            for (std::int64_t i = 0; i < needed && price <= eval("MAIN.$playerData.$scenarioData.$money").toInt(); ++i) {
                                const auto added = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_BUS)").object());
                                REQUIRE(added);
                                REQUIRE(transit.extend(added->id, stops.front()));
                                REQUIRE(transit.extend(added->id, stops.back()));
                                REQUIRE(transit.extend(added->id, stops.front()));
                                engine.interpreter().globals["objectiveLine"] = script::Value(std::static_pointer_cast<script::Object>(added));
                                REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + model + "\"; $purchased = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($objectiveLine, $purchased); MAIN.$linepanel.togglePauseLine($objectiveLine);"));
                                REQUIRE(transit.line(added->id)->active);
                            }
                            if (eval(expression).toInt() >= required) lineGoals.push_back(task);
                        }
                    }
                    run(15);
                    for (const auto& task : goals) {
                        CAPTURE(task);
                        const bool complete = eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy();
                        CHECK(complete);
                        routeObjectives += complete;
                    }
                    for (const auto& task : lineGoals) {
                        CAPTURE(task);
                        const bool complete = eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy();
                        CHECK(complete);
                        lineCountObjectives += complete;
                    }
                }
            }
        }
        // Keep explicit coverage of the original early-return predicates.
        const std::map<int, std::vector<std::string>> guardedGoals{
            {6, {"s06_task12", "s06_task13", "s06_task17"}},
            {9, {"s09_task02", "s09_task04"}},
            {11, {"s11_task15"}}
        };
        if (const auto found = guardedGoals.find(n); found != guardedGoals.end())
            for (const auto& task : found->second) {
                CAPTURE(task);
                CHECK(eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy());
            }
        // Cash objectives use the original bank panel and its credit limit.
        const std::regex cashCondition(R"(function condition_(\w+)\(\$task\)\s*\{\s*return\s*\(?\s*\$money\s*>=\s*\$task\["balance"\]\s*\)?\s*;\s*\})");
        for (auto match = std::sregex_iterator(text.begin(), text.end(), cashCondition); match != std::sregex_iterator(); ++match) {
            const auto task = (*match)[1].str();
            const auto completed = "defined MAIN.$score.$completedTasks[\"" + task + "\"]";
            if (!eval(completed).truthy()) {
                const auto current = eval("MAIN.$scenario.$scenario.$objectives").map();
                REQUIRE(current);
                for (const auto& [key, value] : current->items) {
                    (void)key;
                    const auto goal = value.map();
                    if (!goal || !goal->find("task") || goal->at("task").toString() != task) continue;
                    const auto target = goal->at("balance").toInt();
                    const auto banks = eval("#MAIN.$gameData.$availableBanks").toInt();
                    if (eval("MAIN.$playerData.$scenarioData.$money").toInt() < target && banks > 0) {
                        REQUIRE(engine.act("run:MAIN.$hqpanel.selectTab(1);"));
                        for (std::int64_t bank = 0; bank < std::min<std::int64_t>(banks, 6); ++bank) {
                            const auto balance = eval("MAIN.$playerData.$scenarioData.$money").toInt();
                            if (balance >= target || eval("#MAIN.$gameData.$loanPayments").toInt() >= 14) break;
                            REQUIRE(engine.act("run:MAIN.$hqpanel.$tabs[1].selectBankItem(MAIN.$hqpanel.$tabs[1].$bankItems[" + std::to_string(bank) + "]);"));
                            const auto limit = eval("MAIN.$hqpanel.$tabs[1].$slider.$max").toInt();
                            const auto amount = std::min(limit, (target - balance + 24999) / 25000);
                            if (amount <= 0) continue;
                            const auto loans = eval("#MAIN.$gameData.$loanPayments").toInt();
                            REQUIRE(engine.act("run:MAIN.$ui.setSliderPos(MAIN.$hqpanel.$tabs[1].$slider, " + std::to_string(amount) + "); MAIN.$hqpanel.$tabs[1].takeLoan();"));
                            CHECK(eval("#MAIN.$gameData.$loanPayments").toInt() == loans + 1);
                        }
                    }
                    break;
                }
                run(10);
            }
            if (eval(completed).truthy()) ++cashObjectives;
            else MESSAGE(task << " still pending after available normal credit");
        }
        // Other line-count petitions specify a mode even when no pure
        // route petition exists in that scenario. Use the existing network
        // and any available pair of stops, then buy and activate each line.
        struct CountGoal { int transport; const char* mask; const char* baseline; const char* target; int number; };
        const std::map<std::string, CountGoal> otherLineTasks{
            {"s05_task05", {3, "BOAT", "originalNumber", "targetNumber", 0}},
            {"s05_task12", {1, "TRAM", "originalNumber", "targetNumber", 0}},
            {"s06_task04", {1, "TRAM", "originalNumber", "", 2}},
            {"s06_task14", {3, "BOAT", "originalNumber", "", 1}},
            {"s08_task12", {4, "HELICOPTER", "originalLineNumber", "number", 0}},
            {"s08_task14", {3, "BOAT", "originalNumber", "targetNumber", 0}},
            {"s08_task15", {1, "TRAM", "originalNumber", "targetNumber", 0}},
            {"s11_task05", {2, "METRO", "originalNumber", "", 1}},
            {"s12_task10", {0, "ALL", "originalLineNumber", "targetLineNumber", 0}}
        };
        const auto countGoals = eval("MAIN.$scenario.$scenario.$objectives").map();
        REQUIRE(countGoals);
        const auto countSnapshot = countGoals->items;
        for (const auto& [key, value] : countSnapshot) {
            (void)key;
            const auto goal = value.map();
            if (!goal || !goal->find("task")) continue;
            const auto task = goal->at("task").toString();
            const auto found = otherLineTasks.find(task);
            if (found == otherLineTasks.end()) continue;
            CAPTURE(task);
            const auto completed = "defined MAIN.$score.$completedTasks[\"" + task + "\"]";
            if (eval(completed).truthy()) { ++additionalLineObjectives; continue; }
            const auto& spec = found->second;
            const auto required = goal->at(spec.baseline).toInt() +
                (spec.number ? spec.number : goal->at(spec.target).toInt());
            const std::string expression = "MAIN.$grid.lines.countLines(TRANSPORTLINE_MASK_" + std::string(spec.mask) + ", true)";
            const auto needed = required - eval(expression).toInt();
            if (needed <= 0) continue;
            auto& current = *grid->simulation();
            auto& lines = current.transit();
            std::optional<std::uint16_t> vehicleType;
            for (std::uint16_t i = 0; i < lines.types().size(); ++i)
                if (lines.types()[i].transport == spec.transport && current.onSale(i) &&
                    (!vehicleType || lines.types()[i].price < lines.types()[*vehicleType].price)) vehicleType = i;
            if (!vehicleType) continue;
            const auto model = lines.types()[*vehicleType].name;
            const auto object = "MAIN.$grid.getGridObject(\"" + model + "\")";
            const auto price = eval("MAIN.$economy.getPrice(int(" + object + ".$price * MAIN.$gameData.$availableVehicles[\"" + model + "\"][\"priceMultiplier\"] / 100 * MAIN.$gameData.$vehiclePriceMultiplier[" + object + ".$type]))").toInt();
            if (price * needed > eval("MAIN.$playerData.$scenarioData.$money").toInt()) continue;
            std::vector<std::uint32_t> sites;
            for (const auto& line : lines.lines())
                if (line.transport == spec.transport && line.closed && line.stops.size() >= 2) {
                    sites = line.stops;
                    if (sites.front() == sites.back()) sites.pop_back();
                    break;
                }
            if (sites.empty()) {
                for (std::uint32_t i = 0; i < lines.sites().size(); ++i) {
                    const auto& site = lines.sites()[i];
                    if (site.removed || site.way != spec.transport || (spec.transport >= 2 && !lines.stops()[i].built)) continue;
                    if (sites.empty()) { sites.push_back(i); continue; }
                    const auto& first = lines.sites()[sites.front()];
                    const auto distance = Transit::distance(site.position, first.position);
                    if (distance < 100 || distance > 1600) continue;
                    if (current.network().route(first.segment, site.segment).empty() ||
                        current.network().route(site.segment, first.segment).empty()) continue;
                    sites.push_back(i);
                    break;
                }
            }
            if (sites.size() < 2) { MESSAGE(task << " requires more connected stops"); continue; }
            for (auto site : sites)
                if (!lines.stops()[site].built) REQUIRE(grid->buildStop(site, 0, "Campaign connection"));
            for (std::int64_t i = 0; i < needed; ++i) {
                const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_" + std::string(transportNames[spec.transport]) + ")").object());
                REQUIRE(line);
                for (auto site : sites) REQUIRE(lines.extend(line->id, site));
                REQUIRE(lines.extend(line->id, sites.front()));
                engine.interpreter().globals["objectiveLine"] = script::Value(std::static_pointer_cast<script::Object>(line));
                REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + model + "\"; $purchased = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($objectiveLine, $purchased); MAIN.$linepanel.togglePauseLine($objectiveLine);"));
                REQUIRE(lines.line(line->id)->active);
            }
            run(10);
            CHECK(eval(completed).truthy());
            if (eval(completed).truthy()) ++additionalLineObjectives;
        }

        if (n == 3) {
            // Vienna's university objective counts actual students arriving
            // between the university and four dormitories.
            REQUIRE(engine.act(R"(run:foreach (values MAIN.$scenario.$scenario.$objectives) { if (defined current["task"] && current["task"] == "s03_task06") $studentGoal = current; })"));
            REQUIRE(eval("defined $studentGoal").truthy());
            const auto studentGoal = eval("$studentGoal").map();
            REQUIRE(studentGoal);
            std::vector<std::uint32_t> studentStops;
            for (int i = 0; i < 5; ++i) {
                const auto position = grid->toMap(ui::vectorOf(studentGoal->at("pos" + std::to_string(i))));
                const auto site = transit.nearestSite(position, Transit::catchment(0), RoadNetwork::Road);
                REQUIRE(site != Transit::kNone);
                studentStops.push_back(site);
                if (!transit.stops()[site].built) REQUIRE(grid->buildStop(site, 0, "University service"));
            }
            std::optional<std::uint16_t> bus;
            for (std::uint16_t i = 0; i < transit.types().size(); ++i)
                if (transit.types()[i].transport == 0 && sim.onSale(i) &&
                    (!bus || transit.types()[i].price < transit.types()[*bus].price)) bus = i;
            REQUIRE(bus);
            const auto model = transit.types()[*bus].name;
            for (std::size_t i = 1; i < studentStops.size(); ++i) {
                if (studentStops[i] == studentStops.front()) continue;
                const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_BUS)").object());
                REQUIRE(line);
                REQUIRE(transit.extend(line->id, studentStops[i]));
                REQUIRE(transit.extend(line->id, studentStops.front()));
                REQUIRE(transit.extend(line->id, studentStops[i]));
                engine.interpreter().globals["objectiveLine"] = script::Value(std::static_pointer_cast<script::Object>(line));
                // A second bus improves service frequency on each dormitory route.
                for (int busNumber = 0; busNumber < 2; ++busNumber) {
                    REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + model + "\"; $purchased = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($objectiveLine, $purchased);"));
                    REQUIRE(transit.line(line->id)->vehicles.size() == static_cast<std::size_t>(busNumber + 1));
                }
                REQUIRE(engine.act("run:MAIN.$linepanel.togglePauseLine($objectiveLine);"));
                REQUIRE(transit.line(line->id)->active);
            }
            REQUIRE(engine.act("run:MAIN.$grid.timeSpeed = 10; MAIN.$mainClock.speed = 10;"));
            for (int i = 0; i < 4320; ++i) {
                engine.update(0.25);
                if (i % 20 == 0 && eval(R"(defined MAIN.$score.$completedTasks["s03_task06"])").truthy()) break;
            }
            REQUIRE(engine.act("run:MAIN.$grid.timeSpeed = 1; MAIN.$mainClock.speed = 1;"));
            MESSAGE("Vienna university: " << eval(R"($studentGoal["arrived"])").toInt() << " student arrivals");
            CHECK(eval(R"(defined MAIN.$score.$completedTasks["s03_task06"])").truthy());
        }

        // Fleet petitions specify particular models. Buy those vehicles from
        // the normal shop when they are on sale, without assigning them to a
        // line: the original predicates count depot vehicles as well.
        const std::map<std::string, std::string> fleetTasks{
            {"s03_task15", "bus08"}, {"s05_task09", "waterbus-03"}, {"s08_task16", "bus14"}
        };
        const auto activeObjectives = eval("MAIN.$scenario.$scenario.$objectives").map();
        REQUIRE(activeObjectives);
        const auto fleetGoals = activeObjectives->items;
        for (const auto& [key, value] : fleetGoals) {
            (void)key;
            const auto goal = value.map();
            if (!goal || !goal->find("task")) continue;
            const auto task = goal->at("task").toString();
            const auto found = fleetTasks.find(task);
            if (found == fleetTasks.end()) continue;
            CAPTURE(task);
            const auto& model = found->second;
            const auto completed = "defined MAIN.$score.$completedTasks[\"" + task + "\"]";
            // These tasks are normally offered years into the scenario.
            // Move the test clock to the original offer date's eve so the
            // year-change events make the correct vehicles available.
            const std::regex scheduled(R"(if\s*\(\$date\s*==\s*(mkdate\([^)]*\))\)\s*MAIN\.\$scenario\.addThread\(this,\s*"start_)" + task + R"("\))");
            std::smatch scheduledDate;
            REQUIRE(std::regex_search(text, scheduledDate, scheduled));
            const std::string date = scheduledDate[1].str();
            if (eval("MAIN.$mainClock.date < " + date).truthy()) {
                REQUIRE(engine.act("run:MAIN.$mainClock.date = " + date + " - 1;"));
                run(3);
            }
            const auto& actual = *grid->simulation();
            const auto& types = actual.transit().types();
            const auto type = std::find_if(types.begin(), types.end(), [&](const auto& vehicle) { return vehicle.name == model; });
            REQUIRE(type != types.end());
            REQUIRE(actual.onSale(static_cast<std::uint16_t>(type - types.begin())));
            const auto target = goal->at("targetNumber").toInt() +
                (goal->find("originalNumber") ? goal->at("originalNumber").toInt() : 0);
            REQUIRE(engine.act("run:$fleetCount = 0; foreach (values MAIN.$gameData.$ownVehicles) { if (current[\"name\"] == \"" + model + "\") ++$fleetCount; }"));
            const auto object = "MAIN.$grid.getGridObject(\"" + model + "\")";
            const auto price = eval("MAIN.$economy.getPrice(int(" + object + ".$price * MAIN.$gameData.$availableVehicles[\"" + model + "\"][\"priceMultiplier\"] / 100 * MAIN.$gameData.$vehiclePriceMultiplier[" + object + ".$type]))").toInt();
            const auto count = eval("$fleetCount").toInt();
            if (target > count && price * (target - count) <= eval("MAIN.$playerData.$scenarioData.$money").toInt()) {
                REQUIRE_FALSE(eval(completed).truthy());
                for (auto i = count; i < target; ++i) {
                    const auto owned = eval("#MAIN.$gameData.$ownVehicles").toInt();
                    REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + model + "\"; MAIN.$vehiclepanel.purchaseVehicle();"));
                    CHECK(eval("#MAIN.$gameData.$ownVehicles").toInt() == owned + 1);
                }
                run(10);
                CHECK(eval(completed).truthy());
            }
            if (eval(completed).truthy()) ++fleetObjectives;
            else MESSAGE(task << " fleet objective still pending");
        }
        if (n == 9 || n == 12) {
            // Fulfil the fare petitions through the original company policy panel.
            const std::string ticketTask = n == 9 ? "s09_task08" : "s12_task19";
            const std::string ticketCompleted = "defined MAIN.$score.$completedTasks[\"" + ticketTask + "\"]";
            REQUIRE(engine.act("run:foreach (values MAIN.$scenario.$scenario.$objectives) { if (defined current[\"task\"] && current[\"task\"] == \"" + ticketTask + "\") $fareObjective = current; }"));
            REQUIRE(eval("defined $fareObjective").truthy());
            REQUIRE_FALSE(eval(ticketCompleted).truthy());
            REQUIRE(engine.act("run:MAIN.$hqpanel.selectTab(3);"));
            for (int type = 0; type < (n == 9 ? 5 : 4); ++type) {
                const std::string index = std::to_string(type);
                const std::string target = n == 9
                    ? "$fareObjective[\"originalPrices\"][" + index + "] - 10"
                    : "$fareObjective[\"originalPrice" + index + "\"] - $fareObjective[\"targetPrice\"]";
                const auto price = eval(target).toInt();
                REQUIRE(price >= 10);
                REQUIRE(engine.act("run:MAIN.$hqpanel.$tabs[3].changeTicketPrice(" + index + ", " + std::to_string(price) + ");"));
                CHECK(eval("MAIN.$gameData.$ticketPrices[" + index + "]").toInt() == price);
            }
            run(15);
            CHECK(eval(ticketCompleted).truthy());
        }
        if (n == 12) {
            REQUIRE(engine.act(R"(run:foreach (values MAIN.$scenario.$scenario.$objectives) { if (defined current["task"] && current["task"] == "s12_task22") $wageObjective = current; })"));
            REQUIRE(eval("defined $wageObjective").truthy());
            REQUIRE_FALSE(eval(R"(defined MAIN.$score.$completedTasks["s12_task22"])").truthy());
            for (int type = 0; type < 4; ++type) {
                const auto index = std::to_string(type);
                const auto wage = eval("$wageObjective[\"originalWageLevel" + index + "\"] + $wageObjective[\"raiseAmount\"]").toInt();
                REQUIRE(engine.act("run:MAIN.$hqpanel.$tabs[3].changeWageLevel(" + index + ", " + std::to_string(wage) + ");"));
                CHECK(eval("MAIN.$gameData.$wageLevel[" + index + "]").toInt() == wage);
            }
            run(15);
            CHECK(eval(R"(defined MAIN.$score.$completedTasks["s12_task22"])").truthy());
        }
        const auto sellVehicle = [&](const std::string& number) {
            REQUIRE(engine.act("run:foreach (MAIN.$grid.lines.children()) { $line = current; foreach ($line.getVehicles()) { if (.$id == " + number + ") { MAIN.$linepanel.selectLine($line); MAIN.$linepanel.deleteVehicle(" + number + "); break; } } } MAIN.$vehiclepanel.sellVehicle(" + number + ");"));
            CHECK_FALSE(eval("defined MAIN.$gameData.$ownVehicles[" + number + "]").truthy());
        };
        if (n == 6 || n == 11 || n == 12) {
            const std::string task = n == 6 ? "s06_task07" : n == 11 ? "s11_task09" : "s12_task12";
            const std::string model = n == 6 ? "tram-06" : n == 11 ? "metro-04" : "metro-06";
            const int transport = n == 6 ? 1 : 2;
            const std::regex scheduled(R"(if\s*\(\$date\s*==\s*(mkdate\([^)]*\))\)\s*MAIN\.\$scenario\.addThread\(this,\s*"start_)" + task + R"("\))");
            std::smatch scheduledDate;
            REQUIRE(std::regex_search(text, scheduledDate, scheduled));
            if (eval("MAIN.$mainClock.date < " + scheduledDate[1].str()).truthy()) {
                REQUIRE(engine.act("run:MAIN.$mainClock.date = " + scheduledDate[1].str() + " - 1;"));
                run(3);
            }
            const auto owned = eval("MAIN.$gameData.$ownVehicles").map();
            REQUIRE(owned);
            std::vector<std::string> obsolete;
            std::int64_t matching = 0;
            for (const auto& [key, value] : owned->items) {
                const auto vehicle = value.map();
                REQUIRE(vehicle);
                const auto name = vehicle->at("name").toString();
                if (name == model) ++matching;
                else if (eval("MAIN.$grid.getGridObject(\"" + name + "\").$type == " + std::to_string(transport)).truthy()) obsolete.push_back(script::toSource(key));
            }
            for (const auto& number : obsolete) sellVehicle(number);
            const std::int64_t required = n == 6 ? 3 : 1;
            for (auto quantity = matching; quantity < required; ++quantity) {
                REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + model + "\"; $exclusivePurchase = MAIN.$vehiclepanel.purchaseVehicle();"));
                REQUIRE(eval("$exclusivePurchase != \"\"").truthy());
            }
            run(15);
            CHECK(eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy());
            if (n == 6) {
                const auto fleet = eval("MAIN.$gameData.$ownVehicles").map();
                REQUIRE(fleet);
                std::vector<std::string> trams;
                for (const auto& [key, value] : fleet->items)
                    if (value.map()->at("name").toString() == model) trams.push_back(script::toSource(key));
                REQUIRE(trams.size() >= 2);
                sellVehicle(trams[0]); sellVehicle(trams[1]);
                run(15);
                CHECK(eval(R"(defined MAIN.$score.$completedTasks["s06_task20"])").truthy());
            }
        }
        if (n == 6 || n == 12) {
            if (n == 6) {
                const auto children = eval("MAIN.$grid.lines.children()").list();
                REQUIRE(children);
                const auto candidates = children->items;
                for (const auto& value : candidates) {
                    if (eval("MAIN.$grid.lines.countLines(TRANSPORTLINE_MASK_METRO, false)").toInt() < 2) break;
                    const auto line = std::dynamic_pointer_cast<ui::GridLine>(value.object());
                    if (!line || !line->line() || line->line()->transport != 2) continue;
                    engine.interpreter().globals["withdrawnLine"] = value;
                    REQUIRE(engine.act("run:MAIN.$linepanel.deleteLine($withdrawnLine);"));
                    run(1);
                    REQUIRE(engine.act("click:OK"));
                    run(2);
                }
            }
            const auto needed = n == 6 ? std::max<std::int64_t>(0, 3 - eval("MAIN.$grid.lines.countLines(TRANSPORTLINE_MASK_ALL & ~TRANSPORTLINE_MASK_METRO, true)").toInt()) : 2;
            if (needed > 0) {
                auto& lines = sim.transit();
                std::vector<std::uint32_t> stops;
                for (const auto& line : lines.lines())
                    if (line.transport == 0 && line.closed && line.stops.size() >= 2) {
                        stops = line.stops;
                        if (stops.front() == stops.back()) stops.pop_back();
                        if (stops.size() >= 2) break;
                        stops.clear();
                    }
                REQUIRE(stops.size() >= 2);
                std::optional<std::uint16_t> bus;
                for (std::uint16_t type = 0; type < lines.types().size(); ++type)
                    if (lines.types()[type].transport == 0 && sim.onSale(type) &&
                        (!bus || lines.types()[type].price < lines.types()[*bus].price)) bus = type;
                REQUIRE(bus);
                const auto model = lines.types()[*bus].name;
                for (std::int64_t number = 0; number < needed; ++number) {
                    const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_BUS)").object());
                    REQUIRE(line);
                    for (auto site : stops) REQUIRE(lines.extend(line->id, site));
                    REQUIRE(lines.extend(line->id, stops.front()));
                    engine.interpreter().globals["expansionLine"] = script::Value(std::static_pointer_cast<script::Object>(line));
                    for (int vehicle = 0; vehicle < (n == 12 ? 2 : 1); ++vehicle)
                        REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + model + "\"; $purchased = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($expansionLine, $purchased);"));
                    REQUIRE(engine.act("run:MAIN.$linepanel.togglePauseLine($expansionLine);"));
                    REQUIRE(lines.line(line->id)->active);
                }
            }
            run(15);
            const std::string task = n == 6 ? "s06_task01" : "s12_task09";
            CHECK(eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy());
        }
        if (n == 8 || n == 11) {
            // These original petitions require disposing of old vehicles,
            // or all buses. Sell through the same panels used by the player.
            const std::string task = n == 8 ? "s08_task01" : "s11_task01";
            const auto owned = eval("MAIN.$gameData.$ownVehicles").map();
            REQUIRE(owned);
            std::vector<std::string> sell;
            for (const auto& [key, value] : owned->items) {
                const auto vehicle = value.map();
                REQUIRE(vehicle);
                const bool dispose = n == 8 ?
                    vehicle->at("purchaseDate").toInt() < eval("MAIN.$mainClock.date - 365").toInt() :
                    eval("MAIN.$grid.getGridObject(\"" + vehicle->at("name").toString() + "\").$type == TRANSPORTLINE_BUS").truthy();
                if (dispose) sell.push_back(script::toSource(key));
            }
            for (const auto& number : sell) {
                sellVehicle(number);
            }
            run(15);
            CHECK(eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy());
        }
        if (n == 2 || n == 4 || n == 8 || n == 9 || n == 10) {
            // Withdraw service using the line engine's actual stop-removal
            // operation. No objective counters or task states are assigned.
            REQUIRE(engine.act(R"(run:foreach (MAIN.$grid.lines.children()) { .active = false; while (.getStopCount() > 0) .deleteStop(0); })"));
            if (n == 8 || n == 9 || n == 10) {
                const std::string task = n == 8 ? "s08_task08" : n == 9 ? "s09_task03" : "s10_task10";
                REQUIRE(engine.act("run:$removalGoal = null; foreach (values MAIN.$scenario.$scenario.$objectives) { if (defined current[\"task\"] && current[\"task\"] == \"" + task + "\") $removalGoal = current; }"));
                REQUIRE(eval("$removalGoal != null").truthy());
                const std::string mask = n == 9 ? "TRANSPORTLINE_MASK_ALL" : "TRANSPORTLINE_MASK_BUS | TRANSPORTLINE_MASK_TRAM";
                const auto target = n == 9 ? std::max<std::int64_t>(0, eval(R"($removalGoal["originalNumber"])").toInt() - 3) : 0;
                const std::string count = "MAIN.$grid.lines.countStops(" + mask + ", false)";
                for (std::uint32_t site = 0; site < sim.transit().sites().size() && eval(count).toInt() > target; ++site) {
                    if (!sim.transit().stops()[site].built || sim.transit().sites()[site].removed || sim.transit().sites()[site].way > 1) continue;
                    REQUIRE(sim.demolish(sim.thingOf(site)));
                    grid->changed();
                }
                CHECK(eval(count).toInt() <= target);
                run(15);
                CHECK(eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy());
                if (n == 10) CHECK(eval(R"(defined MAIN.$score.$completedTasks["s10_task16"])").truthy());
            }
            if (n == 2 || n == 4 || n == 8) {
                // Advance the original calendar one day at a time, allowing
                // the original timed predicates to observe every day.
                const std::string task = n == 2 ? "s02_task10" : n == 4 ? "s04_task08" : "s08_task20";
                for (int day = 0; day < (n == 8 ? 31 : 15); ++day) {
                    REQUIRE(engine.act("run:MAIN.$mainClock.date = MAIN.$mainClock.date + 1;"));
                    run(6);
                }
                CHECK(eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy());
            }
        }
        for (const auto& task : offeredTasks)
            if (!eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy())
                MESSAGE(path << ": objective not fulfilled by this test: " << task);
        for (const std::string& e : engine.interpreter().errors()) FAIL_CHECK(e);
    }
    MESSAGE(started << " tasks started, " << objectives << " objectives checked, " << running << " threads still running");
    MESSAGE(routeObjectives << " route objectives fulfilled with newly built transport lines");
    MESSAGE(lineCountObjectives << " line-count objectives fulfilled by creating active lines");
    MESSAGE(cashObjectives << " cash-balance objectives fulfilled with ordinary company funds or loans");
    MESSAGE(fleetObjectives << " specific vehicle-purchase objectives fulfilled");
    MESSAGE(additionalLineObjectives << " additional mode-specific line-count objectives fulfilled");
    CHECK(fleetObjectives == 3);
    CHECK(additionalLineObjectives > 0);
    CHECK(cashObjectives == 10);
    CHECK(routeObjectives >= 40);
    CHECK(lineCountObjectives > 0);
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

TEST_CASE("the CiMx birthday pack loads its map, vehicles and French texts") {
    Vfs* vfs = gameWithContent();
    if (!vfs || !vfs->exists("addons/cimcity/maps/CIMcity.grid") || !vfs->exists("addons/hovercabs version 2/scripts/environment.script")) return;
    for (const char* language : {"en_US", "fr", "de", "es"}) {
        const std::string path = std::string("addons/cimx-birthday-translations/strings/") + language + ".strings";
        REQUIRE(vfs->exists(path));
        CHECK_NOTHROW(script::parse(vfs->readText(path), path));
    }
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-cimx-birthday";
    std::filesystem::remove_all(user);
    std::filesystem::create_directories(user);
    std::string settings = GraphicsSettings{}.writeTo(vfs->readText("metro/defaults/settings.script"));
    settings.replace(settings.find("$language = \"\""), 14, "$language = \"fr\"");
    std::ofstream(user / "settings.script", std::ios::binary) << settings;
    ui::UiEngine engine(*vfs, user);
    engine.start(1440, 900);
    const auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30);
    };
    int evaluated = 0;
    const auto eval = [&](const std::string& expression) {
        return engine.interpreter().evaluate("return (" + expression + ");", "test#cimx" + std::to_string(++evaluated), nullptr);
    };
    run(12);
    CHECK(eval("MAIN.$strings.$vehicle_hoverbus").toString() == "SM HoverCab rétro");
    CHECK(eval("MAIN.$strings.getVariable(\"category_Metro-props\")").toString() == "Accessoires de métro");
    REQUIRE(engine.act("click:Nouvelle partie"));
    run(2);
    REQUIRE(engine.act("click:BAC À SABLE"));
    run(2);
    eval("MAIN.$main.$submenu.selectMap(\"addons/cimcity/maps/CIMcity.grid\")");
    REQUIRE(engine.act("click:DÉMARRER"));
    run(40);
    REQUIRE(engine.clickText(eval("MAIN.$strings.$menu_loading_button").toString()));
    run(3);
    REQUIRE(engine.grid());
    REQUIRE(engine.grid()->city());
    for (const char* name : {"bus150", "bus9", "bus3", "bus7", "hovercop01", "OptimusPrime", "CimForce"}) {
        CHECK(engine.grid()->city()->catalog.find(name));
        const auto& types = engine.grid()->simulation()->transit().types();
        CHECK(std::any_of(types.begin(), types.end(), [&](const auto& type) { return type.name == name && type.transport == 4; }));
    }
    auto& simulation = *engine.grid()->simulation();
    const auto& types = simulation.transit().types();
    for (const auto& [name, year, month, day] : {std::tuple{"bus150", 1955, 8, 1}, std::tuple{"bus9", 1955, 8, 1},
             std::tuple{"bus3", 1959, 9, 20}, std::tuple{"bus7", 2000, 1, 1}, std::tuple{"hovercop01", 2000, 1, 1},
             std::tuple{"OptimusPrime", 2000, 1, 1}, std::tuple{"CimForce", 1955, 8, 1}}) {
        const auto type = std::find_if(types.begin(), types.end(), [&](const auto& t) { return t.name == name; });
        REQUIRE(type != types.end());
        const auto index = static_cast<std::uint16_t>(type - types.begin());
        simulation.company().setDay(ui::dayOfDate(year, month, day) - 1);
        CHECK_FALSE(simulation.onSale(index));
        simulation.company().setDay(ui::dayOfDate(year, month, day));
        CHECK(simulation.onSale(index));
    }
    const auto kind = std::find_if(simulation.kinds().begin(), simulation.kinds().end(), [](const auto& k) { return k.def && k.def->name == "bus7"; });
    REQUIRE(kind != simulation.kinds().end());
    REQUIRE(kind->motion);
    CHECK(kind->motion->loopFrames == 16);
    REQUIRE(kind->motion->frames.size() == 16);
    REQUIRE_FALSE(kind->motion->frames[0].empty());
    CHECK(kind->motion->frames[0][0].position.y != doctest::Approx(kind->motion->frames[4][0].position.y));
    CHECK(eval("MAIN.$grid.getGridObject(\"bus150\").displayName").toString() == "SM HoverCab rétro");
    CHECK(eval("MAIN.$grid.getGridObject(\"sm Mainline City Station\").displayName").toString() == "Gare centrale de métro");
    CHECK(eval("MAIN.$toolbar.$buttonCount").toInt() >= 8);
    eval("MAIN.$toolbar.openBuildingMenu()");
    CHECK(eval("MAIN.$toolbar.$list.$itemCount").toInt() > 0);
    for (const std::string& error : engine.interpreter().errors()) FAIL_CHECK(error);
    std::filesystem::remove_all(user);
}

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
    // Up in the air the platforms are reached by the station's stairs, from the street.
    for (const auto s : stops) {
        CHECK(transit.climbs(s));
        const Vec3 from = transit.walkPoint(s, transit.sites()[s].position + Vec3{500, 0, 0});
        CHECK(transit.sites()[s].position.y - from.y > 5);
        CHECK(std::hypot(from.x - transit.sites()[s].position.x, from.z - transit.sites()[s].position.z) < 20);
    }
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

TEST_CASE("the saved lines show their paths in the city, and the eye hides them") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-paths";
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
        return engine.interpreter().evaluate("return (" + e + ");", "test#paths" + std::to_string(++evaluated), nullptr);
    };
    run(12);
    REQUIRE(engine.act("click:New game"));
    run(2);
    REQUIRE(engine.act("click:Scenarios"));
    run(3);
    REQUIRE(engine.act("click:Berlin Foundations"));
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
    const auto grid = engine.grid();
    REQUIRE(grid);
    const std::size_t lines = grid->simulation()->transit().lines().size();
    MESSAGE(lines << " lines, " << grid->linePaths().size() << " paths");
    // The colours of linepanel.script ($pathColors), for a bus line.
    CHECK(grid->linePaths()[0].color == 0xC040A0FFu);
    CHECK(lines > 0);
    const std::size_t shown = grid->linePaths().size();
    CHECK(shown > 0);
    // The line panel, from its button of the bar on the left; its eye for
    // all the lines of the kind hides them (linepanel.script, toggleShowLine).
    eval("MAIN.$linepanel.show()");
    run(1);
    REQUIRE(engine.act("click:#linepanel/eye"));
    run(0.5);
    MESSAGE(grid->linePaths().size() << " paths after the eye");
    CHECK(grid->linePaths().empty());
    REQUIRE(engine.act("click:#linepanel/eye"));
    run(0.5);
    CHECK(grid->linePaths().size() == shown);
}

TEST_CASE("people waiting at stops show their mood and those who give up walk away angry") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto user = std::filesystem::temp_directory_path() / "opencim-test-moods";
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
        return engine.interpreter().evaluate("return (" + e + ");", "test#moods" + std::to_string(++evaluated), nullptr);
    };
    run(12);
    REQUIRE(engine.act("click:New game"));
    run(2);
    REQUIRE(engine.act("click:Scenarios"));
    run(3);
    REQUIRE(engine.act("click:Berlin Foundations"));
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
    const auto grid = engine.grid();
    REQUIRE(grid);
    Simulation& sim = *grid->simulation();
    eval("MAIN.$minimap.selectSpeed(3)");
    const double happiness = eval("MAIN.$gameData.$customerHappiness[0]").toFloat();
    std::size_t moody = 0, angry = 0;
    for (int i = 0; i < 240; ++i) {
        run(1);
        for (const Transit::Stop& stop : sim.transit().stops())
            for (const auto& w : stop.queue) {
                if (!w.mood()) continue;
                ++moody;
                const auto character = grid->waiterOf(w.citizen); // the mood shows over them
                REQUIRE(character);
                CHECK(character->place());
            }
        for (const Pedestrians::Person& p : sim.pedestrians().people())
            angry += p.citizen != Pedestrians::kStroller && sim.citizens().info(p.citizen).angry;
    }
    // Waits pushed past the patience: those people walk away, angry, with
    // the angry mood over them.
    std::vector<std::uint32_t> waited;
    for (const Transit::Stop& stop : sim.transit().stops())
        for (auto& w : const_cast<Transit::Stop&>(stop).queue) {
            w.since = 600;
            waited.push_back(w.citizen);
        }
    REQUIRE_FALSE(waited.empty());
    eval("MAIN.$minimap.selectSpeed(1)");
    run(1);
    for (const Pedestrians::Person& p : sim.pedestrians().people())
        if (p.citizen != Pedestrians::kStroller && sim.citizens().info(p.citizen).angry) {
            ++angry;
            const auto walker = grid->walkerOf(p.citizen);
            REQUIRE(walker);
            CHECK(walker->place());
        }
    MESSAGE(waited.size() << " waits pushed past the patience");
    CHECK(angry > 0);
    const double after = eval("MAIN.$gameData.$customerHappiness[0]").toFloat();
    MESSAGE(moody << " impatient waits seen, " << angry << " angry walkers seen; happiness of the first class " << happiness << " -> " << after);
    CHECK(moody > 0);
    CHECK(eval("#keys MAIN.$gameData.$customerHappiness > 0").truthy());
    for (const auto& error : engine.interpreter().errors()) MESSAGE(error);
    CHECK(engine.interpreter().errors().empty());
    std::filesystem::remove_all(user);
}

TEST_CASE("the city's trains, planes and boats come into London's stations, airport and river with the models of their era") {
    Vfs* vfs = game();
    if (!vfs) return;
    ui::UiEngine engine(*vfs, std::filesystem::temp_directory_path() / "opencim-test-world-vehicles");
    script::Interpreter& in = engine.interpreter();
    const auto grid = std::make_shared<ui::Grid>(engine);
    in.globals["grid"] = script::Value(std::static_pointer_cast<script::Object>(grid));
    // game.script's updateERA for 1990, as it calls the engine.
    in.run(R"(
$grid.loadFromFile("addons/london/maps/london.grid");
$grid.vehicles.setCargoTrains();
$grid.vehicles.setPassengerTrains();
$grid.vehicles.setAirplanes();
$grid.vehicles.setCargoTrains(["diesel-locomotive", "open-carriage-02", "tanker-carriage-01", "box-carriage"]);
$grid.vehicles.setPassengerTrains(["diesel-locomotive", "passenger-carriage", "passenger-carriage"]);
$grid.vehicles.setPassengerTrains(["eltrain-engine", "eltrain-carriage", "eltrain-carriage", "!eltrain-engine"]);
$grid.vehicles.setAirplanes("aircraft-03");
$grid.vehicles.setAirplanes("aircraft-04");
$grid.vehicles.setBoats();
$grid.vehicles.setBoats(["cargo-ship-01"], ["cargo-ship-02"], ["tug-01-a"], ["tug-01-a", "tug-01-b"]);
$grid.vehicles.enabled = true;
)", "era.script");
    REQUIRE(grid->simulation());
    Simulation& sim = *grid->simulation();
    const WorldVehicles& world = sim.world();
    CHECK(world.enabled());
    REQUIRE(world.compositions(WorldVehicles::Kind::PassengerTrain).size() == 2);
    CHECK(world.compositions(WorldVehicles::Kind::CargoTrain).size() == 1);
    CHECK(world.compositions(WorldVehicles::Kind::Airplane).size() == 2);
    CHECK(world.compositions(WorldVehicles::Kind::Boat).size() == 4);
    const auto& eltrain = world.compositions(WorldVehicles::Kind::PassengerTrain)[1];
    REQUIRE(eltrain.size() == 4);
    CHECK(!eltrain.front().reversed);
    CHECK(eltrain.back().reversed);
    CHECK(sim.kinds()[eltrain.back().kind].def->name == "eltrain-engine");
    CHECK(eltrain.front().front == doctest::Approx(7.9f)); // its script's frontOffset
    // London's terminals, portals and airport are in the engine's lists.
    CHECK(world.lists().passengerStarts.size() >= 8);
    CHECK(world.lists().runwayStarts.size() >= 1);
    CHECK(world.lists().gateEnds.size() >= 1);
    CHECK(world.lists().boatStarts.size() >= 4); // the Thames at the map's edges
    std::size_t trains = 0, planes = 0, boats = 0;
    for (int i = 0; i < 600; ++i) {
        grid->advance(1);
        boats = std::max(boats, world.count(WorldVehicles::Kind::Boat));
        trains = std::max(trains, world.count(WorldVehicles::Kind::PassengerTrain));
        planes = std::max(planes, world.count(WorldVehicles::Kind::Airplane));
        CHECK(world.count(WorldVehicles::Kind::Airplane) <= 2);
    }
    MESSAGE("trains at most " << trains << ", planes at most " << planes << ", boats at most " << boats);
    CHECK(trains >= 3);
    CHECK(planes >= 1);
    CHECK(boats >= 1);
    CHECK(boats <= static_cast<std::size_t>(std::sqrt(static_cast<double>(world.lists().boatStarts.size()))));
    // They are drawn as units of their models.
    std::size_t units = 0;
    for (const auto& v : world.vehicles()) units += v.units.size();
    std::size_t shown = 0;
    for (const Agent& a : sim.agents())
        for (const auto& v : world.vehicles())
            if (!v.units.empty() && a.kind == v.units.front().kind) {
                ++shown;
                break;
            }
    CHECK(shown >= world.vehicles().size());
    CHECK(units > 0);
    const auto checkpoint=sim.saveMap();
    REQUIRE(checkpoint.world);
    REQUIRE(checkpoint.strollers);
    REQUIRE_FALSE(checkpoint.world->vehicles.empty());
    const auto directory=std::filesystem::temp_directory_path()/"opencim-test-world-save";
    std::filesystem::create_directories(directory);
    const auto bytes=checkpoint.write();
    std::ofstream(directory/"map.grid",std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    std::ofstream(directory/"map.scenario")<<vfs->readText("addons/london/maps/london.scenario");
    vfs->mountDirectory(directory,"userdata/saves/world/");
    const auto loaded=City::load(*vfs,"userdata/saves/world/map.grid");
    Simulation resumed(*vfs,loaded,Simulation::Options{1,0,false});
    const auto restored=resumed.saveMap();
    REQUIRE(restored.world);
    CHECK(resumed.network().segments().size() == sim.network().segments().size());
    REQUIRE(checkpoint.roadAccess.has_value());
    CHECK(restored.roadAccess == checkpoint.roadAccess);
    CHECK(restored.world->enabled==checkpoint.world->enabled);
    CHECK(restored.world->randomState==checkpoint.world->randomState);
    CHECK(restored.world->compositions==checkpoint.world->compositions);
    REQUIRE(restored.world->vehicles.size()==checkpoint.world->vehicles.size());
    for(std::size_t i=0;i<checkpoint.world->vehicles.size();++i) {
        const auto& a=checkpoint.world->vehicles[i]; const auto& b=restored.world->vehicles[i];
        CHECK(b.id==a.id); CHECK(b.kind==a.kind); CHECK(b.units==a.units);
        CHECK(b.route==a.route); CHECK(b.s==a.s); CHECK(b.speed==a.speed); CHECK(b.phase==a.phase);
    }
    std::vector<Agent> originalAgents,resumedAgents;
    world.appendAgents(originalAgents); resumed.world().appendAgents(resumedAgents);
    REQUIRE(originalAgents.size()==resumedAgents.size());
    for(std::size_t i=0;i<originalAgents.size();++i)
        CHECK(length(originalAgents[i].position-resumedAgents[i].position)<0.001f);
    REQUIRE(restored.strollers);
    REQUIRE(restored.strollers->size()==checkpoint.strollers->size());
    CHECK(restored.pedestrianRandomState==checkpoint.pedestrianRandomState);
    for(std::size_t i=0;i<checkpoint.strollers->size();++i) {
        const auto& a=(*checkpoint.strollers)[i]; const auto& b=(*restored.strollers)[i];
        CHECK(b.model==a.model); CHECK(b.person.serial==a.person.serial);
        CHECK(length(b.person.position-a.person.position)<0.001f); CHECK(b.person.phase==a.person.phase);
    }
    resumed.update(5);
    // Off, nothing new comes; unspawnVehicles takes all away.
    in.run("$grid.vehicles.enabled = false; $grid.vehicles.unspawnVehicles();", "off.script");
    CHECK(world.vehicles().empty());
    grid->advance(5);
    CHECK(world.vehicles().empty());
    in.run("$grid.loadFromFile(\"userdata/saves/world/map.grid\");", "reload-world.script");
    REQUIRE(grid->simulation());
    CHECK(grid->simulation()->world().enabled()==checkpoint.world->enabled);
    CHECK(grid->simulation()->world().vehicles().size()==checkpoint.world->vehicles.size());
    CHECK(grid->simulation()->world().compositions(WorldVehicles::Kind::PassengerTrain).size()==checkpoint.world->compositions[0].size());
    for (const auto& e : in.errors()) MESSAGE(e);
    CHECK(in.errors().empty());
}

TEST_CASE("removing tram rails preserves the underlying and neighbouring roads") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/scenario12/map.grid");
    const MetroLayout layout(city);
    std::size_t checked = 0;
    for (const Placement& p : city.placements) {
        if (!isTramTrack(*p.def) || p.def->stop) continue;
        const auto plan = layout.planRemoval(p.item);
        REQUIRE(plan.refusal.empty());
        for (const auto id : plan.removed) {
            const ObjectDef* def = layout.defOf(id);
            REQUIRE(def);
            INFO(p.def->name << " removes " << def->name);
            CHECK_FALSE(isCarRoad(*def));
        }
        for (const auto& piece : plan.pieces) CHECK_FALSE(isCarRoad(*piece.def));
        ++checked;
    }
    CHECK(checked > 50);
}

TEST_CASE("tram rails of the saved games are the pieces the rails tool gives for their connections") {
    const Vfs* vfs = game();
    if (!vfs) return;
    std::size_t same = 0, total = 0, aligned = 0, onRoad = 0, roadOk = 0;
    for (const char* path : {"metro/maps/scenario12/map.grid", "addons/munich/maps/germany03/map.grid"}) {
        const City city = City::load(*vfs, path);
        const MetroLayout layout(city);
        for (const GridMap::Item& item : city.map.items) {
            const ObjectDef* def = city.catalog.find(city.map.names[item.name]);
            const int type = def ? MetroLayout::wayType(def->type) : 0;
            if (type < 10 || type > 12 || def->stop || def->generatedDiagonal || !def->connections) continue;
            ++total;
            const auto m = layout.roadModel(type, def->variation, MetroLayout::turn32(def->connections, item.rotation),
                                            MetroLayout::turn32(def->connections2, item.rotation), def->keyFlags);
            const auto [nx, nz] = MetroLayout::wayNodeOf(*def, item.rotation, item.x, item.z);
            aligned += nx % 4 == 0 && nz % 4 == 0;
            same += m && m->def == def && MetroLayout::wayCornerOf(*m->def, m->rotation, nx, nz) == std::pair<int, int>{item.x, item.z};
            if (m && m->def != def) MESSAGE(def->name << " -> " << m->def->name);
            if (!m) MESSAGE(def->name << " no model");
            if (type > 10) {
                ++onRoad;
                bool found = false;
                for (const std::uint32_t road : layout.roadsAt(nx, nz))
                    found = found || MetroLayout::wayType(layout.defOf(road)->type) == type - 6;
                roadOk += found;
            }
        }
    }
    MESSAGE(same << " of " << total << ", aligned " << aligned << ", on roads " << roadOk << " of " << onRoad);
    CHECK(total > 100);
    CHECK(same == total);
}

TEST_CASE("stations of the saved games are placed back where the place tool puts them") {
    const Vfs* vfs = game();
    if (!vfs) return;
    std::size_t same = 0, total = 0;
    for (const char* path : {"metro/maps/scenario07/map.grid", "addons/munich/maps/germany04/map.grid"}) {
        const City city = City::load(*vfs, path);
        const float cs = city.map.cellSize;
        for (const GridMap::Item& item : city.map.items) {
            const ObjectDef* def = city.catalog.find(city.map.names[item.name]);
            if (!def || def->type != "GRID_ITEM_METRO_STATION") continue;
            ++total;
            const int w = item.rotation & 1 ? def->length : def->width, l = item.rotation & 1 ? def->width : def->length;
            // Some cell of the station's middle 4 by 4 puts it back exactly.
            bool found = false;
            for (int dz = 0; dz < 4 && !found; ++dz)
                for (int dx = 0; dx < 4 && !found; ++dx) {
                    const Vec3 pointer{(static_cast<float>(item.x + (w >> 1) + dx) + 0.5f) * cs, 0, (static_cast<float>(item.z + (l >> 1) + dz) + 0.5f) * cs};
                    found = MetroLayout::stationCorner(*def, pointer, item.rotation, cs) == std::pair<int, int>{item.x, item.z};
                }
            same += found;
        }
    }
    MESSAGE(same << " of " << total);
    CHECK(total >= 10);
    CHECK(same == total);
}

TEST_CASE("the stop tool takes the straight road under the pointer, on its side") {
    const Vfs* vfs = game();
    if (!vfs) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    Simulation simulation(*vfs, city);
    const float cs = city.map.cellSize;
    std::size_t straight = 0, sides = 0, junctions = 0;
    for (const Placement& p : city.placements) {
        if (p.def->name == "road_small_basic" && straight < 20) {
            // Each half of a straight small road has its own place, on that side.
            const float c = std::cos(p.yaw), s = std::sin(p.yaw);
            const Vec3 across{-s * cs, 0, c * cs}; // across the road (the road runs along x before turning)
            const std::uint32_t a = simulation.stopSiteAt(p.position + across, RoadNetwork::Road);
            const std::uint32_t b = simulation.stopSiteAt(p.position - across, RoadNetwork::Road);
            if (a == Transit::kNone || b == Transit::kNone) continue;
            ++straight;
            sides += a != b;
        } else if (p.def->name.starts_with("road_small_junction") && !(p.def->connections & 0xAA) && junctions < 20) {
            // (the diagonal junctions overlap straight diagonal roads, which take stops)
            ++junctions;
            CHECK(simulation.stopSiteAt(p.position, RoadNetwork::Road) == Transit::kNone);
        }
    }
    CHECK(straight >= 10);
    CHECK(sides == straight);
    CHECK(junctions >= 10);
    // Far from any road: nothing, where the old tool took a place up to 15 m away.
    CHECK(simulation.stopSiteAt(Vec3{-100, 0, -100}, RoadNetwork::Road) == Transit::kNone);
}

TEST_CASE("city boats keep to the water and queue behind each other instead of running through") {
    const Vfs* vfs = game();
    if (!vfs) return;
    for (const char* path : {"metro/maps/amsterdam.grid", "addons/london/maps/london.grid"}) {
        if (!vfs->exists(path)) continue;
        const City city = City::load(*vfs, path);
        Simulation simulation(*vfs, city);
        const std::size_t made = simulation.setWorldVehicles(WorldVehicles::Kind::Boat, {{"cargo-ship-01"}, {"tug-01-a"}, {"tug-01-a", "tug-01-b"}});
        simulation.world().setEnabled(true);
        const WorldVehicles& world = simulation.world();
        REQUIRE(made == 3);
        const float cs = city.map.cellSize;
        std::size_t spawned = 0, offWater = 0, close = 0, samples = 0, boatsClose = 0;
        bool sawWake = false;
        (void)cs;
        std::set<const void*> seen;
        for (int t = 0; t < 900; ++t) {
            simulation.update(1);
            sawWake = sawWake || std::any_of(simulation.agents().begin(), simulation.agents().end(), [](const Agent& a) { return a.wake > 0; });
            std::vector<Agent> agents;
            world.appendAgents(agents);
            for (const auto& v : world.vehicles()) {
                if (v.kind != WorldVehicles::Kind::Boat) continue;
                if (seen.insert(&v).second && v.s < 5) ++spawned;
            }
            std::vector<Vec3> fronts;
            for (const auto& v : world.vehicles())
                if (v.kind == WorldVehicles::Kind::Boat && v.s > 0 && v.s < v.total) {
                    const std::size_t k = static_cast<std::size_t>(std::upper_bound(v.starts.begin(), v.starts.end(), v.s) - v.starts.begin()) - 1;
                    fronts.push_back(world.network().position(v.route[k], v.s - v.starts[k]));
                }
            for (std::size_t i = 0; i < fronts.size(); ++i)
                for (std::size_t j = i + 1; j < fronts.size(); ++j)
                    if (std::hypot(fronts[i].x - fronts[j].x, fronts[i].z - fronts[j].z) < 20) ++boatsClose;
            for (std::size_t i = 0; i < agents.size(); ++i) {
                ++samples;
                const int x = static_cast<int>(agents[i].position.x / cs), z = static_cast<int>(agents[i].position.z / cs);
                if (x >= 0 && z >= 0 && x < static_cast<int>(city.map.width) && z < static_cast<int>(city.map.depth) && !city.map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).water()) ++offWater;
                for (std::size_t j = i + 1; j < agents.size(); ++j)
                    if (std::hypot(agents[i].position.x - agents[j].position.x, agents[i].position.z - agents[j].position.z) < 8) ++close;
            }
        }
        MESSAGE(std::string(path) << ": spawned " << spawned << ", off water " << offWater << " of " << samples << ", overlapping pairs " << close << ", boats within 20 m " << boatsClose);
        CHECK(spawned >= 2);
        CHECK(sawWake);
        CHECK(offWater == 0);
        // Before the holding of FUN_1010de50, 98 and 540 overlapping pairs.
        CHECK(close <= samples / 500);
    }
}

TEST_CASE("cargo ships keep off the rivers under low bridges, as in Paris, and still come into Amsterdam") {
    const Vfs* vfs = game();
    for (const char* path : {"addons/paris/maps/paris.grid", "metro/maps/amsterdam.grid"}) {
        if (!vfs || !vfs->exists(path)) continue;
        const City city = City::load(*vfs, path);
        Simulation simulation(*vfs, city);
        // game.script's updateERA gives every city the same boats.
        simulation.setWorldVehicles(WorldVehicles::Kind::Boat, {{"cargo-ship-01"}, {"cargo-ship-02"}, {"tug-01-a"}, {"tug-01-a", "tug-01-b"}, {"tug-01-a", "tug-01-c"}});
        simulation.world().setEnabled(true);
        std::set<const void*> seen;
        std::size_t tall = 0, small = 0;
        for (int t = 0; t < 1800; ++t) {
            simulation.update(1);
            for (const auto& v : simulation.world().vehicles())
                if (v.kind == WorldVehicles::Kind::Boat && seen.insert(&v).second && v.s < 5) ++(v.units.front().height > 1 ? tall : small);
        }
        MESSAGE(std::string(path) << ": cargo ships " << tall << ", tugs " << small);
        CHECK(small > 0);
        if (std::string(path).find("paris") != std::string::npos) CHECK(tall == 0);
        else CHECK(tall > 0);
    }
}

namespace {

/// A unit of a vehicle as a stretch of line between its bumpers.
struct Body { Vec3 a, b; std::size_t owner; };

Body bodyOf(const Agent& a, std::size_t owner) {
    const Vec3 f{-std::sin(a.yaw) * std::cos(a.pitch), std::sin(a.pitch), -std::cos(a.yaw) * std::cos(a.pitch)};
    return {a.position + f * a.front, a.position - f * a.rear, owner};
}

/// The least distance on the ground between two stretches, sampled.
float apart(const Body& p, const Body& q) {
    float best = 1e30f;
    for (int i = 0; i <= 8; ++i) {
        const Vec3 x = p.a + (p.b - p.a) * (static_cast<float>(i) / 8);
        const Vec3 d = q.b - q.a;
        const float len2 = d.x * d.x + d.z * d.z;
        const float t = len2 > 0 ? std::clamp(((x.x - q.a.x) * d.x + (x.z - q.a.z) * d.z) / len2, 0.0f, 1.0f) : 0;
        const Vec3 y = q.a + d * t;
        if (std::abs(x.y - y.y) > 2.5f) continue; // over or under it
        best = std::min(best, std::hypot(x.x - y.x, x.z - y.z));
    }
    return best;
}

/// Pairs of units of different vehicles nearer than `clearance`.
std::size_t overlaps(const std::vector<Body>& bodies, float clearance) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < bodies.size(); ++i)
        for (std::size_t j = i + 1; j < bodies.size(); ++j) {
            const Body &p = bodies[i], &q = bodies[j];
            if (p.owner == q.owner) continue;
            const Vec3 mp = (p.a + p.b) * 0.5f, mq = (q.a + q.b) * 0.5f;
            const float reach = (length(p.b - p.a) + length(q.b - q.a)) * 0.5f + clearance;
            if (std::abs(mp.x - mq.x) > reach || std::abs(mp.z - mq.z) > reach) continue;
            n += apart(p, q) < clearance && apart(q, p) < clearance;
        }
    return n;
}

} // namespace

TEST_CASE("native Helsinki boats remain on their recorded journeys after saving and loading") {
    const auto* vfs = game();
    if (!vfs) return;
    for (const char* path : {"metro/maps/scenario05/map.grid", "metro/maps/scenario10/map.grid"}) {
        CAPTURE(path);
        const auto city = City::load(*vfs, path);
        Simulation original(*vfs, city, Simulation::Options{1, 0, false});
        REQUIRE(original.world().count(WorldVehicles::Kind::Boat) == 55);
        const auto saved = GridMap::parse(original.saveMap().write());
        const auto resumedCity = City::fromMap(*vfs, saved, ObjectCatalog::forMap(*vfs, path), path);
        Simulation resumed(*vfs, resumedCity, Simulation::Options{1, 0, false});
        auto& world = resumed.world();
        REQUIRE(world.count(WorldVehicles::Kind::Boat) == 55);
        for (const auto& before : original.world().vehicles()) {
            if (before.kind != WorldVehicles::Kind::Boat) continue;
            const auto* after = world.find(before.id);
            REQUIRE(after);
            CHECK(after->speed == doctest::Approx(before.speed));
            CHECK(after->s == doctest::Approx(before.s));
            CHECK(after->units.size() == before.units.size());
            CHECK(length(world.middle(*after) - original.world().middle(before)) < 0.01f);
        }
        // Run only the existing vessels until their original journeys finish.
        // In the Olympic scenario, two hull pairs initially touch in the
        // saved traffic. The normal obstacle handling clears the congestion.
        world.setEnabled(false);
        for (int t = 1; t <= 240; ++t) {
            world.step(1);
            if (t < 60 || t % 30) continue;
            std::vector<Agent> agents;
            world.appendAgents(agents);
            std::vector<Body> boats;
            std::size_t first = 0;
            for (const auto& vehicle : world.vehicles()) {
                if (vehicle.kind == WorldVehicles::Kind::Boat)
                    for (std::size_t i = 0; i < vehicle.units.size(); ++i)
                        boats.push_back(bodyOf(agents[first + i], vehicle.id));
                first += vehicle.units.size();
            }
            CHECK(overlaps(boats, 6.0f) == 0);
        }
        for (const auto& vessel : world.vehicles()) {
            if (vessel.kind != WorldVehicles::Kind::Boat) continue;
            const auto location = world.middle(vessel);
            MESSAGE("remaining " << vessel.id << " at " << location.x << "," << location.z << " wait " << vessel.wait
                << " speed " << vessel.speed << " progress " << vessel.s << "/" << vessel.end);
        }
        CHECK(world.count(WorldVehicles::Kind::Boat) == 0);
    }
}

TEST_CASE("native autonomous trains finish their journeys after loading crowded railways") {
    const auto* vfs = game();
    if (!vfs) return;
    for (const auto* path : {"addons/london/maps/london03/map.grid", "addons/paris/maps/paris03/map.grid",
                            "addons/tokyo/maps/tokyo01/map.grid", "metro/maps/scenario01/map.grid", "metro/maps/scenario06/map.grid"}) {
        if (!vfs->exists(path)) continue;
        CAPTURE(path);
        const auto city = City::load(*vfs, path);
        Simulation original(*vfs, city, Simulation::Options{1, 0, false});
        const auto count = original.world().count(WorldVehicles::Kind::PassengerTrain);
        REQUIRE(count > 0);
        const auto saved = GridMap::parse(original.saveMap().write());
        const auto resumedCity = City::fromMap(*vfs, saved, ObjectCatalog::forMap(*vfs, path), path);
        Simulation resumed(*vfs, resumedCity, Simulation::Options{1, 0, false});
        auto& world = resumed.world();
        REQUIRE(world.count(WorldVehicles::Kind::PassengerTrain) == count);
        for (const auto& before : original.world().vehicles()) {
            if (before.kind != WorldVehicles::Kind::PassengerTrain && before.kind != WorldVehicles::Kind::CargoTrain) continue;
            const auto* after = world.find(before.id);
            REQUIRE(after);
            CHECK(after->s == doctest::Approx(before.s));
            CHECK(after->speed == doctest::Approx(before.speed));
            CHECK(after->units.size() == before.units.size());
            CHECK(length(world.middle(*after) - original.world().middle(before)) < 0.01f);
        }
        world.setEnabled(false);
        for (int t = 1; t <= 6000; ++t) {
            world.step(0.1f);
            if (t < 1800 || t % 600) continue;
            std::vector<Agent> agents;
            world.appendAgents(agents);
            std::vector<Body> trains;
            std::size_t first = 0;
            for (const auto& vehicle : world.vehicles()) {
                if (vehicle.kind == WorldVehicles::Kind::PassengerTrain || vehicle.kind == WorldVehicles::Kind::CargoTrain)
                    for (std::size_t i = 0; i < vehicle.units.size(); ++i)
                        trains.push_back(bodyOf(agents[first + i], vehicle.id));
                first += vehicle.units.size();
            }
            CHECK(overlaps(trains, 2.0f) == 0);
        }
        CHECK(world.count(WorldVehicles::Kind::PassengerTrain) == 0);
    }
}

TEST_CASE("vehicles do not run through each other") {
    const Vfs* vfs = game();
    if (!vfs) return;
    for (const char* path : {"metro/maps/scenario01/map.grid", "metro/maps/amsterdam.grid", "addons/london/maps/london.grid"}) {
        if (!vfs->exists(path)) continue;
        const City city = City::load(*vfs, path);
        Simulation simulation(*vfs, city);
        simulation.setWorldVehicles(WorldVehicles::Kind::Boat, {{"cargo-ship-01"}, {"cargo-ship-02"}, {"tug-01-a"}, {"tug-01-a", "tug-01-b"}, {"tug-01-a", "tug-01-c"}});
        simulation.setWorldVehicles(WorldVehicles::Kind::PassengerTrain, {{"diesel-locomotive", "passenger-carriage", "passenger-carriage"}});
        simulation.setWorldVehicles(WorldVehicles::Kind::CargoTrain, {{"diesel-locomotive", "open-carriage-02", "box-carriage"}});
        simulation.world().setEnabled(true);
        std::size_t road = 0, rails = 0, water = 0, roadSamples = 0, worldSamples = 0;
        for (int t = 0; t < 600; ++t) {
            simulation.update(1);
            if (t < 60 || t % 5) continue;
            std::vector<Body> cars, trains, boats;
            std::vector<Agent> parts;
            const auto& all = simulation.traffic().cars();
            for (std::size_t i = 0; i < all.size(); ++i) {
                parts.clear();
                simulation.traffic().appendAgents(all[i], parts);
                for (const Agent& a : parts) cars.push_back(bodyOf(a, i));
            }
            const auto& vehicles = simulation.world().vehicles();
            parts.clear();
            simulation.world().appendAgents(parts);
            std::size_t k = 0;
            for (std::size_t i = 0; i < vehicles.size(); ++i)
                for (std::size_t u = 0; u < vehicles[i].units.size(); ++u)
                    (vehicles[i].kind == WorldVehicles::Kind::Boat ? boats : trains).push_back(bodyOf(parts[k++], i));
            // Middle lines nearer than a car's width, or a ship's.
            road += overlaps(cars, 1.0f);
            rails += overlaps(trains, 2.0f);
            water += overlaps(boats, 6.0f);
            roadSamples += cars.size();
            worldSamples += trains.size() + boats.size();
        }
        MESSAGE(std::string(path) << ": road units overlapping " << road << " of " << roadSamples << ", city trains and planes " << rails << ", boats " << water << " of " << worldSamples);
        // Before: 284, 174 and 266 on the road (lane changes beside each
        // other), trains meeting head on out of a terminus, boats through
        // each other where waterways cross. Left: a few boats that stand
        // across each other's way, where one has to pass.
        CHECK(road * 1000 < roadSamples);
        // A stopped freight train must be clear of the entire passing
        // consist, including wagons swinging out on the London curve.
        CHECK(rails == 0);
        CHECK(water <= 12);
    }
}

TEST_CASE("vehicles open their doors at stops, make their sounds and keep their units coupled") {
    const Vfs* vfs = game();
    if (!vfs) return;
    // What the scripts give: the bogies, the end cab turned round, the doors' times and the sounds.
    const City metroCity = City::load(*vfs, "metro/maps/scenario04/map.grid");
    const ObjectDef* metro = metroCity.catalog.find("metro-01");
    REQUIRE(metro);
    CHECK(metro->frontAnchor == doctest::Approx(5.5f));
    CHECK(metro->rearAnchor == doctest::Approx(5.5f));
    REQUIRE(metro->trailers.size() == 3);
    REQUIRE(metro->trailerTurned.size() == 3);
    CHECK_FALSE(metro->trailerTurned[0]);
    CHECK(metro->trailerTurned[2]);
    CHECK(metro->doorTimes.openStart == doctest::Approx(70.0f / 30.0f));
    CHECK(metro->doorTimes2.closeStart == doctest::Approx(35.0f / 30.0f));
    CHECK(metro->moveTunnelSound.path == "metro/sounds/4. Subway train run1 - tunnel (pitch2).wav");
    CHECK(metro->moveSound.maxDistance == doctest::Approx(450.0f));
    CHECK(metro->skeleton == "metro/objects/vehicles/metro-01/metro01_scene.skeleton");
    for (const ObjectDef::Sound* s : {&metro->doorOpenSound, &metro->doorCloseSound, &metro->bellSound, &metro->moveSound})
        CHECK(vfs->exists(s->path));
    // The metro's poses: the right doors (+x) move with the second set, the left ones with the first.
    const auto motion = VehicleAnimation::load(*vfs, *metro);
    REQUIRE(motion);
    CHECK(motion->sets == 2);
    CHECK(motion->side[0] == -1);
    CHECK(motion->side[1] == 1);

    const City city = City::load(*vfs, "metro/maps/scenario01/map.grid");
    const ObjectDef* bus = city.catalog.find("bus01");
    REQUIRE(bus);
    CHECK(bus->engineSound.any());
    CHECK(bus->hornSound.volume == doctest::Approx(1.0f));
    CHECK(bus->engineSound.volume == doctest::Approx(0.25f));
    Simulation simulation(*vfs, city);
    std::size_t opened = 0, closed = 0, posed = 0, heard = 0, engines = 0;
    for (int i = 0; i < 300; ++i) {
        simulation.update(0.5f);
        for (const Simulation::SoundEvent& e : simulation.takeSoundEvents()) {
            opened += e.kind == Simulation::SoundEvent::Kind::DoorOpen;
            closed += e.kind == Simulation::SoundEvent::Kind::DoorClose;
            CHECK(e.def->doorOpenSound.any());
        }
        for (const Agent& a : simulation.agents())
            if (simulation.kinds()[a.kind].motion && a.frame > 0) ++posed;
        heard = std::max(heard, simulation.vehicleSounds().size());
        for (const Simulation::VehicleSound& v : simulation.vehicleSounds()) engines += v.def->engineSound.any() && v.speed > 1;
    }
    MESSAGE(opened << " doors opened, " << closed << " closed, " << posed << " poses with doors moving or open, " << heard << " vehicles heard at most");
    CHECK(opened > 5);
    CHECK(closed > 5);
    CHECK(posed > 20);
    CHECK(heard > 50);
    CHECK(engines > 0);

    // A metro line: its four units hang between their bogies and touch each other.
    Simulation underground(*vfs, metroCity);
    std::vector<std::uint32_t> platforms;
    for (std::uint32_t i = 0; i < underground.transit().sites().size(); ++i)
        if (underground.transit().sites()[i].way == RoadNetwork::Metro && underground.transit().stops()[i].built) platforms.push_back(i);
    REQUIRE(platforms.size() >= 2);
    std::uint16_t type = 0xFFFF;
    for (std::size_t t = 0; t < underground.transit().types().size(); ++t)
        if (underground.transit().types()[t].name == "metro-01") type = static_cast<std::uint16_t>(t);
    REQUIRE(type != 0xFFFF);
    // Two platforms of different stations, joined by the tracks.
    bool running = false;
    for (std::size_t a = 0; a < platforms.size() && !running; ++a)
        for (std::size_t b = a + 1; b < platforms.size() && !running; ++b) {
            if (Transit::distance(underground.transit().sites()[platforms[a]].position, underground.transit().sites()[platforms[b]].position) < 100) continue;
            const std::uint32_t line = underground.createLine(2);
            underground.transit().addStop(line, platforms[a]);
            underground.transit().addStop(line, platforms[b]);
            const Transit::Line* l = underground.transit().line(line);
            if (l && !l->hops.empty() && !l->hops[0].route.empty() && underground.transit().addVehicle(line, type)) running = true;
        }
    REQUIRE(running);
    float worstGap = 0, curved = 0;
    std::size_t trains = 0, turned = 0, stairs = 0;
    // The entrances' stairs, from the street down to their foot.
    MESSAGE(underground.stairsKnown() << " entrances with their stairs");
    CHECK(underground.stairsKnown() == 5); // every entrance of the map
    for (int i = 0; i < 240; ++i) {
        underground.update(0.5f);
        stairs = std::max(stairs, underground.onStairs());
        for (const auto& l : underground.transit().lines())
            for (const auto& v : l.vehicles) {
                const Traffic::Car* car = underground.traffic().find(v.car);
                if (!car) continue;
                std::vector<Agent> units;
                underground.traffic().appendAgents(*car, units);
                if (units.size() != 4) continue;
                ++trains;
                const auto end = [](const Agent& u, bool front) {
                    const Vec3 facing{-std::sin(u.yaw), 0, -std::cos(u.yaw)};
                    return u.position + facing * (front ? u.front : -u.rear);
                };
                for (std::size_t k = 0; k + 1 < units.size(); ++k) {
                    // The facing ends of two units, whichever way each is turned.
                    float gap = 1e9f;
                    for (bool fa : {false, true})
                        for (bool fb : {false, true}) gap = std::min(gap, Transit::distance(end(units[k], fa), end(units[k + 1], fb)));
                    worstGap = std::max(worstGap, gap);
                    float turn = std::abs(units[k].yaw - units[k + 1].yaw);
                    turn = std::min(turn, std::abs(turn - kPi));
                    turn = std::min(turn, std::abs(turn - 2 * kPi));
                    curved = std::max(curved, turn);
                }
                // The end cab faces the other way: last, or first once the train changed cab.
                const auto flipped = [](const Agent& a, const Agent& b) { return std::abs(std::remainder(a.yaw - b.yaw, 2 * kPi)) > 2.5f; };
                turned += car->reversed ? flipped(units[0], units[1]) && !flipped(units[2], units[3]) : flipped(units[2], units[3]) && !flipped(units[0], units[1]);
            }
    }
    MESSAGE(trains << " train positions, widest gap between units " << worstGap << " m, sharpest bend between units " << curved << " rad, end cab turned in " << turned);
    CHECK(trains > 100);
    CHECK(worstGap < 0.6f);
    MESSAGE(stairs << " people at most on the stairs of the entrances");
    CHECK(stairs > 0);
    CHECK(turned > trains * 9 / 10);
}

TEST_CASE("San Francisco fires have an engine at every reachable incident") {
    Vfs* vfs = game();
    if (!vfs || !vfs->exists("addons/usa/maps/sanfrancisco.grid")) return;
    City city = City::load(*vfs, "addons/usa/maps/sanfrancisco.grid");
    city.map.citizens = 20;
    Simulation simulation(*vfs, city, Simulation::Options{4, 4, false});
    simulation.setDrivers(0);
    for (int i = 0; i < 12; ++i) {
        simulation.startFire();
        simulation.update(1);
    }
    REQUIRE_FALSE(simulation.fires().empty());
    for (const auto& fire : simulation.fires()) {
        INFO("placement " << fire.placement);
        CHECK((!fire.engines.empty() || !fire.waiting.empty()));
    }
}

TEST_CASE("San Francisco fire crews deploy three people and stop spraying when the fire ends") {
    Vfs* vfs = game();
    if (!vfs || !vfs->exists("addons/usa/maps/sanfrancisco.grid")) return;
    City city = City::load(*vfs, "addons/usa/maps/sanfrancisco.grid");
    city.map.citizens = 20;
    Simulation simulation(*vfs, city, Simulation::Options{4, 4, false});
    simulation.setDrivers(0);
    simulation.startFire();
    simulation.update(1);
    REQUIRE(simulation.fires().size() == 1);
    simulation.setFires(false);
    simulation.update(8);
    REQUIRE(simulation.firefighters().size() == 3);
    for (const auto& crew : simulation.firefighters()) {
        CHECK(crew.spraying);
        CHECK(crew.agent.lights == 32);
        CHECK(simulation.kinds()[crew.agent.kind].def->name == "firefighter");
        CHECK(crew.agent.frame >= FirefighterModel::kWalkFrames + FirefighterModel::kDeployFrames);
        CHECK(length(crew.nozzle - crew.agent.position) < 1.6f);
        CHECK(crew.nozzle.y > crew.agent.position.y + 1.1f);
        CHECK(crew.hoseOrigin.y > crew.agent.position.y);
        CHECK(std::isfinite(crew.agent.position.x));
    }
    const Vec3 nozzle = simulation.firefighters().front().nozzle;
    simulation.update(0.25f);
    CHECK(length(simulation.firefighters().front().nozzle - nozzle) > 0.001f);
    simulation.update(125);
    CHECK(simulation.fires().empty());
    CHECK(simulation.firefighters().empty());
}

TEST_CASE("San Francisco autonomous ships leave only after their stern reaches the map edge") {
    Vfs* vfs = game();
    if (!vfs || !vfs->exists("addons/usa/maps/sanfrancisco.grid")) return;
    City city = City::load(*vfs, "addons/usa/maps/sanfrancisco.grid");
    WorldVehicles world(*vfs, city, 42);
    auto unit = WorldVehicles::Unit{};
    unit.front = unit.rear = 35;
    world.setCompositions(WorldVehicles::Kind::Boat, {{unit}});
    bool spawned = false;
    for (int attempt = 0; attempt < 100 && !spawned; ++attempt) spawned = world.spawnBoat();
    REQUIRE(spawned);
    const auto& boat = world.vehicles().front();
    CHECK(boat.end >= boat.total + boat.length());
    WaterReservations reservations;
    world.setWaterReservations(&reservations);
    world.setEnabled(true);
    float longestWait = 0;
    std::set<std::uint32_t> seenShips;
    for (int tick = 0; tick < 6000; ++tick) {
        world.step(0.1f);
        for (const auto& vessel : world.vehicles())
            if (vessel.kind == WorldVehicles::Kind::Boat) {
                seenShips.insert(vessel.id);
                longestWait = std::max(longestWait, vessel.wait);
            }
    }
    CHECK(longestWait < 120);
    CHECK(seenShips.size() > world.count(WorldVehicles::Kind::Boat) + 5);
}

TEST_CASE("San Francisco retries a fire engine when its arrival lane was occupied") {
    Vfs* vfs = game();
    if (!vfs || !vfs->exists("addons/usa/maps/sanfrancisco.grid")) return;
    City city = City::load(*vfs, "addons/usa/maps/sanfrancisco.grid");
    city.map.citizens = 20;
    Simulation reference(*vfs, city, Simulation::Options{4, 4, false});
    reference.setDrivers(0);
    reference.startFire();
    reference.update(1);
    REQUIRE(reference.fires().size() == 1);
    REQUIRE_FALSE(reference.fires().front().engines.empty());
    Simulation blocked(*vfs, city, Simulation::Options{4, 4, false});
    blocked.setDrivers(0);
    std::vector<std::uint32_t> blockers;
    for (auto id : reference.fires().front().engines) {
        const auto* car = reference.traffic().find(id);
        REQUIRE(car);
        const auto blocker = blocked.traffic().launch(car->model, car->path[car->at], car->s, {1, 1, 1}, true);
        REQUIRE(blocker != Traffic::kNone);
        blockers.push_back(blocker);
    }
    blocked.startFire();
    blocked.update(1);
    REQUIRE(blocked.fires().size() == 1);
    CHECK_FALSE(blocked.fires().front().waiting.empty());
    for (auto id : blockers) blocked.traffic().remove(id);
    blocked.update(1);
    CHECK_FALSE(blocked.fires().front().engines.empty());
}

TEST_CASE("Amsterdam fire crews stand in front of the building instead of several blocks away") {
    Vfs* vfs = game();
    if (!vfs) return;
    City city = City::load(*vfs, "metro/maps/amsterdam.grid");
    city.location.year = 1920;
    city.map.citizens = 20;
    Simulation simulation(*vfs, city, Simulation::Options{4, 0, false});
    simulation.setDrivers(0);
    simulation.startFire();
    simulation.update(1);
    simulation.setFires(false);
    simulation.update(8);
    REQUIRE(simulation.fires().size() == 1);
    const auto& fire = simulation.fires().front();
    const auto& building = city.placements[fire.placement];

    REQUIRE_FALSE(fire.engines.empty());
    for (auto id : fire.engines) {
        const auto* car = simulation.traffic().find(id);
        REQUIRE(car);
        std::vector<Agent> units;
        simulation.traffic().appendAgents(*car, units);
        REQUIRE_FALSE(units.empty());
        const auto& a = units.front();
        const auto& kind = simulation.kinds()[a.kind];
        const auto mesh = ObjectMesh::parse(vfs->read(kind.def->meshPath));
        CHECK(kind.def->name == "era1-fire-engine");
        CHECK(mesh.boundsMax.y - mesh.boundsMin.y > 1.5f);
        CHECK(std::abs(a.position.y - city.groundHeight(a.position.x, a.position.z)) < 1);
        CHECK(length(a.position - fire.position) < 60);
        CHECK(std::any_of(simulation.agents().begin(), simulation.agents().end(), [&](const Agent& rendered) {
            return rendered.kind == a.kind && length(rendered.position - a.position) < 0.01f;
        }));
    }
    REQUIRE(simulation.firefighters().size() == 3);
    const auto f = mappicture::footprint(building, city.map.cellSize);
    const auto access = simulation.citizens().roadAccess(fire.placement);
    REQUIRE(access != RoadNetwork::kNone);
    Vec3 outward = simulation.network().segments()[access].to - building.position;
    outward.y = 0;
    for (const auto& crew : simulation.firefighters()) {
        const Vec3 p = crew.agent.position;
        const auto& kind = simulation.kinds()[crew.agent.kind];
        REQUIRE(kind.walk);
        CHECK_FALSE(kind.walk->frames.empty());
        CHECK(crew.spraying);
        CHECK(length(crew.target - p) < 30);
        CHECK(dot(p - building.position, outward) > 0);
        CHECK((crew.target.x == doctest::Approx(f.x * city.map.cellSize) ||
               crew.target.x == doctest::Approx((f.x + f.width) * city.map.cellSize) ||
               crew.target.z == doctest::Approx(f.z * city.map.cellSize) ||
               crew.target.z == doctest::Approx((f.z + f.length) * city.map.cellSize)));
        CHECK(p.y == doctest::Approx(city.groundHeight(p.x, p.z)));
        CHECK((p.x < f.x * city.map.cellSize || p.x > (f.x + f.width) * city.map.cellSize ||
               p.z < f.z * city.map.cellSize || p.z > (f.z + f.length) * city.map.cellSize));
    }
}

TEST_CASE("classic headlights match the actual glass faces in both native detail levels") {
    Vfs* vfs = game();
    if (!vfs) return;
    for (const auto& profile : kClassicHeadlamps) {
        const std::string path = "metro/objects/vehicles/era1/" + std::string(profile.model);
        INFO(path);
        const auto model = ObjectMesh::parse(vfs->read(path));
        const auto lens = classicHeadlampProfile(path);
        REQUIRE(lens[3] > 0);
        for (const Mesh* mesh : {&model.mesh, &model.secondary}) {
            REQUIRE_FALSE(mesh->vertices.empty());
            for (float side : {-1.0f, 1.0f}) {
                Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
                unsigned faces = 0;
                for (std::size_t i = 0; i + 2 < mesh->indices.size(); i += 3) {
                    const auto& a = mesh->vertices[mesh->indices[i]];
                    const auto& b = mesh->vertices[mesh->indices[i + 1]];
                    const auto& c = mesh->vertices[mesh->indices[i + 2]];
                    const Vec3 centre = (a.position + b.position + c.position) * (1.0f / 3);
                    if (a.normal.z > -0.98f || b.normal.z > -0.98f || c.normal.z > -0.98f ||
                        std::abs(centre.z - lens[2]) > 0.005f ||
                        std::hypot(centre.x - side * lens[0], centre.y - lens[1]) > lens[3]) continue;
                    ++faces;
                    for (Vec3 point : {a.position, b.position, c.position}) {
                        low = {std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
                        high = {std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
                    }
                }
                REQUIRE(faces >= 2);
                CHECK((low.x + high.x) / 2 == doctest::Approx(side * lens[0]).epsilon(0.005));
                CHECK((low.y + high.y) / 2 == doctest::Approx(lens[1]).epsilon(0.005));
                CHECK((high.x - low.x) / 2 == doctest::Approx(lens[3]).epsilon(0.01));
                CHECK(high.z - low.z < 0.005f);
            }
        }
    }
    // The upper red warning lamps use their separate mask, as do newer cars.
    CHECK(classicHeadlampProfile("metro/objects/vehicles/era2/sedan-01/sedan01.object")[3] == 0);
}

TEST_CASE("the steam locomotive lantern profile matches the actual faces above its buffers") {
    Vfs* vfs = game();
    if (!vfs) return;
    const std::string path = "metro/objects/vehicles/era1/steam-locomotive/steam-locomotive.object";
    const auto model = ObjectMesh::parse(vfs->read(path));
    const auto lens = classicHeadlampProfile(path);
    REQUIRE(lens[3] > 0);
    CHECK(lens[2] > model.boundsMin.z + 0.4f); // the buffers are farther forward
    for (float side : {-1.0f, 1.0f}) {
        unsigned faces = 0;
        for (std::size_t i = 0; i + 2 < model.mesh.indices.size(); i += 3) {
            const auto& a = model.mesh.vertices[model.mesh.indices[i]];
            const auto& b = model.mesh.vertices[model.mesh.indices[i + 1]];
            const auto& c = model.mesh.vertices[model.mesh.indices[i + 2]];
            const Vec3 centre = (a.position + b.position + c.position) * (1.0f / 3);
            if (a.normal.z > -0.98f || b.normal.z > -0.98f || c.normal.z > -0.98f ||
                std::abs(centre.z - lens[2]) > 0.005f ||
                std::hypot(centre.x - side * lens[0], centre.y - lens[1]) > lens[3]) continue;
            ++faces;
            for (const Vec3 p : {a.position, b.position, c.position}) {
                CHECK(std::abs(p.z - lens[2]) < 0.005f);
                CHECK(std::hypot(p.x - side * lens[0], p.y - lens[1]) <= lens[3] + 0.001f);
            }
        }
        CHECK(faces == 3); // each native lantern is a five-sided face
    }
    CHECK(classicHeadlampProfile("metro/objects/vehicles/era1/steam-locomotive/coal_carriage.object")[3] == 0);
}

TEST_CASE("the steam cabin glass maps to the cab and its rear opens onto the backhead") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto model = ObjectMesh::parse(vfs->read(std::string(kSteamLocomotiveMesh)));
    const auto weights = [](Vec2 p, Vec2 a, Vec2 b, Vec2 c) -> std::optional<Vec3> {
        const float d = (b.y-c.y)*(a.x-c.x)+(c.x-b.x)*(a.y-c.y);
        if (std::abs(d)<1e-8f) return std::nullopt;
        const float u = ((b.y-c.y)*(p.x-c.x)+(c.x-b.x)*(p.y-c.y))/d;
        const float v = ((c.y-a.y)*(p.x-c.x)+(a.x-c.x)*(p.y-c.y))/d;
        if (u < -1e-5f || v < -1e-5f || u+v > 1.00001f) return std::nullopt;
        return Vec3{u,v,1-u-v};
    };
    for (const auto& pane : kSteamCabinWindows) {
        const Vec2 uv{(pane[0]+pane[2])*0.5f,(pane[1]+pane[3])*0.5f};
        unsigned glassFaces = 0;
        for (std::size_t i=0;i+2<model.mesh.indices.size();i+=3) {
            const auto& a=model.mesh.vertices[model.mesh.indices[i]];
            const auto& b=model.mesh.vertices[model.mesh.indices[i+1]];
            const auto& c=model.mesh.vertices[model.mesh.indices[i+2]];
            const auto wrap=[](Vec2 p) { return Vec2{p.x-std::floor(p.x),p.y-std::floor(p.y)}; };
            const auto w=weights(uv,wrap(a.uv),wrap(b.uv),wrap(c.uv));
            if (!w) continue;
            const Vec3 at=a.position*w->x+b.position*w->y+c.position*w->z;
            if (at.z<0 || at.y<1.3f || at.y>2.6f) continue;
            ++glassFaces;
            CHECK(std::abs(at.x)>0.5f);
            CHECK(at.z<1.8f);
        }
        CHECK(glassFaces>0);
    }
    // A view through the rear at the height of the driver's windows reaches
    // the inner backhead, not a closed wall at the rear edge of the roof.
    float backhead=-1e9f;
    for (std::size_t i=0;i+2<model.mesh.indices.size();i+=3) {
        const auto& a=model.mesh.vertices[model.mesh.indices[i]];
        const auto& b=model.mesh.vertices[model.mesh.indices[i+1]];
        const auto& c=model.mesh.vertices[model.mesh.indices[i+2]];
        if (a.normal.z<0.7f || b.normal.z<0.7f || c.normal.z<0.7f) continue;
        const auto w=weights({0,2.1f},{a.position.x,a.position.y},{b.position.x,b.position.y},{c.position.x,c.position.y});
        if (w) backhead=std::max(backhead,a.position.z*w->x+b.position.z*w->y+c.position.z*w->z);
    }
    CHECK(backhead>1.1f);
    CHECK(backhead<1.3f);
    CHECK(model.boundsMax.z-backhead>1.3f);
}

TEST_CASE("modern add-on metros enter the shop in their own era") {
    Vfs* vfs = game();
    if (!vfs) return;
    const auto city = City::empty(*vfs, 128, 128, "metro/locations/berlin");
    Simulation sim(*vfs, city);
    const auto& types = sim.transit().types();
    for (const auto& [name, year] : {std::pair{"metro-01", 1920}, {"x01-metro01", 1920},
                                    {"xparis-metro01", 1920}, {"xparis-metro02", 1969},
                                    {"xstpetersburg-metro01", 2003}}) {
        CAPTURE(name);
        const auto type = std::find_if(types.begin(), types.end(), [&](const auto& t) { return t.name == name; });
        if (type == types.end() && name[0] == 'x') continue;
        REQUIRE(type != types.end());
        const auto index = static_cast<std::uint16_t>(type - types.begin());
        sim.company().setDay(ui::dayOfDate(1920, 1, 1));
        CHECK(sim.onSale(index) == (year == 1920));
        sim.company().setDay(ui::dayOfDate(year - 1, 12, 31));
        CHECK_FALSE(sim.onSale(index));
        sim.company().setDay(ui::dayOfDate(year, 1, 1));
        CHECK(sim.onSale(index));
    }
}

TEST_CASE("the Paris TTS tram goes on sale in 1980 rather than 1920") {
    Vfs* vfs = game();
    if (!vfs || !vfs->exists("addons/paris/scripts/environment.script")) return;
    const City city = City::load(*vfs, "metro/maps/berlin.grid");
    const auto& vehicles = city.catalog.playerVehicles();
    const auto tts = std::find_if(vehicles.begin(), vehicles.end(), [](const auto& v) { return v.name == "xparis-tram02"; });
    const auto other = std::find_if(vehicles.begin(), vehicles.end(), [](const auto& v) { return v.name == "xparis-tram01"; });
    REQUIRE(tts != vehicles.end());
    REQUIRE(other != vehicles.end());
    CHECK(tts->from == 1980);
    CHECK(other->from == 1920);
    REQUIRE(city.catalog.find(tts->name));
    CHECK(city.catalog.find(tts->name)->displayName == "$vehicle_parisTram01");
    Simulation simulation(*vfs, city);
    const auto& types = simulation.transit().types();
    const auto type = std::find_if(types.begin(), types.end(), [](const auto& t) { return t.name == "xparis-tram02"; });
    REQUIRE(type != types.end());
    const auto index = static_cast<std::uint16_t>(type - types.begin());
    for (const int year : {1920, 1979}) {
        simulation.company().setDay(ui::dayOfDate(year, 12, 31));
        CHECK_FALSE(simulation.onSale(index));
    }
    simulation.company().setDay(ui::dayOfDate(1980, 1, 1));
    CHECK(simulation.onSale(index));
}

TEST_SUITE_END();

TEST_CASE("native trams and their trailers open separate doors on both sides" * doctest::test_suite("installation")) {
    const Vfs* vfs = game();
    if (!vfs) return;
    const auto catalog = ObjectCatalog::forLocation(*vfs, "metro/locations/germany");
    int checked = 0, trailers = 0;
    for (const auto& [name, def] : catalog.all()) {
        if (def.transport != 1 && def.transport != 7 && def.trailerTransport != 1 && def.trailerTransport != 7) continue;
        if (def.doorTimes.openLen == 0) continue;
        INFO(name);
        const auto motion = VehicleAnimation::load(*vfs, def);
        REQUIRE(motion);
        REQUIRE(motion->sets == 2);
        CHECK(motion->side[0] == -motion->side[1]);
        CHECK(motion->side[0] != 0);
        REQUIRE(motion->frameCount() == 25);
        const auto& mesh = motion->mesh.mesh;
        std::array<double, 2> movement{};
        for (int set = 0; set < 2; ++set) {
            const auto& open = motion->frames[VehicleAnimation::openFrame(set) - 1];
            REQUIRE(open.size() == mesh.vertices.size());
            double wrong = 0;
            for (std::size_t i = 0; i < open.size(); ++i) {
                const float d = length(open[i].position - mesh.vertices[i].position);
                REQUIRE(std::isfinite(d));
                if (mesh.vertices[i].position.x * motion->side[set] > 0) movement[set] += d;
                else wrong += d;
            }
            CHECK(movement[set] > 0.1);
            CHECK(wrong < 0.05);
        }
        // Mirrored apertures open by the same amount, without moving the
        // opposite doors or the cab, roof and running gear along with them.
        if (motion->adaptedTramDoors) CHECK(movement[0] == doctest::Approx(movement[1]).epsilon(0.01));
        for (const auto& part : mesh.subMeshes) {
            CHECK(part.firstIndex + part.indexCount <= mesh.indices.size());
            CHECK(part.firstVertex + part.vertexCount <= mesh.vertices.size());
        }
        for (const auto i : mesh.indices) REQUIRE(i < mesh.vertices.size());
        if (name == "tram-01") {
            // Its original inner wall hid the new left opening even when
            // the door leaf itself moved. Both complete apertures must clear.
            const auto blocked = [&](const std::vector<Vertex>& pose, float z, int side) {
                for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
                    const Vec3 a = pose[mesh.indices[t]].position;
                    const Vec3 b = pose[mesh.indices[t + 1]].position;
                    const Vec3 c = pose[mesh.indices[t + 2]].position;
                    const float det = (b.y-a.y)*(c.z-a.z) - (b.z-a.z)*(c.y-a.y);
                    if (std::abs(det) < 1e-8f) continue;
                    const float u = ((1.3f-a.y)*(c.z-a.z) - (z-a.z)*(c.y-a.y)) / det;
                    const float v = ((b.y-a.y)*(z-a.z) - (b.z-a.z)*(1.3f-a.y)) / det;
                    if (u >= 0 && v >= 0 && u+v <= 1 && (a.x+(b.x-a.x)*u+(c.x-a.x)*v)*side > 0.5f) return true;
                }
                return false;
            };
            for (int set = 0; set < 2; ++set)
                for (float z : {-2.5f, 2.5f}) {
                    CHECK(blocked(mesh.vertices, z, motion->side[set]));
                    CHECK_FALSE(blocked(motion->frames[VehicleAnimation::openFrame(set)-1], z, motion->side[set]));
                }
        }
        ++checked;
        trailers += def.trailerTransport == 1 || def.trailerTransport == 7;
    }
    CHECK(checked >= 14);
    CHECK(trailers > 0);
    MESSAGE(checked << " tram models, including " << trailers << " trailers");
}
