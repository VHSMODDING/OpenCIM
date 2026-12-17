// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Grid.h"

#include "core/Log.h"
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
    citizens_ = std::make_shared<GridCitizens>(engine, *this);
    lines_ = std::make_shared<Stub>(engine, "lines");
    lines_->visible = true;
}

Grid::~Grid() = default;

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
            t.object = std::make_shared<Stub>(engine, type);
            t.object->visible = true;
        }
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
            const std::string dds = city_->path.substr(0, city_->path.rfind('.')) + ".dds";
            if (engine.vfs().exists(dds)) {
                t->path = dds;
                std::tie(t->width, t->height) = engine.textureSize(dds);
            }
        }
        result = Value();
        return true;
    }
    if (name == "saveToFile") {
        log::warning("grid: saving a map is not done yet (" + arg(a, 0).toString() + ")");
        result = Value(false);
        return true;
    }
    return Stub::call(in, name, a, result);
}

bool Grid::load(Interpreter& in, const std::string& path) {
    const std::string file = path.starts_with("/") ? path.substr(1) : path;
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
    width_ = static_cast<int>(city_->map.width);
    length_ = static_cast<int>(city_->map.depth);
    makeLines();
    log::info("grid: " + path + ", " + std::to_string(width_) + " x " + std::to_string(length_) + " cells, " +
              std::to_string(city_->placements.size()) + " objects");
    in.fire(shared_from_this(), "onLoadProgress", Value(), {Value(1.0)});
    return true;
}

void Grid::makeLines() {
    lines_->children.clear();
    if (!sim_) return;
    for (const Transit::Line& l : sim_->transit().lines()) {
        auto line = std::make_shared<GridLine>(engine, *this, l.id);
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
    if (sim_ && seconds * timeSpeed_ > 0) sim_->update(static_cast<float>(seconds * timeSpeed_));
}

void Grid::setModelMask(unsigned mask) {
    modelMask_ = mask;
    if (sim_) sim_->setModelMask(mask);
}

GridLine::GridLine(UiEngine& engine, Grid& grid, std::uint32_t id) : Stub(engine, "transportLine"), id(id), grid_(grid) {}

Value GridLine::get(Interpreter& in, const std::string& name) {
    const Transit::Line* l = grid_.simulation() ? grid_.simulation()->transit().line(id) : nullptr;
    if (l) {
        if (name == "type") return Value(static_cast<std::int64_t>(l->transport));
        if (name == "active") return Value(l->active);
        if (name == "id") return Value(static_cast<std::int64_t>(l->id));
    }
    return Stub::get(in, name);
}

void GridLine::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "active" && grid_.simulation()) {
        grid_.simulation()->setLineActive(id, value.truthy());
        return;
    }
    Stub::set(in, name, value);
}

bool GridLine::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    const Transit::Line* l = grid_.simulation() ? grid_.simulation()->transit().line(id) : nullptr;
    if (name == "getVehicles") {
        auto list = std::make_shared<script::List>();
        if (l)
            for (std::size_t i = 0; i < l->vehicles.size(); ++i) {
                auto v = std::make_shared<Stub>(engine, "vehicle");
                v->props["index"] = count(i);
                list->items.emplace_back(std::static_pointer_cast<script::Object>(v));
            }
        result = Value(list);
        return true;
    }
    if (name == "getStopCount") {
        result = count(l ? l->stops.size() : 0);
        return true;
    }
    return Stub::call(in, name, a, result);
}

GridCitizens::GridCitizens(UiEngine& engine, Grid& grid) : Stub(engine, "citizens"), grid_(grid) { visible = true; }

Value GridCitizens::get(Interpreter& in, const std::string& name) {
    if (name == "count") return count(grid_.simulation() ? grid_.simulation()->citizens().count() : 0);
    if (name == "modelMask") return Value(static_cast<std::int64_t>(grid_.modelMask()));
    return Stub::get(in, name);
}

void GridCitizens::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "modelMask") grid_.setModelMask(static_cast<unsigned>(value.toInt()));
    else Stub::set(in, name, value);
}

bool GridCitizens::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    const Simulation* s = grid_.simulation();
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

Value GridPlayer::get(Interpreter& in, const std::string& name) {
    try {
        return Control::get(in, name);
    } catch (const script::ScriptError&) {
    }
    engine.stub(className() + "." + name);
    auto child = std::make_shared<Stub>(engine, name);
    child->visible = true;
    props[name] = Value(std::static_pointer_cast<script::Object>(child));
    return props[name];
}

void GridPlayer::set(Interpreter& in, const std::string& name, const Value& value) {
    try {
        Control::set(in, name, value);
    } catch (const script::ScriptError&) {
        props[name] = value;
    }
}

bool GridPlayer::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (Control::call(in, name, a, result)) return true;
    engine.stub(className() + "." + name + "()");
    result = Value();
    return true;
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
            result = Value(false);
        } else if (name == "applyChanges") {
            result = Value::undefined(); // no zone conflict, nothing changed
        } else if (name == "checkDay") {
            result = Value(false);
        } else if (name == "getActions") {
            result = Value(std::make_shared<script::List>());
        } else if (name == "saveToFile") {
            result = Value(false);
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
