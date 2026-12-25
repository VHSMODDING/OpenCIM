// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/TransitObjects.h"

#include "ui/Grid.h"
#include "ui/UiEngine.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace ocim::ui {

namespace {

using script::Interpreter;
using Args = std::vector<Value>;

const Value& arg(const Args& a, std::size_t i) {
    static const Value none;
    return i < a.size() ? a[i] : none;
}

Value count(std::size_t n) { return Value(static_cast<std::int64_t>(n)); }
Value whole(int n) { return Value(static_cast<std::int64_t>(n)); }
Value object(const std::shared_ptr<script::Object>& o) { return o ? Value(o) : Value(); }

/// The lines a mask of TRANSPORTLINE_MASK_* names.
bool masked(std::int64_t mask, int transport) { return (mask >> transport & 1) != 0; }

constexpr double kJammed = 180; ///< seconds still before onJammed (FUN_101152a0)

} // namespace

// GridThing

GridThing::GridThing(UiEngine& engine, std::string name, std::shared_ptr<GridLink> link) : Stub(engine, std::move(name)), link_(std::move(link)) {}

Simulation* GridThing::sim() const { return link_->grid ? link_->grid->simulation() : nullptr; }

bool GridThing::forceSounds() const {
    const auto it = props.find("forceSounds");
    return !destroyed && it != props.end() && it->second.truthy();
}

Value GridThing::get(Interpreter& in, const std::string& name) {
    if ((name == "position" || name == "globalPos") && grid())
        if (const auto p = place()) return makeVector(grid()->toScript(*p));
    return Stub::get(in, name);
}

bool GridThing::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "hasMember") {
        const std::string member = arg(a, 0).toString();
        result = Value(has(member) || props.contains(member));
    } else if (name == "getModel") {
        result = grid() ? grid()->type(model()) : Value();
    } else if (name == "hasInstance") {
        result = Value(place().has_value());
    } else if (name == "playSound") {
        // linepanel.script plays the ticket sound on the vehicle that earned it.
        // Keep its 3D distances and the secondary view's forceSounds property.
        const auto o = std::dynamic_pointer_cast<Module>(arg(a, 0).object());
        if (o && !o->destroyed && o->audible && engine.soundsEnabled() && sim()) {
            if (const auto at = place()) {
                ObjectDef::Sound sound;
                sound.path = o->get(in, "filename").toString();
                sound.volume = static_cast<float>(o->get(in, "volume").toFloat());
                if (const auto it = o->props.find("minDistance"); it != o->props.end())
                    sound.minDistance = static_cast<float>(it->second.toFloat());
                if (const auto it = o->props.find("maxDistance"); it != o->props.end())
                    sound.maxDistance = static_cast<float>(it->second.toFloat());
                sim()->playSound({std::move(sound), *at, soundSource(), forceSounds(),
                    static_cast<float>(o->get(in, "pitch").toFloat())});
            }
        }
        result = Value();
    } else {
        return Stub::call(in, name, a, result);
    }
    return true;
}

std::uint32_t GridVehicle::soundSource() const {
    const auto* v = vehicle();
    return v ? v->car : Traffic::kNone;
}

// GridLines

bool GridLines::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    Simulation* s = sim();
    const auto lineOf = [](const std::shared_ptr<Module>& m) {
        const auto l = std::dynamic_pointer_cast<GridLine>(m);
        return l && !l->destroyed ? l->line() : nullptr;
    };
    if (name == "createLine") {
        if (!s) return Stub::call(in, name, a, result);
        // Open, without a stop; the script says which kind (linepanel.script).
        const auto line = std::make_shared<GridLine>(engine, link_, s->transit().createLine(0, false));
        line->visible = true;
        line->attach(std::static_pointer_cast<Module>(shared_from_this()));
        result = object(line);
    } else if (name == "getStopCount") {
        result = count(grid() ? grid()->stops().size() : 0);
    } else if (name == "getStop") {
        const std::int64_t i = arg(a, 0).toInt();
        const bool known = grid() && i >= 0 && static_cast<std::size_t>(i) < grid()->stops().size();
        result = known ? object(grid()->stops()[static_cast<std::size_t>(i)]) : Value();
    } else if (name == "countLines") {
        const std::int64_t mask = a.empty() ? -1 : a[0].toInt();
        std::size_t n = 0;
        for (const auto& c : children)
            if (const auto* l = lineOf(c)) n += masked(mask, l->transport) && (!arg(a, 1).truthy() || l->active);
        result = count(n);
    } else if (name == "stopExists") {
        // A stop of that kind already has the name.
        const std::int64_t kind = arg(a, 0).toInt();
        const std::string wanted = arg(a, 1).toString();
        bool found = false;
        if (s)
            for (std::size_t i = 0; i < s->transit().stops().size(); ++i) {
                const Transit::Stop& stop = s->transit().stops()[i];
                found |= stop.built && s->transit().sites()[i].way == kind && stop.name == wanted;
            }
        result = Value(found);
    } else if (name == "countStops") {
        // (mask, on active lines only, model name). Original scenarios use
        // the translated display name, shared by a stop's road variants.
        // Keep accepting the internal model name as well.
        const std::int64_t mask = a.empty() ? -1 : a[0].toInt();
        const std::string wanted = a.size() > 2 ? a[2].toString() : std::string();
        std::size_t n = 0;
        if (s && grid())
            for (const auto& stop : grid()->stops()) {
                if (!masked(mask, s->transit().sites()[stop->site].way)) continue;
                if (!wanted.empty() && stop->model() != wanted &&
                    in.member(grid()->type(stop->model()), "displayName").toString() != wanted) continue;
                if (!arg(a, 1).truthy()) {
                    ++n;
                    continue;
                }
                n += std::any_of(children.begin(), children.end(), [&](const auto& c) {
                    const auto* l = lineOf(c);
                    return l && l->active && masked(mask, l->transport) && std::find(l->stops.begin(), l->stops.end(), stop->site) != l->stops.end();
                });
            }
        result = count(n);
    } else if (name == "routeExists") {
        // (mask, from, to): one can travel by those lines; (mask, position):
        // how many stops of lines in service are in reach.
        const auto kinds = static_cast<unsigned>(arg(a, 0).toInt());
        const bool isPlace = std::dynamic_pointer_cast<Vector>(arg(a, 2).object()) != nullptr;
        result = Value(false);
        if (s && grid() && isPlace) {
            result = Value(s->transit().plan(grid()->toMap(vectorOf(a[1])), grid()->toMap(vectorOf(a[2])), Transit::Rider{}, 1e9f, kinds).has_value());
        } else if (s && grid()) {
            const Vec3 p = grid()->toMap(vectorOf(arg(a, 1)));
            std::size_t n = 0;
            for (const Transit::Line& l : s->transit().lines()) {
                if (!l.active || !l.closed || !masked(static_cast<std::int64_t>(kinds), l.transport)) continue;
                for (const std::uint32_t stop : l.stops) n += Transit::distance(s->transit().sites()[stop].position, p) <= Transit::catchment(l.transport);
            }
            result = count(n);
        }
    } else {
        return GridThing::call(in, name, a, result);
    }
    return true;
}

// GridLine

const Transit::Line* GridLine::line() const { return sim() ? sim()->transit().line(id) : nullptr; }

Value GridLine::get(Interpreter& in, const std::string& name) {
    if (const Transit::Line* l = line()) {
        if (name == "type") return whole(l->transport);
        if (name == "active") return Value(l->active);
        if (name == "serviceStart") return Value(l->serviceStart);
        if (name == "serviceEnd") return Value(l->serviceEnd);
        if (name == "serviceOpen") return Value(l->serviceOpen);
        if (name == "id") return Value(static_cast<std::int64_t>(l->id));
        if (name == "stopCount") return count(l->stops.size());
        if (name == "isClosed") return Value(l->closed && !l->stops.empty());
        if (name == "hasTempStops") return Value(tentative);
        if (name == "passengersTransported") return count(l->carried);
        if (name == "ticketPrice") return Value(static_cast<std::int64_t>(std::lround(sim()->transit().ticket(*l))));
    }
    return GridThing::get(in, name);
}

void GridLine::set(Interpreter& in, const std::string& name, const Value& value) {
    Simulation* s = sim();
    if (s && (name == "serviceStart" || name == "serviceEnd")) {
        if (const auto* l = line())
            s->transit().setServiceHours(id, name == "serviceStart" ? static_cast<int>(value.toInt()) : l->serviceStart,
                                       name == "serviceEnd" ? static_cast<int>(value.toInt()) : l->serviceEnd);
    } else if (s && name == "active") {
        s->setLineActive(id, value.truthy());
    } else if (s && name == "type") {
        s->transit().setTransport(id, std::clamp(static_cast<int>(value.toInt()), 0, 4));
    } else if (s && name == "ticketPrice") {
        s->transit().setTicket(id, static_cast<float>(value.toFloat()));
    } else if (name != "stopCount" && name != "isClosed" && name != "hasTempStops" && name != "passengersTransported") {
        GridThing::set(in, name, value);
    }
}

bool GridLine::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    const Transit::Line* l = line();
    if (!l || !grid()) return GridThing::call(in, name, a, result);
    Transit& transit = sim()->transit();
    const auto index = [&](std::size_t i) { return static_cast<std::size_t>(std::max<std::int64_t>(0, arg(a, i).toInt())); };
    const bool inside = !a.empty() && a[0].isNumber() && a[0].toInt() >= 0 && index(0) < l->stops.size();
    result = Value();
    if (name == "setServiceHours") {
        if (a.size() == 2) transit.setServiceHours(id, static_cast<int>(a[0].toInt()), static_cast<int>(a[1].toInt()));
    } else if (name == "getStop") {
        if (inside) result = object(grid()->stop(l->stops[index(0)]));
    } else if (name == "getStopCount") {
        result = count(l->stops.size());
    } else if (name == "deleteStop") {
        if (inside) transit.shorten(id, index(0));
    } else if (name == "moveStop") {
        transit.swapStops(id, index(0), index(1));
    } else if (name == "getVehicles") {
        auto list = std::make_shared<script::List>();
        std::vector<std::uint32_t> ids;
        for (const Transit::Vehicle& v : l->vehicles) ids.push_back(v.id);
        for (const std::uint32_t v : ids) list->items.push_back(object(grid()->vehicle(v)));
        result = Value(list);
    } else if (name == "addVehicle") {
        const std::string type = Grid::typeName(arg(a, 0));
        const auto& types = transit.types();
        const auto it = std::find_if(types.begin(), types.end(), [&](const auto& t) { return t.name == type; });
        if (it != types.end() && transit.addVehicle(id, static_cast<std::uint16_t>(it - types.begin()))) result = object(grid()->vehicle(l->vehicles.back().id));
        else in.fail("addVehicle: \"" + type + "\" does not run on this line");
    } else if (name == "getPassengersTransported" || name == "getWaitingTime") {
        const bool waits = name == "getWaitingTime";
        result = waits ? Value(0.0) : count(0);
        if (inside)
            if (const auto it = l->use.find(l->stops[index(0)]); it != l->use.end()) result = waits ? Value(it->second.waited) : count(it->second.carried);
    } else if (name == "calculateLength") {
        double metres = 0;
        for (const Transit::Hop& h : l->hops) metres += h.length;
        result = Value(metres);
    } else if (name == "calculateCoverage") {
        // Share of the buildings within the catchment area of a stop.
        std::size_t near = 0, all = 0;
        const float reach = Transit::catchment(l->transport);
        for (const Placement& p : grid()->city()->placements) {
            if (p.def->type != "GRID_ITEM_BUILDING") continue;
            ++all;
            near += std::any_of(l->stops.begin(), l->stops.end(), [&](std::uint32_t s) { return Transit::distance(transit.sites()[s].position, p.position) <= reach; });
        }
        result = Value(all ? static_cast<double>(near) / static_cast<double>(all) : 0.0);
    } else if (name == "countConnectedStops") {
        result = count(transit.connectedStops(*l, static_cast<unsigned>(arg(a, 0).toInt())));
    } else {
        return GridThing::call(in, name, a, result);
    }
    return true;
}

void GridLine::destroy() {
    if (destroyed) return;
    const auto keep = shared_from_this();
    if (const Transit::Line* l = line()) {
        std::vector<std::uint32_t> ids;
        for (const Transit::Vehicle& v : l->vehicles) ids.push_back(v.id);
        for (const std::uint32_t v : ids)
            if (const auto vehicle = grid()->vehicle(v)) {
                engine.interpreter().fire(vehicle, "onDestroy");
                vehicle->destroy();
            }
        if (sim()) sim()->removeLine(id);
    }
    Module::destroy();
}

// GridVehicle

const Transit::Vehicle* GridVehicle::vehicle() const {
    if (!sim()) return nullptr;
    const auto [line, index] = sim()->transit().locate(id);
    return line ? &line->vehicles[index] : nullptr;
}

std::optional<Vec3> GridVehicle::place() const {
    const Transit::Vehicle* v = vehicle();
    if (!v || v->car == Transit::kNone) return std::nullopt;
    const auto p = sim()->vehiclePlace(v->car);
    return p ? std::optional<Vec3>(p->first) : std::nullopt;
}

std::string GridVehicle::model() const {
    const Transit::Vehicle* v = vehicle();
    return v ? sim()->transit().types()[v->type].name : std::string();
}

bool GridVehicle::has(const std::string& m) const {
    for (const char* own : {"isVehicle", "passengerCount", "capacity", "condition", "attractiveness", "travelDistance", "passengersTransported", "stopTime", "line", "broken"})
        if (m == own) return true;
    return GridThing::has(m);
}

Value GridVehicle::get(Interpreter& in, const std::string& name) {
    if (name == "isVehicle") return Value(true);
    if (const Transit::Vehicle* v = vehicle()) {
        if (name == "passengerCount") return count(v->aboard.size());
        if (name == "capacity") return whole(sim()->transit().types()[v->type].capacity);
        if (name == "condition") return Value(static_cast<double>(v->condition));
        if (name == "travelDistance") return Value(v->metres);
        if (name == "passengersTransported") return count(v->carried);
        if (name == "broken") return Value(v->broken > 0);
        if (name == "stopTime") return Value(static_cast<double>(std::max(0.0f, v->broken > 0 ? v->broken : v->timer)));
        if (name == "line") return object(grid()->line(sim()->transit().locate(id).first->id));
        // Off the road it has no place: the first stop of its line, or the middle of the map.
        if ((name == "position" || name == "globalPos") && !place()) {
            if (v->stop != Transit::kNone) return makeVector(grid()->toScript(sim()->transit().sites()[v->stop].position));
            return makeVector({});
        }
    }
    return GridThing::get(in, name);
}

void GridVehicle::set(Interpreter& in, const std::string& name, const Value& value) {
    if (Simulation* s = sim()) {
        const auto [line, index] = s->transit().locate(id);
        if (line) {
            const float condition = line->vehicles[index].condition;
            if (name == "condition") return s->transit().setCondition(line->id, index, static_cast<float>(value.toFloat()));
            if (name == "travelDistance") return s->transit().setCondition(line->id, index, condition, value.toFloat());
            if (name == "passengersTransported")
                return s->transit().setCondition(line->id, index, condition, std::nullopt, static_cast<std::size_t>(std::max<std::int64_t>(0, value.toInt())));
            if (name == "stopTime") return s->transit().repair({line->id, index}, static_cast<float>(value.toFloat()));
            // OpenCiM's realistic wear: the maintenance level of its kind, for the breakdowns.
            if (name == "opencimUpkeep") {
                s->transit().setUpkeep(line->id, index, static_cast<float>(value.toFloat()));
                return;
            }
        }
    }
    GridThing::set(in, name, value);
}

bool GridVehicle::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    result = Value();
    if (name == "isSpawned") {
        const Transit::Vehicle* v = vehicle();
        spawned_ = v && v->car != Transit::kNone;
        result = Value(spawned_);
    } else if (name == "addTrailer" || name == "getCitizen") {
        // OpenCiM's vehicles come with their trailers; nobody in particular drives them.
    } else if (name == "getID") {
        result = Value(static_cast<std::int64_t>(id));
    } else if (name == "opencimOperatingCost") {
        const auto* v = vehicle();
        const int premium = v ? sim()->transit().types()[v->type].operatingPremium : 0;
        result = Value(Company::operatingCost(arg(a, 0).toInt(), premium));
    } else if (name == "opencimWear") {
        // OpenCiM's realistic wear at the end of a month, called by player.script
        // with the option: (reliability, maintenance level, age in years), the
        // new condition back.
        if (Simulation* s = sim()) {
            const auto [line, index] = s->transit().locate(id);
            if (line)
                result = Value(static_cast<double>(s->transit().wearMonth(line->id, index, static_cast<float>(arg(a, 0).toFloat()),
                                                                          static_cast<int>(std::lround(arg(a, 1).toFloat())), arg(a, 2).toFloat())));
        }
    } else {
        return GridThing::call(in, name, a, result);
    }
    return true;
}

void GridVehicle::destroy() {
    if (destroyed) return;
    const auto keep = shared_from_this();
    if (Simulation* s = sim())
        if (const auto [line, index] = s->transit().locate(id); line) s->transit().removeVehicle(line->id, index, s->traffic());
    Module::destroy();
}

void GridVehicle::report(double seconds) {
    const Transit::Vehicle* v = vehicle();
    if (!v || destroyed) return;
    Interpreter& in = engine.interpreter();
    const auto self = shared_from_this();
    const bool spawned = v->car != Transit::kNone, broken = v->broken > 0, standing = v->standing;
    const auto [line, index] = sim()->transit().locate(id);
    const bool running = line->active && line->closed;
    const std::optional<Vec3> at = place();
    if (spawned && !standing && !broken && at && last_ && Transit::distance(*at, *last_) < 0.1f) still_ += seconds;
    else still_ = 0, jammed_ = false;
    last_ = at;
    // The way to the next stop, from where it stands.
    std::optional<Vec3> unreachable;
    if (running && standing && line->stops.size() > 1)
        for (std::size_t i = 0; i < line->stops.size() && i < line->hops.size(); ++i)
            if (line->stops[i] == v->stop && line->hops[i].route.empty()) unreachable = sim()->transit().sites()[line->stops[(i + 1) % line->stops.size()]].position;

    // The handlers may do anything, remove the vehicle included: `v` is not used any more.
    if (spawned != spawned_) {
        spawned_ = spawned;
        in.fire(self, spawned ? "onSpawn" : "onUnspawn");
    }
    if (broken_ && !broken) in.fire(self, "onFixed");
    broken_ = broken;
    if (still_ >= kJammed && !jammed_) {
        jammed_ = true;
        in.fire(self, "onJammed");
    }
    if (unreachable && !lost_ && grid()) in.fire(self, "onCannotReach", Value(), {makeVector(grid()->toScript(*unreachable))});
    lost_ = unreachable.has_value();
}

// GridStop

std::optional<Vec3> GridStop::place() const { return sim() ? std::optional<Vec3>(sim()->transit().sites()[site].position) : std::nullopt; }

std::string GridStop::model() const {
    if (!sim()) return {};
    return planned ? sim()->stopModel(site, *planned) : sim()->stopModel(site);
}


bool GridStop::has(const std::string& m) const {
    for (const char* own : {"passengerCount", "attractiveness", "mood", "catchmentArea", "type"})
        if (m == own) return true;
    return GridThing::has(m);
}

Value GridStop::get(Interpreter& in, const std::string& name) {
    if (Simulation* s = sim()) {
        const Transit::Stop& stop = s->transit().stops()[site];
        if (name == "type") return whole(s->transit().sites()[site].way);
        if (name == "name" && planned) {
            const auto it = props.find(name);
            return it == props.end() ? Value(std::string()) : it->second;
        }
        if (name == "name") return Value(stop.name);
        if (name == "passengerCount") return count(stop.queue.size());
        if (name == "attractiveness") return Value(static_cast<double>(s->transit().attractiveness(site)));
        if (name == "mood") return whole(s->transit().mood(site));
        if (name == "catchmentArea") return Value(static_cast<double>(Transit::catchment(s->transit().sites()[site].way)));
    }
    return GridThing::get(in, name);
}

void GridStop::set(Interpreter& in, const std::string& name, const Value& value) {
    Simulation* s = sim();
    if (planned) GridThing::set(in, name, value);
    else if (s && name == "name") s->transit().setStopName(site, value.toString());
    else if (s && name == "attractiveness") s->transit().setStopAttractiveness(site, static_cast<float>(value.toFloat()));
    else GridThing::set(in, name, value);
}

bool GridStop::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (!sim()) return GridThing::call(in, name, a, result);
    const Transit& transit = sim()->transit();
    if (name == "getFlags") {
        result = count(planned ? 0x100000 : 0); // GRID_ITEM_TEMP
    } else if (name == "getConnections") {
        result = whole(transit.sites()[site].diagonal ? 0x2 : 0x1);
    } else if (name == "getPos") {
        result = count(site);
    } else if (name == "setColor") {
        props["color"] = arg(a, 0);
        result = Value();
    } else if (name == "getPassengersByLine") {
        // line -> people waiting for it, and the worst mood from bit 24.
        auto map = std::make_shared<script::Map>();
        const Transit::Stop& stop = transit.stops()[site];
        for (const Transit::Line& l : transit.lines()) {
            if (std::find(l.stops.begin(), l.stops.end(), site) == l.stops.end()) continue;
            std::int64_t waiting = 0, mood = 0;
            for (const auto& w : stop.queue)
                if (w.line == l.id) {
                    ++waiting;
                    mood = std::max<std::int64_t>(mood, w.mood());
                }
            if (const auto line = grid()->line(l.id)) map->at(object(line)) = Value(waiting | mood << 24);
        }
        result = Value(map);
    } else {
        return GridThing::call(in, name, a, result);
    }
    return true;
}

void GridStop::report() {
    const int mood = sim() ? sim()->transit().mood(site) : 0;
    if (mood == mood_ || destroyed) return;
    mood_ = mood;
    engine.interpreter().fire(shared_from_this(), "onMoodChange", Value(), {whole(mood)});
}

// GridPlace

std::optional<Vec3> GridPlace::place() const { return grid() && grid()->city() ? std::optional<Vec3>(grid()->city()->placements[index].position) : std::nullopt; }

std::string GridPlace::model() const { return grid() && grid()->city() ? grid()->city()->placements[index].def->name : std::string(); }

Value GridPlace::get(Interpreter& in, const std::string& name) {
    if (name == "name") {
        if (const auto it = props.find(name); it != props.end()) return it->second;
        if (!grid() || !grid()->city()) return Value(std::string());
        const GridMap& map = grid()->city()->map;
        const std::uint32_t item = grid()->city()->placements[index].item;
        if (const std::string* given = sim() ? sim()->label(item) : nullptr) return Value(*given);
        return Value(map.labels.size() == map.items.size() && item < map.labels.size() ? map.labels[item] : std::string());
    }
    if (name == "type") return engine.interpreter().member(grid() ? grid()->type(model()) : Value(), "type");
    return GridThing::get(in, name);
}

void GridPlace::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "name" && sim() && grid()->city()) sim()->setLabel(grid()->city()->placements[index].item, value.toString());
    GridThing::set(in, name, value);
}

bool GridPlace::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "getPos") result = count(index);
    else if (name == "getFlags" || name == "getStats") result = count(0);
    else return GridThing::call(in, name, a, result);
    return true;
}

// GridPiece

Value GridPiece::get(Interpreter& in, const std::string& name) {
    if (name == "name") {
        const auto it = props.find(name);
        return it == props.end() ? Value(std::string()) : it->second;
    }
    if (name == "type") return engine.interpreter().member(grid() ? grid()->type(model()) : Value(), "type");
    return GridThing::get(in, name);
}

void GridPiece::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "name" && sim() && thing != Simulation::kNothing) sim()->setLabel(thing, value.toString());
    GridThing::set(in, name, value);
}

bool GridPiece::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "getFlags") result = count(thing == Simulation::kNothing ? 0x100000 : 0); // GRID_ITEM_TEMP
    else if (name == "getPos" || name == "getStats") result = count(0);
    else return GridThing::call(in, name, a, result);
    return true;
}

// GridCar and GridCharacter

std::optional<Vec3> GridCar::place() const {
    if (sim()) {
        if (const auto p = sim()->vehiclePlace(id)) return p->first;
    }
    return std::nullopt;
}

std::string GridCar::model() const {
    const auto* car = sim() ? sim()->traffic().find(id) : nullptr;
    return car ? sim()->carModel(car->model) : std::string();
}

Value GridCar::get(Interpreter& in, const std::string& name) {
    if (name == "isVehicle") return Value(true);
    return GridThing::get(in, name);
}

bool GridCar::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "getID") {
        result = Value(static_cast<std::int64_t>(id));
        return true;
    }
    if (name != "getCitizen") return GridThing::call(in, name, a, result);
    result = grid() && driver < sim()->citizens().count() ? object(grid()->citizen(driver)) : Value();
    return true;
}

std::optional<Vec3> GridWorldVehicle::place() const {
    const auto* v = sim() ? sim()->world().find(id) : nullptr;
    return v ? std::optional<Vec3>(sim()->world().middle(*v)) : std::nullopt;
}

std::string GridWorldVehicle::model() const {
    const auto* v = sim() ? sim()->world().find(id) : nullptr;
    if (!v || v->units.empty() || v->units.front().kind >= sim()->kinds().size()) return {};
    const ObjectDef* def = sim()->kinds()[v->units.front().kind].def;
    return def ? def->name : std::string();
}

Value GridWorldVehicle::get(Interpreter& in, const std::string& name) {
    if (name == "isVehicle") return Value(true);
    return GridThing::get(in, name);
}

bool GridWorldVehicle::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "getID") result = Value(static_cast<std::int64_t>(id));
    else if (name == "getCitizen") result = Value(); // nobody drives it
    else return GridThing::call(in, name, a, result);
    return true;
}

const Pedestrians::Person* GridCharacter::person() const {
    if (!sim() || (serial & kWaiting)) return nullptr;
    const auto& people = sim()->pedestrians().people();
    const auto found = std::find_if(people.begin(), people.end(), [&](const auto& p) { return p.serial == serial; });
    return found == people.end() ? nullptr : &*found;
}

std::optional<Vec3> GridCharacter::place() const {
    if (serial & kWaiting) {
        const auto w = sim() ? sim()->waiting(citizen) : std::nullopt;
        return w ? std::optional<Vec3>(w->position) : std::nullopt;
    }
    const auto* p = person();
    if (!p) return std::nullopt;
    return Vec3{p->position.x, grid()->city()->groundHeight(p->position.x, p->position.z), p->position.z};
}

std::string GridCharacter::model() const {
    if (serial & kWaiting) return sim() ? sim()->personModel(citizen) : std::string();
    const auto* p = person();
    return p ? sim()->walkerModel(p->model) : std::string();
}

Value GridCharacter::get(Interpreter& in, const std::string& name) {
    if (name == "isCharacter") return Value(true);
    return GridThing::get(in, name);
}

bool GridCharacter::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "getID") {
        // The citizen's number, as for names and portraits; a passer-by has its walk's.
        result = Value(sim() && citizen < sim()->citizens().count() ? static_cast<std::int64_t>(sim()->citizens().identifier(citizen)) : static_cast<std::int64_t>(serial));
        return true;
    }
    if (name != "getCitizen") return GridThing::call(in, name, a, result);
    result = grid() && citizen < sim()->citizens().count() ? object(grid()->citizen(citizen)) : Value();
    return true;
}

// GridCitizen

std::shared_ptr<GridThing> GridCitizen::carrier() {
    if (!sim() || id >= sim()->citizens().count()) return nullptr;
    using State = Citizens::State;
    const State state = sim()->citizens().info(id).state;
    if (state == State::Idle) return nullptr;
    if (state == State::Walking || state == State::ToStop || state == State::FromStop || state == State::ToCar || state == State::FromCar) return grid()->walkerOf(id);
    if (state == State::Driving) return grid()->carOf(id);
    for (const auto& line : sim()->transit().lines())
        for (const auto& v : line.vehicles)
            if (std::any_of(v.aboard.begin(), v.aboard.end(), [&](const auto& p) { return p.citizen == id; })) return grid()->vehicle(v.id);
    return grid()->waiterOf(id);
}

void GridCitizen::report() {
    const auto current = carrier();
    std::uint64_t key = 0;
    if (const auto walker = std::dynamic_pointer_cast<GridCharacter>(current)) key = (1ull << 32) | walker->serial;
    else if (const auto car = std::dynamic_pointer_cast<GridCar>(current)) key = (2ull << 32) | car->id;
    else if (const auto vehicle = std::dynamic_pointer_cast<GridVehicle>(current)) key = (3ull << 32) | vehicle->id;
    if (key == carrierKey_) return;
    const bool first = carrierKey_ == ~0ull;
    carrierKey_ = key;
    if (first) return; // the scripts asked what carries it when they took it
    if (!current) engine.interpreter().fire(shared_from_this(), "onIdle");
    else engine.interpreter().fire(shared_from_this(), (key >> 32) == 1 ? "onSpawnCharacter" : "onSpawnVehicle", Value(), {object(current)});
}

bool GridCitizen::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    Simulation* s = sim();
    if (!s || id >= s->citizens().count()) return GridThing::call(in, name, a, result);
    const Citizens::Info info = s->citizens().info(id);
    const auto building = [&](std::uint32_t p) { return p == Citizens::kNowhere ? Value() : object(grid()->building(p)); };
    result = Value();
    if (name == "getID") {
        result = Value(static_cast<std::int64_t>(s->citizens().identifier(id)));
    } else if (name == "getClass") {
        result = count(info.kind);
    } else if (name == "getState") {
        // GRID_CITIZEN_IDLE, on foot, driving, GRID_CITIZEN_TRAVEL (48).
        using State = Citizens::State;
        int state = 0;
        if (info.state == State::Walking) state = 16;
        else if (info.state != State::Idle) state = 48;
        if (info.state == State::Driving) state = 32;
        if (info.state == State::ToCar) state = 0x120;
        if (info.state == State::FromCar) state = 0x220;
        result = whole(ride ? 48 : state);
    } else if (name == "getStart") {
        result = building(ride ? ride->start : info.start);
    } else if (name == "getTarget") {
        result = building(ride ? ride->target : info.target);
    } else if (name == "getHome") {
        result = building(info.home);
    } else if (name == "getWorkplace") {
        result = building(info.work);
    } else if (name == "getCharModel") {
        result = grid()->type(s->personModel(id));
    } else if (name == "getCarModel") {
        if (info.car >= 0) result = grid()->type(s->carModel(info.car));
    } else if (name == "getVehicle") {
        if (const auto car = grid()->carOf(id)) {
            result = object(car);
            return true;
        }
        for (const Transit::Line& l : s->transit().lines())
            for (const Transit::Vehicle& v : l.vehicles)
                if (std::any_of(v.aboard.begin(), v.aboard.end(), [&](const auto& p) { return p.citizen == id; })) {
                    result = object(grid()->vehicle(v.id));
                    return true;
                }
    } else if (name == "getCharacter") {
        std::shared_ptr<GridCharacter> character = grid()->walkerOf(id);
        if (!character) character = grid()->waiterOf(id);
        result = object(character);
    } else if (name == "getMood") {
        // GSystem.dll (citizen methods): 3, 2 or 1 by the citizen's mood flags, else 0.
        int mood = 0;
        if (info.angry) mood = 3;
        else if (const auto w = s->waiting(id)) mood = w->mood;
        result = whole(mood);
    } else if (name == "usedTransport") {
        const unsigned used = ride ? ride->used : 0;
        result = a.empty() ? count(static_cast<std::size_t>(std::popcount(used))) : Value((used >> arg(a, 0).toInt() & 1u) != 0);
    } else {
        return GridThing::call(in, name, a, result);
    }
    return true;
}

} // namespace ocim::ui
