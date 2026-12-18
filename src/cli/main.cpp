// SPDX-License-Identifier: GPL-3.0-or-later
// opencim-cli: command-line inspection of an installed copy of the game.
#include "core/ByteReader.h"
#include "core/Log.h"
#include "core/Text.h"
#include "formats/Material.h"
#include "formats/ObjectMesh.h"
#include "formats/Dds.h"
#include "game/City.h"
#include "game/IntegrityCheck.h"
#include "game/MapList.h"
#include "core/Paths.h"
#include "script/Parser.h"
#include "ui/UiEngine.h"
#include "formats/Timeline.h"
#include "sim/MapPicture.h"
#include "sim/Metro.h"
#include "sim/Rails.h"
#include "sim/Simulation.h"
#include "steam/SteamLocator.h"
#include "vfs/Vfs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace ocim;

namespace {

constexpr const char* kUsage = R"(OpenCiM command-line tool

Usage: opencim-cli [--game DIR] [--verbose] COMMAND

  detect             locate the game and check its archives
  archives           list the mounted archives
  list [TEXT]        list game files whose path contains TEXT
  info FILE          describe a texture, mesh, material or map
  cat FILE           write a game file to standard output
  extract FILE DEST  copy one game file to DEST, for personal study
  maps               list the available maps
  city MAP           load a map and report what could be placed
  near MAP X Z R     list the objects within R metres of a point
  simulate MAP SEC   run the traffic of a map and report how it flows
  line MAP SEC X,Z X,Z ...
                     build a bus line through the stops closest to these points,
                     and report how people use it
  economy [MAP]       compare the running costs of a saved company with its accounts
  rails MAP...       compare the rails of saved games with the pieces OpenCiM would lay
  metro MAP...       compare the metro tracks and stations of saved games with what OpenCiM would build
  ui-run SEC [--user=DIR] [click:TEXT|click:#IMAGE|click:@X,Y|key:NAME|wait:SEC|eval:EXPR]...
                     run the game's interface for SEC seconds without a window,
                     acting once a second (wait:SEC to wait more), and list
                     what it shows
  minimap MAP OUT [MODE] [SEC]
                     draw the small map as the engine does into a BMP file, in a
                     GRID_VIEW_* data mode (0x10000 homes ... 0x80000 popularity)
  timeline [MAP] [YEAR]
                     apply the timeline of a map (every map without MAP) up to
                     1 January of YEAR (2020), and report what its actions found
  scripts [TEXT]     parse every game script whose path contains TEXT, report failures
  walks MAP...       check the passengers of saved games against the walking distances of the engine
  jobs MAP...        compare who has a job in saved games and in OpenCiM
  check              read and parse every file of the installation

The game files stay the property of their owners: do not redistribute them.
)";

int notFound() {
    std::fputs("Cities in Motion was not found.\n"
               "Install it from Steam (app 73010), or pass its folder with --game DIR.\n",
               stderr);
    return 2;
}

int detect(const GameInstall& g) {
    std::cout << "Install folder: " << g.installDir.string() << "\nData folder:    " << g.dataDir.string() << "\n";
    if (!g.buildId.empty()) std::cout << "Steam build:    " << g.buildId << "\n";
    for (const unsigned id : g.dlcAppIds) std::cout << "Installed DLC:  app " << id << "\n";
    const ValidationReport report = validate(g);
    std::cout << "Archives:       " << report.archives.size() << "\n";
    for (const auto& a : report.archives) std::cout << "  " << a << "\n";
    for (const auto& m : report.missing) std::cout << "  MISSING " << m << "\n";
    std::cout << (report.ok() ? "All required archives are present.\n"
                              : "Some archives are missing. Use \"Verify integrity of game files\" in Steam.\n");
    return report.ok() ? 0 : 1;
}

int info(const Vfs& vfs, const std::string& path) {
    const Bytes data = vfs.read(path);
    const std::string ext = extension(path);
    std::cout << vfs.find(path)->path << ": " << data.size() << " bytes\n";
    if (ext == ".dds") {
        const DdsImage img = DdsImage::parse(data);
        constexpr const char* kNames[] = {"DXT1", "DXT5", "BGRA 8-bit", "BGR 8-bit"};
        std::cout << img.levels[0].width << "x" << img.levels[0].height << ", " << kNames[static_cast<int>(img.format)]
                  << ", " << img.levels.size() << " mip level(s)" << (img.cubeMap ? ", cube map" : "") << "\n";
    } else if (ext == ".object") {
        const ObjectMesh o = ObjectMesh::parse(data);
        std::cout << "name " << o.name << ", " << o.mesh.vertices.size() << " vertices, " << o.mesh.indices.size() / 3
                  << " triangles" << (o.mesh.hasUv2 ? ", second UV set" : "") << (!o.mesh.skin.empty() ? ", skinned" : "") << "\n";
        if (!o.secondary.indices.empty()) std::cout << "secondary mesh: " << o.secondary.indices.size() / 3 << " triangles\n";
        std::cout << "bounds (" << o.boundsMin.x << ", " << o.boundsMin.y << ", " << o.boundsMin.z << ") to ("
                  << o.boundsMax.x << ", " << o.boundsMax.y << ", " << o.boundsMax.z << ") m\n";
        for (const auto& s : o.mesh.subMeshes) std::cout << "  material " << s.material << ": " << s.indexCount / 3 << " triangles\n";
        for (const auto& n : o.nodes) std::cout << "  node " << n.name << " (" << n.position.x << ", " << n.position.y << ", " << n.position.z << ")\n";
    } else if (ext == ".material") {
        const Material m = Material::parse(data);
        std::cout << "name " << m.name << "\n  diffuse      " << m.diffuse << (m.alpha == Material::Alpha::Test ? " (cut out)" : m.alpha == Material::Alpha::Blend ? " (translucent)" : "") << "\n  normal       "
                  << m.normal << "\n  specular     " << m.specular << "\n  illumination " << m.illumination << "\n  occlusion    " << m.occlusion << "\n";
    } else if (ext == ".grid") {
        const GridMap m = GridMap::parse(data);
        std::cout << m.width << "x" << m.depth << " cells of " << m.cellSize << " m, " << m.items.size() << " items, "
                  << m.names.size() << " object names\n";
    }
    return 0;
}

int cityReport(const Vfs& vfs, const std::string& path) {
    const City city = City::load(vfs, path);
    std::size_t noMesh = 0;
    for (const auto& p : city.placements) noMesh += !vfs.exists(p.def->meshPath);
    std::cout << "Location:       " << city.catalog.location() << "\nItems:          " << city.map.items.size()
              << "\nPlaced:         " << city.placements.size() << "\nUnknown name:   " << city.unresolved
              << "\nMissing mesh:   " << noMesh << "\n";
    return 0;
}

int near(const Vfs& vfs, const std::string& path, float x, float z, float radius) {
    const City city = City::load(vfs, path);
    for (const auto& p : city.placements) {
        const float distance = std::hypot(p.position.x - x, p.position.z - z);
        if (distance <= radius)
            std::printf("%6.1f m  %-28s (%.1f, %.1f, %.1f)  %s\n", static_cast<double>(distance), p.def->name.c_str(),
                        static_cast<double>(p.position.x), static_cast<double>(p.position.y), static_cast<double>(p.position.z), p.def->meshPath.c_str());
    }
    return 0;
}


/// For study: how the rail tiles of saved games sit on the roads, through
/// the ports of both (see sim/Rails.h).
/// Parses every script of the game and reports those that fail.
int scriptStudy(const Vfs& vfs, const std::string& filter) {
    std::size_t total = 0, failed = 0, statements = 0;
    for (const auto& [key, file] : vfs.files()) {
        if (key.find(filter) == std::string::npos || !(key.ends_with(".script"))) continue;
        ++total;
        try {
            statements += script::parse(vfs.readText(file.path), file.path).statements.size();
        } catch (const std::exception& e) {
            if (++failed <= 40) std::printf("%s\n", e.what());
        }
    }
    std::printf("%zu scripts, %zu parsed, %zu failed, %zu top-level statements\n", total, total - failed, failed, statements);
    return failed ? 1 : 0;
}

/// Runs the game's interface without a window for `seconds`, then prints
/// the errors and the visible controls with their text.
int uiRun(Vfs& vfs, double seconds, const std::string& userDir, const std::vector<std::string>& actions) {
    ui::UiEngine engine(vfs, userDir.empty() ? userDataDir() / "userdata" : std::filesystem::path(userDir));
    engine.interpreter().log = [](const std::string& s) { std::printf("| %s\n", s.c_str()); };
    engine.start(1440, 900);
    std::size_t next = 0;
    double due = 1;
    for (double t = 0; t < seconds; t += 1.0 / 30) {
        engine.update(1.0 / 30);
        // One action a second: "click:TEXT" clicks the control showing TEXT
        // ("click:#PART" the one whose picture has PART, "click:@X,Y" there),
        // "key:NAME" presses a key, "move:X,Y" moves the pointer, "run:CODE"
        // runs statements, "eval:VALUE" shows a value, "wait:SEC" waits longer.
        if (next < actions.size() && t >= due) {
            const std::string& a = actions[next++];
            due = t + 1;
            std::printf("> %s\n", a.c_str());
            if (a.starts_with("wait:")) {
                due = t + std::stod(a.substr(5));
            } else if (a.starts_with("eval:")) {
                const script::Value v = engine.interpreter().evaluate("return (" + a.substr(5) + ");", "eval#" + std::to_string(next), nullptr);
                std::printf("  = %s\n", v.toString().c_str());
            } else if (!engine.act(a)) {
                std::printf("  nothing shows \"%s\"\n", a.substr(a.find(':') + 1).c_str());
            }
        }
    }
    std::printf("\n%zu errors\n", engine.interpreter().errors().size());
    for (const auto& e : engine.interpreter().errors()) std::printf("  %s\n", e.c_str());
    std::printf("\nengine parts used but only pretended:\n");
    for (const auto& [what, count] : engine.stubbed()) std::printf("  %5d %s\n", count, what.c_str());
    std::printf("\nvisible controls:\n");
    const auto dump = [&](auto&& self, const std::shared_ptr<ui::Module>& m, int depth) -> void {
        if (!m->visible || depth > 12) return;
        if (const auto c = std::dynamic_pointer_cast<ui::Control>(m)) {
            const std::string text = ui::plainText(c->shownText(engine.interpreter()));
            if (!c->image.empty() || !text.empty() || (c->background >> 24) != 0 || std::dynamic_pointer_cast<ui::Viewport>(c) ||
                std::dynamic_pointer_cast<ui::Desktop>(c))
                std::printf("%*s%s %.0f,%.0f %.0fx%.0f%s%s%s\n", depth * 2, "", c->className().c_str(), c->screenLeft(), c->screenTop(), c->width,
                            c->height, c->image.empty() ? "" : (" " + c->image).c_str(), text.empty() ? "" : (" \"" + text + "\"").c_str(),
                            (std::string(c->style.font || text.empty() ? "" : " (no font)") + (c->enabled ? "" : " (disabled)")).c_str());
        }
        for (const auto& child : m->children) self(self, child, depth + 1);
    };
    for (const auto& v : engine.window()->video->viewports) dump(dump, v, 0);
    return engine.interpreter().errors().empty() ? 0 : 1;
}

/// Jobs: how many citizens of each class of the saved games have none, how many
/// work places the buildings give them, and the same in OpenCiM.
int jobStudy(const Vfs& vfs, const std::vector<std::string>& maps) {
    for (const std::string& path : maps) {
        const City city = City::load(vfs, path);
        const auto raw = vfs.read(path);
        ByteReader file(raw);
        file.skip(8);
        ByteReader r(file.view(file.remaining()));
        r.skip(24);
        std::array<std::size_t, kCitizenKinds> all{}, jobless{}, places{};
        while (r.remaining() >= 8) {
            const std::uint32_t type = r.u32();
            ByteReader c(r.view(r.u32()));
            if (type != 0x07070000) continue;
            c.skip(4 + 35 * 4);
            while (c.remaining() >= 8) {
                const std::uint32_t t = c.u32();
                ByteReader one(c.view(c.u32()));
                if (t != 0x07070100 || one.remaining() < 56) continue;
                const std::size_t kind = one.u32() & 0xf;
                one.skip(40);
                if (kind >= all.size()) continue;
                ++all[kind];
                jobless[kind] += one.u32() == 0;
            }
        }
        for (const Placement& p : city.placements)
            for (std::size_t k = 0; k < places.size(); ++k) places[k] += p.def->places.works[k];
        const Simulation sim(vfs, city);
        std::printf("%s\n", path.c_str());
        for (std::size_t k = 0; k < places.size(); ++k)
            std::printf("  class %zu: saved %6zu, without a job %5.1f %%; work places %6zu; OpenCiM %6zu, without a job %5.1f %%\n", k, all[k],
                        all[k] ? 100.0 * static_cast<double>(jobless[k]) / static_cast<double>(all[k]) : 0.0, places[k], sim.citizens().countOf(k),
                        sim.citizens().countOf(k) ? 100.0 * static_cast<double>(sim.citizens().joblessOf(k)) / static_cast<double>(sim.citizens().countOf(k)) : 0.0);
    }
    return 0;
}

/// Passengers of the saved games against the engine's walking rules: is each
/// one's trip, from the place it starts to its target, possible with the
/// saved lines? `rules` 0: the engine's (catchment 100 m for bus and tram, 150 m
/// for the others, 150 m along each axis at the end, changes within the larger
/// catchment), 1: the distances measured before (140 m, 200 m, 140 m).
int walkStudy(const Vfs& vfs, const std::vector<std::string>& maps) {
    std::size_t riders = 0, explained[2] = {0, 0};
    std::vector<float> firstWalk;
    for (const std::string& path : maps) {
        const City city = City::load(vfs, path);
        std::vector<std::optional<Vec3>> centre(city.map.items.size());
        for (const Placement& p : city.placements) centre[p.item] = p.position;
        struct Stop { Vec3 at; int kind; std::size_t line; };
        std::vector<Stop> stops;
        for (std::size_t l = 0; l < city.map.lines.size(); ++l)
            for (const std::uint32_t s : city.map.lines[l].stops)
                if (s < centre.size() && centre[s]) stops.push_back({*centre[s], static_cast<int>(city.map.lines[l].type), l});
        // Citizens: chunk 0x07070000, then one 0x07070100 of 64 bytes each.
        const auto raw = vfs.read(path);
        ByteReader file(raw);
        file.skip(8);
        ByteReader r(file.view(file.remaining()));
        r.skip(24);
        std::size_t mapRiders = 0, mapExplained[2] = {0, 0};
        while (r.remaining() >= 8) {
            const std::uint32_t type = r.u32();
            ByteReader c(r.view(r.u32()));
            if (type != 0x07070000) continue;
            c.skip(4 + 35 * 4);
            while (c.remaining() >= 8) {
                const std::uint32_t t = c.u32();
                ByteReader one(c.view(c.u32()));
                if (t != 0x07070100 || one.remaining() < 56) continue;
                const std::uint32_t state = one.u32();
                one.skip(44);
                const std::uint32_t from = one.u32(), to = one.u32();
                if ((state & 0xf0) != 0x30 || !from || !to || from > centre.size() || to > centre.size()) continue;
                const auto a = centre[from - 1], b = centre[to - 1];
                if (!a || !b) continue;
                ++mapRiders;
                float nearest = 1e9f;
                for (const Stop& s : stops) nearest = std::min(nearest, std::hypot(s.at.x - a->x, s.at.z - a->z));
                firstWalk.push_back(nearest);
                for (int rules = 0; rules < 2; ++rules) {
                    const auto catchment = [&](int kind) { return rules ? 140.0f : kind >= 2 ? 150.0f : 100.0f; };
                    const auto atEnd = [&](const Stop& s) {
                        return rules ? std::hypot(s.at.x - b->x, s.at.z - b->z) <= 200 : std::abs(s.at.x - b->x) <= 150 && std::abs(s.at.z - b->z) <= 150;
                    };
                    // Lines reachable with k legs, by breadth.
                    std::set<std::size_t> reach;
                    for (const Stop& s : stops)
                        if (std::hypot(s.at.x - a->x, s.at.z - a->z) <= catchment(s.kind)) reach.insert(s.line);
                    bool ok = false;
                    for (int leg = 0; leg < 3 && !ok; ++leg) {
                        for (const Stop& s : stops)
                            if (reach.contains(s.line) && atEnd(s)) ok = true;
                        if (ok) break;
                        std::set<std::size_t> next = reach;
                        for (const Stop& s : stops)
                            if (reach.contains(s.line))
                                for (const Stop& u : stops)
                                    if (!next.contains(u.line) && std::hypot(s.at.x - u.at.x, s.at.z - u.at.z) <= std::max(catchment(s.kind), catchment(u.kind)))
                                        next.insert(u.line);
                        reach = std::move(next);
                    }
                    if (ok) ++mapExplained[rules];
                }
            }
        }
        std::printf("%-40s riders %5zu  engine %5zu  measured %5zu\n", path.c_str(), mapRiders, mapExplained[0], mapExplained[1]);
        riders += mapRiders;
        explained[0] += mapExplained[0];
        explained[1] += mapExplained[1];
    }
    std::sort(firstWalk.begin(), firstWalk.end());
    std::printf("all: riders %zu, possible with the engine's rules %zu, with the measured distances %zu\n", riders, explained[0], explained[1]);
    if (!firstWalk.empty())
        std::printf("nearest stop from the start: median %.0f m, 90%% %.0f m, 99%% %.0f m, max %.0f m\n", firstWalk[firstWalk.size() / 2],
                    firstWalk[firstWalk.size() * 9 / 10], firstWalk[firstWalk.size() * 99 / 100], firstWalk.back());
    return 0;
}

/// Checks MetroLayout against the metro of saved games: the piece it picks for
/// each saved track node, and what it places with each saved station.
int metroStudy(const Vfs& vfs, const std::vector<std::string>& maps) {
    int same = 0, total = 0, kidsSame = 0, kidsTotal = 0;
    for (const std::string& path : maps) {
        const City city = City::load(vfs, path);
        const MetroLayout layout(city);
        const auto& items = city.map.items;
        // Track pieces by node.
        std::map<std::tuple<int, int, int>, std::size_t> byNode;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const ObjectDef* def = city.catalog.find(city.map.names[items[i].name]);
            if (!def || !metroKind(def->type) || def->stop || !def->connections) continue;
            const auto [nx, nz] = MetroLayout::nodeOf(*def, items[i].rotation, items[i].x, items[i].z);
            byNode[{nx, nz, def->tunnel}] = i;
        }
        for (const auto& [where, i] : byNode) {
            const GridMap::Item& item = items[i];
            const ObjectDef* def = city.catalog.find(city.map.names[item.name]);
            const auto kind = *metroKind(def->type);
            const std::uint8_t c = MetroLayout::turn(static_cast<std::uint8_t>(def->connections >> 24), item.rotation);
            int up = 0;
            if (def->slope) {
                // The side whose neighbour is higher.
                constexpr int dx[8] = {0, 1, 1, 1, 0, -1, -1, -1}, dz[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
                for (int k = 0; k < 8; ++k)
                    if (c >> k & 1) {
                        const auto o = byNode.find({std::get<0>(where) + 4 * dx[k], std::get<1>(where) + 4 * dz[k], std::get<2>(where)});
                        if (o != byNode.end() && items[o->second].height > item.height) up = k;
                    }
            }
            const auto m = layout.model(kind, c, def->slope != 0, up);
            ++total;
            if (m && m->def == def && MetroLayout::cornerOf(*m->def, m->rotation, std::get<0>(where), std::get<1>(where)) == std::pair<int, int>{item.x, item.z}) ++same;
            else std::printf("  %s turn %d at %d,%d: picked %s turn %d\n", def->name.c_str(), item.rotation, item.x, item.z, m ? m->def->name.c_str() : "nothing", m ? m->rotation : -1);
        }
        // Stations: the items that follow one and name it as their parent.
        for (std::size_t i = 0; i < items.size(); ++i) {
            const ObjectDef* def = city.catalog.find(city.map.names[items[i].name]);
            if (!def || def->type != "GRID_ITEM_METRO_STATION" || def->children.empty()) continue;
            const auto plan = layout.planStation(*def, items[i].x, items[i].z, items[i].rotation, items[i].height / MetroLayout::kLevel, false);
            std::multiset<std::tuple<std::string, int, int, int, int>> saved, placed;
            for (std::size_t j = i + 1; j < items.size() && j < i + 64; ++j)
                if (items[j].parent == i + 1) saved.insert({city.map.names[items[j].name], items[j].x, items[j].z, items[j].height, items[j].rotation});
            for (std::size_t k = 1; k < plan.pieces.size(); ++k)
                if (plan.pieces[k].parent == 0)
                    placed.insert({plan.pieces[k].def->name, plan.pieces[k].x, plan.pieces[k].z, plan.pieces[k].height, plan.pieces[k].rotation});
            kidsTotal += static_cast<int>(saved.size());
            for (const auto& s : saved)
                if (placed.contains(s)) ++kidsSame;
                else std::printf("  %s at %d,%d: saved %s %d,%d h%d turn %d not placed\n", def->name.c_str(), items[i].x, items[i].z, std::get<0>(s).c_str(), std::get<1>(s), std::get<2>(s), std::get<3>(s), std::get<4>(s));
            for (const auto& q : placed)
                if (!saved.contains(q)) std::printf("  %s at %d,%d: placed %s %d,%d h%d turn %d, not saved\n", def->name.c_str(), items[i].x, items[i].z, std::get<0>(q).c_str(), std::get<1>(q), std::get<2>(q), std::get<3>(q), std::get<4>(q));
            if (placed.size() != saved.size()) std::printf("  %s at %d,%d: %zu placed, %zu saved\n", def->name.c_str(), items[i].x, items[i].z, placed.size(), saved.size());
        }
    }
    std::printf("track pieces: %d of %d picked as saved\n", same, total);
    std::printf("station parts: %d of %d placed as saved\n", kidsSame, kidsTotal);
    return same == total && kidsSame == kidsTotal ? 0 : 1;
}

int railStudy(const Vfs& vfs, const std::vector<std::string>& maps) {
    std::map<std::string, int> counts;
    for (const std::string& path : maps) {
        const City city = City::load(vfs, path);
        const RailSet rails(vfs, city.catalog);
        std::vector<Port> roadPorts;
        std::vector<int> roadKinds;
        for (const auto& p : city.placements)
            if (isCarRoad(*p.def) && !p.def->generatedDiagonal)
                for (const Port& q : tilePorts(rails.lanes(*p.def), p.position, p.yaw)) roadPorts.push_back(q), roadKinds.push_back(railKind(*p.def));
        for (const auto& p : city.placements) {
            if (!isTramTrack(*p.def) || p.def->generatedDiagonal) continue;
            const auto ports = tilePorts(rails.lanes(*p.def), p.position, p.yaw);
            const auto piece = rails.fit(ports);
            ++counts[!piece ? "fit: none " + p.def->name + " ports " + std::to_string(ports.size()) : piece->def != p.def ? "fit: other " + p.def->name + " -> " + piece->def->name
                     : std::hypot(piece->position.x - p.position.x, piece->position.z - p.position.z) > 0.3f || std::abs(piece->position.y - p.position.y) > 0.3f ? "fit: moved"
                     : "fit: same"];
            for (const Port& q : ports) {
                std::string key = "rail spread " + std::to_string(std::lround(q.spread * 10)) + " <- ";
                bool any = false;
                for (std::size_t i = 0; i < roadPorts.size(); ++i) {
                    const Port& r = roadPorts[i];
                    if (r.dir == q.dir && std::hypot(r.point.x - q.point.x, r.point.z - q.point.z) < 0.5f && std::abs(r.point.y - q.point.y) < 0.5f) {
                        key += "road kind " + std::to_string(roadKinds[i]) + " spread " + std::to_string(std::lround(r.spread * 10));
                        any = true;
                        break;
                    }
                }
                if (!any) key += "no road port " + p.def->name;
                ++counts[key];
            }
        }
    }
    // Laying again: per road tile, the rails that leave it by its ports.
    for (const std::string& path : maps) {
        const City city = City::load(vfs, path);
        const RailSet rails(vfs, city.catalog);
        std::vector<std::pair<const Placement*, std::vector<Port>>> railPorts;
        for (const auto& p : city.placements)
            if (isTramTrack(*p.def) && !p.def->generatedDiagonal) railPorts.push_back({&p, tilePorts(rails.lanes(*p.def), p.position, p.yaw)});
        for (const auto& road : city.placements) {
            if (!isCarRoad(*road.def) || road.def->generatedDiagonal) continue;
            std::vector<Port> wanted;
            for (const Port& r : tilePorts(rails.lanes(*road.def), road.position, road.yaw))
                for (const auto& [rail, ports] : railPorts)
                    for (const Port& q : ports)
                        if (q.dir == r.dir && std::hypot(r.point.x - q.point.x, r.point.z - q.point.z) < 0.5f && std::abs(r.point.y - q.point.y) < 0.5f &&
                            std::none_of(wanted.begin(), wanted.end(), [&](const Port& w) { return w.dir == q.dir && std::hypot(w.point.x - q.point.x, w.point.z - q.point.z) < 0.5f; }))
                            wanted.push_back(q);
            if (wanted.empty()) continue;
            const auto piece = rails.fit(wanted);
            bool found = false;
            if (piece)
                for (const auto& [rail, ports] : railPorts)
                    found |= rail->def == piece->def && std::hypot(rail->position.x - piece->position.x, rail->position.z - piece->position.z) < 0.3f;
            ++counts[std::string(!piece ? "relay: no piece" : found ? "relay: as saved" : "relay: not saved") + " " + road.def->name + " " + std::to_string(wanted.size())];
        }
    }
    for (const auto& [k, n] : counts) std::printf("%5d  %s\n", n, k.c_str());
    return 0;
}

int check(const Vfs& vfs) {
    const IntegrityResult r = checkIntegrity(vfs);
    for (const auto& [ext, count] : r.byExtension) {
        std::printf("%-12s %6zu ok", ext.c_str(), count.ok);
        if (count.failed) std::printf(" %6zu FAILED", count.failed);
        std::printf("\n");
    }
    for (const auto& e : r.errors) std::printf("%s\n", e.c_str());
    return r.errors.empty() ? 0 : 1;
}

void reportLines(const Simulation& sim);

int simulate(const Vfs& vfs, const std::string& path, int seconds) {
    const City city = City::load(vfs, path);
    Simulation sim(vfs, city);
    std::printf("Lanes connected: %.2f %%\n%zu citizens, %zu of them drive, %zu on foot\n", sim.network().connectedShare() * 100, sim.citizens().count(),
                sim.citizens().drivers(), sim.pedestrians().people().size());
    for (int t = 0; t < seconds; ++t) {
        sim.update(1);
        if ((t + 1) % 30 && t + 1 != seconds) continue;
        const auto s = sim.traffic().stats();
        std::size_t overlaps = 0;
        for (const auto& car : sim.traffic().cars()) {
            float speed = 0;
            overlaps += sim.traffic().gapAhead(car, speed) < 0;
        }
        std::printf("%4d s  %zu cars, %.1f m/s on average, %zu standing, %zu stuck over 30 s, %zu parked, %zu overlaps, %zu on foot, trips %zu/%zu\n", t + 1, s.cars,
                    static_cast<double>(s.meanSpeed), s.standing, s.stuck, sim.citizens().parked(), overlaps, sim.pedestrians().people().size(),
                    sim.citizens().tripsByCar(), sim.citizens().tripsOnFoot());
        if (!sim.transit().lines().empty()) reportLines(sim);
    }
    return 0;
}

/// The small map of a map as the engine draws it, in a data mode, as a BMP file.
int timeline(const Vfs& vfs, const std::string& only, int year) {
    // Days since 1 January 1920, leap years included.
    std::uint32_t until = 0;
    for (int y = 1920; y < year; ++y) until += (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)) ? 366 : 365;
    int status = 0;
    for (const auto& [key, file] : vfs.files()) {
        if (!key.ends_with(".timeline") || (!only.empty() && file.path != only && file.path != stripExtension(only) + ".timeline")) continue;
        const std::string grid = stripExtension(file.path) + ".grid";
        if (!vfs.exists(grid)) continue;
        try {
            const Timeline t = Timeline::parse(vfs.read(file));
            GridMap map = GridMap::parse(vfs.read(grid));
            const ObjectCatalog catalog = ObjectCatalog::forMap(vfs, grid);
            const std::size_t before = map.items.size();
            const Timeline::Report r = t.apply(map, t.savedDay + 1, until, timelineShapes(catalog));
            std::printf("%-44s saved day %5u, %3zu days: %6zu added, %6zu removed, %5zu labels, %5zu values, %5zu strokes, %4zu not found, %3zu new names; %zu -> %zu items\n",
                        file.path.c_str(), t.savedDay, t.days.size(), r.added, r.removed, r.labelled, r.valued, r.strokes, r.missing, r.unknownNames, before,
                        map.items.size());
            if (!only.empty())
                for (const std::string& m : r.notFound) std::printf("  not found: %s\n", m.c_str());
        } catch (const std::exception& e) {
            std::printf("%s: %s\n", file.path.c_str(), e.what());
            status = 1;
        }
    }
    return status;
}

int minimap(const Vfs& vfs, const std::string& path, const std::string& out, std::uint32_t mode, int seconds) {
    const City city = City::load(vfs, path);
    Simulation sim(vfs, city);
    for (int t = 0; t < seconds; ++t) sim.update(1);
    const std::vector<std::uint32_t> pixels = mappicture::draw(city, sim, mode);
    const int n = mappicture::kSize;
    std::string bmp(54, '\0');
    const auto put = [&](std::size_t at, std::uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) bmp[at + i] = static_cast<char>(v >> (8 * i) & 0xFF);
    };
    bmp[0] = 'B';
    bmp[1] = 'M';
    put(2, 54 + n * n * 4, 4);
    put(10, 54, 4);
    put(14, 40, 4);
    put(18, n, 4);
    put(22, static_cast<std::uint32_t>(-n), 4); // from the top
    put(26, 1, 2);
    put(28, 32, 2);
    for (const std::uint32_t p : pixels) {
        // RGBA to BGRA, alpha left out (as over a black panel).
        const std::uint32_t a = p >> 24;
        const auto c = [&](int shift) { return static_cast<char>((p >> shift & 0xFF) * a / 255); };
        bmp += {c(16), c(8), c(0), static_cast<char>(0xFF)};
    }
    std::ofstream(out, std::ios::binary) << bmp;
    std::size_t valued = 0;
    for (const int v : mappicture::dataValues(city, sim, mode)) valued += v >= 0;
    std::printf("%s: %zu objects with a value\n", out.c_str(), valued);
    return 0;
}

void reportLines(const Simulation& sim) {
    const Transit& transit = sim.transit();
    for (const Transit::Line& l : transit.lines()) {
        std::size_t aboard = 0, waiting = 0, places = 0;
        for (const auto& v : l.vehicles) {
            aboard += v.aboard.size();
            places += static_cast<std::size_t>(transit.types()[v.type].capacity);
        }
        for (const auto& s : transit.stops()) waiting += static_cast<std::size_t>(std::count_if(s.queue.begin(), s.queue.end(), [&](const auto& w) { return w.line == l.id; }));
        float loop = 0;
        for (const auto& h : l.hops) loop += h.seconds;
        std::printf("  line %u%s: %zu stops, %zu vehicles, %zu/%zu aboard, %zu waiting, %zu carried (%zu from another line), %.0f s of waiting on average, loop of about %.0f s\n", l.id, l.active ? "" : " (paused)",
                    l.stops.size(), l.vehicles.size(), aboard, places, waiting, l.carried, l.changed, l.carried ? l.waited / static_cast<double>(l.carried) : 0.0, static_cast<double>(loop));
    }
    std::printf("  trips by line %zu, given up %zu\n", sim.citizens().tripsByLine(), sim.citizens().deserted());
}

/// Running costs of the company saved with a campaign map, against those the game wrote down.
int economy(const Vfs& vfs, const std::string& path) {
    const City city = City::load(vfs, path);
    const auto saved = SavedAccounts::compare(vfs, city);
    if (!saved) {
        std::printf("%s: no saved company\n", path.c_str());
        return 1;
    }
    const Company company = Company::load(vfs, path);
    const CivilDate d = company.date();
    std::printf("%s, %04d-%02d-%02d, %.2f in cash%s, %zu vehicles in the accounts, %zu stops and stations\n", path.c_str(), d.year, d.month, d.day,
                static_cast<double>(company.money()) / 100, company.unlimited() ? " (unlimited)" : "", saved->vehicles, saved->stops);
    for (const std::string& name : saved->unknown) std::printf("  unknown vehicle %s\n", name.c_str());
    const auto row = [&](const char* title, Money game, Money computed) {
        std::printf("  %-20s game %10.2f  OpenCiM %10.2f  %s\n", title, static_cast<double>(game) / 100, static_cast<double>(computed) / 100, game == computed ? "same" : "DIFFERENT");
    };
    row("Wages", saved->game.wages, saved->computed.wages);
    row("Vehicle upkeep", saved->game.vehicleUpkeep, saved->computed.vehicleUpkeep);
    row("Stop upkeep", saved->game.stopUpkeep, saved->computed.stopUpkeep);
    row("Energy", saved->game.energy, saved->computed.energy);
    return saved->sameVehicleCosts() && saved->game.stopUpkeep == saved->computed.stopUpkeep ? 0 : 2;
}

int buildLine(const Vfs& vfs, const std::vector<std::string>& args) {
    const City city = City::load(vfs, args[1]);
    Simulation sim(vfs, city);
    const Transit& transit = sim.transit();
    const std::uint32_t line = sim.createLine();
    for (std::size_t i = 3; i < args.size(); ++i) {
        float x = 0, z = 0;
        if (std::sscanf(args[i].c_str(), "%f,%f", &x, &z) != 2) throw std::runtime_error("expected X,Z instead of " + args[i]);
        const std::uint32_t site = transit.nearestSite({x, 0, z}, 60);
        if (site == Transit::kNone) throw std::runtime_error("no place for a stop within 60 m of " + args[i]);
        const Vec3 p = transit.sites()[site].position;
        std::printf("stop at %.0f, %.0f%s\n", static_cast<double>(p.x), static_cast<double>(p.z), sim.addStop(line, site, 1) ? "" : " not added: the line has it already");
    }
    for (std::uint16_t t = 0; t < transit.types().size(); ++t) {
        if (!sim.onSale(t)) continue;
        const auto& type = transit.types()[t];
        if (!sim.addVehicle(line, t) || !sim.addVehicle(line, t)) throw std::runtime_error("a line needs two stops");
        std::printf("two buses \"%s\" for %d passengers each\n", type.title.c_str(), type.capacity);
        break;
    }
    for (const auto& h : transit.line(line)->hops)
        if (h.route.empty()) std::puts("warning: there is no way between two of the stops");
    const int seconds = std::atoi(args[2].c_str());
    for (int t = 0; t < seconds; ++t) {
        sim.update(1);
        if ((t + 1) % 120 && t + 1 != seconds) continue;
        std::printf("%4d s\n", t + 1);
        reportLines(sim);
    }
    return 0;
}

int run(std::vector<std::string> args) {
    log::setConsoleLevel(log::Level::Warning);
    std::optional<GameInstall> game;
    bool custom = false;
    while (!args.empty() && args[0].starts_with("--")) {
        if (args[0] == "--verbose") {
            log::setConsoleLevel(log::Level::Debug);
            args.erase(args.begin());
        } else if (args[0] == "--game" && args.size() > 1) {
            game = inspectFolder(args[1]);
            custom = true;
            args.erase(args.begin(), args.begin() + 2);
        } else {
            std::fputs(kUsage, args[0] == "--help" ? stdout : stderr);
            return args[0] == "--help" ? 0 : 2;
        }
    }
    if (args.empty() || args[0] == "help") {
        std::fputs(kUsage, stdout);
        return args.empty() ? 2 : 0;
    }
    if (!custom) game = locateGame();
    if (!game) return notFound();

    const std::string& command = args[0];
    if (command == "detect") return detect(*game);

    Vfs vfs;
    vfs.mountGame(game->dataDir);
    if (command == "check") return check(vfs);
    if (command == "archives") {
        for (const auto& a : vfs.archives())
            std::printf("%-20s %6zu files  mounted at /%s\n", a->path().filename().string().c_str(), a->entries().size(), a->mountPoint().c_str());
        return 0;
    }
    if (command == "maps") {
        for (const MapInfo& m : listMaps(vfs)) std::printf("%-26s %s\n", m.title.c_str(), m.path.c_str());
        return 0;
    }
    if (command == "list") {
        const std::string filter = args.size() > 1 ? toLower(args[1]) : std::string();
        for (const auto& [key, file] : vfs.files())
            if (key.find(filter) != std::string::npos)
                std::printf("%10llu  %s\n", static_cast<unsigned long long>(file.size), file.path.c_str());
        return 0;
    }
    if (command == "ui-run") {
        std::string dir;
        std::vector<std::string> actions;
        for (std::size_t i = 2; i < args.size(); ++i) {
            if (args[i].starts_with("--user=")) dir = args[i].substr(7);
            else actions.push_back(args[i]);
        }
        return uiRun(vfs, args.size() > 1 ? std::stod(args[1]) : 15.0, dir, actions);
    }
    if (command == "scripts") return scriptStudy(vfs, args.size() > 1 ? toLower(args[1]) : std::string());
    if (command == "simulate" && args.size() > 1) return simulate(vfs, args[1], args.size() > 2 ? std::atoi(args[2].c_str()) : 60);
    if (command == "line" && args.size() > 4) return buildLine(vfs, args);
    if (command == "timeline") return timeline(vfs, args.size() > 1 ? args[1] : std::string(), args.size() > 2 ? std::atoi(args[2].c_str()) : 2020);
    if (command == "minimap" && args.size() > 2)
        return minimap(vfs, args[1], args[2], args.size() > 3 ? static_cast<std::uint32_t>(std::stoul(args[3], nullptr, 0)) : 0,
                       args.size() > 4 ? std::atoi(args[4].c_str()) : 0);
    if (command == "economy") {
        if (args.size() > 1) return economy(vfs, args[1]);
        int status = 0;
        for (const MapInfo& m : listMaps(vfs))
            if (m.scenario) status = std::max(status, economy(vfs, m.path));
        return status;
    }
    if (args.size() < 2) {
        std::fputs(kUsage, stderr);
        return 2;
    }
    if (command == "info") return info(vfs, args[1]);
    if (command == "city") return cityReport(vfs, args[1]);
    if (command == "rails" && args.size() > 1) return railStudy(vfs, {args.begin() + 1, args.end()});
    if (command == "jobs" && args.size() > 1) return jobStudy(vfs, {args.begin() + 1, args.end()});
    if (command == "walks" && args.size() > 1) return walkStudy(vfs, {args.begin() + 1, args.end()});
    if (command == "metro" && args.size() > 1) return metroStudy(vfs, {args.begin() + 1, args.end()});
    if (command == "near" && args.size() == 5)
        return near(vfs, args[1], std::stof(args[2]), std::stof(args[3]), std::stof(args[4]));
    if (command == "cat" || command == "extract") {
        const Bytes data = vfs.read(args[1]);
        if (command == "cat") {
            std::fwrite(data.data(), 1, data.size(), stdout);
            return 0;
        }
        if (args.size() < 3) {
            std::fputs(kUsage, stderr);
            return 2;
        }
        std::ofstream out(args[2], std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!out) throw std::runtime_error("cannot write " + args[2]);
        return 0;
    }
    std::fputs(kUsage, stderr);
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    try {
        return run({argv + 1, argv + argc});
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
