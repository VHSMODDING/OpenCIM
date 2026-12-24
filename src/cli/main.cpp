// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/WindowMask.h"
// opencim-cli: command-line inspection of an installed copy of the game.
#include "core/ByteReader.h"
#include "core/Log.h"
#include "core/Text.h"
#include "formats/Material.h"
#include "formats/ObjectMesh.h"
#include "formats/Dds.h"
#include "game/Calendar.h"
#include "game/City.h"
#include "game/IntegrityCheck.h"
#include "game/MapList.h"
#include "game/VehicleCapacity.h"
#include "game/RealisticCity.h"

#include <chrono>
#include "core/Paths.h"
#include "script/Parser.h"
#include "ui/UiEngine.h"
#include "ui/Clock.h"
#include "formats/Timeline.h"
#include "sim/MapPicture.h"
#include "sim/Metro.h"
#include "sim/Rails.h"
#include "sim/Simulation.h"
#include "sim/WorldVehicles.h"
#include "steam/SteamLocator.h"
#include "vfs/Vfs.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <tuple>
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
  stations MAP...    place the saved games' metro stations again with the place tool's checks
  vehicles MAP       list the vehicles on sale on a map: units, length, places
                     (and with the realistic capacities option), doors
  buildings MAP      list the buildings of a map with homes and jobs: lot, mesh
                     size, storeys, floor area, original and realistic places
  rhythm MAP [YYYY-MM-DD] [MINUTES] [realistic]
                     a day of the city in realistic time (a day lasting MINUTES,
                     24), hour by hour: traffic, walkers, riders, trips
  simulate MAP SEC [realistic]
                     run the traffic of a map and report how it flows (with the
                     realistic city option)
  frames MAP SEC [realistic] [xSPEED]
                     the work of each frame at 60 frames a second: mean, worst
                     and frames over 16 ms, every 10 s (at the game speed
                     SPEED: x4 and x10 are the original's fast speeds)
  line MAP SEC X,Z X,Z ...
                     build a bus line through the stops closest to these points,
                     and report how people use it
  economy [MAP]       compare the running costs of a saved company with its accounts
  rails MAP...       compare the rails of saved games with the pieces OpenCiM would lay
  world MAP...       the city's own trains, planes and boats of each map: the engine's
                     lists of starts and ends, then ten minutes of them
  roads MAP...       check that the model lookup gives back every road, alley and railway piece of the maps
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
  timeline-check BASE VANILLA [N]
                     apply the timeline of BASE up to the day the original game
                     saved VANILLA (a later map of the same city) and list the
                     differences, N of them in detail
  timeline-game MAP FROM TO [list]
                     grow the city from day FROM to day TO as during a game and
                     compare it with the city loaded on day TO
  scripts [TEXT]     parse every game script whose path contains TEXT, report failures
  walks MAP...       check the passengers of saved games against the walking distances of the engine
  jobs MAP...        compare who has a job in saved games and in OpenCiM
  window-audit       inspect all building specular atlases for grain fallback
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

int vehicleList(const Vfs& vfs, const std::string& path) {
    const ObjectCatalog catalog = ObjectCatalog::forMap(vfs, path);
    for (const PlayerVehicle& v : catalog.playerVehicles()) {
        const ObjectDef* def = catalog.find(v.name);
        if (!def) {
            std::printf("%-22s (no object)\n", v.name.c_str());
            continue;
        }
        std::printf("%-22s type %2d  %4d-%-4d  price %8d", v.name.c_str(), def->transport, v.from, v.to, def->price);
        int places = 0, realistic = 0;
        float length = 0;
        std::vector<const ObjectDef*> units{def};
        for (const std::string& t : def->trailers)
            if (const ObjectDef* unit = catalog.find(t)) units.push_back(unit);
        std::vector<Vec3> sizes;
        for (const ObjectDef* unit : units) {
            Vec3 size{};
            try {
                const ObjectMesh mesh = ObjectMesh::parse(vfs.read(unit->meshPath));
                size = mesh.boundsMax - mesh.boundsMin;
            } catch (const std::exception&) {
            }
            sizes.push_back(size);
            places += unit->capacity;
            realistic += RealisticCapacity::of(*unit, def->transport, size);
            length += unit->frontOffset + unit->rearOffset;
        }
        std::printf("  %zu unit(s), %5.1f m, %3d places, realistic %3d\n", units.size(), static_cast<double>(length), places, realistic);
        for (std::size_t i = 0; i < units.size(); ++i) {
            const ObjectDef* unit = units[i];
            const Vec3 size = sizes[i];
            std::printf("    %-20s %5.1f m  mesh %5.1f x %4.1f x %4.1f m  %3d places, realistic %3d  %d door(s), %d to enter\n", unit->name.c_str(),
                        static_cast<double>(unit->frontOffset + unit->rearOffset), static_cast<double>(size.z), static_cast<double>(size.x),
                        static_cast<double>(size.y), unit->capacity, RealisticCapacity::of(*unit, def->transport, size), unit->doors, unit->entrances);
        }
    }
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
            if (!def || !metroKind(def->type, def->variation) || def->stop || !def->connections) continue;
            const auto [nx, nz] = MetroLayout::nodeOf(*def, items[i].rotation, items[i].x, items[i].z);
            byNode[{nx, nz, def->tunnel}] = i;
        }
        for (const auto& [where, i] : byNode) {
            const GridMap::Item& item = items[i];
            const ObjectDef* def = city.catalog.find(city.map.names[item.name]);
            const auto kind = *metroKind(def->type, def->variation);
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

// The stations of saved games, placed by the original: taken off the map and
// placed again with the checks of the place tool. Each refusal is a rule
// stricter than the engine's.
int stationStudy(const Vfs& vfs, const std::vector<std::string>& maps) {
    int placed = 0, total = 0;
    for (const std::string& path : maps) {
        const City saved = City::load(vfs, path);
        const auto& items = saved.map.items;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const ObjectDef* def = saved.catalog.find(saved.map.names[items[i].name]);
            if (!def || def->type != "GRID_ITEM_METRO_STATION" || items[i].parent) continue;
            City city = City::load(vfs, path);
            // The station and what hangs on it go.
            const auto none = static_cast<std::uint16_t>(city.map.names.size());
            city.map.names.push_back("-");
            std::vector<bool> gone(items.size());
            gone[i] = true;
            for (std::size_t j = i + 1; j < items.size(); ++j)
                if (items[j].parent && gone[items[j].parent - 1]) gone[j] = true;
            for (std::size_t j = 0; j < items.size(); ++j)
                if (gone[j]) city.map.items[j].name = none;
            const MetroLayout layout(city);
            const auto plan = layout.planStation(*def, items[i].x, items[i].z, items[i].rotation, items[i].height / MetroLayout::kLevel, true);
            ++total;
            if (plan.refusal.empty()) ++placed;
            else std::printf("  %s %s at %d,%d h%d turn %d: %s\n", path.c_str(), def->name.c_str(), items[i].x, items[i].z, items[i].height, items[i].rotation, plan.refusal.c_str());
        }
    }
    std::printf("stations placed again: %d of %d\n", placed, total);
    return placed == total ? 0 : 1;
}

int roadStudy(const Vfs& vfs, const std::vector<std::string>& maps) {
    // Every road, alley and railway piece of the maps: does the model lookup
    // (FUN_100ba260) give it back from its connections, in the same place?
    int same = 0, total = 0;
    std::map<std::string, int> wrong;
    for (const std::string& path : maps) {
        const City city = City::load(vfs, path);
        const MetroLayout layout(city);
        const auto& items = city.map.items;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const ObjectDef* def = city.catalog.find(city.map.names[items[i].name]);
            if (!def || def->generatedDiagonal || def->stop) continue;
            const int type = MetroLayout::wayType(def->type);
            if (!type || !def->connections) continue;
            const int r = items[i].rotation & 3;
            const auto m = layout.roadModel(type, def->variation, MetroLayout::turn32(def->connections, r), MetroLayout::turn32(def->connections2, r), def->keyFlags);
            ++total;
            bool ok = m && m->def == def;
            if (ok && m->rotation != r) {
                // Another turn with the same key: it stands elsewhere unless the corner is the same.
                const auto [nx, nz] = MetroLayout::wayNodeOf(*def, r, items[i].x, items[i].z);
                ok = MetroLayout::wayCornerOf(*def, m->rotation, nx, nz) == std::pair<int, int>{items[i].x, items[i].z};
            }
            if (ok) ++same;
            else if (++wrong[def->name] <= 2)
                std::printf("  %s: %s turn %d at %d,%d: picked %s turn %d\n", path.c_str(), def->name.c_str(), r, items[i].x, items[i].z, m ? m->def->name.c_str() : "nothing", m ? m->rotation : -1);
        }
    }
    for (const auto& [name, n] : wrong) std::printf("  %-32s %d not picked\n", name.c_str(), n);
    std::printf("way pieces: %d of %d picked as saved\n", same, total);
    return same == total ? 0 : 1;
}

int roadPlan(const Vfs& vfs, const std::vector<std::string>& args) {
    // roadplan ROAD WAY VARIATION x0 z0 x1 z1 [ROAD WAY VARIATION x0 z0 x1 z1]...: lays ways on an empty map of 256 cells.
    City city = City::empty(vfs, 256, 256, "metro/locations/germany");
    MetroLayout layout(city);
    const float cs = city.map.cellSize;
    for (std::size_t i = 0; i < args.size();) {
        if (args[i] == "rm" && i + 2 < args.size()) {
            // rm NX NZ: the bulldozer on the piece of that node.
            const auto plan = layout.planRemoval(layout.roadAt(std::atoi(args[i + 1].c_str()), std::atoi(args[i + 2].c_str())));
            std::printf("rm %s,%s: %zu removed, %zu put back%s%s\n", args[i + 1].c_str(), args[i + 2].c_str(), plan.removed.size(), plan.pieces.size(),
                        plan.refusal.empty() ? "" : ", refused: ", plan.refusal.c_str());
            for (const auto& p : plan.pieces) std::printf("  %-28s corner %3d,%3d h %5d turn %d\n", p.def->name.c_str(), p.x, p.z, p.height, p.rotation);
            if (plan.refusal.empty()) layout.apply(plan);
            i += 3;
            continue;
        }
        if (i + 6 >= args.size()) break;
        MetroLayout::RoadTool tool;
        tool.road = static_cast<MetroLayout::Road>(std::atoi(args[i].c_str()));
        tool.way = static_cast<MetroLayout::Way>(std::atoi(args[i + 1].c_str()));
        tool.variation = std::atoi(args[i + 2].c_str());
        const auto at = [&](std::size_t k) { return Vec3{(std::stof(args[k]) + 0.5f) * cs, 0, (std::stof(args[k + 1]) + 0.5f) * cs}; };
        const auto plan = layout.planRoad(at(i + 3), at(i + 5), tool);
        std::printf("%s %s -> %s: %zu pieces, %zu removed%s%s\n", args[i].c_str(), args[i + 1].c_str(), args[i + 5].c_str(), plan.pieces.size(), plan.removed.size(),
                    plan.refusal.empty() ? "" : ", refused: ", plan.refusal.c_str());
        for (const auto& p : plan.pieces) {
            const auto [nx, nz] = MetroLayout::wayNodeOf(*p.def, p.rotation, p.x, p.z);
            std::printf("  %-28s node %3d,%3d corner %3d,%3d h %5d turn %d%s\n", p.def->name.c_str(), nx, nz, p.x, p.z, p.height, p.rotation, p.parent != MetroLayout::kNone ? " (part)" : "");
        }
        if (plan.refusal.empty()) layout.apply(plan);
        i += 7;
    }
    return 0;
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

int buildingList(const Vfs& vfs, const std::string& path) {
    const City city = City::load(vfs, path);
    struct Row { const ObjectDef* def; int count = 0; Vec3 at; };
    std::map<std::string, Row> rows;
    for (const Placement& p : city.placements) {
        if (!p.def || !p.def->places.any()) continue;
        Row& r = rows[p.def->name];
        if (!r.count) r = {p.def, 0, p.position};
        ++r.count;
    }
    std::vector<Row> sorted;
    for (const auto& [name, r] : rows) sorted.push_back(r);
    std::sort(sorted.begin(), sorted.end(), [](const Row& a, const Row& b) { return a.count > b.count; });
    const float cell = city.map.cellSize;
    std::printf("%-28s %4s %9s %22s %3s %7s %10s %10s  at\n", "building", "n", "lot m", "mesh x*y*z m", "fl", "area", "homes", "jobs");
    for (const Row& r : sorted) {
        Vec3 size{};
        float area = 0, ground = 0;
        const bool hall = RealisticCity::isHall(*r.def);
        try {
            if (vfs.exists(r.def->meshPath)) {
                const ObjectMesh mesh = ObjectMesh::parse(vfs.read(r.def->meshPath));
                size = mesh.boundsMax - mesh.boundsMin;
                area = RealisticCity::floorArea(mesh.mesh, hall);
                ground = RealisticCity::floorArea(mesh.mesh, true) / RealisticCity::kUsable;
            }
        } catch (const std::exception&) {}
        const Places real = RealisticCity::of(r.def->places, area);
        int h0 = 0, h1 = 0, j0 = 0, j1 = 0;
        for (std::size_t k = 0; k < kCitizenKinds; ++k) {
            h0 += r.def->places.homes[k]; h1 += real.homes[k];
            j0 += r.def->places.works[k]; j1 += real.works[k];
        }
        std::printf("%-28s %4d %4.0fx%-4.0f %6.1fx%5.1fx%6.1f %3.1f %7.0f %4d->%-5d %4d->%-5d %.0f,%.0f\n", r.def->name.substr(0, 28).c_str(), r.count,
                    static_cast<double>(r.def->width * cell), static_cast<double>(r.def->length * cell), static_cast<double>(size.x),
                    static_cast<double>(size.y), static_cast<double>(size.z), static_cast<double>(hall ? 1.0f : (ground > 0 ? area / RealisticCity::kUsable / ground : 0)),
                    static_cast<double>(area), h0, h1, j0, j1, static_cast<double>(r.at.x), static_cast<double>(r.at.z));
        std::printf("    %s%s  built %.0f m2  homes", r.def->category.c_str(), hall ? " (hall)" : "", static_cast<double>(ground));
        for (std::size_t k = 0; k < kCitizenKinds; ++k) std::printf(" %d", r.def->places.homes[k]);
        std::printf("  works");
        for (std::size_t k = 0; k < kCitizenKinds; ++k) std::printf(" %d", r.def->places.works[k]);
        std::printf("  visits");
        for (std::size_t v = 0; v < kVisitKinds; ++v) std::printf(" %d", r.def->places.visits[v]);
        std::printf("\n");
    }
    return 0;
}

/// A day of a city in realistic time, hour by hour.
int rhythm(const Vfs& vfs, const std::string& path, const std::string& date, int minutes, bool realisticCity) {
    int year = 1980, month = 1, day = 15;
    std::sscanf(date.c_str(), "%d-%d-%d", &year, &month, &day);
    City city = City::load(vfs, path);
    Simulation::Options options;
    if (realisticCity) {
        options.realisticCity = true;
        options.populationScale = RealisticCity::apply(city, vfs).populationScale();
    }
    Simulation sim(vfs, city, options);
    const long gameDay = ui::dayOfDate(year, month, day);
    const DayInfo info = dayInfo(gameDay, city.location.region);
    const char* kinds[] = {"working day", "Saturday", "Sunday", "holiday"};
    std::printf("%s, %04d-%02d-%02d: %s%s%s, a day lasting %d min; %zu citizens\n", path.c_str(), year, month, day, kinds[static_cast<int>(info.kind)],
                info.holiday.empty() ? "" : ", ", holidayName(info.holiday, "en").c_str(), minutes, sim.citizens().count());
    const float dayLength = static_cast<float>(minutes) * 60;
    const float secondsPerHour = dayLength / 24;
    float hour = 4;
    sim.citizens().setDate(gameDay, dayLength);
    sim.citizens().setClock(hour, info);
    std::printf("hour   cars  standing  on foot  waiting+aboard  set out by car / on foot / by line\n");
    const auto sum = [](const auto& a) { return std::accumulate(a.begin(), a.end(), std::size_t{0}); };
    for (int h = 0; h < 24; ++h) {
        sim.citizens().resetTrips();
        for (float t = 0; t < secondsPerHour; t += 1) {
            sim.citizens().setClock(hour, info);
            sim.update(1);
            hour += 1 / secondsPerHour;
            if (hour >= 24) hour -= 24;
        }
        const auto st = sim.traffic().stats();
        const auto ts = sim.transit().stats();
        const auto& trips = sim.citizens().trips();
        std::printf("%02d-%02d %5zu %9zu %8zu %15zu  %zu / %zu / %zu\n", (4 + h) % 24, (5 + h) % 24, st.cars, st.standing, sim.pedestrians().people().size(),
                    ts.waiting + ts.aboard, sum(trips.drive), sum(trips.walk), sum(trips.travel));
    }
    return 0;
}

void reportLines(const Simulation& sim);

/// The city's own trains and planes on each map: the engine's node lists,
/// then ten minutes of play with the models game.script gives in 1990.
int worldStudy(const Vfs& vfs, const std::vector<std::string>& maps) {
    for (const std::string& path : maps) {
        const City city = City::load(vfs, path);
        WorldVehicles world(vfs, city, 1);
        const auto unit = [&](const std::string& written) {
            WorldVehicles::Unit u;
            const bool reversed = written.starts_with("!");
            if (const ObjectDef* def = city.catalog.find(reversed ? written.substr(1) : written)) {
                if (def->frontOffset > 0) u.front = def->frontOffset;
                if (def->rearOffset > 0) u.rear = def->rearOffset;
                u.speed = def->speed;
                u.acceleration = def->acceleration;
            }
            u.reversed = reversed;
            return u;
        };
        const auto make = [&](std::initializer_list<const char*> names) {
            WorldVehicles::Composition c;
            for (const char* n : names) c.push_back(unit(n));
            return c;
        };
        world.setCompositions(WorldVehicles::Kind::PassengerTrain, {make({"eltrain-engine", "eltrain-carriage", "eltrain-carriage", "eltrain-carriage", "eltrain-carriage", "!eltrain-engine"})});
        world.setCompositions(WorldVehicles::Kind::CargoTrain, {make({"diesel-locomotive", "box-carriage", "box-carriage", "box-carriage", "box-carriage", "box-carriage"})});
        world.setCompositions(WorldVehicles::Kind::Airplane, {make({"aircraft-04"})});
        world.setCompositions(WorldVehicles::Kind::Boat, {make({"cargo-ship-01"}), make({"tug-01-a", "tug-01-b"})});
        world.setEnabled(true);
        const auto& l = world.lists();
        std::printf("%s\n  rail segments %zu: passenger %zu -> %zu, cargo %zu -> %zu\n  runways: landing %zu -> gates %zu, take-off gates %zu -> %zu\n  waterways: %zu -> %zu\n", path.c_str(),
                    world.network().segments().size(), l.passengerStarts.size(), l.passengerEnds.size(), l.cargoStarts.size(), l.cargoEnds.size(), l.runwayStarts.size(),
                    l.gateEnds.size(), l.gateStarts.size(), l.runwayEnds.size(), l.boatStarts.size(), l.boatEnds.size());
        std::size_t most = 0, planes = 0;
        for (int t = 0; t < 6000; ++t) {
            world.step(0.1f);
            most = std::max(most, world.vehicles().size());
            planes = std::max(planes, world.count(WorldVehicles::Kind::Airplane));
        }
        std::printf("  after 10 min: %zu on their way (most %zu, planes at most %zu)\n", world.vehicles().size(), most, planes);
        for (const auto& v : world.vehicles())
            std::printf("    %s, %zu units, route %.0f m, at %.0f m, %.1f m/s%s\n", v.kind == WorldVehicles::Kind::Boat ? "boat" : v.kind == WorldVehicles::Kind::Airplane ? "plane" : v.kind == WorldVehicles::Kind::CargoTrain ? "cargo" : "passenger",
                        v.units.size(), v.total, v.s, v.speed, v.phase == WorldVehicles::Phase::Waiting ? " (standing)" : "");
    }
    return 0;
}

int simulate(const Vfs& vfs, const std::string& path, int seconds, bool realistic) {
    City city = City::load(vfs, path);
    Simulation::Options options;
    if (realistic) {
        const RealisticCity::Result r = RealisticCity::apply(city, vfs);
        std::printf("Realistic city: %.0f homes -> %.0f, %.0f jobs -> %.0f\n", r.homesBefore, r.homesAfter, r.jobsBefore, r.jobsAfter);
        options.realisticCity = true;
        options.populationScale = r.populationScale();
    }
    const auto start = std::chrono::steady_clock::now();
    Simulation sim(vfs, city, options);
    std::printf("Ready in %.1f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    double busy = 0;
    std::printf("Lanes connected: %.2f %%\n%zu citizens, %zu of them drive, %zu on foot\n", sim.network().connectedShare() * 100, sim.citizens().count(),
                sim.citizens().drivers(), sim.pedestrians().people().size());
    for (int t = 0; t < seconds; ++t) {
        const auto before = std::chrono::steady_clock::now();
        sim.update(1);
        busy += std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
        if ((t + 1) % 30 && t + 1 != seconds) continue;
        std::printf("     %.1f ms of work a simulated second\n", busy * 1000 / (t + 1));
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

/// The simulation's share of each frame at 60 frames a second: what makes
/// the city stutter on screen.
int frames(const Vfs& vfs, const std::string& path, int seconds, bool realistic, double speed) {
    City city = City::load(vfs, path);
    Simulation::Options options;
    if (realistic) {
        options.realisticCity = true;
        options.populationScale = RealisticCity::apply(city, vfs).populationScale();
    }
    Simulation sim(vfs, city, options);
    double total = 0, worst = 0;
    int slow = 0, count = 0;
    std::size_t still = 0, seen = 0, waiting = 0;
    for (int f = 0; f < seconds * 60; ++f) {
        std::vector<Vec3> was;
        for (const auto& p : sim.pedestrians().people()) was.push_back(p.position);
        const auto before = std::chrono::steady_clock::now();
        sim.update(static_cast<float>(speed / 60));
        // Walkers who did not move this frame (the same people, by index, when none left).
        const auto& people = sim.pedestrians().people();
        if (people.size() == was.size())
            for (std::size_t i = 0; i < people.size(); ++i) {
                ++seen;
                still += length(people[i].position - was[i]) < 1e-4f;
                waiting += people[i].waited > 0;
            }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count();
        total += ms;
        worst = std::max(worst, ms);
        slow += ms > 16;
        ++count;
        if ((f + 1) % 600) continue;
        // A fingerprint of where everyone is: two builds that simulate alike print the same.
        std::uint32_t state = 2166136261u;
        const auto mix = [&](float v) { state = (state ^ std::bit_cast<std::uint32_t>(v)) * 16777619u; };
        for (const auto& c : sim.traffic().cars()) mix(static_cast<float>(c.path[c.at])), mix(c.s), mix(c.speed);
        for (const auto& p : people) mix(p.position.x), mix(p.position.z);
        std::printf("%4d s  %.2f ms a frame, worst %.1f ms, %d frames over 16 ms; %zu cars, %zu on foot, %.1f %% of them still, %.1f %% at the kerb; state %08x\n", (f + 1) / 60,
                    total / count, worst, slow, sim.traffic().stats().cars, people.size(), seen ? 100.0 * static_cast<double>(still) / static_cast<double>(seen) : 0.0,
                    seen ? 100.0 * static_cast<double>(waiting) / static_cast<double>(seen) : 0.0, state);
        total = worst = 0;
        slow = count = 0;
        still = seen = waiting = 0;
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
            const Timeline::Report r = t.apply(map, t.savedDay + 1, until, timelineRules(catalog, vfs));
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

/// Compare what OpenCiM makes of BASE and its timeline with VANILLA, a map the
/// original game saved later from the same city (a scenario's map): the items
/// each has that the other has not, by kind, and the ground.
int timelineCheck(const Vfs& vfs, const std::string& base, const std::string& vanilla, int detail) {
    const Timeline mine = Timeline::parse(vfs.read(stripExtension(base) + ".timeline"));
    const Timeline theirs = Timeline::parse(vfs.read(stripExtension(vanilla) + ".timeline"));
    // As a game starts there: the timeline, then the roads mended (City::load).
    const City city = City::load(vfs, base, theirs.savedDay);
    const GridMap& map = city.map;
    const GridMap want = GridMap::parse(vfs.read(vanilla));
    const ObjectCatalog& catalog = city.catalog;
    std::printf("%s days %u to %u\n", base.c_str(), mine.savedDay + 1, theirs.savedDay);
    using Key = std::tuple<std::string, int, int, int, int>;
    const auto keys = [](const GridMap& m) {
        std::map<Key, int> k;
        for (const GridMap::Item& i : m.items) ++k[{m.names[i.name], i.x, i.z, i.height, i.rotation & 3}];
        return k;
    };
    if (detail < 0) { // every item of both, for study: side name x z height rotation flags type w l
        for (const auto* m : {&map, &want})
            for (const GridMap::Item& i : m->items) {
                const ObjectDef* d = catalog.find(m->names[i.name]);
                std::printf("%c\t%s\t%d\t%d\t%d\t%d\t%u\t%s\t%d\t%d\t%d\n", m == &map ? 'O' : 'V', m->names[i.name].c_str(), i.x, i.z, i.height, i.rotation & 3,
                            i.flags, d ? d->type.c_str() : "?", d ? d->gridWidth : 1, d ? d->gridLength : 1, d && d->optional);
            }
        if (map.width == want.width && map.depth == want.depth)
            for (std::size_t c = 0; c < map.cells.size(); ++c)
                if (map.cells[c].height != want.cells[c].height || map.cells[c].attributes != want.cells[c].attributes)
                    std::printf("C\t%zu\t%zu\t%d\t%d\t%x\t%x\n", c % map.width, c / map.width, map.cells[c].height, want.cells[c].height, map.cells[c].attributes,
                                want.cells[c].attributes);
        return 0;
    }
    const auto a = keys(map), b = keys(want);
    std::map<std::string, std::pair<int, int>> byKind; // kind: (OpenCiM only, vanilla only)
    std::vector<std::string> lines;
    const auto kind = [&](const std::string& name) {
        const ObjectDef* d = catalog.find(name);
        if (!d) return std::string("?");
        return d->type + (d->optional ? " (optional)" : "");
    };
    const auto note = [&](const Key& k, int n, bool ours) {
        auto& [o, v] = byKind[kind(std::get<0>(k))];
        (ours ? o : v) += n;
        if (static_cast<int>(lines.size()) < detail)
            lines.push_back(std::string(ours ? "  OpenCiM only: " : "  vanilla only: ") + std::get<0>(k) + " " + std::to_string(std::get<1>(k)) + "," +
                            std::to_string(std::get<2>(k)) + " h" + std::to_string(std::get<3>(k)) + " r" + std::to_string(std::get<4>(k)) + " x" +
                            std::to_string(n));
    };
    for (const auto& [k, n] : a) {
        const auto it = b.find(k);
        const int other = it == b.end() ? 0 : it->second;
        if (n > other) note(k, n - other, true);
    }
    for (const auto& [k, n] : b) {
        const auto it = a.find(k);
        const int other = it == a.end() ? 0 : it->second;
        if (n > other) note(k, n - other, false);
    }
    std::printf("  %zu items here, %zu in %s\n", map.items.size(), want.items.size(), vanilla.c_str());
    for (const auto& [k, n] : byKind) std::printf("  %-40s OpenCiM only %6d, vanilla only %6d\n", k.c_str(), n.first, n.second);
    if (map.width == want.width && map.depth == want.depth) {
        std::size_t height = 0, cover = 0, surface = 0;
        for (std::size_t i = 0; i < map.cells.size(); ++i) {
            height += map.cells[i].height != want.cells[i].height;
            cover += map.cells[i].coverMask() != want.cells[i].coverMask();
            surface += (map.cells[i].attributes & 0x3f) != (want.cells[i].attributes & 0x3f);
        }
        std::printf("  cells: %zu heights, %zu covers, %zu surfaces differ\n", height, cover, surface);
    }
    for (const std::string& l : lines) std::puts(l.c_str());
    return 0;
}

/// The city growing day after day during a game (Simulation::applyTimeline)
/// against the same city loaded on the last day (City::load): what differs.
int timelineGame(const Vfs& vfs, const std::string& base, std::uint32_t from, std::uint32_t to, bool list) {
    const Timeline timeline = Timeline::parse(vfs.read(stripExtension(base) + ".timeline"));
    City city = City::load(vfs, base, from);
    Simulation sim(vfs, city, Simulation::Options{1, 0, false});
    Simulation::TimelineReport total;
    const auto t0 = std::chrono::steady_clock::now();
    for (std::uint32_t day = from + 1; day <= to; ++day) {
        if (!timeline.changes(day, day)) continue;
        const auto r = sim.applyTimeline(timeline, day, &city);
        sim.settleGround(city);
        total.added += r.added, total.removed += r.removed, total.strokes += r.strokes, total.leftOut += r.leftOut, total.missing += r.missing;
        total.valued += r.valued, total.skipped += r.skipped;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%s days %u to %u during a game: %zu added, %zu removed, %zu strokes, %zu values, %zu left out, %zu not found, %zu skipped, %.1f s\n",
                base.c_str(), from + 1, to, total.added, total.removed, total.strokes, total.valued, total.leftOut, total.missing, total.skipped, seconds);
    const GridMap played = sim.saveMap();
    const City loaded = City::load(vfs, base, to);
    using Key = std::tuple<std::string, int, int, int, int>;
    const auto keys = [](const GridMap& m) {
        std::map<Key, int> k;
        for (const GridMap::Item& i : m.items) ++k[{m.names[i.name], i.x, i.z, i.height, i.rotation & 3}];
        return k;
    };
    const auto a = keys(played), b = keys(loaded.map);
    std::map<std::string, std::pair<int, int>> byKind;
    std::vector<std::string> lines;
    const auto kind = [&](const std::string& name) {
        const ObjectDef* d = city.catalog.find(name);
        return d ? d->type + (d->optional ? " (optional)" : "") : std::string("?");
    };
    for (const auto& [k, n] : a)
        if (const int o = b.contains(k) ? b.at(k) : 0; n > o) {
            byKind[kind(std::get<0>(k))].first += n - o;
            if (list) lines.push_back("  game only: " + std::get<0>(k) + " " + std::to_string(std::get<1>(k)) + "," + std::to_string(std::get<2>(k)) + " h" + std::to_string(std::get<3>(k)));
        }
    for (const auto& [k, n] : b)
        if (const int o = a.contains(k) ? a.at(k) : 0; n > o) {
            byKind[kind(std::get<0>(k))].second += n - o;
            if (list) lines.push_back("  load only: " + std::get<0>(k) + " " + std::to_string(std::get<1>(k)) + "," + std::to_string(std::get<2>(k)) + " h" + std::to_string(std::get<3>(k)));
        }
    for (const auto& [k, n] : byKind) std::printf("  %-40s game only %6d, load only %6d\n", k.c_str(), n.first, n.second);
    std::size_t height = 0, attributes = 0;
    for (std::size_t i = 0; i < city.map.cells.size() && i < loaded.map.cells.size(); ++i) {
        height += city.map.cells[i].height != loaded.map.cells[i].height;
        attributes += (city.map.cells[i].attributes & 0x303f) != (loaded.map.cells[i].attributes & 0x303f);
    }
    std::printf("  cells: %zu heights, %zu ground attributes differ\n", height, attributes);
    for (const std::string& l : lines) std::puts(l.c_str());
    return 0;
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
    vfs.mountGame(game->dataDir, contentDir());
    if (command == "window-audit") {
        std::size_t checked = 0, affected = 0, failures = 0;
        std::set<std::string> atlases;
        for (const auto& [key, file] : vfs.files()) {
            if (key.ends_with("_s.dds")) atlases.insert(key);
            if (!key.ends_with(".material")) continue;
            const auto material = Material::parse(vfs.read(file.path));
            if (material.specular.empty()) continue;
            const auto slash = file.path.rfind('/');
            const auto texture = Vfs::normalise(file.path.substr(0, slash + 1) + material.specular);
            if (vfs.exists(texture)) atlases.insert(texture);
        }
        for (const auto& path : atlases) {
            try {
                const auto image = DdsImage::parse(vfs.read(path));
                std::size_t level = 0;
                while (level + 1 < image.levels.size() && std::max(image.levels[level].width, image.levels[level].height) > 512) ++level;
                const auto mask = buildingWindowCandidates(image.toRgba(level), image.levels[level].width, image.levels[level].height);
                ++checked;
                if (mask.grains) {
                    ++affected;
                    std::printf("grain fallback: %s\n", path.c_str());
                }
                for (std::size_t i = 0; i < mask.crisp.size(); ++i)
                    if (mask.crisp[i] && (!mask.coverage[i] || mask.attenuatesDiffuse(i))) throw std::runtime_error("authored glazing lost");
            } catch (const std::exception& e) {
                ++failures;
                std::printf("FAIL %s: %s\n", path.c_str(), e.what());
            }
        }
        std::printf("%zu atlases checked, %zu grain fallbacks, %zu failures\n", checked, affected, failures);
        return failures ? 1 : 0;
    }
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
    if (command == "simulate" && args.size() > 1)
        return simulate(vfs, args[1], args.size() > 2 ? std::atoi(args[2].c_str()) : 60, args.size() > 3 && args[3] == "realistic");
    if (command == "frames" && args.size() > 1)
    {
        bool realistic = false;
        double speed = 1;
        for (std::size_t i = 3; i < args.size(); ++i) {
            if (args[i] == "realistic") realistic = true;
            else if (args[i].starts_with("x")) speed = std::max(0.1, std::atof(args[i].c_str() + 1));
        }
        return frames(vfs, args[1], args.size() > 2 ? std::atoi(args[2].c_str()) : 60, realistic, speed);
    }
    if (command == "line" && args.size() > 4) return buildLine(vfs, args);
    if (command == "timeline") return timeline(vfs, args.size() > 1 ? args[1] : std::string(), args.size() > 2 ? std::atoi(args[2].c_str()) : 2020);
    if (command == "timeline-game" && args.size() > 3)
        return timelineGame(vfs, args[1], static_cast<std::uint32_t>(std::stoul(args[2])), static_cast<std::uint32_t>(std::stoul(args[3])),
                            args.size() > 4 && args[4] == "list");
    if (command == "timeline-check" && args.size() > 2)
        return timelineCheck(vfs, args[1], args[2], args.size() > 3 ? std::atoi(args[3].c_str()) : 0);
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
    if (command == "vehicles") return vehicleList(vfs, args[1]);
    if (command == "buildings") return buildingList(vfs, args[1]);
    if (command == "rhythm")
        return rhythm(vfs, args[1], args.size() > 2 ? args[2] : "1980-01-15", args.size() > 3 ? std::atoi(args[3].c_str()) : 24,
                      args.size() > 4 && args[4] == "realistic");
    if (command == "roadplan" && args.size() > 7) return roadPlan(vfs, {args.begin() + 1, args.end()});
    if (command == "roads" && args.size() > 1) return roadStudy(vfs, {args.begin() + 1, args.end()});
    if (command == "rails" && args.size() > 1) return railStudy(vfs, {args.begin() + 1, args.end()});
    if (command == "jobs" && args.size() > 1) return jobStudy(vfs, {args.begin() + 1, args.end()});
    if (command == "walks" && args.size() > 1) return walkStudy(vfs, {args.begin() + 1, args.end()});
    if (command == "world" && args.size() > 1) return worldStudy(vfs, {args.begin() + 1, args.end()});
    if (command == "metro" && args.size() > 1) return metroStudy(vfs, {args.begin() + 1, args.end()});
    if (command == "stations" && args.size() > 1) return stationStudy(vfs, {args.begin() + 1, args.end()});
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
