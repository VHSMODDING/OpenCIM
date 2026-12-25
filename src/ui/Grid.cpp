// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Grid.h"

#include "core/Log.h"
#include "formats/Bmp.h"
#include "game/TramRoads.h"
#include "game/VehicleCapacity.h"
#include "game/RealisticCity.h"
#include "game/Weather.h"
#include "core/Text.h"
#include "render/Camera.h"
#include "sim/MapPicture.h"
#include "ui/UiEngine.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace ocim::ui {

namespace {

using script::Interpreter;
using Args = std::vector<Value>;

const Value& arg(const Args& a, std::size_t i) {
    static const Value none;
    return i < a.size() ? a[i] : none;
}

Value count(std::size_t n) { return Value(static_cast<std::int64_t>(n)); }
Value object(const std::shared_ptr<script::Object>& o) { return Value(o); }

} // namespace

Grid::Grid(UiEngine& engine) : Stub(engine, "grid") {
    link_ = std::make_shared<GridLink>(this);
    citizens_ = std::make_shared<GridCitizens>(engine, *this);
    world_ = std::make_shared<GridWorldVehicles>(engine, *this);
    lines_ = std::make_shared<GridLines>(engine, link_);
}

Grid::~Grid() { link_->grid = nullptr; }

Value Grid::get(Interpreter& in, const std::string& name) {
    if (name == "width") return Value(static_cast<std::int64_t>(width_));
    if (name == "length") return Value(static_cast<std::int64_t>(length_));
    if (name == "citizens") return object(citizens_);
    if (name == "vehicles") return object(world_);
    if (name == "lines") return object(lines_);
    if (name == "timeSpeed") return Value(timeSpeed_);
    if (name == "hasSavedSchedules") return Value(city_ && !city_->map.citizenSchedules.empty());
    if (name == "disableEvents") return Value(disableEvents_);
    if (name == "realisticTime") return Value(realisticTime_);
    if (name == "holiday") {
        if (!realisticTime_ || day_.holiday.empty()) return Value(std::string());
        return Value(holidayName(day_.holiday, in.evaluate("return MAIN.$language;", "opencim#language", nullptr).toString()));
    }
    return Stub::get(in, name);
}

void Grid::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "width" || name == "length" || name == "citizens" || name == "vehicles" || name == "lines") return; // read only
    if (name == "timeSpeed") {
        timeSpeed_ = std::max(0.0, value.toFloat());
        return;
    }
    if (name == "disableEvents") {
        disableEvents_ = value.truthy();
        if (sim_) sim_->setPaying(!disableEvents_);
        if (sim_) sim_->setFires(!disableEvents_);
        if (sim_) sim_->setAccidents(!disableEvents_);
        return;
    }
    if (name == "startFire") {
        // The engine's flag: the next building it looks at catches fire, and
        // the flag goes down again (FUN_100c48c0).
        if (value.truthy() && sim_) sim_->startFire();
        return;
    }
    Stub::set(in, name, value);
}

bool Grid::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "loadFromFile") {
        const std::string path = arg(a, 0).toString();
        std::string file = toLower(path);
        if (file.starts_with("/")) file.erase(0, 1);
        if (file.starts_with("memory/")) {
            // A map the scripts keep in memory: the editor's memory/base.grid
            // (timebar.script, saveMapData in main.script), with the objects
            // of the city there now.
            result = Value(false);
            const auto bytes = engine.readFile(file);
            if (!bytes || !city_) {
                log::warning("grid: cannot open " + path);
                return true;
            }
            try {
                GridMap map = GridMap::parse(ByteView(reinterpret_cast<const std::uint8_t*>(bytes->data()), bytes->size()));
                auto city = std::make_unique<City>(City::fromMap(engine.vfs(), std::move(map), city_->catalog, city_->path));
                city->day = city_->day;
                result = Value(load(in, path, std::nullopt, std::move(city)));
            } catch (const std::exception& e) {
                log::error("grid: " + path + ": " + e.what());
            }
            return true;
        }
        result = Value(load(in, path));
        return true;
    }
    if (name == "setSize") {
        // An empty map of that many cells (the editor's new map, level.script),
        // with the objects of the location chosen in the map settings.
        result = Value();
        const auto cells = [&](std::size_t i) { return static_cast<std::uint32_t>(std::clamp<std::int64_t>(arg(a, i).toInt(), 16, 2048)); };
        std::string location;
        try {
            location = in.evaluate("return MAIN.$gridLocation : \"\";", "opencim#location", nullptr).toString();
        } catch (const std::exception&) {
        }
        try {
            auto city = std::make_unique<City>(City::empty(engine.vfs(), cells(0), cells(1), location));
            load(in, "", std::nullopt, std::move(city));
        } catch (const std::exception& e) {
            log::error("grid: new map: " + std::string(e.what()));
        }
        width_ = static_cast<int>(cells(0));
        length_ = static_cast<int>(cells(1));
        return true;
    }
    if (name == "loadGridObject") {
        // A type of object the map may use (trees, props, buildings,
        // vehicles); the scripts keep and set its members (displayName...).
        const std::string type = arg(a, 0).toString();
        auto& t = types_[type];
        t.model = arg(a, 1).toString();
        t.lod = arg(a, 2).toString();
        if (!t.object) {
            t.object = std::make_shared<GridType>(engine, type);
            t.object->visible = true;
            t.object->props["idName"] = Value(type);
        }
        if (const auto g = std::dynamic_pointer_cast<GridType>(t.object)) g->model = t.model;
        describe(in, t.object, t.model, t.lod, a);
        result = object(t.object);
        return true;
    }
    if (name == "getGridObject") {
        // Null for a type nobody loaded: the addons test with it whether
        // their vehicles or landmarks belong to this city.
        const auto it = types_.find(arg(a, 0).toString());
        result = it != types_.end() && it->second.object ? object(it->second.object) : Value();
        return true;
    }
    if (name == "locationBuildings") {
        // OpenCiM: the buildings of every location for the building menu,
        // each [location, category, name, model, w, l, targetW, targetL, foreign].
        auto list = std::make_shared<script::List>();
        if (city_)
            for (const LocationBuilding& b : city_->catalog.locationBuildings()) {
                auto entry = std::make_shared<script::List>();
                for (const std::string& text : {b.location, b.category, b.name, b.model}) entry->items.emplace_back(text);
                for (const int n : {b.width, b.length, b.targetWidth, b.targetLength}) entry->items.emplace_back(static_cast<std::int64_t>(n));
                entry->items.emplace_back(b.foreign);
                list->items.emplace_back(Value(entry));
            }
        result = Value(list);
        return true;
    }
    if (name == "findNames") {
        auto list = std::make_shared<script::List>();
        for (const std::string& n : findNames(toMap(vectorOf(arg(a, 0))), arg(a, 1).truthy())) list->items.emplace_back(n);
        result = Value(list);
        return true;
    }
    if (name == "findItem" || name == "getRandomItem") {
        result = Value();
        if (!city_ || !sim_) return true;
        const bool random = name == "getRandomItem";
        if (std::dynamic_pointer_cast<Bag>(arg(a, 0).object())) {
            // FUN_100b9e80, FUN_100b6060: an object of that type, the first one
            // or one drawn at random.
            const std::string type = typeName(arg(a, 0));
            std::vector<Simulation::Thing> found;
            for (const Placement& p : city_->placements)
                if (p.def->name == type && sim_->standing(p.item)) {
                    found.push_back(p.item);
                    if (!random) break;
                }
            if (found.empty() || random)
                for (const Simulation::Thing t : sim_->builtThings())
                    if (const auto p = sim_->standing(t); p && p->def->name == type) found.push_back(t);
            if (found.empty()) return true;
            // The engine draws a cell of its object grid at random and takes the first
            // object of the type there; here each object has the same chance (*assumed*).
            draw_ = draw_ * 214013u + 2531011u;
            const auto t = found[random ? ((draw_ >> 16) & 0x7FFF) % found.size() : 0];
            if (const auto o = thing(t)) result = object(o);
            return true;
        }
        if (random) {
            // getRandomItem(GRID_VISIT_*, GRID_CITIZEN_*, min, max): a building whose
            // homes, jobs or visitors for that kind are within the range.
            const auto group = arg(a, 0).toInt(), kind = arg(a, 1).toInt();
            const auto low = arg(a, 2).toInt(), high = arg(a, 3).toInt();
            std::vector<std::uint32_t> found;
            for (std::size_t i = 0; i < city_->placements.size(); ++i) {
                const Placement& p = city_->placements[i];
                if (p.def->type != "GRID_ITEM_BUILDING" || !sim_->standing(p.item) || kind < 0 || kind >= static_cast<std::int64_t>(kCitizenKinds)) continue;
                const Places& places = p.def->places;
                std::int64_t n = 0;
                if (group == 1) n = places.homes[static_cast<std::size_t>(kind)];
                else if (group == 2) n = places.works[static_cast<std::size_t>(kind)];
                else if (places.barred >> kind & 1) continue;
                else if (group >= 3 && group <= 5) n = places.visitors(static_cast<Visit>(group - 2)); // shopping, leisure, government
                else continue;
                if (n >= low && n <= high) found.push_back(static_cast<std::uint32_t>(i));
            }
            if (found.empty()) return true;
            draw_ = draw_ * 214013u + 2531011u;
            result = object(building(found[((draw_ >> 16) & 0x7FFF) % found.size()]));
            return true;
        }
        // FUN_100b9e80: the object with that label, such as a street name or a
        // "$marker" of the scenarios; with a position, the one within 1 m of it.
        const std::string label = arg(a, 0).toString();
        const GridMap& map = city_->map;
        if (map.labels.size() != map.items.size()) return true;
        const bool near = a.size() > 1;
        const Vec3 at = near ? toMap(vectorOf(arg(a, 1))) : Vec3{};
        // The labels the timeline gave during the game come instead of the map's.
        const auto& given = sim_->timelineLabels();
        const auto found = [&](Simulation::Thing t, const Placement& p) {
            if (near && length(p.position - at) >= 1.0f) return false;
            if (p.def->type == "GRID_ITEM_MARKER") {
                // Markers of the editor carry places of the scenarios; nothing shows them.
                auto& marker = markers_[t];
                if (!marker) marker = std::make_shared<GridPiece>(engine, link_, p, Simulation::kNothing);
                result = object(marker);
                return true;
            }
            if (!sim_->standing(t)) return false;
            if (const auto o = thing(t)) result = object(o);
            return true;
        };
        for (std::uint32_t i = 0; i < map.items.size(); ++i) {
            const auto g = given.find(i);
            if ((g != given.end() ? g->second : map.labels[i]) != label || sim_->gone(i)) continue;
            const ObjectDef* def = city_->catalog.find(map.names[map.items[i].name]);
            if (def && found(i, placeItem(map.items[i], *def, map.cellSize))) return true;
        }
        for (auto g = given.lower_bound(Simulation::kBuiltThing); g != given.end(); ++g)
            if (g->second == label)
                if (const auto p = sim_->laidPlace(g->first); p && found(g->first, *p)) return true;
        return true;
    }
    if (name == "getAreaY") {
        // Ground height around a point given in metres from the middle of
        // the map (ui.script places the camera with it).
        double y = 0;
        if (city_) {
            const double halfW = city_->map.width * city_->map.cellSize * 0.5, halfL = city_->map.depth * city_->map.cellSize * 0.5;
            y = city_->groundHeight(static_cast<float>(arg(a, 0).toFloat() + halfW), static_cast<float>(arg(a, 1).toFloat() + halfL));
        }
        result = Value(y);
        return true;
    }
    if (name == "getAreaType") {
        // What surrounds a point (metres from the middle of the map) within
        // a radius: 0 town, 1 countryside, 2 water, 3 industry, 4 harbour,
        // the order of ambience.script's sounds. OpenCiM's own measure of
        // the blocks around (the engine's rule is not known).
        std::int64_t kind = 1;
        if (city_ && sim_) {
            const float halfW = city_->map.width * city_->map.cellSize * 0.5f, halfL = city_->map.depth * city_->map.cellSize * 0.5f;
            const Vec3 at{static_cast<float>(arg(a, 0).toFloat()) + halfW, 0, static_cast<float>(arg(a, 1).toFloat()) + halfL};
            kind = static_cast<std::int64_t>(sim_->surroundings(at, static_cast<float>(arg(a, 2).toFloat())));
        }
        result = Value(kind);
        return true;
    }
    if (name == "getAverageY") {
        // Mean ground height over w x l cells from (x, z), in cells as the
        // object scripts count them; in metres.
        const double x = arg(a, 0).toFloat(), z = arg(a, 1).toFloat();
        const double w = std::max<double>(1, a.size() > 2 ? a[2].toFloat() : 1), l = std::max<double>(1, a.size() > 3 ? a[3].toFloat() : 1);
        double sum = 0;
        int n = 0;
        if (city_) {
            const float cell = city_->map.cellSize;
            for (int i = 0; i <= static_cast<int>(w); ++i)
                for (int j = 0; j <= static_cast<int>(l); ++j, ++n)
                    sum += city_->groundHeight(static_cast<float>((x + i) * cell), static_cast<float>((z + j) * cell));
        }
        result = Value(n ? sum / n : 0.0);
        return true;
    }
    if (name == "renderMap") {
        // renderMap(texture, width, height, mode): the engine draws the map
        // from above into the texture, 256 x 256 pixels whatever the size asked.
        if (const auto t = std::dynamic_pointer_cast<TextureRef>(arg(a, 0).object()); t && city_ && sim_) {
            t->pixels = mappicture::draw(*city_, *sim_, static_cast<std::uint32_t>(arg(a, 3).toInt()));
            t->width = t->height = mappicture::kSize;
            if (!t->path.starts_with("pixels:")) {
                static int serial = 0;
                t->path = "pixels:" + std::to_string(++serial);
            }
            ++t->revision;
        }
        result = Value();
        return true;
    }
    if (name == "saveToFile") {
        result = Value(false);
        if (!sim_ || !city_) return true;
        try {
            sim_->settleGround(*city_);
            const Bytes data = sim_->saveMap().write();
            result = Value(engine.writeFile(arg(a, 0).toString(), std::string(data.begin(), data.end()), false));
        } catch (const std::exception& e) {
            log::error("grid: cannot save " + arg(a, 0).toString() + ": " + e.what());
        }
        return true;
    }
    return Stub::call(in, name, a, result);
}

void Grid::describe(Interpreter& in, const std::shared_ptr<Stub>& type, const std::string& model, const std::string& source, const Args& a) {
    const auto scriptOf = [](std::string mesh) {
        if (mesh.starts_with("/")) mesh.erase(0, 1);
        return mesh.substr(0, mesh.rfind('.')) + ".script";
    };
    std::string path = scriptOf(model);
    bool turned = false;
    if (!engine.vfs().exists(path) && !source.empty()) {
        // The diagonal form the engine makes from the straight one.
        path = scriptOf(source);
        turned = !engine.vfs().exists(model.starts_with("/") ? model.substr(1) : model);
    }
    if (!engine.vfs().exists(path)) return;
    in.load("/" + path, type);
    if (!turned) return;
    const auto scale = [&](const char* size, std::size_t i) {
        const double n = type->props[size].toFloat();
        const double steps = a.size() > i ? n * a[i].toFloat() / 1.414213562373095 : n / 1.414213562373095;
        type->props[size] = Value(std::max<std::int64_t>(1, static_cast<std::int64_t>(steps + 0.5)));
    };
    scale("width", 3);
    scale("length", 4);
}

Value GridType::get(Interpreter& in, const std::string& name) {
    if (!props.contains(name)) {
        // What a script does not set has the value the engine's constructor
        // gives it (FUN_100f04e0): width, height and length 1, offsets 1.5,
        // anchors 2. The shop's camera (objectlist/renderer.script) stands
        // back by width + length + height, so a vehicle, which never sets its
        // width and height, would fill its picture with zeros.
        for (const char* one : {"width", "height", "length"})
            if (name == one) return Value(std::int64_t{1});
        if (name == "frontOffset" || name == "rearOffset") return Value(1.5);
        if (name == "frontAnchor" || name == "rearAnchor") return Value(2.0);
        for (const char* whole : {"negHeight", "flags", "connections", "diagonals", "type", "variation", "offsetx", "offsetz", "capacity"})
            if (name == whole) return Value(std::int64_t{0});
        for (const char* real : {"acceleration", "braking", "turning", "speed"})
            if (name == real) return Value(0.0);
        if (name == "displayName") return Value(std::string());
        if (name == "colorMap") return Value();
        // The script it runs, next to its mesh: mods print it while loading.
        if (name == "scriptFilename") {
            const std::string mesh = model.starts_with("/") ? model.substr(1) : model;
            return Value(mesh.empty() ? std::string() : stripExtension(mesh) + ".script");
        }
    }
    return Stub::get(in, name);
}

bool GridType::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    const auto at = static_cast<std::size_t>(std::max<std::int64_t>(0, arg(a, 0).toInt()));
    const auto places = [&](auto& list, const char* add, const char* get) {
        if (name != add && name != get) return false;
        if (name == add && at < list.size()) list[at] += arg(a, 1).toInt();
        result = name == get ? Value(at < list.size() ? list[at] : std::int64_t{0}) : Value();
        return true;
    };
    if (name == "colorize") {
        color = static_cast<std::uint32_t>(arg(a, 0).toInt());
        result = Value();
        return true;
    }
    if (name == "addVisitPlaces" && at == 8) { // GRID_VISIT_EMERGENCY: injuries, fire and police (FUN_100e8500)
        for (std::size_t v = 9; v <= 11; ++v) visits_[v] += arg(a, 1).toInt();
        result = Value();
        return true;
    }
    return places(homes_, "addHomePlaces", "getHomePlaces") || places(works_, "addWorkPlaces", "getWorkPlaces") ||
           places(visits_, "addVisitPlaces", "getVisitPlaces") || Stub::call(in, name, a, result);
}

bool sceneShot(UiEngine& engine, const Viewport& viewport, UiEngine::SceneShot& shot) {
    const auto target = viewport.effect.lock();
    const auto scene = std::dynamic_pointer_cast<Module>(viewport.scene.object());
    const auto eye = std::dynamic_pointer_cast<SceneObject>(viewport.camera.object());
    if (!target || !scene || !eye || target->texture->target) return false;
    shot.texture = target->texture;
    const auto clean = [](std::string mesh) {
        while (!mesh.empty() && mesh.front() == '/') mesh.erase(0, 1);
        return mesh;
    };
    const auto yawOf = [](const Value& v) {
        const auto q = std::dynamic_pointer_cast<Quat>(v.object());
        return q ? 2.0f * std::atan2(q->y, q->w) : 0.0f; // turned about the vertical only
    };
    for (const auto& child : scene->children) {
        if (child->destroyed || !child->visible) continue;
        UiEngine::SceneShot::Model m;
        if (const auto o = std::dynamic_pointer_cast<SceneObject>(child)) {
            if (o == eye || o->mesh.empty()) continue;
            m.mesh = o->mesh;
            m.position = o->position;
            m.yaw = 2.0f * std::atan2(o->orientation.y, o->orientation.w);
            m.color = o->color;
        } else if (const auto t = std::dynamic_pointer_cast<GridType>(child)) {
            if (t->model.empty()) continue;
            m.mesh = clean(t->model);
            const auto it = t->props.find("orientation");
            m.yaw = it == t->props.end() ? 0.0f : yawOf(it->second);
            if (const auto p = t->props.find("position"); p != t->props.end()) m.position = vectorOf(p->second);
            m.color = t->color;
        } else {
            continue;
        }
        if (!engine.vfs().exists(m.mesh)) continue;
        shot.models.push_back(std::move(m));
    }
    if (shot.models.empty()) return false;
    // The camera as the scripts turn it, quat(tilt, X) * quat(direction, Y),
    // at `offset` from its position (see cameraView).
    const auto prop = [&](const char* name) -> Value {
        const auto it = eye->props.find(name);
        return it == eye->props.end() ? Value() : it->second;
    };
    shot.target = eye->position;
    if (const auto off = std::dynamic_pointer_cast<Vector>(prop("offset").object())) shot.distance = std::max(0.01f, length(off->v));
    const Quat& q = eye->orientation;
    shot.tilt = 2.0f * std::atan2(q.x, q.w);
    shot.direction = 2.0f * std::atan2(q.y, q.w);
    if (shot.tilt > kPi) shot.tilt -= 2 * kPi;
    if (shot.tilt < -kPi) shot.tilt += 2 * kPi;
    if (shot.tilt < 0) {
        shot.tilt = -shot.tilt;
        shot.direction += kPi;
    }
    shot.fovDegrees = eye->fov;
    shot.farPlane = viewport.props.contains("maxDistance") ? static_cast<float>(viewport.props.at("maxDistance").toFloat()) : eye->maxDistance;
    return true;
}

bool Grid::timelineTo(Interpreter& in, std::uint32_t day) {
    if (!city_ || ran_ || path_.empty() || day <= city_->day || !engine.vfs().exists(path_.starts_with("/") ? path_.substr(1) : path_)) return false;
    const std::string path = path_;
    return load(in, path, day);
}

bool Grid::applyToMap(Interpreter& in, const Timeline& timeline, std::uint32_t from, std::uint32_t to) {
    if (!sim_ || !city_ || !timeline.changes(from, to)) return false;
    sim_->settleGround(*city_);
    GridMap map = sim_->saveMap();
    const Timeline::Report report = timeline.apply(map, from, to, timelineRules(city_->catalog, engine.vfs()));
    log::info("timeline: days " + std::to_string(from) + " to " + std::to_string(to) + " on the map, " + std::to_string(report.added) + " added, " +
              std::to_string(report.removed) + " removed, " + std::to_string(report.strokes) + " strokes, " + std::to_string(report.missing) + " not found");
    auto city = std::make_unique<City>(City::fromMap(engine.vfs(), std::move(map), city_->catalog, city_->path));
    city->day = city_->day;
    const std::string path = path_;
    return load(in, path, std::nullopt, std::move(city));
}

Value Grid::applyTimeline(Interpreter& in, const Timeline& timeline, std::uint32_t to, std::uint32_t ahead) {
    if (!sim_ || !city_) return Value::undefined();
    const auto report = sim_->applyTimeline(timeline, to, city_.get());
    if (report.added || report.removed || report.labelled || report.strokes)
        log::info("timeline: day " + std::to_string(to) + ", " + std::to_string(report.added) + " added, " + std::to_string(report.removed) + " removed, " +
                  std::to_string(report.labelled) + " labels, " + std::to_string(report.strokes) + " strokes, " + std::to_string(report.missing) +
                  " not found, " + std::to_string(report.skipped) + " skipped, " + std::to_string(report.leftOut) + " left out");
    for (const std::uint32_t site : report.droppedStops) in.fire(shared_from_this(), "forcedDemolish", Value(), {object(stop(site))});
    if (!ahead) return Value::undefined();
    const auto site = sim_->timelineConflict(timeline, to + 1, to + ahead);
    if (!site) return Value::undefined();
    return makeVector(toScript(sim_->transit().sites()[*site].position));
}

bool Grid::load(Interpreter& in, const std::string& path, std::optional<std::uint32_t> day, std::unique_ptr<City> made) {
    const std::string file = path.starts_with("/") ? path.substr(1) : path;
    // A saved game, or a map of the player: their folder becomes part of the game's files.
    if (toLower(file).starts_with("userdata/") && file.rfind('/') != std::string::npos) engine.mountUserFolder(file.substr(0, file.rfind('/')));
    if (!made && !engine.vfs().exists(file)) {
        // Maps of the player (userdata/maps, saves) come later.
        log::warning("grid: cannot open " + path);
        return false;
    }
    in.fire(shared_from_this(), "onLoadProgress", Value(), {Value(0.0)});
    // What the scripts were given of the city before stands for nothing now.
    for (const auto& s : stops_) s->destroy();
    for (const auto& [key, o] : places_) o->destroy();
    for (const auto& [key, o] : markers_) o->destroy();
    for (const auto& [key, o] : pieces_) o->destroy();
    for (const auto& [key, o] : vehicles_) o->destroy();
    stops_.clear();
    places_.clear();
    pieces_.clear();
    markers_.clear();
    vehicles_.clear();
    for (const auto& [key, weak] : cars_) if (const auto car = weak.lock()) car->destroy();
    for (const auto& [key, weak] : characters_) if (const auto character = weak.lock()) character->destroy();
    cars_.clear();
    characters_.clear();
    people_.clear();
    overlay_.clear();
    try {
        city_ = made ? std::move(made) : std::make_unique<City>(day ? City::load(engine.vfs(), file, *day) : City::load(engine.vfs(), file));
        if (day) modelMask_ = vehicleEraMask(city_->location.year);
        // The Remastered options of the game, as the menu saved them.
        RemasteredSettings remastered;
        remastered.read(engine.readFile("userdata/settings.script").value_or(""));
        if (remastered.realisticCapacity)
            log::info("grid: realistic capacities for " + std::to_string(RealisticCapacity::apply(city_->catalog, engine.vfs())) + " vehicle units");
        float populationScale = 1;
        if (remastered.realisticCity) {
            const RealisticCity::Result r = RealisticCity::apply(*city_, engine.vfs());
            populationScale = r.populationScale();
            log::info("grid: realistic city, " + std::to_string(static_cast<long>(r.homesAfter)) + " homes and " + std::to_string(static_cast<long>(r.jobsAfter)) + " jobs");
        }
        // The editor shows the markers (editor.script sets showMarkers before
        // level.script loads): they become objects that can be seen, named
        // and taken away. The game leaves them out.
        const bool markers = props.contains("showMarkers") && props["showMarkers"].truthy();
        if (markers)
            for (std::uint32_t i = 0; i < city_->map.items.size(); ++i) {
                const GridMap::Item& item = city_->map.items[i];
                const ObjectDef* def = item.name < city_->map.names.size() ? city_->catalog.find(city_->map.names[item.name]) : nullptr;
                if (!def || def->type != "GRID_ITEM_MARKER") continue;
                Placement p = placeItem(item, *def, city_->map.cellSize);
                p.item = i;
                city_->placements.push_back(p);
            }
        in.fire(shared_from_this(), "onLoadProgress", Value(), {Value(0.5)});
        Simulation::Options options{1, modelMask_, false}; // presimulate.script fills the streets
        options.allDoors = remastered.allDoors;
        options.realisticWear = remastered.realisticWear;
        options.realisticEconomy = remastered.realisticEconomy;
        options.realisticCity = remastered.realisticCity;
        options.populationScale = populationScale;
        // Realistic time: sandbox games only, scenarios keep their deadlines.
        const auto evaluate = [&](const char* code) {
            try {
                return in.evaluate(code, "opencim#time", nullptr).toString();
            } catch (const std::exception&) {
                return std::string();
            }
        };
        const bool sandbox = evaluate("return MAIN.$campaign.$campaign.$current : \"\";") == "sandbox";
        realisticTime_ = remastered.realisticTime && sandbox;
        initialLockYear_ = remastered.lockYear && sandbox;
        clockSettingsPending_ = true;
        hasClockDate_ = false;
        dayLength_ = realisticTime_ ? static_cast<float>(remastered.effectiveDayMinutes()) * 60 : 8.64f;
        dayOf_ = -1;
        if (realisticTime_) log::info("grid: realistic time, a day lasts " + std::to_string(remastered.effectiveDayMinutes()) + " min");
        options.servicesTraffic = remastered.servicesTraffic;
        sim_ = std::make_unique<Simulation>(engine.vfs(), *city_, options);
        try {
            const auto color = static_cast<std::uint32_t>(in.evaluate("return MAIN.$campaign.$campaign.$companyColor : 4294967295;", "opencim#companyColor", nullptr).toInt());
            sim_->setCompanyColor({static_cast<float>((color >> 16) & 255) / 255.0f,
                                   static_cast<float>((color >> 8) & 255) / 255.0f,
                                   static_cast<float>(color & 255) / 255.0f});
        } catch (const std::exception&) {}
        sim_->showMarkers(markers);
        sim_->setFires(!disableEvents_);
        sim_->setAccidents(!disableEvents_);
        fireInstances_.clear();
    } catch (const std::exception& e) {
        log::error("grid: " + path + ": " + e.what());
        sim_.reset();
        city_.reset();
        return false;
    }
    path_ = path;
    ran_ = false;
    sim_->setScripted(true); // money, prices and wear are the scripts' business
    std::static_pointer_cast<GridCitizens>(citizens_)->apply();
    const auto worldControl=std::static_pointer_cast<GridWorldVehicles>(world_);
    if(city_->map.world) worldControl->adopt(*city_->map.world);
    else worldControl->apply();
    width_ = static_cast<int>(city_->map.width);
    length_ = static_cast<int>(city_->map.depth);
    makeLines();
    makeStops();
    log::info("grid: " + path + ", " + std::to_string(width_) + " x " + std::to_string(length_) + " cells, " +
              std::to_string(city_->placements.size()) + " objects");
    // The objects the map names, so that the editor shows their names as it
    // does after renaming (editor.script keeps a label on objectRenamed;
    // assumed: the engine tells of them as it loads them).
    const GridMap& map = city_->map;
    if (map.labels.size() == map.items.size())
        for (std::uint32_t i = 0; i < city_->placements.size(); ++i) {
            const std::uint32_t item = city_->placements[i].item;
            if (item < map.labels.size() && !map.labels[item].empty()) in.fire(shared_from_this(), "objectRenamed", Value(), {object(building(i))});
        }
    in.fire(shared_from_this(), "onLoadProgress", Value(), {Value(1.0)});
    return true;
}

void Grid::makeLines() {
    lines_->children.clear();
    if (!sim_) return;
    for (const Transit::Line& l : sim_->transit().lines()) {
        auto line = std::make_shared<GridLine>(engine, link_, l.id);
        line->visible = true;
        line->attach(lines_);
    }
}

std::optional<Grid::View> Grid::view() const {
    if (!city_ || !engine.window()) return std::nullopt;
    for (const auto& vp : engine.window()->video->viewports) {
        if (!vp->visible || vp->destroyed) continue;
        const auto camera = std::dynamic_pointer_cast<Stub>(vp->camera.object());
        if (!camera || vp->scene.isNull()) continue;
        return cameraView(*camera);
    }
    return std::nullopt;
}

std::uint32_t Grid::focusedSoundVehicle() const {
    // secondaryview.script sets forceSounds when its camera is visible and
    // clears it on selection changes, unspawn and when switching to data.
    for (const auto& [id, v] : vehicles_)
        if (v->forceSounds() && v->soundSource() != Traffic::kNone) return v->soundSource();
    for (const auto& [id, ref] : cars_)
        if (const auto v = ref.lock(); v && v->forceSounds() && v->place()) return v->soundSource();
    for (const auto& [id, ref] : worldVehicles_)
        if (const auto v = ref.lock(); v && v->forceSounds() && v->place()) return v->soundSource();
    return Traffic::kNone;
}

std::optional<Grid::View> Grid::cameraView(const Stub& camera) const {
    if (!city_) return std::nullopt;
    const auto prop = [&](const char* name) -> Value {
        const auto it = camera.props.find(name);
        return it == camera.props.end() ? Value() : it->second;
    };
    View v;
    // The scripts' coordinates are metres from the middle of the map
    // (ui.script keeps the camera within 1.465 x the cells of the centre).
    // A camera with a target follows it: its position is then from the
    // target (secondaryview.script).
    const Vec3 p = vectorOf(prop("position"));
    const auto followed = std::dynamic_pointer_cast<GridThing>(prop("target").object());
    if (const auto at = followed ? followed->place() : std::nullopt) v.target = *at + p;
    else v.target = toMap(p);
    if (const auto off = std::dynamic_pointer_cast<Vector>(prop("offset").object())) v.distance = length(off->v);
    // The scripts always turn it as quat(tilt, X) * quat(direction, Y):
    // for that product x/w = tan(tilt/2) and y/w = tan(direction/2).
    // The engine turns the world by it, so the view turns the other way:
    // ui.script scrolls and reads the ground below the camera at
    // (-sin, +cos) of its angle, which only holds for the opposite sign.
    if (const auto q = std::dynamic_pointer_cast<Quat>(prop("orientation").object())) {
        v.tilt = 2.0f * std::atan2(q->x, q->w);
        v.direction = -2.0f * std::atan2(q->y, q->w);
        if (v.tilt > kPi) v.tilt -= 2 * kPi;
        if (v.tilt < -kPi) v.tilt += 2 * kPi;
        if (v.tilt < 0) { // the other sign of the same rotation
            v.tilt = -v.tilt;
            v.direction += kPi;
        }
    }
    if (const Value f = prop("fov"); f.isNumber()) v.fovDegrees = static_cast<float>(f.toFloat());
    if (const Value f = prop("maxDistance"); f.isNumber()) v.farPlane = static_cast<float>(f.toFloat());
    return v;
}

void Grid::readClock(Interpreter& in) {
    const Value clockValue = citizens_->get(in, "clock");
    const auto clock = clockValue.object();
    if (!clock) return;
    if (clockSettingsPending_) {
        clock->set(in, "lockYear", Value(initialLockYear_));
        clockSettingsPending_ = false;
    }
    const Value date = clock->get(in, "date"), time = clock->get(in, "time");
    if (!date.isNumber() || !time.isNumber()) return; // not a clock (yet)
    clockDate_ = static_cast<long>(date.toInt());
    hasClockDate_ = true;
    sim_->company().setDay(clockDate_);
    clockHour_ = static_cast<float>(time.toFloat() / 3600000.0);
    Citizens& citizens = sim_->citizens();
    citizens.setDate(clockDate_, dayLength_);
    if (!realisticTime_) { citizens.clearClock(); return; }
    // The date runs with the day and night cycle: speed 10000 of the scripts
    // stands for one day in dayLength_ seconds.
    const double scale = 86400.0 / dayLength_ / 10000.0;
    if (clock->get(in, "timeScale").toFloat() != scale) clock->set(in, "timeScale", Value(scale));
    if (clockDate_ != dayOf_) {
        dayOf_ = clockDate_;
        day_ = dayInfo(clockDate_, city_->location.region);
    }
    citizens.setClock(clockHour_, day_);
    sim_->setHour(clockHour_);
}

void Grid::advance(double seconds) {
    if (!sim_) return;
    readClock(engine.interpreter());
    if (seconds * timeSpeed_ <= 0) return;
    ran_ = true;
    sim_->update(static_cast<float>(seconds * timeSpeed_));
    if (hasClockDate_) sim_->company().setDay(clockDate_);
    report(seconds * timeSpeed_);
}

void Grid::makeStops() {
    if (!sim_) return;
    const auto& stops = sim_->transit().stops();
    for (std::uint32_t i = 0; i < stops.size(); ++i)
        if (stops[i].built) stop(i);
    const auto made = stops_;
    for (const auto& s : made) {
        s->announced = true;
        engine.interpreter().fire(shared_from_this(), "transportStopCreated", Value(), {object(s)});
    }
}

void Grid::report(double seconds) {
    const Simulation::Happened happened = sim_->takeHappened();
    auto& in = engine.interpreter();
    // Fires, as the engine tells the fire object of its instances
    // (onCreateInstance and onRemoveInstance, events 0xc and 0xd of
    // FUN_100c48c0): fire-medium.script puts the news in the ticker, counts
    // the fires of the year, and takes the news away.
    if (const auto type = types_.find("fire-medium"); type != types_.end() && type->second.object) {
        for (const Simulation::Fire& f : happened.firesStarted) {
            auto instance = std::make_shared<Stub>(engine, "gridItem");
            instance->props["position"] = makeVector(toScript(f.position));
            instance->props["type"] = object(type->second.object);
            fireInstances_[f.id] = instance;
            in.fire(type->second.object, "onCreateInstance", Value(), {object(instance)});
        }
        for (const Simulation::Fire& f : happened.firesEnded) {
            const auto it = fireInstances_.find(f.id);
            if (it == fireInstances_.end()) continue;
            const auto instance = it->second;
            fireInstances_.erase(it);
            in.fire(type->second.object, "onRemoveInstance", Value(), {object(instance)});
        }
    }
    if (disableEvents_) return; // the streets fill up: nothing to tell
    // Accidents: game.script counts them and puts the news in the ticker.
    for (const std::uint32_t id : happened.crashes)
        if (const auto c = car(id)) in.fire(world_, "onCrashBegin", Value(), {object(c)});
    for (const Transit::Boarding& b : happened.boardings)
        if (const auto v = vehicle(b.vehicleId))
            in.fire(v, "onGetPassenger", Value(), {object(citizen(b.citizen)), Value(static_cast<double>(b.waited)), Value(b.alreadyPaid)});
    for (const std::uint32_t id : happened.broken)
        if (const auto v = vehicle(id)) in.fire(v, "onBroken"); // sets how long the repair takes (stopTime)
    std::vector<std::uint32_t> ids;
    for (const Transit::Line& l : sim_->transit().lines())
        for (const Transit::Vehicle& v : l.vehicles) ids.push_back(v.id);
    for (const std::uint32_t id : ids)
        if (const auto v = vehicle(id)) v->report(seconds);
    const auto stops = stops_;
    for (const auto& s : stops) s->report();
    for (const Citizens::Ride& r : happened.rides) {
        const auto who = citizen(r.citizen);
        if (!who) continue;
        who->ride = &r;
        in.fire(citizens_, "onCitizenArrive", Value(), {object(who)});
        who->ride = nullptr;
    }
    // Cars and walkers the scripts hold end with their trip; the citizens
    // they hold hear what carries them now.
    const auto ended = [&](auto& known) {
        std::vector<std::shared_ptr<GridThing>> gone; // told after the walk through `known`, which the scripts may change
        for (auto it = known.begin(); it != known.end();) {
            const auto o = it->second.lock();
            if (o && !o->destroyed && o->place()) {
                ++it;
                continue;
            }
            if (o && !o->destroyed) gone.push_back(o);
            it = known.erase(it);
        }
        for (const auto& o : gone) {
            in.fire(o, "onDestroy");
            o->destroy();
        }
    };
    ended(cars_);
    ended(characters_);
    // Moods over people (GSystem.dll FUN_100cc990): impatient from half the
    // patience at a stop, annoyed from three quarters, angry walking away
    // after it ran out. ui.script shows them over the person and counts the
    // angry ones in the customers' happiness. Told while there is someone
    // to show them over.
    std::unordered_map<std::uint32_t, int> moods;
    for (const Transit::Stop& stop : sim_->transit().stops())
        for (const auto& w : stop.queue)
            if (const int mood = w.mood()) moods[w.citizen] = mood;
    for (const Pedestrians::Person& p : sim_->pedestrians().people())
        if (p.citizen != Pedestrians::kStroller && p.citizen < sim_->citizens().count() && sim_->citizens().info(p.citizen).angry) moods[p.citizen] = 3;
    std::vector<std::uint32_t> changed;
    for (const auto& [id, mood] : moods)
        if (const auto was = moods_.find(id); was == moods_.end() || was->second != mood) changed.push_back(id);
    for (const auto& [id, mood] : moods_)
        if (!moods.contains(id)) changed.push_back(id);
    moods_ = std::move(moods);
    std::sort(changed.begin(), changed.end());
    for (const std::uint32_t id : changed)
        if (walkerOf(id) || waiterOf(id)) in.fire(citizens_, "onCitizenMood", Value(), {object(citizen(id))});
    std::vector<std::shared_ptr<GridCitizen>> held;
    for (auto it = people_.begin(); it != people_.end();) {
        if (const auto c = it->second.lock()) {
            held.push_back(c);
            ++it;
        } else {
            it = people_.erase(it);
        }
    }
    for (const auto& c : held) c->report();
}

Vec3 Grid::toScript(Vec3 p) const {
    if (!city_) return p;
    return {p.x - static_cast<float>(city_->map.width) * city_->map.cellSize * 0.5f, p.y, p.z - static_cast<float>(city_->map.depth) * city_->map.cellSize * 0.5f};
}

Vec3 Grid::toMap(Vec3 p) const {
    if (!city_) return p;
    return {p.x + static_cast<float>(city_->map.width) * city_->map.cellSize * 0.5f, p.y, p.z + static_cast<float>(city_->map.depth) * city_->map.cellSize * 0.5f};
}

std::vector<EmitterDef> Grid::fireEffect() const {
    const auto it = types_.find("fire-medium");
    if (it == types_.end() || !it->second.object) return {};
    return ParticleEmitter::of(*it->second.object);
}

std::vector<EmitterDef> Grid::wreckEffect(const std::string& model) const {
    const auto it = types_.find(model);
    if (it == types_.end() || !it->second.object) return {};
    std::vector<EmitterDef> effect = ParticleEmitter::of(*it->second.object);
    std::erase_if(effect, [](const EmitterDef& e) { return e.conditions != 0x40000; }); // GRIDVEHICLE_CRASHED
    return effect;
}

Value Grid::type(const std::string& name) const {
    const auto it = types_.find(name);
    return it != types_.end() && it->second.object ? object(it->second.object) : Value();
}

std::string Grid::typeName(const Value& type) {
    if (const auto o = std::dynamic_pointer_cast<Bag>(type.object())) {
        const auto it = o->props.find("idName");
        return it == o->props.end() ? std::string() : it->second.toString();
    }
    return type.toString();
}

std::shared_ptr<GridLine> Grid::line(std::uint32_t id) const {
    for (const auto& c : lines_->children)
        if (const auto l = std::dynamic_pointer_cast<GridLine>(c); l && l->id == id && !l->destroyed) return l;
    return nullptr;
}

std::vector<LinePath> Grid::linePaths() const {
    std::vector<LinePath> out;
    if (!sim_ || !lines_) return out;
    const RoadNetwork& network = sim_->network();
    const auto& sites = sim_->transit().sites();
    const auto material = [](const GridLine& line, const char* name) -> std::shared_ptr<Stub> {
        const auto it = line.props.find(name);
        return it == line.props.end() ? nullptr : std::dynamic_pointer_cast<Stub>(it->second.object());
    };
    const auto diffuse = [](const std::shared_ptr<Stub>& m, std::uint32_t otherwise) {
        if (!m) return otherwise;
        const auto it = m->props.find("diffuse");
        return it != m->props.end() && it->second.isNumber() ? static_cast<std::uint32_t>(it->second.toInt()) : otherwise;
    };
    for (const auto& child : lines_->children) {
        const auto line = std::dynamic_pointer_cast<GridLine>(child);
        if (!line || line->destroyed || !line->visible) continue;
        const Transit::Line* l = line->line();
        if (!l || l->stops.size() < 2) continue;
        // linepanel.script's colours by kind, until the scripts give theirs.
        constexpr std::uint32_t kPath[] = {0xC040A0FF, 0xC0FF6040, 0xC040FF40, 0xC0FFFF40, 0xC0FF40FF};
        constexpr std::uint32_t kTemp[] = {0x6080C0FF, 0x60FFA080, 0x6080FF80, 0x60FFFF80, 0x60FF80FF};
        const int kind = std::clamp(l->transport, 0, 4);
        const auto path = material(*line, "pathMaterial");
        const std::uint32_t color = diffuse(path, kPath[kind]), temp = diffuse(material(*line, "tempPathMaterial"), kTemp[kind]);
        float pulse = 0;
        if (path)
            if (const auto it = path->props.find("shaderParams0"); it != path->props.end())
                if (const auto q = std::dynamic_pointer_cast<Quat>(it->second.object())) pulse = q->x;
        // The last stop leads back to the first once the line is closed.
        const std::size_t n = l->stops.size(), hops = std::min(l->hops.size(), l->closed ? n : n - 1);
        for (std::size_t i = 0; i < hops; ++i) {
            const auto& route = l->hops[i].route;
            if (route.empty()) continue;
            const std::uint32_t from = l->stops[i], to = l->stops[(i + 1) % n];
            LinePath p;
            // FUN_101119d0: tempPathMaterial to and from a stop only tried
            // (line->tried == n: the way back that would close the line).
            const bool trial = line->tentative && (line->tried == n ? i + 1 == n : i == line->tried || (i + 1) % n == line->tried);
            p.color = trial ? temp : color;
            p.pulse = pulse;
            // Where the vehicle stands on a stop's own segment.
            const auto halt = [&](std::uint32_t stop, std::uint32_t segment, float otherwise) {
                const RoadNetwork::StopSite& s = sites[stop];
                return segment == s.segment ? s.halt : segment == s.alternative ? s.alternativeHalt : otherwise;
            };
            float along = 0;
            for (std::size_t k = 0; k < route.size(); ++k) {
                const std::uint32_t segment = route[k];
                const float length = network.segments()[segment].length;
                const float a = k == 0 ? halt(from, segment, 0) : 0, b = k + 1 == route.size() ? halt(to, segment, length) : length;
                if (b <= a) continue;
                // Four steps along each piece of the way, the texture once every 4 m.
                for (int q = p.left.empty() ? 0 : 1; q <= 4; ++q) {
                    const float d = a + (b - a) * static_cast<float>(q) / 4;
                    const Vec3 at = network.position(segment, d), way = network.direction(segment, d);
                    const float flat = std::hypot(way.x, way.z);
                    const Vec3 side = flat > 1e-4f ? Vec3{-way.z / flat, 0, way.x / flat} : Vec3{1, 0, 0};
                    p.left.push_back(at + side);
                    p.right.push_back(at - side);
                    p.v.push_back((along + d - a) / 4);
                }
                along += b - a;
            }
            if (p.left.size() > 1) out.push_back(std::move(p));
        }
    }
    return out;
}

std::shared_ptr<GridVehicle> Grid::vehicle(std::uint32_t id) {
    if (!sim_ || !sim_->transit().locate(id).first) {
        vehicles_.erase(id);
        return nullptr;
    }
    auto& v = vehicles_[id];
    if (!v) v = std::make_shared<GridVehicle>(engine, link_, id);
    return v;
}

std::shared_ptr<GridStop> Grid::stop(std::uint32_t site) {
    for (const auto& s : stops_)
        if (s->site == site && !s->destroyed) return s;
    stops_.push_back(std::make_shared<GridStop>(engine, link_, site));
    return stops_.back();
}

std::shared_ptr<GridPlace> Grid::building(std::uint32_t placement) {
    if (!city_ || placement >= city_->placements.size()) return nullptr;
    auto& p = places_[placement];
    if (!p) p = std::make_shared<GridPlace>(engine, link_, placement);
    return p;
}

std::shared_ptr<GridCitizen> Grid::citizen(std::uint32_t id) {
    if (!sim_ || id >= sim_->citizens().count()) return nullptr;
    if (people_.size() > 4096) std::erase_if(people_, [](const auto& p) { return p.second.expired(); });
    auto& known = people_[id];
    auto c = known.lock();
    if (!c) known = c = std::make_shared<GridCitizen>(engine, link_, id);
    return c;
}

std::shared_ptr<GridCar> Grid::car(std::uint32_t id) {
    const Traffic::Car* found = sim_ ? sim_->traffic().find(id) : nullptr;
    // Ambulances, police cars and fire engines on a call have no citizen at
    // the wheel: their secondary view shows the model, as for the city's trains.
    if (!found || (found->driver == Traffic::kNone && !found->emergencyService)) return nullptr;
    auto& known = cars_[id];
    auto c = known.lock();
    if (!c) known = c = std::make_shared<GridCar>(engine, link_, id, found->driver);
    return c;
}

std::shared_ptr<GridWorldVehicle> Grid::worldVehicle(std::uint32_t id) {
    if (!sim_ || !sim_->world().find(id)) return nullptr;
    if (worldVehicles_.size() > 256) std::erase_if(worldVehicles_, [](const auto& p) { return p.second.expired(); });
    auto& known = worldVehicles_[id];
    auto c = known.lock();
    if (!c) known = c = std::make_shared<GridWorldVehicle>(engine, link_, id);
    return c;
}

std::shared_ptr<GridCharacter> Grid::character(std::uint32_t serial) {
    if (!sim_) return nullptr;
    const auto& people = sim_->pedestrians().people();
    const auto p = std::find_if(people.begin(), people.end(), [&](const Pedestrians::Person& q) { return q.serial == serial; });
    if (p == people.end()) return nullptr;
    auto& known = characters_[serial];
    auto c = known.lock();
    if (!c) known = c = std::make_shared<GridCharacter>(engine, link_, serial, p->citizen);
    return c;
}

std::shared_ptr<GridCar> Grid::carOf(std::uint32_t citizen) {
    if (!sim_) return nullptr;
    for (const Traffic::Car& c : sim_->traffic().cars())
        if (c.driver == citizen) return car(c.id);
    return nullptr;
}

std::shared_ptr<GridCharacter> Grid::walkerOf(std::uint32_t citizen) {
    if (!sim_ || citizen == Pedestrians::kStroller) return nullptr;
    for (const Pedestrians::Person& p : sim_->pedestrians().people())
        if (p.citizen == citizen) return character(p.serial);
    return nullptr;
}

std::shared_ptr<GridCharacter> Grid::waiterOf(std::uint32_t citizen) {
    if (!sim_ || citizen == Pedestrians::kStroller || !sim_->waiting(citizen)) return nullptr;
    const std::uint32_t key = GridCharacter::kWaiting | citizen;
    auto& known = characters_[key];
    auto c = known.lock();
    if (!c) known = c = std::make_shared<GridCharacter>(engine, link_, key, citizen);
    return c;
}

std::vector<std::string> Grid::findNames(Vec3 point, bool station) const {
    std::map<std::string, float> found;
    if (!city_) return {};
    const GridMap& map = city_->map;
    const bool labelled = map.labels.size() == map.items.size();
    std::vector<const ObjectDef*> defs;
    for (const std::string& n : map.names) defs.push_back(city_->catalog.find(n));
    for (std::size_t i = 0; i < map.items.size(); ++i) {
        const ObjectDef* def = defs[map.items[i].name];
        if (!def) continue;
        const std::string label = labelled ? map.labels[i] : std::string();
        // Buildings with many visitors, jobs or guests lend the name of their kind.
        const Places& p = def->places;
        int jobs = 0;
        for (const auto n : p.works) jobs += n;
        const bool large = p.homes[static_cast<std::size_t>(Citizen::Tourist)] >= 10 || jobs >= 20 ||
                           p.visitors(Visit::Shopping) + p.visitors(Visit::Leisure) + p.visitors(Visit::Government) >= 20;
        if (label.empty() && !large) continue;
        const bool marker = def->type == "GRID_ITEM_MARKER"; // carries the name of a street
        const float reach = map.cellSize * (marker ? static_cast<float>(def->width) * 1.66667f : static_cast<float>(std::max(20, def->width + def->length)) * 0.5f);
        const Vec3 d = placeItem(map.items[i], *def, map.cellSize).position - point;
        float score = dot(d, d) / (reach * reach);
        if (score >= 4) continue;
        if (marker != station) score += 4;
        const auto keep = [&](const std::string& name, float value) {
            const auto [it, added] = found.emplace(name, value);
            if (!added) it->second = std::min(it->second, value);
        };
        if (!label.empty()) keep(label, score - 1);
        if (!large) continue;
        const Value kind = type(def->name);
        const auto o = std::dynamic_pointer_cast<Bag>(kind.object());
        if (!o) continue;
        if (const auto it = o->props.find("displayName"); it != o->props.end() && !it->second.toString().empty()) keep(it->second.toString(), score);
    }
    std::vector<std::pair<float, std::string>> order;
    for (const auto& [name, score] : found) order.emplace_back(score, name);
    std::sort(order.begin(), order.end());
    std::vector<std::string> names;
    for (auto& [score, name] : order) names.push_back(std::move(name));
    return names;
}

std::shared_ptr<GridStop> Grid::plannedStop(std::uint32_t site, std::uint8_t look) {
    const auto s = std::make_shared<GridStop>(engine, link_, site);
    s->planned = look;
    return s;
}

bool Grid::buildStop(std::uint32_t site, std::uint8_t look, const std::string& name) {
    if (!sim_ || !sim_->placeStop(site, look, name)) return false;
    changed();
    return true;
}

std::optional<Grid::Projection> Grid::projection() const {
    // Kept for the frame, unless the camera moved meanwhile (ui.script
    // moves it there and back to pan the view).
    const auto v = view();
    if (projected_ == engine.frame() && projection_ && v && v->target.x == projectedAt_.x && v->target.y == projectedAt_.y && v->target.z == projectedAt_.z) return projection_;
    projected_ = engine.frame();
    projection_.reset();
    if (!v) return std::nullopt;
    projectedAt_ = v->target;
    Projection p;
    for (const auto& vp : engine.window()->video->viewports)
        if (vp->visible && !vp->destroyed && !vp->scene.isNull()) {
            p.width = static_cast<float>(vp->width);
            p.height = static_cast<float>(vp->height);
            break;
        }
    if (p.width <= 0 || p.height <= 0) return std::nullopt;
    Camera camera;
    camera.target = v->target;
    camera.pitch = v->tilt;
    camera.yaw = v->direction;
    camera.distance = v->distance;
    camera.fovY = v->fovDegrees * kPi / 180.0f;
    p.matrix = camera.viewProjection(p.width / p.height);
    p.eye = camera.eye();
    p.forward = normalize(camera.target - p.eye);
    p.right = normalize(cross(p.forward, {0, 1, 0}));
    p.up = cross(p.right, p.forward);
    p.tanY = std::tan(camera.fovY / 2);
    projection_ = p;
    return p;
}

std::optional<std::pair<float, float>> Grid::project(Vec3 point) const {
    const auto p = projection();
    if (!p) return std::nullopt;
    const auto& m = p->matrix.m;
    const float w = m[3] * point.x + m[7] * point.y + m[11] * point.z + m[15];
    if (w <= 0.1f) return std::nullopt;
    const Vec3 c = p->matrix.point(point);
    return std::pair{(c.x / w * 0.5f + 0.5f) * p->width, (0.5f - c.y / w * 0.5f) * p->height};
}

std::optional<Vec3> Grid::sight(float x, float y) const {
    const auto p = projection();
    if (!p || !city_) return std::nullopt;
    const float u = (x / p->width * 2 - 1) * p->tanY * p->width / p->height, v = (1 - y / p->height * 2) * p->tanY;
    return normalize(p->forward + p->right * u + p->up * v);
}

std::optional<Vec3> Grid::atHeight(float x, float y, float height) const {
    const auto ray = sight(x, y);
    if (!ray || ray->y > -1e-3f) return std::nullopt;
    const Vec3 eye = projection()->eye;
    const float t = (height - eye.y) / ray->y;
    return t > 0 && t < 3000 ? std::optional(eye + *ray * t) : std::nullopt;
}

// Keep the supporting street out of the way until its reserved tram
// track has been removed. City railways remain editor-only.
static bool editorOnlyWay(const ObjectDef& def) {
    return (isCarRoad(def) && isTramRoad(def.variation)) ||
           def.type == "GRID_ITEM_SINGLE_TRACK" || def.type == "GRID_ITEM_DOUBLE_TRACK";
}

Simulation::Thing Grid::pickThing(float x, float y, bool allWays) const {
    const auto ray = sight(x, y);
    if (!ray || !sim_) return Simulation::kNothing;
    const Vec3 eye = projection()->eye;
    const bool below = underground();
    const float cell = city_->map.cellSize;
    Simulation::Thing best = Simulation::kNothing;
    // Nothing on the surface hides behind the ground.
    float nearest = 3000;
    if (!below)
        if (const auto g = ground(x, y)) nearest = length(*g - eye) + cell / 2;
    const auto consider = [&](Simulation::Thing thing, const Placement& p) {
        const ObjectDef& def = *p.def;
        const bool deep = p.position.y + static_cast<float>(def.height) * cell < city_->groundHeight(p.position.x, p.position.z) - cell / 2;
        if (deep != below) return;
        const float step = def.generatedDiagonal ? 1.41421356f : 1.0f;
        const float half[3] = {static_cast<float>(def.width) * step * cell / 2, 0, static_cast<float>(def.length) * step * cell / 2};
        const float bottom = p.position.y - static_cast<float>(def.negHeight) * cell, top = p.position.y + std::max(static_cast<float>(def.height) * cell, 0.6f);
        const Vec3 d = eye - p.position;
        const float c = std::cos(p.yaw), s = std::sin(p.yaw);
        const float from[3] = {d.x * c - d.z * s, eye.y, d.x * s + d.z * c}, along[3] = {ray->x * c - ray->z * s, ray->y, ray->x * s + ray->z * c};
        const float low[3] = {-half[0], bottom, -half[2]}, high[3] = {half[0], top, half[2]};
        float in = 0, out = nearest;
        for (int a = 0; a < 3; ++a) {
            if (std::abs(along[a]) < 1e-6f) {
                if (from[a] < low[a] || from[a] > high[a]) return;
                continue;
            }
            const float t0 = (low[a] - from[a]) / along[a], t1 = (high[a] - from[a]) / along[a];
            in = std::max(in, std::min(t0, t1));
            out = std::min(out, std::max(t0, t1));
        }
        // Rails and their road can have identical selection bounds. In the
        // editor the rails must win that tie so the bulldozer keeps the road.
        const auto previous = sim_->standing(best);
        const bool railsFirst = in == nearest && isTramTrack(def) && previous && isCarRoad(*previous->def);
        if (in <= out && (in < nearest || railsFirst)) {
            nearest = in;
            best = thing;
        }
    };
    for (const Placement& p : city_->placements)
        if ((allWays || !editorOnlyWay(*p.def)) && sim_->standing(p.item)) consider(p.item, p);
    for (const Simulation::Thing t : sim_->builtThings())
        if (const auto p = sim_->standing(t); p && (allWays || !editorOnlyWay(*p->def))) consider(t, *p); // roads of the timeline as those of the map
    for (const auto& s : stops_)
        if (const Simulation::Thing t = sim_->thingOf(s->site); t == (Simulation::kStopThing | s->site))
            if (const auto p = sim_->standing(t)) consider(t, *p);
    // The pillar of a bridge stands for the bridge.
    const auto whole = sim_->standing(sim_->wholeOf(best, true));
    return whole && (allWays || !editorOnlyWay(*whole->def)) ? sim_->wholeOf(best, true) : Simulation::kNothing;
}

std::optional<Vec3> Grid::pickUnderground(float x, float y) const {
    const auto ray = sight(x, y);
    if (!ray || !sim_ || !city_) return std::nullopt;
    const Vec3 eye = projection()->eye;
    const float cell = city_->map.cellSize;
    float nearest = 3000;
    std::optional<Vec3> best;
    const auto consider = [&](const Placement& p) {
        const ObjectDef& def = *p.def;
        // FUN_100b8020: only the items flagged as underground (0x8000), boxes
        // at most 0x400 high.
        if (!def.tunnel) return;
        const float step = def.generatedDiagonal ? 1.41421356f : 1.0f;
        const float hx = static_cast<float>(def.width) * step * cell / 2, hz = static_cast<float>(def.length) * step * cell / 2;
        const float bottom = p.position.y - static_cast<float>(def.negHeight) * cell;
        const float top = p.position.y + std::max(std::min(static_cast<float>(def.height), 4.0f) * cell, 0.6f);
        const Vec3 d = eye - p.position;
        const float c = std::cos(p.yaw), s = std::sin(p.yaw);
        const float from[3] = {d.x * c - d.z * s, eye.y, d.x * s + d.z * c}, along[3] = {ray->x * c - ray->z * s, ray->y, ray->x * s + ray->z * c};
        const float low[3] = {-hx, bottom, -hz}, high[3] = {hx, top, hz};
        float in = 0, out = nearest;
        for (int a = 0; a < 3; ++a) {
            if (std::abs(along[a]) < 1e-6f) {
                if (from[a] < low[a] || from[a] > high[a]) return;
                continue;
            }
            const float t0 = (low[a] - from[a]) / along[a], t1 = (high[a] - from[a]) / along[a];
            in = std::max(in, std::min(t0, t1));
            out = std::min(out, std::max(t0, t1));
        }
        if (in > out || in >= nearest) return;
        nearest = in;
        // The cell where the line enters the box, kept inside the item's
        // cells; the height is the item's own.
        const float lx = std::clamp(from[0] + along[0] * in, -hx + cell / 2, hx - cell / 2);
        const float lz = std::clamp(from[2] + along[2] * in, -hz + cell / 2, hz - cell / 2);
        best = Vec3{p.position.x + lx * c + lz * s, p.position.y, p.position.z - lx * s + lz * c};
    };
    for (const Placement& p : city_->placements)
        if (sim_->standing(p.item)) consider(p);
    for (const Simulation::Thing t : sim_->builtThings())
        if (const auto p = sim_->standing(t)) consider(*p);
    for (const auto& st : stops_)
        if (const Simulation::Thing t = sim_->thingOf(st->site); t == (Simulation::kStopThing | st->site))
            if (const auto p = sim_->standing(t)) consider(*p);
    return best;
}

const std::vector<std::pair<std::uint32_t, std::uint32_t>>& Grid::dataOverlay() {
    const auto it = props.find("viewMode");
    const std::int64_t mode = it != props.end() && it->second.isNumber() ? it->second.toInt() : 0;
    if (!city_ || !sim_ || !(mode & mappicture::kModeMask)) {
        overlay_.clear();
        overlayMode_ = mode;
        return overlay_;
    }
    const auto samePlanned = [&] {
        if (plannedStops.size() != overlayStops_.size()) return false;
        for (std::size_t i = 0; i < plannedStops.size(); ++i) {
            const auto& [k, a] = plannedStops[i];
            const auto& [l, b] = overlayStops_[i];
            if (k != l || a.x != b.x || a.z != b.z) return false;
        }
        return true;
    };
    if (mode != overlayMode_ || !samePlanned() || engine.seconds() - overlayTime_ >= 1 || engine.seconds() < overlayTime_) {
        overlay_ = mappicture::overlay(*city_, *sim_, static_cast<std::uint32_t>(mode), plannedStops);
        overlayStops_ = plannedStops;
        overlayMode_ = mode;
        overlayTime_ = engine.seconds();
    }
    return overlay_;
}

bool Grid::underground() const {
    const auto it = props.find("viewMode");
    return it != props.end() && it->second.isNumber() && it->second.toInt() == 0x180; // GRID_VIEW_UNDERGROUND
}

std::shared_ptr<GridPiece> Grid::plannedPiece(const Placement& placement) {
    return std::make_shared<GridPiece>(engine, link_, placement, Simulation::kNothing);
}

std::shared_ptr<GridThing> Grid::thing(Simulation::Thing thing) {
    if (!sim_) return nullptr;
    if (const std::uint32_t site = sim_->siteOf(thing); site != Transit::kNone && sim_->transit().stops()[site].built) return stop(site);
    const auto place = sim_->standing(thing);
    if (!place) return nullptr;
    if (!(thing & (Simulation::kBuiltThing | Simulation::kStopThing))) {
        const auto it = std::lower_bound(city_->placements.begin(), city_->placements.end(), thing, [](const Placement& p, std::uint32_t item) { return p.item < item; });
        return building(static_cast<std::uint32_t>(it - city_->placements.begin()));
    }
    auto& p = pieces_[thing];
    if (!p) p = std::make_shared<GridPiece>(engine, link_, *place, thing);
    return p;
}

void Grid::changed(const std::vector<std::pair<Vec3, std::string>>& names) {
    if (!sim_) return;
    auto& in = engine.interpreter();
    sim_->settleGround(*city_);
    for (const auto& [before, now] : sim_->takeMovedStops())
        for (const auto& s : stops_)
            if (s->site == before) {
                s->site = now;
                break;
            }
    const auto& built = sim_->transit().stops();
    std::vector<std::shared_ptr<GridStop>> gone;
    std::erase_if(stops_, [&](const auto& s) {
        if (built[s->site].built) return false;
        gone.push_back(s);
        return true;
    });
    for (const auto& s : gone) {
        in.fire(s, "onDestroy");
        s->destroy();
    }
    for (auto it = pieces_.begin(); it != pieces_.end();) {
        if (sim_->standing(it->first)) {
            ++it;
            continue;
        }
        it->second->destroy();
        it = pieces_.erase(it);
    }
    for (const auto& [at, name] : names) {
        if (const std::uint32_t site = sim_->transit().nearestSite(at, 2, RoadNetwork::Metro); site != Transit::kNone && built[site].built) sim_->transit().setStopName(site, name);
        for (const int way : {RoadNetwork::Water, RoadNetwork::Air})
            if (const std::uint32_t site = sim_->transit().nearestSite(at, 8, way); site != Transit::kNone && built[site].built) sim_->transit().setStopName(site, name);
        for (const Simulation::Thing t : sim_->builtThings())
            if (const auto p = sim_->standing(t); p && length(p->position - at) < 0.1f)
                if (const auto o = std::dynamic_pointer_cast<GridPiece>(thing(t))) o->props["name"] = Value(name);
    }
    // A stop the view or a tool asked for since it was built has its object
    // already: the scripts were still not told of it, and it had no label.
    std::vector<std::shared_ptr<GridStop>> fresh;
    for (std::uint32_t i = 0; i < built.size(); ++i)
        if (built[i].built)
            if (const auto s = stop(i); !s->announced) fresh.push_back(s);
    for (const auto& s : fresh) {
        s->announced = true;
        in.fire(shared_from_this(), "transportStopCreated", Value(), {object(s)});
    }
}

std::optional<Vec3> Grid::ground(float x, float y) const {
    const auto p = projection();
    const auto sightLine = sight(x, y);
    if (!sightLine) return std::nullopt;
    const Vec3 ray = *sightLine;
    // Down the ray until it goes under the ground, then closer.
    float before = 0;
    for (float t = 0; t < 3000; t += 4) {
        const Vec3 at = p->eye + ray * t;
        if (at.y > city_->groundHeight(at.x, at.z)) {
            before = t;
            continue;
        }
        float lo = before, hi = t;
        for (int i = 0; i < 12; ++i) {
            const float mid = (lo + hi) / 2;
            const Vec3 m = p->eye + ray * mid;
            (m.y > city_->groundHeight(m.x, m.z) ? lo : hi) = mid;
        }
        return p->eye + ray * hi;
    }
    return std::nullopt;
}

std::optional<std::pair<float, float>> Grid::viewSize() const {
    const auto p = projection();
    if (!p) return std::nullopt;
    return std::pair{p->width, p->height};
}

std::shared_ptr<GridThing> Grid::pick(float x, float y, bool stopsOnly, int transport) {
    if (!sim_ || !city_) return nullptr;
    // Vehicles and stops are small: the closest on the screen, within a size
    // that follows the distance (this project's own way; the engine asks its
    // renderer which model the pointer is on).
    const auto here = stopsOnly ? std::optional<Vec3>{} : ground(x, y);
    const bool below = underground();
    if (!here && !below && !stopsOnly) return nullptr;
    std::shared_ptr<GridThing> best;
    float least = 1e9f;
    // How far from the pointer on the screen, if within the size.
    const auto fits = [&](const std::optional<Vec3>& at, float height, float metres) -> std::optional<float> {
        if (!at || (below ? at->y > city_->groundHeight(at->x, at->z) - 3 :
                    !stopsOnly && (!here || Transit::distance(*at, *here) > metres * 4))) return std::nullopt;
        const Vec3 middle = *at + Vec3{0, height, 0};
        const auto a = project(middle), b = project(middle + projection()->right * metres);
        if (!a || !b) return std::nullopt;
        const float size = std::hypot(b->first - a->first, b->second - a->second), d = std::hypot(a->first - x, a->second - y);
        return d <= (stopsOnly ? std::max(size, 18.0f) : size) ? std::optional<float>(d) : std::nullopt;
    };
    const auto consider = [&](const std::shared_ptr<GridThing>& thing, float height, float metres) {
        if (const auto d = fits(thing->place(), height, metres); d && *d < least) {
            least = *d;
            best = thing;
        }
    };
    if (!stopsOnly) {
        std::vector<std::uint32_t> ids;
        for (const Transit::Line& l : sim_->transit().lines())
            for (const Transit::Vehicle& v : l.vehicles) ids.push_back(v.id);
        for (const std::uint32_t id : ids) consider(vehicle(id), 1.5f, 5);
        // The cars and the people of the city, as the original's query tool
        // takes them (secondaryview.script): their objects are made only for
        // the one picked.
        std::optional<std::uint32_t> car, walker, city;
        std::vector<Agent> parts;
        if (!below) {
            // The city's own trains, planes and ships (the engine's world
            // vehicles): the pointer on their length.
            const WorldVehicles& world = sim_->world();
            for (const WorldVehicles::Vehicle& v : world.vehicles()) {
                if (v.phase == WorldVehicles::Phase::Gone) continue;
                const float half = v.length() / 2;
                const float lift = v.kind == WorldVehicles::Kind::Boat ? 3.0f : 2.0f;
                const Vec3 at = world.middle(v);
                std::optional<float> d;
                if (v.kind == WorldVehicles::Kind::Airplane) {
                    // In the air it is far from the ground under the pointer:
                    // only its size on the screen counts.
                    const auto a = project(at), b = project(at + projection()->right * half);
                    if (a && b && std::hypot(a->first - x, a->second - y) <= std::hypot(b->first - a->first, b->second - a->second))
                        d = std::hypot(a->first - x, a->second - y);
                } else {
                    if (here && Transit::distance(at, *here) > half + 30) continue;
                    d = fits(at, lift, std::max(3.0f, half));
                }
                if (d && *d < least) {
                    least = *d;
                    city = v.id;
                }
            }
            for (const Traffic::Car& c : sim_->traffic().cars()) {
                // Line vehicles are picked above; driverless cars are the emergency services'.
                if ((c.driver == Traffic::kNone && !c.emergencyService) || c.at >= c.path.size()) continue;
                if (here && Transit::distance(sim_->network().position(c.path[c.at], c.s), *here) > 30) continue;
                parts.clear();
                sim_->traffic().appendAgents(c, parts);
                if (parts.empty()) continue;
                if (const auto d = fits(parts.front().position, 0.8f, 2.5f); d && *d < least) {
                    least = *d;
                    car = c.id;
                }
            }
            for (const Pedestrians::Person& p : sim_->pedestrians().people()) {
                if (here && Transit::distance(p.position, *here) > 4) continue;
                const Vec3 at{p.position.x, city_->groundHeight(p.position.x, p.position.z), p.position.z};
                if (const auto d = fits(at, 0.9f, 0.9f); d && *d < least) {
                    least = *d;
                    walker = p.serial;
                    car.reset();
                }
            }
        }
        if (walker) best = character(*walker);
        else if (car) best = this->car(*car);
        else if (city) best = worldVehicle(*city);
    }
    // The stop's model: the pointer on its sign, shelter or platform, on the
    // ground or at the height of a shelter (the engine asks its renderer
    // which model is under the pointer).
    const auto floor = below ? std::optional<Vec3>{} : ground(x, y);
    const auto onModel = [&](std::uint32_t site) -> std::optional<float> {
        if (!floor) return std::nullopt;
        const auto a = sim_->stopAgent(site, sim_->transit().stops()[site].look);
        if (!a || a->kind >= sim_->kinds().size() || !sim_->kinds()[a->kind].def) return std::nullopt;
        const ObjectDef& def = *sim_->kinds()[a->kind].def;
        const float c = std::cos(a->yaw), sn = std::sin(a->yaw), half = city_->map.cellSize / 2, margin = 1.0f;
        std::optional<float> best;
        for (const float h : {0.0f, 2.5f}) {
            const auto p = h == 0 ? floor : atHeight(x, y, a->position.y + h);
            if (!p) continue;
            const float dx = p->x - a->position.x, dz = p->z - a->position.z;
            const float u = dx * c - dz * sn, v = dx * sn + dz * c;
            if (std::abs(u) <= static_cast<float>(def.width) * half + margin && std::abs(v) <= static_cast<float>(def.length) * half + margin) {
                const float d = std::hypot(dx, dz);
                if (!best || d < *best) best = d;
            }
        }
        return best;
    };
    std::shared_ptr<GridThing> onStop;
    float nearest = 1e9f;
    for (const auto& s : stops_) {
        const auto& site = sim_->transit().sites()[s->site];
        if (site.removed || !sim_->transit().stops()[s->site].built || (transport >= 0 && site.way != transport)) continue;
        if (!below && site.position.y < city_->groundHeight(site.position.x, site.position.z) - 3) continue;
        consider(s, stopsOnly ? 2.0f : 1.0f, 4);
        if (const auto d = onModel(s->site); d && *d < nearest) {
            nearest = *d;
            onStop = s;
        }
    }
    // A marker or a vehicle right under the pointer wins; otherwise the model the pointer is on.
    if (!best && onStop) best = onStop;
    if (best || stopsOnly || below) return best;
    // The building whose ground the point is on.
    for (std::uint32_t i = 0; i < city_->placements.size(); ++i) {
        const Placement& p = city_->placements[i];
        if (p.def->type != "GRID_ITEM_BUILDING" || !sim_->standing(p.item)) continue;
        const float dx = here->x - p.position.x, dz = here->z - p.position.z;
        const float c = std::cos(p.yaw), s = std::sin(p.yaw), cell = city_->map.cellSize / 2;
        const float u = dx * c - dz * s, v = dx * s + dz * c;
        if (std::abs(u) <= static_cast<float>(p.def->width) * cell && std::abs(v) <= static_cast<float>(p.def->length) * cell) return building(i);
    }
    return nullptr;
}

void Grid::setModelMask(unsigned mask) {
    modelMask_ = mask;
    if (sim_) sim_->setModelMask(mask);
}

GridWorldVehicles::GridWorldVehicles(UiEngine& engine, Grid& grid) : Stub(engine, "vehicles"), grid_(grid) { visible = true; }

Value GridWorldVehicles::get(Interpreter& in, const std::string& name) {
    if (name == "enabled") return Value(enabled_);
    if (name == "count") return count(grid_.simulation() ? grid_.simulation()->world().vehicles().size() : 0);
    return Stub::get(in, name);
}

void GridWorldVehicles::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "enabled") {
        enabled_ = value.truthy();
        return apply();
    }
    Stub::set(in, name, value);
}

void GridWorldVehicles::apply() {
    Simulation* s = grid_.simulation();
    if (!s) return;
    s->world().setEnabled(enabled_);
    for (std::size_t k = 0; k < compositions_.size(); ++k) s->setWorldVehicles(static_cast<WorldVehicles::Kind>(k), compositions_[k]);
}

bool GridWorldVehicles::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    // setPassengerTrains(["engine", "car", ..., "!engine"], ...) adds a
    // composition per list (setAirplanes takes names: one model each); with
    // nothing, it clears the kind. As game.script's updateERA uses them.
    static const std::array<const char*, WorldVehicles::kKinds> setters{"setPassengerTrains", "setCargoTrains", "setAirplanes", "setBoats"};
    for (std::size_t k = 0; k < setters.size(); ++k) {
        if (name != setters[k]) continue;
        result = Value();
        auto& kept = compositions_[k];
        if (a.empty()) kept.clear();
        for (const Value& v : a) {
            std::vector<std::string> names;
            if (const auto list = v.list()) {
                for (const Value& n : list->items) names.push_back(n.toString());
            } else {
                names.push_back(v.toString());
            }
            if (!names.empty()) kept.push_back(std::move(names));
        }
        apply();
        return true;
    }
    if (name == "unspawnVehicles") {
        result = Value();
        if (Simulation* s = grid_.simulation()) s->world().clear();
        return true;
    }
    return Stub::call(in, name, a, result);
}

GridCitizens::GridCitizens(UiEngine& engine, Grid& grid) : Stub(engine, "citizens"), grid_(grid) { visible = true; }

Value GridCitizens::get(Interpreter& in, const std::string& name) {
    if (name == "count") return count(grid_.simulation() ? grid_.simulation()->citizens().count() : 0);
    if (name == "modelMask") return Value(static_cast<std::int64_t>(grid_.modelMask()));
    if (name == "carMultiplier" || name == "joblessRate") {
        const auto it = props.find(name);
        return it == props.end() ? Value(name == "carMultiplier" ? 1.0 : 0.0) : it->second;
    }
    return Stub::get(in, name);
}

void GridCitizens::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "modelMask") return grid_.setModelMask(static_cast<unsigned>(value.toInt()));
    Stub::set(in, name, value);
    apply();
}

void GridCitizens::apply() {
    Simulation* s = grid_.simulation();
    if (!s) return;
    if (const auto it = props.find("joblessRate"); it != props.end()) s->citizens().setJoblessRate(static_cast<int>(it->second.toInt()));
    if (const auto it = props.find("carMultiplier"); it != props.end()) {
        const auto drivers = static_cast<std::size_t>(s->driverShare(static_cast<float>(std::max(0.0, it->second.toFloat()))) * static_cast<double>(s->citizens().owners()));
        if (drivers != s->citizens().drivers()) s->setDrivers(drivers);
    }
    CitizenRules& rules = s->citizens().rules();
    const auto copy = [](auto& to, const auto& from) {
        for (std::size_t i = 0; i < to.size(); ++i)
            if (from[i]) to[i] = *from[i];
    };
    copy(rules.priceSignificance, significance_);
    copy(rules.reasons, reasons_);
    copy(rules.dutyProbability, duties_);
    if (!clusters_.empty() && grid_.city() && clustersWidth_ == grid_.city()->map.width &&
        clusters_.size() == std::size_t(grid_.city()->map.width) * grid_.city()->map.depth)
        s->citizens().setClusters(std::exchange(clusters_, {}));
}

bool GridCitizens::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "resetTraffic") {
        if (auto* simulation = grid_.simulation()) simulation->resetNativeTraffic();
        result = Value();
        return true;
    }
    const Simulation* s = grid_.simulation();
    const auto real = [&](std::size_t i) { return static_cast<float>(arg(a, i).toFloat()); };
    if (name == "setPriceSignificance" || name == "setReasonProbability") {
        // The rules the economy changes (economy.script); kept until the map is loaded.
        result = Value();
        const auto kind = static_cast<std::size_t>(arg(a, 0).toInt());
        if (kind >= kCitizenKinds) return true;
        if (name == "setPriceSignificance") significance_[kind] = real(1);
        else reasons_[kind] = CitizenRules::Reasons{real(1), real(2), real(3), real(4)};
        apply();
        return true;
    }
    if (name == "setClusterData") {
        // FUN_100ce8d0: an image of the map, a cell a pixel; its first channel
        // splits the city (the Berlin wall of scenario 4).
        result = Value();
        const std::string path = arg(a, 0).toString();
        const std::string file = path.starts_with("/") ? path.substr(1) : path;
        if (!engine.vfs().exists(file)) return true;
        try {
            const BmpImage image = BmpImage::parse(engine.vfs().read(file));
            clusters_.resize(std::size_t(image.width) * image.height);
            for (std::size_t i = 0; i < clusters_.size(); ++i) clusters_[i] = image.rgba[i * 4];
            clustersWidth_ = image.width;
        } catch (const std::exception& e) {
            log::warning("setClusterData " + path + ": " + e.what());
        }
        apply();
        return true;
    }
    if (name == "getCharacter") {
        // A model of that kind of citizen among those of the years in use
        // (game.script's addCharacter): the scenarios take its portraits.
        result = Value();
        if (!s) return true;
        const auto kind = static_cast<int>(arg(a, 0).toInt());
        std::vector<const std::string*> models;
        for (const CitizenRules::Character& c : s->citizens().rules().characters)
            if (c.citizen == kind && (c.eras & grid_.modelMask())) models.push_back(&c.model);
        if (!models.empty()) result = grid_.type(*models[random_.below(static_cast<std::uint32_t>(models.size()))]);
        return true;
    }
    if (name == "findCitizen" || name == "getRandomCitizen") {
        result = Value();
        const std::size_t all = s ? s->citizens().count() : 0;
        if (!all) return true;
        std::optional<std::uint32_t> id;
        if (name == "getRandomCitizen") {
            id = random_.below(static_cast<std::uint32_t>(all));
        } else {
            for (std::uint32_t i = 0; i < all && !id; ++i)
                if (s->citizens().identifier(i) == arg(a, 0).toInt()) id = i;
        }
        if (id) result = object(grid_.citizen(*id));
        return true;
    }
    const auto counted = [&](std::size_t n) {
        result = count(s ? n : 0);
        return true;
    };
    if (name == "count") return counted(s ? s->citizens().count() : 0);
    if (name == "getHomeCount") return counted(s ? s->citizens().count() : 0);
    // The trips of a class of citizens, or of all with -1.
    using Trips = Citizens::Trips;
    static constexpr std::pair<const char*, std::array<std::size_t, kCitizenKinds> Trips::*> kTrips[] = {
        {"getWalkCount", &Trips::walk},           {"getDriveCount", &Trips::drive},
        {"getTravelCount", &Trips::travel},       {"getCanTravelCount", &Trips::canTravel},
        {"getPriceTooHighCount", &Trips::priceTooHigh},
    };
    for (const auto& [method, member] : kTrips) {
        if (name != method) continue;
        if (!s) return counted(0);
        const auto& trips = s->citizens().trips().*member;
        const std::int64_t kind = a.empty() ? -1 : a[0].toInt();
        if (kind < 0) return counted(std::accumulate(trips.begin(), trips.end(), std::size_t{0}));
        return counted(static_cast<std::size_t>(kind) < trips.size() ? trips[static_cast<std::size_t>(kind)] : 0);
    }
    if (name == "resetTripCounts") {
        if (grid_.simulation()) grid_.simulation()->resetTrips();
        result = Value();
        return true;
    }
    if (name == "getUnemployment") {
        // Share without a job among the classes given.
        std::size_t jobless = 0, all = 0;
        for (const Value& v : a) {
            if (!s) break;
            jobless += s->citizens().joblessOf(static_cast<std::size_t>(v.toInt()));
            all += s->citizens().countOf(static_cast<std::size_t>(v.toInt()));
        }
        result = Value(all ? static_cast<double>(jobless) / static_cast<double>(all) : 0.0);
        return true;
    }
    return Stub::call(in, name, a, result);
}

// GridTimeline

namespace {

/// The title the time bar shows for an action of its own (the engine's
/// actions, their third function): a pattern of timebar.script's checkActions.
std::string actionTitle(const Timeline::Action& a) {
    switch (a.type) {
    case Timeline::Ground: // FUN_10103df0
        if (a.brush >= 1 && a.brush <= 8) return "%!13";
        if (a.brush == 9) return "%!14";
        if (a.brush >= 10 && a.brush <= 0x11) return "%!15";
        if (a.brush == 0x12) return "%!16";
        if (a.brush >= 0x13 && a.brush <= 0x16) return "%!" + std::to_string(a.brush - 0x13 + 17);
        return "%!21";
    case Timeline::Water: return a.value ? "%!22" : "%!23"; // FUN_10103f40
    case Timeline::Label8:
    case Timeline::Label16: return "%!24"; // FUN_10104180
    case Timeline::Value: return "%!25";   // FUN_10104350
    case Timeline::Remove: return "%!12";  // FUN_10103c60
    default: return "%!11";                // FUN_10103ad0, adding
    }
}

} // namespace

Value GridTimeline::get(Interpreter& in, const std::string& name) {
    if (name == "currentDay") return Value(currentDay_);
    return Stub::get(in, name);
}

void GridTimeline::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "currentDay") {
        currentDay_ = std::max<std::int64_t>(0, value.toInt());
        stroking_ = false;
    } else {
        Stub::set(in, name, value);
    }
}

Timeline::Day* GridTimeline::today(bool make) {
    if (!timeline_) {
        if (!make) return nullptr;
        timeline_.emplace();
    }
    auto& days = timeline_->days;
    const auto day = static_cast<std::uint32_t>(currentDay_);
    auto it = std::find_if(days.begin(), days.end(), [&](const Timeline::Day& d) { return d.day >= day; });
    if (it != days.end() && it->day == day) return &*it;
    if (!make) return nullptr;
    Timeline::Day d;
    d.day = day;
    return &*days.insert(it, std::move(d));
}

void GridTimeline::changed() {
    edited_ = true;
    engine.interpreter().fire(shared_from_this(), "onChange");
}

void GridTimeline::begin(const std::string& name) {
    stroking_ = false;
    if (open_) {
        ++nested_;
        return;
    }
    Timeline::Changes group;
    group.name = name;
    today(true)->groups.insert(today(true)->groups.begin(), std::move(group));
    open_ = true;
    changed();
}

void GridTimeline::add(Timeline::Action action) {
    stroking_ = false;
    Timeline::Day* day = today(true);
    if (open_ && !day->groups.empty()) {
        auto& actions = day->groups.front().actions;
        actions.insert(actions.begin(), std::move(action));
        return;
    }
    Timeline::Changes lone;
    lone.lone = true;
    lone.actions.push_back(std::move(action));
    day->groups.insert(day->groups.begin(), std::move(lone));
    changed();
}

void GridTimeline::end() {
    stroking_ = false;
    if (nested_) {
        --nested_;
        return;
    }
    if (!open_) return;
    open_ = false;
    if (Timeline::Day* day = today(false); day && !day->groups.empty() && day->groups.front().actions.empty()) day->groups.erase(day->groups.begin());
    changed();
}

void GridTimeline::stroke(int kind, int radius, int x, int strength, int z) {
    Timeline::Day* day = today(true);
    Timeline::Action* last = nullptr;
    if (stroking_ && !day->groups.empty()) {
        auto& group = day->groups.front();
        if (!group.actions.empty()) last = &group.actions.front();
    }
    if (!last || last->type != Timeline::Ground || last->brush != kind || last->radius != radius || last->strength != strength) {
        Timeline::Action a;
        a.type = Timeline::Ground;
        a.brush = static_cast<std::int8_t>(kind);
        a.radius = static_cast<std::int8_t>(radius);
        a.strength = static_cast<std::int16_t>(strength);
        add(std::move(a));
        day = today(true);
        last = &day->groups.front().actions.front();
    }
    last->points.emplace_back(static_cast<std::int16_t>(x), static_cast<std::int16_t>(z));
    stroking_ = true;
}

bool GridTimeline::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    const auto day = [&](std::size_t i) { return static_cast<std::uint32_t>(std::max<std::int64_t>(0, arg(a, i).toInt())); };
    result = Value();
    if (name == "loadFromFile") {
        const std::string path = arg(a, 0).toString();
        result = Value(false);
        timeline_.reset();
        open_ = stroking_ = edited_ = false;
        nested_ = 0;
        const auto text = engine.readFile(path);
        if (!text) return true;
        try {
            timeline_ = Timeline::parse(ByteView(reinterpret_cast<const std::uint8_t*>(text->data()), text->size()));
            currentDay_ = timeline_->savedDay;
            result = Value(true);
        } catch (const std::exception& e) {
            log::warning("timeline " + path + ": " + e.what());
        }
    } else if (name == "applyChanges") {
        // FUN_10105560: the days from the first argument to the second. The
        // engine also marks what comes within the third (182 days) and, with a
        // fourth, returns where the city's plans meet the player's network.
        result = Value::undefined();
        if (!timeline_) return true;
        const std::uint32_t from = day(0), to = day(1);
        const auto grid = engine.grid();
        if (!grid) return true;
        if (grid->running()) {
            result = grid->applyTimeline(in, *timeline_, to, a.size() > 3 && arg(a, 3).truthy() ? day(2) : 0);
            return true;
        }
        // A map being opened goes to that day from its file; the editor's
        // timeline, or a map that came from memory, changes the map as it is.
        if (!edited_ && grid->timelineTo(in, to)) return true;
        grid->applyToMap(in, *timeline_, from, to);
    } else if (name == "checkDay") {
        // FUN_10102230: whether a day, or a day of a range, changes the city.
        // Day 0 always does (the time bar's root state).
        const std::uint32_t from = day(0), to = a.size() > 1 ? day(1) : from;
        result = Value(from == 0 || (timeline_ && timeline_->changes(from, to)));
    } else if (name == "getActions") {
        // FUN_10103040: the titles of the day's actions, the newest first.
        auto list = std::make_shared<script::List>();
        if (const Timeline::Day* d = today(false)) {
            for (const Timeline::Changes& g : d->groups) {
                if (g.lone && !g.actions.empty() && g.actions.front().type == Timeline::WaterProfile) {
                    const auto kind = std::min(g.actions.front().value, 2u);
                    const auto language = in.evaluate("return MAIN.$language;", "opencim#water-language", nullptr).toString();
                    const std::array<const char*, 3> names = language == "fr" ? std::array{"Rivière", "Lac", "Mer"} :
                        language == "de" ? std::array{"Fluss", "See", "Meer"} :
                        language == "es" ? std::array{"Río", "Lago", "Mar"} : std::array{"River", "Lake", "Sea"};
                    list->items.emplace_back(names[kind]);
                } else list->items.emplace_back(g.lone && !g.actions.empty() ? actionTitle(g.actions.front()) : g.name);
            }
        }
        result = Value(list);
    } else if (name == "removeDay" || name == "removeLastAction" || name == "removeAction") {
        // FUN_10101330, FUN_101013a0, FUN_10101400: all of the day, its newest
        // action, or the one at that index (0 the newest). onChange.
        stroking_ = false;
        Timeline::Day* d = today(false);
        if (!d || d->groups.empty()) return true;
        if (name == "removeDay") {
            d->groups.clear();
        } else {
            const std::int64_t i = name == "removeAction" ? arg(a, 0).toInt() : 0;
            if (i < 0 || i >= static_cast<std::int64_t>(d->groups.size())) return true;
            d->groups.erase(d->groups.begin() + i);
        }
        open_ = false;
        nested_ = 0;
        changed();
    } else if (name == "clear") {
        // Every day (debug.script's flatten_timeline).
        if (timeline_) timeline_->days.clear();
        open_ = stroking_ = false;
        nested_ = 0;
        changed();
    } else if (name == "removeRedundantActions") {
        // FUN_10106320: the removals of the day that find nothing on the map,
        // which timebar.script has brought to the day before (FUN_10106490).
        // A group left empty goes too (*assumed*).
        stroking_ = false;
        Timeline::Day* d = today(false);
        const auto grid = engine.grid();
        if (!d || !grid || !grid->simulation()) return true;
        const GridMap map = grid->simulation()->saveMap();
        std::unordered_map<std::string, std::uint16_t> names;
        for (std::size_t i = 0; i < map.names.size(); ++i) names.emplace(map.names[i], static_cast<std::uint16_t>(i));
        const auto there = [&](const Timeline::ItemRef& ref) {
            const auto n = names.find(ref.name);
            if (n == names.end()) return false;
            return std::any_of(map.items.begin(), map.items.end(), [&](const GridMap::Item& item) {
                return item.name == n->second && item.x == static_cast<std::uint16_t>(ref.x) && item.z == static_cast<std::uint16_t>(ref.z) &&
                       item.rotation == (ref.rotation & 3);
            });
        };
        for (auto g = d->groups.begin(); g != d->groups.end();) {
            std::erase_if(g->actions, [&](const Timeline::Action& action) { return action.type == Timeline::Remove && !there(action.item); });
            g = g->actions.empty() ? d->groups.erase(g) : g + 1;
        }
        changed();
    } else if (name == "saveToFile") {
        // FUN_10103130, with the day the saved map is at (main.script sets
        // currentDay to 0 for the map of the editor): the days after it come again.
        Timeline out = timeline_.value_or(Timeline{});
        const auto grid = engine.grid();
        out.savedDay = static_cast<std::uint32_t>(currentDay_);
        if (grid && grid->running() && grid->simulation()) out.savedDay = grid->simulation()->timelineDay();
        std::erase_if(out.days, [](const Timeline::Day& d) { return d.groups.empty(); });
        if (!out.days.empty()) out.lastDay = std::max(out.lastDay, out.days.back().day + 1);
        const Bytes bytes = out.write();
        result = Value(engine.writeFile(arg(a, 0).toString(), std::string(bytes.begin(), bytes.end()), false));
    } else {
        return Stub::call(in, name, a, result);
    }
    return true;
}

void installGrid(UiEngine& engine) {
    engine.interpreter().define("new_gridTimeline", [&engine](Interpreter&, const Args& a) {
        auto t = std::make_shared<GridTimeline>(engine);
        t->attach(std::dynamic_pointer_cast<Module>(arg(a, 0).object()));
        return Value(std::static_pointer_cast<script::Object>(t));
    });
    for (const char* kind : {"gridPlayer", "editor"}) {
        const std::string name = kind;
        engine.interpreter().define("new_" + name, [&engine, name](Interpreter&, const Args& a) {
            auto p = std::make_shared<GridPlayer>(engine, name);
            p->attach(std::dynamic_pointer_cast<Module>(arg(a, 0).object()));
            engine.setPlayer(p);
            return Value(std::static_pointer_cast<script::Object>(p));
        });
    }
    engine.interpreter().define("new_grid", [&engine](Interpreter&, const Args& a) {
        auto g = std::make_shared<Grid>(engine);
        g->visible = true;
        g->attach(std::dynamic_pointer_cast<Module>(arg(a, 0).object()));
        engine.setGrid(g);
        // The scene runs what it holds, unless the scripts stopped it (menus, pause).
        engine.every(g, [grid = std::weak_ptr<Grid>(g)](double seconds) {
            const auto self = grid.lock();
            if (!self) return;
            for (std::shared_ptr<Module> m = self; m; m = m->parent())
                if (!m->enabled) return;
            self->advance(seconds);
        });
        return Value(std::static_pointer_cast<script::Object>(g));
    });
}

} // namespace ocim::ui
