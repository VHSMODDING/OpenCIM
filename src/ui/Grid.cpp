// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Grid.h"

#include "core/Log.h"
#include "core/Text.h"
#include "render/Camera.h"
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
    lines_ = std::make_shared<GridLines>(engine, link_);
}

Grid::~Grid() { link_->grid = nullptr; }

Value Grid::get(Interpreter& in, const std::string& name) {
    if (name == "width") return Value(static_cast<std::int64_t>(width_));
    if (name == "length") return Value(static_cast<std::int64_t>(length_));
    if (name == "citizens") return object(citizens_);
    if (name == "lines") return object(lines_);
    if (name == "timeSpeed") return Value(timeSpeed_);
    if (name == "disableEvents") return Value(disableEvents_);
    return Stub::get(in, name);
}

void Grid::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "width" || name == "length" || name == "citizens" || name == "lines") return; // read only
    if (name == "timeSpeed") {
        timeSpeed_ = std::max(0.0, value.toFloat());
        return;
    }
    if (name == "disableEvents") {
        disableEvents_ = value.truthy();
        if (sim_) sim_->setPaying(!disableEvents_);
        return;
    }
    Stub::set(in, name, value);
}

bool Grid::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "loadFromFile") {
        result = Value(load(in, arg(a, 0).toString()));
        return true;
    }
    if (name == "setSize") {
        // An empty map of that many cells (the editor's new map).
        width_ = static_cast<int>(arg(a, 0).toInt());
        length_ = static_cast<int>(arg(a, 1).toInt());
        result = Value();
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
    if (name == "findNames") {
        auto list = std::make_shared<script::List>();
        for (const std::string& n : findNames(toMap(vectorOf(arg(a, 0))), arg(a, 1).truthy())) list->items.emplace_back(n);
        result = Value(list);
        return true;
    }
    if (name == "findItem") {
        // The first object of that type on the map.
        const std::string type = typeName(arg(a, 0));
        result = Value();
        if (city_)
            for (std::size_t i = 0; i < city_->placements.size(); ++i)
                if (city_->placements[i].def->name == type) {
                    result = object(building(static_cast<std::uint32_t>(i)));
                    break;
                }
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
        // The engine draws the map seen from above into the texture. Each map
        // comes with that picture (`<map>.dds`, the menus' preview): it stands
        // in for the drawing, whatever the data mode (assumed).
        if (const auto t = std::dynamic_pointer_cast<TextureRef>(arg(a, 0).object()); t && city_) {
            if (!picture_.empty()) {
                t->path = picture_;
                std::tie(t->width, t->height) = engine.textureSize(picture_);
            }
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
        // What a script does not set has the engine's empty value.
        for (const char* whole : {"width", "height", "negHeight", "length", "flags", "connections", "diagonals", "type", "variation", "offsetx", "offsetz", "capacity"})
            if (name == whole) return Value(std::int64_t{0});
        for (const char* real : {"frontOffset", "rearOffset", "frontAnchor", "rearAnchor", "acceleration", "braking", "turning", "speed"})
            if (name == real) return Value(0.0);
        if (name == "displayName") return Value(std::string());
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
    if (name == "addVisitPlaces" && at == 8) { // GRID_VISIT_EMERGENCY: injuries, fire and police (FUN_100e8500)
        for (std::size_t v = 9; v <= 11; ++v) visits_[v] += arg(a, 1).toInt();
        result = Value();
        return true;
    }
    return places(homes_, "addHomePlaces", "getHomePlaces") || places(works_, "addWorkPlaces", "getWorkPlaces") ||
           places(visits_, "addVisitPlaces", "getVisitPlaces") || Stub::call(in, name, a, result);
}

bool Grid::load(Interpreter& in, const std::string& path) {
    const std::string file = path.starts_with("/") ? path.substr(1) : path;
    // A saved game, or a map of the player: their folder becomes part of the game's files.
    if (toLower(file).starts_with("userdata/") && file.rfind('/') != std::string::npos) engine.mountUserFolder(file.substr(0, file.rfind('/')));
    if (!engine.vfs().exists(file)) {
        // Maps of the player (userdata/maps, saves) come later.
        log::warning("grid: cannot open " + path);
        return false;
    }
    in.fire(shared_from_this(), "onLoadProgress", Value(), {Value(0.0)});
    try {
        city_ = std::make_unique<City>(City::load(engine.vfs(), file));
        in.fire(shared_from_this(), "onLoadProgress", Value(), {Value(0.5)});
        sim_ = std::make_unique<Simulation>(engine.vfs(), *city_, Simulation::Options{1, modelMask_, false}); // presimulate.script fills the streets
    } catch (const std::exception& e) {
        log::error("grid: " + path + ": " + e.what());
        sim_.reset();
        city_.reset();
        return false;
    }
    sim_->setScripted(true); // money, prices and wear are the scripts' business
    std::static_pointer_cast<GridCitizens>(citizens_)->apply();
    width_ = static_cast<int>(city_->map.width);
    length_ = static_cast<int>(city_->map.depth);
    makeLines();
    makeStops();
    // A saved game has no picture of its own: that of its city, by the $cityID of its map.scenario.
    picture_ = file.substr(0, file.rfind('.')) + ".dds";
    if (!engine.vfs().exists(picture_)) {
        picture_.clear();
        const std::string scenario = file.substr(0, file.rfind('.')) + ".scenario";
        const std::string id = engine.vfs().exists(scenario) ? scanAssignment(engine.vfs().readText(scenario), "$cityID") : "";
        const std::string city = id.size() > 2 && id.front() == '"' ? id.substr(1, id.size() - 2) : "";
        for (const auto& [key, f] : engine.vfs().files())
            if (!city.empty() && key.ends_with("/maps/" + toLower(city) + ".dds")) picture_ = f.path;
    }
    log::info("grid: " + path + ", " + std::to_string(width_) + " x " + std::to_string(length_) + " cells, " +
              std::to_string(city_->placements.size()) + " objects");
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
        const auto prop = [&](const char* name) -> Value {
            const auto it = camera->props.find(name);
            return it == camera->props.end() ? Value() : it->second;
        };
        View v;
        // The scripts' coordinates are metres from the middle of the map
        // (ui.script keeps the camera within 1.465 x the cells of the centre).
        const Vec3 p = vectorOf(prop("position"));
        const float halfW = static_cast<float>(city_->map.width) * city_->map.cellSize * 0.5f;
        const float halfL = static_cast<float>(city_->map.depth) * city_->map.cellSize * 0.5f;
        v.target = {p.x + halfW, p.y, p.z + halfL};
        if (const auto off = std::dynamic_pointer_cast<Vector>(prop("offset").object())) v.distance = length(off->v);
        // ui.script always turns it as quat(tilt, X) * quat(direction, Y):
        // for that product x/w = tan(tilt/2) and y/w = tan(direction/2).
        if (const auto q = std::dynamic_pointer_cast<Quat>(prop("orientation").object())) {
            v.tilt = 2.0f * std::atan2(q->x, q->w);
            v.direction = 2.0f * std::atan2(q->y, q->w);
            if (v.tilt > kPi) v.tilt -= 2 * kPi;
            if (v.tilt < -kPi) v.tilt += 2 * kPi;
            if (v.tilt < 0) { // the other sign of the same rotation
                v.tilt = -v.tilt;
                v.direction += kPi;
            }
        }
        if (const Value f = prop("fov"); f.isNumber()) v.fovDegrees = static_cast<float>(f.toFloat());
        return v;
    }
    return std::nullopt;
}

void Grid::advance(double seconds) {
    if (!sim_ || seconds * timeSpeed_ <= 0) return;
    sim_->update(static_cast<float>(seconds * timeSpeed_));
    report(seconds * timeSpeed_);
}

void Grid::makeStops() {
    if (!sim_) return;
    const auto& stops = sim_->transit().stops();
    for (std::uint32_t i = 0; i < stops.size(); ++i)
        if (stops[i].built) stop(i);
    const auto made = stops_;
    for (const auto& s : made) engine.interpreter().fire(shared_from_this(), "transportStopCreated", Value(), {object(s)});
}

void Grid::report(double seconds) {
    const Simulation::Happened happened = sim_->takeHappened();
    if (disableEvents_) return; // the streets fill up: nothing to tell
    auto& in = engine.interpreter();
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
}

Vec3 Grid::toScript(Vec3 p) const {
    if (!city_) return p;
    return {p.x - static_cast<float>(city_->map.width) * city_->map.cellSize * 0.5f, p.y, p.z - static_cast<float>(city_->map.depth) * city_->map.cellSize * 0.5f};
}

Vec3 Grid::toMap(Vec3 p) const {
    if (!city_) return p;
    return {p.x + static_cast<float>(city_->map.width) * city_->map.cellSize * 0.5f, p.y, p.z + static_cast<float>(city_->map.depth) * city_->map.cellSize * 0.5f};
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
    if (projected_ == engine.frame() && projection_) return projection_;
    projected_ = engine.frame();
    projection_.reset();
    const auto v = view();
    if (!v) return std::nullopt;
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

/// The roads and railways of a city, which the player cannot demolish.
static bool cityWay(const ObjectDef& def) {
    return isCarRoad(def) || def.type == "GRID_ITEM_SINGLE_TRACK" || def.type == "GRID_ITEM_DOUBLE_TRACK" || def.type.ends_with("_RAMP");
}

Simulation::Thing Grid::pickThing(float x, float y) const {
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
        if (in <= out && in < nearest) {
            nearest = in;
            best = thing;
        }
    };
    for (const Placement& p : city_->placements)
        if (!cityWay(*p.def) && sim_->standing(p.item)) consider(p.item, p);
    for (const Simulation::Thing t : sim_->builtThings()) consider(t, *sim_->standing(t));
    for (const auto& s : stops_)
        if (const Simulation::Thing t = sim_->thingOf(s->site); t == (Simulation::kStopThing | s->site))
            if (const auto p = sim_->standing(t)) consider(t, *p);
    // The pillar of a bridge stands for the bridge.
    const auto whole = sim_->standing(sim_->wholeOf(best));
    return whole && !cityWay(*whole->def) ? sim_->wholeOf(best) : Simulation::kNothing;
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
    if (!(thing & (Simulation::kBuiltThing | Simulation::kRailThing | Simulation::kStopThing))) {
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
    std::vector<std::shared_ptr<GridStop>> fresh;
    for (std::uint32_t i = 0; i < built.size(); ++i)
        if (built[i].built && std::none_of(stops_.begin(), stops_.end(), [&](const auto& s) { return s->site == i; })) fresh.push_back(stop(i));
    for (const auto& s : fresh) in.fire(shared_from_this(), "transportStopCreated", Value(), {object(s)});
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

std::shared_ptr<GridThing> Grid::pick(float x, float y, bool stopsOnly) {
    if (!sim_ || !city_) return nullptr;
    // Vehicles and stops are small: the closest on the screen, within a size
    // that follows the distance (this project's own way; the engine asks its
    // renderer which model the pointer is on).
    const auto here = ground(x, y);
    const bool below = underground();
    if (!here && !below) return nullptr;
    std::shared_ptr<GridThing> best;
    float least = 1e9f;
    const auto consider = [&](const std::shared_ptr<GridThing>& thing, float height, float metres) {
        const auto at = thing->place();
        if (!at || (below ? at->y > city_->groundHeight(at->x, at->z) - 3 : Transit::distance(*at, *here) > metres * 4)) return;
        const Vec3 middle = *at + Vec3{0, height, 0};
        const auto a = project(middle), b = project(middle + projection()->right * metres);
        if (!a || !b) return;
        const float size = std::hypot(b->first - a->first, b->second - a->second), d = std::hypot(a->first - x, a->second - y);
        if (d <= size && d < least) {
            least = d;
            best = thing;
        }
    };
    if (!stopsOnly) {
        std::vector<std::uint32_t> ids;
        for (const Transit::Line& l : sim_->transit().lines())
            for (const Transit::Vehicle& v : l.vehicles) ids.push_back(v.id);
        for (const std::uint32_t id : ids) consider(vehicle(id), 1.5f, 5);
    }
    for (const auto& s : stops_) consider(s, 1, 4);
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
        const auto drivers = static_cast<std::size_t>(std::max(0.0, it->second.toFloat()) * static_cast<double>(s->citizens().owners()));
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
}

bool GridCitizens::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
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
    if (name == "findCitizen" || name == "getRandomCitizen") {
        result = Value();
        const std::size_t all = s ? s->citizens().count() : 0;
        if (!all) return true;
        std::optional<std::uint32_t> id;
        if (name == "getRandomCitizen") {
            id = random_.below(static_cast<std::uint32_t>(all));
        } else {
            for (std::uint32_t i = 0; i < all && !id; ++i)
                if (GridCitizen::idNumber(i) == arg(a, 0).toInt()) id = i;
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

namespace {

/// `new_gridTimeline()`: the changes a map goes through over the years
/// (`<map>.timeline`, roads and buildings the city adds). OpenCiM does not
/// read that file yet, so the timeline has no change: nothing to apply, no
/// marked day, no action, which is what a map without a timeline gives.
class GridTimeline : public Stub {
public:
    GridTimeline(UiEngine& engine) : Stub(engine, "gridTimeline") { visible = true; }
    Value get(Interpreter& in, const std::string& name) override {
        if (name == "currentDay") return Value(currentDay_);
        return Stub::get(in, name);
    }
    void set(Interpreter& in, const std::string& name, const Value& value) override {
        if (name == "currentDay") currentDay_ = value.toInt();
        else Stub::set(in, name, value);
    }
    bool call(Interpreter& in, const std::string& name, const Args& a, Value& result) override {
        if (name == "loadFromFile") {
            log::warning("timeline: the changes of " + arg(a, 0).toString() + " are not applied yet");
            loaded_ = engine.readFile(arg(a, 0).toString()).value_or("");
            result = Value(false);
        } else if (name == "applyChanges") {
            result = Value::undefined(); // no zone conflict, nothing changed
        } else if (name == "checkDay") {
            result = Value(false);
        } else if (name == "getActions") {
            result = Value(std::make_shared<script::List>());
        } else if (name == "saveToFile") {
            // Kept as it was read: its changes are not applied yet.
            result = Value(engine.writeFile(arg(a, 0).toString(), loaded_, false));
        } else if (name == "clear" || name == "removeAction" || name == "removeDay" || name == "removeLastAction" ||
                   name == "removeRedundantActions") {
            result = Value();
        } else {
            return Stub::call(in, name, a, result);
        }
        return true;
    }

private:
    std::int64_t currentDay_ = 0;
    std::string loaded_; ///< the file as read
};

} // namespace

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
