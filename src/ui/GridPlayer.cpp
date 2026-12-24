// SPDX-License-Identifier: GPL-3.0-or-later
// The player's tools over the view, and the controls that follow the city.
#include "core/Log.h"
#include "game/TramRoads.h"
#include "ui/Grid.h"
#include "ui/UiEngine.h"

#include <algorithm>
#include <cmath>

namespace ocim::ui {

namespace {

using script::Interpreter;
using Args = std::vector<Value>;

const Value& arg(const Args& a, std::size_t i) {
    static const Value none;
    return i < a.size() ? a[i] : none;
}

Value object(const std::shared_ptr<script::Object>& o) { return o ? Value(o) : Value(); }

/// Where the point a control follows is, in OpenCiM's coordinates.
std::optional<Vec3> placeOf(const Grid& grid, const Value& target) {
    const auto o = target.object();
    if (!o || o->destroyed) return std::nullopt;
    if (const auto thing = std::dynamic_pointer_cast<GridThing>(o)) return thing->place();
    if (const auto part = std::dynamic_pointer_cast<Stub>(o))
        if (const auto it = part->props.find("position"); it != part->props.end()) return grid.toMap(vectorOf(it->second));
    return std::nullopt;
}

double real(const Bag& bag, const char* name, double otherwise) {
    const auto it = bag.props.find(name);
    return it == bag.props.end() ? otherwise : it->second.toFloat();
}

Value kept(const Bag& bag, const char* name) {
    const auto it = bag.props.find(name);
    return it == bag.props.end() ? Value() : it->second;
}

/// A member that counts something, 0 while the scripts have not set it.
std::int64_t whole(const Bag& bag, const char* name) {
    const Value v = kept(bag, name);
    return v.isNumber() ? v.toInt() : 0;
}

constexpr double kAway = -10000; ///< where controls without a place in the view go

/// What stands on the map, as the timeline names it, with the texture
/// variation (a Value action of its own when not 0).
using Standing = std::map<Simulation::Thing, std::pair<Timeline::ItemRef, unsigned>>;

std::optional<std::pair<Timeline::ItemRef, unsigned>> refOf(const Simulation& sim, const City& city, Simulation::Thing thing) {
    const auto p = sim.standing(thing);
    if (!p) return std::nullopt;
    const GridMap::Item item = itemOf(*p, city.map.cellSize);
    Timeline::ItemRef ref;
    ref.name = p->def->name;
    ref.x = static_cast<std::int16_t>(item.x);
    ref.height = item.height;
    ref.z = static_cast<std::int16_t>(item.z);
    ref.rotation = item.rotation;
    return std::pair{ref, p->variation & 3};
}

Standing standingNow(const Simulation& sim, const City& city) {
    Standing out;
    const auto add = [&](Simulation::Thing t) {
        if (auto r = refOf(sim, city, t)) out.emplace(t, std::move(*r));
    };
    for (const Placement& p : city.placements) add(p.item);
    for (const Simulation::Thing t : sim.builtThings()) add(t);
    return out;
}

/// An object added: on its own or hanging on its parent, then its texture
/// (FUN_101027b0, FUN_10102b50).
void recordAdded(GridTimeline& timeline, const Simulation& sim, const Standing& now, Simulation::Thing thing) {
    const auto it = now.find(thing);
    if (it == now.end()) return;
    Timeline::Action a;
    a.type = Timeline::Add;
    a.item = it->second.first;
    const Simulation::Thing whole = sim.wholeOf(thing);
    if (const auto parent = now.find(whole); whole != thing && parent != now.end()) {
        a.type = Timeline::AddChild;
        a.parent = parent->second.first;
    }
    timeline.add(a);
    if (!it->second.second) return;
    Timeline::Action v;
    v.type = Timeline::Value;
    v.item = it->second.first;
    v.value = it->second.second;
    timeline.add(std::move(v));
}

/// What a tool changed: the removals (FUN_10102900), then what came.
void recordChanges(GridTimeline& timeline, const Simulation& sim, const Standing& before, const Standing& after) {
    for (const auto& [thing, ref] : before)
        if (!after.contains(thing)) {
            Timeline::Action a;
            a.type = Timeline::Remove;
            a.item = ref.first;
            timeline.add(std::move(a));
        }
    for (const auto& [thing, ref] : after)
        if (!before.contains(thing)) recordAdded(timeline, sim, after, thing);
}

/// The thing of the map an object of the scripts stands for.
Simulation::Thing thingOf(const Grid& grid, const GridThing& o) {
    if (const auto* place = dynamic_cast<const GridPlace*>(&o); place && grid.city() && place->index < grid.city()->placements.size())
        return grid.city()->placements[place->index].item;
    if (const auto* piece = dynamic_cast<const GridPiece*>(&o)) return piece->thing;
    return Simulation::kNothing;
}

} // namespace

std::shared_ptr<GridTimeline> GridPlayer::timeline() const {
    return std::dynamic_pointer_cast<GridTimeline>(kept(*this, "timeline").object());
}

std::string GridPlayer::actionName(const std::string& removed) const {
    // FUN_100fd820 and FUN_100fa330: patterns of timebar.script's checkActions.
    switch (mode_) {
    case kLayTrack: return "%3";
    case kBridge: return "%4";
    case kTunnel: return "%5";
    case kLayRails: return "%6";
    case kLayAlley: return "%7";
    case kLayRoad: return "%8";
    case kPlace: return "%9 " + Grid::typeName(kept(*this, "toolObject"));
    case kCreateStop: return "%!10";
    case kRemove: return "%0 " + removed;
    default: return {};
    }
}

// GridPlayer

Value GridPlayer::get(Interpreter& in, const std::string& name) {
    if (name == "editMode") return Value(mode_);
    if (name == "waterProfile") return Value(whole(*this, "waterProfile"));
    if (name == "hoverObject") return object(hovered_);
    if (name == "toolLine") return object(line_);
    if (name == "toolMode" || name == "toolType" || name == "toolSize") {
        const auto it = props.find(name);
        return it == props.end() ? Value(std::int64_t{0}) : it->second;
    }
    if (name == "toolObject" || name == "toolObject2" || name == "timeline") return kept(*this, name.c_str());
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
    if (name == "editMode") return setMode(value.toInt());
    if (name == "hoverObject") return hover(std::dynamic_pointer_cast<GridThing>(value.object()));
    if (name == "toolLine") {
        hover(nullptr);
        line_ = std::dynamic_pointer_cast<GridLine>(value.object());
        return;
    }
    try {
        Control::set(in, name, value);
    } catch (const script::ScriptError&) {
        props[name] = value;
    }
}

bool GridPlayer::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    result = Value();
    if (name == "applyTool") {
        deciding_ = false;
        const bool done = apply();
        result = Value(done);
        // The tool goes on from where the pointer is, unless told not to.
        if (done && builds()) aim(true);
        else if (done && mode_ == kRemove && arg(a, 0).truthy()) {
            const bool down = std::exchange(dragging_, false); // what stood behind does not go by the same click
            aim(true);
            dragging_ = down;
        }
    } else if (name == "canApplyTool") {
        const bool able = mode_ == kAddStop ? tried_ : builds() || mode_ == kRemove || mode_ == kRename ? project_.valid : mode_ == kSelect || shapes();
        deciding_ = able && (builds() || mode_ == kRemove);
        result = Value(able);
    } else if (name == "resetTool") {
        cancel();
    } else if (name == "mouseMove") {
        // The scripts ask for it after they set hoverObject, which already did the work.
    } else if (name == "getWorldPosition") {
        // The ground under a point of the screen, seen from where the camera
        // is now (ui.script moves the camera there and back to pan the view).
        const auto grid = engine.grid();
        const auto p = grid && grid->city() ? grid->ground(static_cast<float>(arg(a, 0).toFloat()), static_cast<float>(arg(a, 1).toFloat())) : std::nullopt;
        result = makeVector(p ? grid->toScript(*p) : Vec3{});
    } else if (name == "getNewItems" || name == "getNewObjects" || name == "getReplacedItems" || name == "getReplacedObjects") {
        // What the tool would build and take away: items are types, objects
        // the things themselves.
        auto list = std::make_shared<script::List>();
        if (const auto grid = engine.grid())
            for (const auto& thing : name.starts_with("getNew") ? project_.added : project_.replaced)
                list->items.push_back(name.ends_with("Items") ? grid->type(thing->model()) : object(thing));
        result = Value(list);
    } else if (!Control::call(in, name, a, result)) {
        engine.stub(className() + "." + name + "()");
        result = Value();
    }
    return true;
}

void GridPlayer::setMode(std::int64_t mode) {
    hover(nullptr);
    cancel();
    line_.reset();
    for (const char* tool : {"toolMode", "toolType", "toolObject", "toolObject2"}) props.erase(tool);
    const std::int64_t old = std::exchange(mode_, mode);
    if (mode != kSelect && mode != kAddStop && mode != kRemove && mode != kRename && !builds() && !shapes()) engine.stub(className() + ".editMode " + std::to_string(mode));
    engine.interpreter().fire(shared_from_this(), "onModeChange", Value(), {Value(old)});
}

void GridPlayer::untry() {
    if (!std::exchange(tried_, false) || !line_ || line_->destroyed) return;
    line_->tentative = false;
    if (const auto grid = engine.grid(); grid && grid->simulation()) grid->simulation()->transit().restore(line_->id, stopsBefore_, closedBefore_);
}

void GridPlayer::hover(const std::shared_ptr<GridThing>& thing) {
    if (thing == hovered_) return;
    Interpreter& in = engine.interpreter();
    const auto self = shared_from_this();
    if (mode_ != kAddStop) {
        hovered_ = thing;
        if (mode_ == kSelect) in.fire(self, "onHoverObject", Value(), {object(thing)});
        return;
    }
    const bool told = tried_;
    untry();
    hovered_.reset();
    if (told) in.fire(self, "onHoverAddStop", Value(), {Value()});
    const auto stop = std::dynamic_pointer_cast<GridStop>(thing);
    const auto grid = engine.grid();
    if (!stop || !line_ || line_->destroyed || !line_->line() || !grid || !grid->simulation()) return;
    stopsBefore_ = line_->line()->stops;
    closedBefore_ = line_->line()->closed;
    if (!grid->simulation()->transit().extend(line_->id, stop->site)) return;
    tried_ = line_->tentative = true;
    const auto& now = line_->line()->stops;
    line_->tried = now.size();
    for (std::size_t i = 0; i < now.size(); ++i)
        if (i >= stopsBefore_.size() || now[i] != stopsBefore_[i]) {
            line_->tried = i;
            break;
        }
    hovered_ = thing;
    in.fire(self, "onHoverAddStop", Value(), {object(stop)});
}

bool GridPlayer::apply() {
    Interpreter& in = engine.interpreter();
    const auto self = shared_from_this();
    if (mode_ == kAddStop) {
        if (!tried_) return false;
        tried_ = false; // the stop stays on the line
        line_->tentative = false;
        hovered_.reset();
        in.fire(self, "onHoverAddStop", Value(), {Value()});
        in.fire(self, "onAddStop");
        return true;
    }
    if (builds() || mode_ == kRemove) {
        const auto grid = engine.grid();
        Simulation* sim = grid ? grid->simulation() : nullptr;
        if (!project_.valid || !sim) return false;
        const Project done = std::exchange(project_, {});
        aimed_ = {};
        std::vector<std::pair<Vec3, std::string>> names; // the scripts name what is planned
        for (const auto& thing : done.added)
            if (const Value n = kept(*thing, "name"); !n.isNull() && !n.toString().empty())
                if (const auto at = thing->place()) names.emplace_back(*at, n.toString());
        // What the editor's timeline records (FUN_100fd820): what went and came.
        const auto recording = timeline();
        std::optional<Standing> before;
        if (recording && grid->city()) before = standingNow(*sim, *grid->city());
        bool built = false;
        if (done.site != Transit::kNone) {
            const auto stop = std::dynamic_pointer_cast<GridStop>(done.added.front());
            built = grid->buildStop(done.site, *stop->planned, names.empty() ? std::string() : names.front().second);
        } else {
            if (mode_ == kRemove) {
                const auto target = sim->standing(done.thing);
                built = sim->demolish(done.thing);
                if (built && target && isTramTrack(*target->def)) removedRails_ = true;
            } else built = sim->buildMetro(done.metro);
            if (built) grid->changed(names);
        }
        if (!built) log::warning("tool: " + sim->refusal());
        if (built && before && grid->city()) {
            const Standing after = standingNow(*sim, *grid->city());
            const auto gone = before->find(done.thing);
            recording->begin(actionName(gone != before->end() ? gone->second.first.name : std::string()));
            recordChanges(*recording, *sim, *before, after);
            recording->end();
        }
        // The planned stop goes as plan() lets it go: its scripts take away its
        // labels (ui.script, onDestroy), which otherwise stayed on the screen.
        for (const auto& thing : done.added) {
            if (done.site != Transit::kNone) in.fire(thing, "onDestroy");
            thing->destroy();
        }
        grid->preview.clear();
        grid->previewReplaced.clear();
        grid->marked.clear();
        // hoverinfo.script keeps demolishing small objects while the button
        // is held. Only releasing/cancelling ends that bulldozer stroke.
        if (mode_ != kRemove) dragging_ = false;
        start_.reset();
        return built;
    }
    if (mode_ == kSelect) {
        in.fire(self, "onSelectObject", Value(), {object(hovered_)});
        return true;
    }
    if (shapes()) {
        // The ground changed as the pointer went (shape()). The editor's
        // timeline gets the raise and lower or ruin stroke now (FUN_100fd820).
        if (const auto recording = timeline(); recording && strength_ && (mode_ == kShift || mode_ == kRuin))
            recording->stroke(mode_ == kShift ? 0x14 : 0x16, static_cast<int>(std::clamp<std::int64_t>(whole(*this, "toolSize"), 0, 60)), pressCell_.first, strength_,
                              pressCell_.second);
        strength_ = 0;
        return true;
    }
    if (mode_ == kRename) {
        // hoverinfo.script has set the names; the editor shows them (objectRenamed).
        const auto grid = engine.grid();
        const auto named = std::exchange(project_, {});
        if (grid)
            for (const auto& thing : named.replaced) in.fire(grid, "objectRenamed", Value(), {object(thing)});
        // The editor's timeline: a label, several in a group "%2" (FUN_100fd820).
        if (const auto recording = timeline(); recording && grid && grid->simulation() && grid->city()) {
            std::vector<Timeline::Action> labels;
            for (const auto& thing : named.replaced) {
                const Simulation::Thing t = thingOf(*grid, *thing);
                const auto ref = refOf(*grid->simulation(), *grid->city(), t);
                const std::string* text = grid->simulation()->label(t);
                if (!ref || !text) continue;
                Timeline::Action a;
                a.type = Timeline::Label16;
                a.item = ref->first;
                a.label = *text;
                labels.push_back(std::move(a));
            }
            if (labels.size() > 1) recording->begin("%2");
            for (auto& a : labels) recording->add(std::move(a));
            if (labels.size() > 1) recording->end();
        }
        aimRename();
        return !named.replaced.empty();
    }
    engine.stub(className() + ".applyTool() " + std::to_string(mode_));
    return false;
}

void GridPlayer::plan(Project project) {
    Interpreter& in = engine.interpreter();
    const auto grid = engine.grid();
    const bool nothing = !told_ && project.empty();
    for (const auto& old : project_.added) {
        if (project_.site != Transit::kNone) in.fire(old, "onDestroy");
        old->destroy();
    }
    project_ = std::move(project);
    if (project_.empty()) aimed_ = {};
    if (grid) {
        grid->preview.clear();
        grid->previewReplaced.clear();
        grid->marked.clear();
        grid->plannedStops.clear();
        if (Simulation* sim = grid->simulation()) {
            for (const auto& thing : project_.added) {
                if (const auto stop = std::dynamic_pointer_cast<GridStop>(thing)) {
                    if (const auto a = sim->stopAgent(stop->site, *stop->planned)) grid->preview.push_back(*a);
                } else if (const auto piece = std::dynamic_pointer_cast<GridPiece>(thing)) {
                    if (auto a = sim->pieceAgent(*piece->placement.def, piece->placement.position, piece->placement.yaw)) {
                        a->previewRail = project_.valid && mode_ == kLayRails && isTramTrack(*piece->placement.def);
                        grid->preview.push_back(*a);
                    }
                }
            }
            for (Agent& a : grid->preview) a.marked = !project_.valid;
            if (mode_ == kLayRails && project_.valid && !grid->preview.empty()) {
                // A repaired curve replaces the old buffer. Drawing both
                // makes a false crossing, even immediately after release.
                for (auto id : project_.metro.removed)
                    if (const auto old = sim->standing(id); old && (isTramTrack(*old->def) || isCarRoad(*old->def)))
                        grid->previewReplaced.insert(id);
            }
            // Stops, tram stops, stations, docks and heliports alike.
            if (project_.site < sim->transit().sites().size()) {
                const auto& site = sim->transit().sites()[project_.site];
                grid->plannedStops.emplace_back(static_cast<int>(site.way), site.position);
            }
            // A station, a dock or a heliport: its stop items (the platforms),
            // of the kind the view shows (-1).
            for (const auto& piece : project_.metro.pieces)
                if (piece.def && piece.def->stop) grid->plannedStops.emplace_back(-1, sim->placeOf(piece).position);
            for (const Simulation::Thing t : sim->partsOf(project_.thing, true)) {
                if (!(t & (Simulation::kBuiltThing | Simulation::kStopThing))) {
                    grid->marked.push_back(t);
                    continue;
                }
                const auto p = sim->standing(t);
                const bool stop = !(t & Simulation::kBuiltThing) && (t & Simulation::kStopThing);
                auto a = stop ? sim->stopAgent(t & ~Simulation::kStopThing, sim->transit().stops()[t & ~Simulation::kStopThing].look)
                              : sim->pieceAgent(*p->def, p->position, p->yaw);
                if (!a) continue;
                a->marked = true;
                grid->preview.push_back(*a);
            }
        }
        if (project_.site != Transit::kNone) in.fire(grid, "transportStopCreated", Value(), {object(project_.added.front())});
    }
    if (nothing) return;
    told_ = !project_.empty();
    if (mode_ == kRemove) in.fire(shared_from_this(), "onHoverDemolish", Value(), {Value(dragging_)});
    else in.fire(shared_from_this(), "onHoverConstruct");
}

std::optional<Vec3> GridPlayer::pointed() const {
    const auto grid = engine.grid();
    if (!grid || !grid->city()) return std::nullopt;
    const std::int64_t level = whole(*this, "toolSize");
    const float x = static_cast<float>(engine.mouseX()), y = static_cast<float>(engine.mouseY());
    if (grid->underground() && level < 0) {
        // FUN_100f93d0 through FUN_100b8020: the track tool takes first an
        // underground item under the pointer (a station, a tunnel at another
        // depth), else the depth of the tool.
        if (mode_ == kLayTrack && !laysWays())
            if (const auto item = grid->pickUnderground(x, y)) return item;
        return grid->atHeight(x, y, static_cast<float>(level) * MetroLayout::kLevel * GridMap::kHeightUnit);
    }
    return grid->ground(x, y);
}

GridPlayer::Project GridPlayer::projectStop() const {
    Project p;
    const auto grid = engine.grid();
    const auto at = pointed();
    if (!at) return p;
    const Transit& transit = grid->simulation()->transit();
    const auto look = static_cast<std::uint8_t>(std::clamp<std::int64_t>(whole(*this, "toolType"), 0, Simulation::kStopLooks - 1));
    // FUN_100f7520: on the straight road or rails under the pointer, on its side.
    const std::uint32_t site = grid->simulation()->stopSiteAt(*at, static_cast<int>(whole(*this, "toolMode")));
    if (site == Transit::kNone) return p;
    const Transit::Stop& there = transit.stops()[site];
    // FUN_100f7520: a stop of another kind replaces the one there.
    if (there.built && there.look == look) return p;
    p.site = site;
    const auto stop = grid->plannedStop(site, look);
    if (there.built) {
        stop->props["name"] = Value(there.name);
        p.replaced.push_back(grid->stop(site));
    }
    p.added.push_back(stop);
    p.valid = true;
    return p;
}

GridPlayer::Project GridPlayer::projectRails() const {
    // GRIDMODE_LAY_RAILS (FUN_100f83e0): one tool on the roads and off them,
    // node by node as the road tools; before the button goes down it shows
    // the piece under the pointer.
    Project p;
    const auto at = pointed();
    if (!at) return p;
    MetroLayout::RoadTool tool;
    tool.road = MetroLayout::Road::Tram;
    tool.variation = static_cast<int>(whole(*this, "toolType"));
    const auto& sim = *engine.grid()->simulation();
    const auto plan = sim.planRoad(start_.value_or(*at), *at, tool);
    // Hovering over the end just placed must not repaint it on the
    // opposite side of the street when the mouse button is released.
    if (!start_ && tool.variation == kPickTramSide) {
        const float cell = engine.grid()->city()->map.cellSize;
        for (auto id : plan.removed) {
            const auto old = sim.standing(id);
            if (!old || !isCarRoad(*old->def) || !isOneWayTramRoad(old->def->variation)) continue;
            if (std::abs(old->position.x-at->x) <= 2*cell && std::abs(old->position.z-at->z) <= 2*cell) return p;
        }
    }
    show(p, plan);
    return p;
}

void GridPlayer::show(Project& p, const MetroLayout::Plan& plan) const {
    const auto grid = engine.grid();
    const Simulation& sim = *grid->simulation();
    p.metro = plan;
    p.valid = plan.refusal.empty() && !plan.pieces.empty();
    for (const auto& piece : plan.pieces) p.added.push_back(grid->plannedPiece(sim.placeOf(piece)));
    for (const std::uint32_t id : plan.removed)
        if (const auto place = sim.standing(id); place && !place->def->optional) // those are only hidden (FUN_100ba2e0)
            if (const auto old = grid->thing(id)) p.replaced.push_back(old);
}

void GridPlayer::turnPlaced(int step) {
    if (mode_ != kPlace) return;
    // Turns the object; with a second one, through it too (placed()).
    const bool second = !Grid::typeName(kept(*this, "toolObject2")).empty() && engine.grid() && !engine.grid()->type(Grid::typeName(kept(*this, "toolObject2"))).isNull();
    props["toolMode"] = Value((whole(*this, "toolMode") + step) & (second ? 7 : 3));
    aim(true);
}

std::int64_t GridPlayer::toolMode() const {
    const auto it = props.find("toolMode");
    return it == props.end() ? 0 : it->second.toInt();
}

GridPlayer::Project GridPlayer::projectRoad() const {
    // Before the button goes down the tool shows the piece under the pointer (FUN_100f7a70: the start is the end).
    Project p;
    const auto at = pointed();
    if (!at) return p;
    MetroLayout::RoadTool tool;
    const std::int64_t kind = whole(*this, "toolMode");
    tool.road = mode_ == kLayAlley ? MetroLayout::Road::Alley
                : mode_ == kLayTrack ? MetroLayout::Road::Rail
                                     : static_cast<MetroLayout::Road>(std::clamp<std::int64_t>(kind, 0, 6));
    tool.way = mode_ == kBridge ? MetroLayout::Way::Bridge : mode_ == kTunnel ? MetroLayout::Way::Tunnel : MetroLayout::Way::Lay;
    tool.variation = static_cast<int>(whole(*this, "toolType"));
    tool.texture = mode_ == kBridge || mode_ == kTunnel ? 0 : static_cast<int>(std::clamp<std::int64_t>(whole(*this, "toolSize"), 0, 3));
    show(p, engine.grid()->simulation()->planRoad(start_ ? *start_ : *at, *at, tool));
    if ((mode_ == kBridge || mode_ == kTunnel) && !start_) p.valid = false;
    return p;
}

GridPlayer::Project GridPlayer::projectTracks() const {
    Project p;
    const auto at = pointed();
    if (!at) return p;
    const std::int64_t kind = whole(*this, "toolMode"), level = whole(*this, "toolSize");
    // GRIDMETRO_*; toolType is selectTool's variation, 1 for Tokyo's monorail.
    const auto what = kind == 7   ? MetroLayout::Kind::Ground
                      : kind == 9 ? (whole(*this, "toolType") == 1 ? MetroLayout::Kind::Mono : MetroLayout::Kind::Elevated)
                                  : MetroLayout::Kind::Subway;
    // Before the button goes down: one length of track from the pointer, to show what the tool lays.
    const float step = static_cast<float>(MetroLayout::kStep) * engine.grid()->city()->map.cellSize;
    const Vec3 from = start_ ? *start_ : *at;
    const Vec3 to = start_ ? *at : Vec3{at->x + step, at->y, at->z};
    show(p, engine.grid()->simulation()->planMetro(from, to, what, level < 0 ? static_cast<int>(level) : MetroLayout::kDefaultLevel));
    return p;
}

std::pair<std::string, int> GridPlayer::placed() const {
    const std::int64_t mode = whole(*this, "toolMode");
    const std::string second = Grid::typeName(kept(*this, "toolObject2"));
    if (second.empty() || !engine.grid() || engine.grid()->type(second).isNull()) return {Grid::typeName(kept(*this, "toolObject")), static_cast<int>(mode & 3)};
    return {mode & 1 ? second : Grid::typeName(kept(*this, "toolObject")), static_cast<int>(mode >> 1 & 3)};
}

GridPlayer::Project GridPlayer::projectStation() const {
    Project p;
    const auto at = pointed();
    const auto [name, turns] = placed();
    if (!at || name.empty()) return p;
    const std::int64_t level = whole(*this, "toolSize");
    show(p, engine.grid()->simulation()->planStation(name, *at, turns, level < 0 ? static_cast<int>(level) : MetroLayout::kDefaultLevel));
    return p;
}

void GridPlayer::aimRename() {
    const auto grid = engine.grid();
    if (!grid || !grid->simulation()) return;
    const Simulation::Thing thing =
        grid->simulation()->wholeOf(grid->pickThing(static_cast<float>(engine.mouseX()), static_cast<float>(engine.mouseY()), true));
    if (thing == project_.thing && !project_.replaced.empty()) return;
    project_ = {};
    project_.thing = thing;
    if (const auto o = thing == Simulation::kNothing ? nullptr : grid->thing(thing)) project_.replaced.push_back(o);
    project_.valid = !project_.replaced.empty();
    engine.interpreter().fire(shared_from_this(), "onHoverRename", Value(), {project_.valid ? object(project_.replaced.front()) : Value()});
}

GridPlayer::Project GridPlayer::projectRemoval(Simulation::Thing thing) const {
    Project p;
    const auto grid = engine.grid();
    // The game script charges before applyTool. Do not quote a road
    // whose removal would destroy a stop in use on this or an adjacent tile.
    if (const auto place = grid->simulation()->standing(thing); place && !place->def->stop) {
        if (dragging_ && removedRails_ && isCarRoad(*place->def)) return p;
        if ((isCarRoad(*place->def) || isTramTrack(*place->def)) &&
            !grid->simulation()->planDemolition(thing).refusal.empty()) return p;
    }
    p.thing = thing;
    for (const Simulation::Thing t : grid->simulation()->partsOf(thing))
        if (const auto o = grid->thing(t)) p.replaced.push_back(o);
    p.valid = !p.replaced.empty();
    return p;
}

void GridPlayer::aim(bool always) {
    const auto grid = engine.grid();
    if (!grid || !grid->simulation() || !grid->city()) return;
    if (mode_ == kRemove) {
        // The editor can also take railway tracks and integrated streets directly.
        const Simulation::Thing thing =
            grid->pickThing(static_cast<float>(engine.mouseX()), static_cast<float>(engine.mouseY()), toolMode() == 0);
        if (always || thing != project_.thing) plan(projectRemoval(thing));
        return;
    }
    const auto at = pointed();
    if (!at) return plan({});
    // The plans go by cells: the same cell gives the same plan.
    // A bend can cross the centreline within one grid cell.
    const bool pickSide = mode_ == kLayRails && whole(*this, "toolType") == kPickTramSide;
    const float cell = grid->city()->map.cellSize / (pickSide && !start_ ? 8.f : 1.f);
    const std::array<std::int64_t, 4> now{static_cast<std::int64_t>(at->x / cell) + 1, static_cast<std::int64_t>(at->z / cell) + 1,
                                          whole(*this, "toolMode") * 64 + whole(*this, "toolType") * 8 + whole(*this, "toolSize"),
                                          start_ ? 1 : 0};
    if (!always && now == aimed_ && mode_ != kCreateStop && mode_ != kPlace) return;
    Project p = mode_ == kCreateStop ? projectStop()
                : mode_ == kLayRails ? projectRails()
                : laysWays()         ? projectRoad()
                : mode_ == kLayTrack ? projectTracks()
                                     : projectStation();
    if (mode_ == kCreateStop && !always && p.site == project_.site && !project_.empty()) return; // still the same stop
    // The interface shows a refused plan in red only, as the original does:
    // the reason goes to the log, once each time it changes.
    if (!p.valid && !p.metro.refusal.empty() && p.metro.refusal != lastRefusal_) log::info("tool: refused: " + p.metro.refusal);
    lastRefusal_ = p.valid ? std::string() : p.metro.refusal;
    plan(std::move(p));
    aimed_ = now;
}

int GridPlayer::stopTransport() const {
    if (mode_ == kCreateStop) return static_cast<int>(whole(*this, "toolMode"));
    return line_ && line_->line() ? line_->line()->transport : -1;
}

void GridPlayer::pointerMoved() {
    if (deciding_) return;
    if (shapes()) return shape();
    if (builds() || mode_ == kRemove) aim();
    if (mode_ == kRename) return aimRename();
    if (mode_ != kSelect && mode_ != kAddStop) return;
    if (const auto grid = engine.grid()) hover(grid->pick(engine.mouseX(), engine.mouseY(), mode_ == kAddStop, mode_ == kAddStop ? stopTransport() : -1));
}

void GridPlayer::pointerLeft() {
    if (deciding_) return;
    if (mode_ == kSelect || mode_ == kAddStop) hover(nullptr);
    if (!dragging_ && !rightDown_) hideBrush();
    if (!dragging_) plan({});
}

void GridPlayer::cancel() {
    hideBrush();
    rightDown_ = false;
    before_.clear();
    trees_.clear();
    deciding_ = false;
    dragging_ = false;
    start_.reset();
    hover(nullptr);
    plan({});
}

// FUN_101004d0: a button goes down. Selecting happens at once, and so does
// the bulldozer, which goes on while the button stays down. The other tools
// start there and do their work when the button goes up (FUN_100f1d80).
void GridPlayer::pressed(int button) {
    if (deciding_) return;
    Interpreter& in = engine.interpreter();
    if (shapes()) {
        const auto grid = engine.grid();
        if (!grid || !grid->city() || (button != 0 && button != 2)) return;
        if (button == 2) {
            rightDown_ = true;
            return shape(true);
        }
        dragging_ = true;
        pressY_ = lastY_ = static_cast<float>(engine.mouseY());
        hideBrush(); // FUN_100fb460: while the button is down, the stroke shows itself
        const auto at = pointed();
        if (!at) return;
        const float cell = grid->city()->map.cellSize;
        pressCell_ = {static_cast<int>(std::floor(at->x / cell)), static_cast<int>(std::floor(at->z / cell))};
        GridMap& map = grid->city()->map;
        if (mode_ == kWater) {
            // 0 retains the original add/remove tool; 1..3 classify the whole
            // connected body, without draining it when clicked again.
            const auto profile = whole(*this, "waterProfile");
            if (profile >= 1 && profile <= 3) {
                if (const auto area = map.setWaterKind(pressCell_.first, pressCell_.second, static_cast<GridMap::WaterKind>(profile - 1))) {
                    reshaped({static_cast<int>((*area)[0]), static_cast<int>((*area)[1]), static_cast<int>((*area)[2]), static_cast<int>((*area)[3])});
                    if (const auto recording = timeline()) {
                        Timeline::Action a;
                        a.type = Timeline::WaterProfile;
                        a.item.x = static_cast<std::int16_t>(pressCell_.first);
                        a.item.z = static_cast<std::int16_t>(pressCell_.second);
                        a.value = static_cast<std::uint32_t>(profile - 1);
                        recording->add(std::move(a));
                    }
                }
                return;
            }
            if (terrain::toggleWater(map, pressCell_.first, pressCell_.second)) {
                reshaped({pressCell_.first, pressCell_.second, pressCell_.first + 1, pressCell_.second + 1});
                // The editor's timeline: the cell and whether it has water now (FUN_10100fb0).
                if (const auto recording = timeline()) {
                    Timeline::Action a;
                    a.type = Timeline::Water;
                    a.item.x = static_cast<std::int16_t>(pressCell_.first);
                    a.item.z = static_cast<std::int16_t>(pressCell_.second);
                    a.value = (map.cell(static_cast<std::uint32_t>(pressCell_.first), static_cast<std::uint32_t>(pressCell_.second)).attributes & terrain::kWater) ? 1 : 0;
                    recording->add(std::move(a));
                }
            }
            return;
        }
        if (mode_ == kShift || mode_ == kRuin) {
            const terrain::Area area = terrain::brushArea(map, pressCell_.first, pressCell_.second, static_cast<int>(whole(*this, "toolSize")));
            beforeArea_ = {area.x0, area.z0, area.x1, area.z1};
            before_.clear();
            for (int z = area.z0; z < area.z1; ++z)
                for (int x = area.x0; x < area.x1; ++x) before_.push_back(map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)));
            strength_ = 0;
            return;
        }
        if (mode_ == kTrees) {
            // The trees there now, by cell, so that each move finds them at once.
            trees_.clear();
            Simulation& sim = *grid->simulation();
            const auto add = [&](Simulation::Thing t) {
                const auto place = sim.standing(t);
                if (!place || place->def->type != "GRID_ITEM_TREE") return;
                const auto x = static_cast<std::uint32_t>(std::floor(place->position.x / cell)), z = static_cast<std::uint32_t>(std::floor(place->position.z / cell));
                trees_[std::uint64_t(z) << 32 | x] = t;
            };
            for (const Placement& p : grid->city()->placements)
                if (p.def->type == "GRID_ITEM_TREE") add(p.item);
            for (const Simulation::Thing t : sim.builtThings()) add(t);
            if (const auto recording = timeline()) recording->begin("%1");
            return;
        }
        return shape(true);
    }
    if (button == 2) {
        if (mode_ == kPlace) {
            turnPlaced(-1);
        } else if (dragging_) {
            cancel();
        }
        return;
    }
    if (button != 0) return;
    if (mode_ == kSelect) {
        if (hovered_) in.fire(shared_from_this(), "onTryApplyTool");
        return;
    }
    if (mode_ == kRename) {
        if (project_.valid) in.fire(shared_from_this(), "onTryApplyTool");
        return;
    }
    if (mode_ == kAddStop) {
        // The HUD label uses mouseDown too. Commit here so that a camera
        // movement or another UI action before release cannot undo the stop.
        pointerMoved();
        if (tried_) apply();
        return;
    }
    dragging_ = true;
    if (mode_ == kRemove) {
        removedRails_ = false;
        aim();
        if (!project_.empty()) in.fire(shared_from_this(), "onTryApplyTool");
        return;
    }
    if (builds()) {
        start_ = pointed();
        aim(true);
    }
}

void GridPlayer::released(int button) {
    if (shapes()) {
        if (button == 2) rightDown_ = false;
        if (button != 0 || !std::exchange(dragging_, false)) return;
        // The stroke is done: the scripts apply the tool (hoverinfo.script), which costs nothing in the editor.
        before_.clear();
        if (mode_ == kTrees)
            if (const auto recording = timeline()) recording->end();
        trees_.clear();
        engine.interpreter().fire(shared_from_this(), "onTryApplyTool");
        return shape(true);
    }
    if (button != 0 || !std::exchange(dragging_, false)) return;
    if (builds()) aim();
    // A track needs a way: a click alone lays nothing.
    const bool ready = builds() && !project_.empty();
    const auto self = shared_from_this();
    if (ready) engine.interpreter().fire(self, "onTryApplyTool");
    if (deciding_) return;
    start_.reset();
    if (mode_ == kLayRails || mode_ == kLayTrack || laysWays()) aim(true); // the piece under the pointer again
}

// The map editor's ground tools (FUN_100fb460, rules in game/Terrain.h).

void GridPlayer::reshaped(const terrain::Area& area) {
    const auto grid = engine.grid();
    if (area.empty() || !grid || !grid->city()) return;
    grid->city()->changedCells.push_back({static_cast<std::uint32_t>(area.x0), static_cast<std::uint32_t>(area.z0), static_cast<std::uint32_t>(area.x1),
                                          static_cast<std::uint32_t>(area.z1)});
}

void GridPlayer::hideBrush() {
    const auto grid = engine.grid();
    if (!brush_ || !grid || !grid->city()) return brush_.reset();
    reshaped(terrain::showBrush(grid->city()->map, brush_->first, brush_->second, brushSize_, false));
    brush_.reset();
}

void GridPlayer::shape(bool again) {
    const auto grid = engine.grid();
    if (!grid || !grid->city()) return;
    GridMap& map = grid->city()->map;
    const int r = static_cast<int>(std::clamp<std::int64_t>(whole(*this, "toolSize"), 0, 60));
    if (dragging_) {
        // These work from where the button went down, by how far the pointer goes up or down.
        if (mode_ == kShift || mode_ == kRuin) return reshape();
        if (mode_ == kTrees) {
            const auto y = static_cast<float>(engine.mouseY());
            const int strength = terrain::dragStrength(lastY_, y);
            lastY_ = y;
            if (strength) growTrees(strength);
            return;
        }
        if (mode_ == kWater) return;
    }
    const auto at = pointed();
    if (!at) return hideBrush();
    const float size = map.cellSize;
    const std::pair cell{static_cast<int>(std::floor(at->x / size)), static_cast<int>(std::floor(at->z / size))};
    const int shown = mode_ == kWater ? 0 : r;
    if (!again && brush_ && *brush_ == cell && brushSize_ == shown) return;
    hideBrush();
    const auto [x, z] = cell;
    terrain::Area changed;
    const int kind = static_cast<int>(whole(*this, "toolMode"));
    // The editor's timeline gets each cell the brush works on (FUN_100fb460).
    const auto recording = timeline();
    if (dragging_) {
        if (mode_ == kLevel) changed.add(terrain::level(map, x, z, r, level_));
        else if (mode_ == kSoften) changed.add(terrain::soften(map, x, z, r, 1));
        else if (mode_ == kPave) changed.add(terrain::pave(map, x, z, r, kind));
        else if (mode_ == kField) changed.add(terrain::sow(map, x, z, r, kind));
        if (recording && (mode_ == kLevel || mode_ == kSoften || mode_ == kPave || mode_ == kField))
            recording->stroke(mode_ == kLevel ? 0x13 : mode_ == kSoften ? 0x15 : mode_ == kPave ? kind + 1 : kind + 10, r, x, mode_ == kLevel ? level_ : 0, z);
    } else if (rightDown_) {
        // The right button takes the paving or the field away.
        if (mode_ == kPave) changed.add(terrain::pave(map, x, z, r, -1));
        else if (mode_ == kField) changed.add(terrain::sow(map, x, z, r, -1));
        if (recording && (mode_ == kPave || mode_ == kField)) recording->stroke(mode_ == kPave ? 9 : 0x12, r, x, 0, z);
    } else if (mode_ == kLevel) {
        level_ = terrain::levelOf(map, x, z);
    }
    changed.add(terrain::showBrush(map, x, z, shown, true));
    brush_ = cell;
    brushSize_ = shown;
    reshaped(changed);
}

void GridPlayer::reshape() {
    const auto grid = engine.grid();
    if (before_.empty() || !grid || !grid->city()) return;
    const int strength = terrain::dragStrength(pressY_, static_cast<float>(engine.mouseY()));
    if (strength == strength_) return;
    strength_ = strength;
    GridMap& map = grid->city()->map;
    const auto [x0, z0, x1, z1] = beforeArea_;
    std::size_t i = 0;
    for (int z = z0; z < z1; ++z)
        for (int x = x0; x < x1; ++x) map.cells[std::size_t(z) * map.width + static_cast<std::size_t>(x)] = before_[i++];
    const int r = static_cast<int>(std::clamp<std::int64_t>(whole(*this, "toolSize"), 0, 60));
    terrain::Area changed{x0, z0, x1, z1};
    if (mode_ == kShift) changed.add(terrain::shift(map, pressCell_.first, pressCell_.second, r, strength));
    else changed.add(terrain::ruin(map, pressCell_.first, pressCell_.second, r, strength, [this] { return terrainRandom_.next(); }));
    reshaped(changed);
}

void GridPlayer::growTrees(int strength) {
    const auto grid = engine.grid();
    if (!grid || !grid->city() || !grid->simulation()) return;
    Simulation& sim = *grid->simulation();
    const City& city = *grid->city();
    const GridMap& map = city.map;
    const int r = static_cast<int>(std::clamp<std::int64_t>(whole(*this, "toolSize"), 0, 60));
    const std::string name = Grid::typeName(kept(*this, "toolObject"));
    const auto key = [](int x, int z) { return std::uint64_t(static_cast<std::uint32_t>(z)) << 32 | static_cast<std::uint32_t>(x); };
    bool changed = false;
    for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx) {
            const int x = pressCell_.first + dx, z = pressCell_.second + dz, d2 = dx * dx + dz * dz;
            if (x < 0 || z < 0 || x >= static_cast<int>(map.width) || z >= static_cast<int>(map.depth) || d2 > r * r) continue;
            const std::uint16_t attributes = map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).attributes;
            if (attributes & (terrain::kLocked | terrain::kField | terrain::kYard)) continue;
            // How likely a tree comes or goes there, out of 16384 (1024 to fell).
            int chance = strength > 0 ? 0xffff : -0xffff;
            if (r) chance = static_cast<int>((std::sin((static_cast<float>(d2) / static_cast<float>(r * r) + 0.4f) * 3.14159265f) + 1.0f) * 0.5f * static_cast<float>(strength));
            const std::uint32_t roll = terrainRandom_.next();
            if (chance < 1) {
                if (static_cast<int>(roll & 0x3ff) >= -chance) continue;
                const auto it = trees_.find(key(x, z));
                if (it == trees_.end()) continue;
                const auto ref = refOf(sim, city, it->second);
                if (!sim.demolish(it->second)) continue;
                if (const auto recording = timeline(); recording && ref) {
                    Timeline::Action a;
                    a.type = Timeline::Remove;
                    a.item = ref->first;
                    recording->add(std::move(a));
                }
                trees_.erase(it);
                changed = true;
                continue;
            }
            if (static_cast<int>(roll & 0x3fff) >= chance || (attributes & terrain::kWater) || name.empty()) continue;
            // Not next to another tree: 3 by 3 cells one time in eight, otherwise 5 by 5.
            const int reach = (terrainRandom_.next() & 7) == 0 ? 1 : 2;
            bool near = false;
            for (int oz = -reach; oz <= reach && !near; ++oz)
                for (int ox = -reach; ox <= reach && !near; ++ox) near = trees_.contains(key(x + ox, z + oz));
            if (near) continue;
            const float cx = (static_cast<float>(x) + 0.5f) * map.cellSize, cz = (static_cast<float>(z) + 0.5f) * map.cellSize;
            const MetroLayout::Plan plan = sim.planStation(name, {cx, city.groundHeight(cx, cz), cz}, static_cast<int>(terrainRandom_.next() & 3));
            if (!plan.refusal.empty() || plan.pieces.empty() || !plan.removed.empty() || !sim.buildMetro(plan)) continue;
            trees_[key(x, z)] = sim.builtThings().back();
            if (const auto recording = timeline()) {
                Standing now;
                if (auto ref = refOf(sim, city, sim.builtThings().back())) now.emplace(sim.builtThings().back(), std::move(*ref));
                recordAdded(*recording, sim, now, sim.builtThings().back());
            }
            changed = true;
        }
    if (changed) grid->changed();
}

// TracerControl

void TracerControl::pointerMoved() {
    const auto stop = std::dynamic_pointer_cast<GridStop>(kept(*this, "targetModule").object());
    if (!stop || stop->destroyed) return;
    // A stop's HUD label can take the mouse before the grid does. Refresh
    // the line preview even when the label was already under the pointer.
    if (const auto player = engine.player(); player && !player->destroyed && player->addingStops())
        player->set(engine.interpreter(), "hoverObject", object(stop));
}

bool TracerControl::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name != "enableFade") return Control::call(in, name, a, result);
    fade_ = std::array<float, 4>{static_cast<float>(arg(a, 0).toFloat()), static_cast<float>(arg(a, 1).toFloat()), static_cast<float>(arg(a, 2).toFloat()),
                                 static_cast<float>(arg(a, 3).toFloat())};
    result = Value();
    return true;
}

void TracerControl::follow() {
    const auto grid = engine.grid();
    const Value target = kept(*this, "targetModule");
    if (!grid) return;
    double x = kAway, y = kAway;
    auto p = placeOf(*grid, target);
    // Scenario pins follow a fixed script position without a target module.
    if (target.isNull() && props.contains("targetPosition")) p = grid->toMap(vectorOf(kept(*this, "targetPosition")));
    if (p) {
        const Vec3 point = *p + (target.isNull() ? Vec3{} : vectorOf(kept(*this, "targetPosition")));
        if (const auto at = grid->project(point)) {
            // 0.5 by default, as the engine's constructor sets them.
            x = std::round(at->first - real(*this, "anchorX", 0.5) * width);
            y = std::round(at->second - real(*this, "anchorY", 0.5) * height);
        }
        turn_.reset();
        if (const Value r = kept(*this, "rotate"); r.truthy()) {
            // The direction is the module's own: for a stop, the way its
            // vehicles go (the scripts give it as the stop's -x, turned with it).
            Vec3 way = vectorOf(kept(*this, "targetDirection"));
            if (const auto stop = std::dynamic_pointer_cast<GridStop>(target.object()); stop && grid->simulation()) {
                const Simulation& sim = *grid->simulation();
                if (stop->site < sim.transit().sites().size()) {
                    const auto& site = sim.transit().sites()[stop->site];
                    if (site.segment < sim.network().segments().size()) way = sim.network().direction(site.segment, site.halt);
                }
            }
            const auto a = grid->project(point), b = grid->project(point + way * 5.0f);
            if (a && b && std::hypot(b->first - a->first, b->second - a->second) > 0.1f)
                turn_ = static_cast<float>(std::atan2(-(b->first - a->first), b->second - a->second));
        }
        if (fade_)
            if (const auto eye = grid->eye()) {
                const float d = length(point - *eye);
                const auto& f = *fade_;
                const auto ramp = [](float v, float from, float to) { return to > from ? std::clamp((v - from) / (to - from), 0.0f, 1.0f) : v >= to ? 1.0f : 0.0f; };
                visibility = std::min(ramp(d, f[0], f[1]), 1.0f - ramp(d, f[2], f[3]));
            }
    }
    // Straight to the place: following a vehicle is not a change of the control's shape.
    left = x;
    top = y;
}

// MapControl, MapItem

bool MapControl::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name != "mapToWorldPosition") return Control::call(in, name, a, result);
    result = makeVector({});
    if (const auto grid = engine.grid(); grid && grid->city() && width > 0 && height > 0) {
        const GridMap& map = grid->city()->map;
        result = makeVector({static_cast<float>((arg(a, 0).toFloat() / width - 0.5) * map.width * map.cellSize), 0,
                             static_cast<float>((arg(a, 1).toFloat() / height - 0.5) * map.depth * map.cellSize)});
    }
    return true;
}

void MapItem::follow() {
    const auto grid = engine.grid();
    const auto map = std::dynamic_pointer_cast<Control>(parent());
    if (!grid || !grid->city() || !map) return;
    std::optional<Vec3> p = placeOf(*grid, kept(*this, "targetModule"));
    if (!p && kept(*this, "targetModule").isNull()) p = grid->toMap(vectorOf(kept(*this, "targetPos")));
    const GridMap& m = grid->city()->map;
    left = p ? std::round(p->x / (m.width * m.cellSize) * map->width - width / 2) : kAway;
    top = p ? std::round(p->z / (m.depth * m.cellSize) * map->height - height / 2) : kAway;
}

namespace {

/// Where a point of the map shows on the small map `map`, from its corner.
std::pair<float, float> onMap(const Grid& grid, const Control& map, Vec3 p) {
    const GridMap& m = grid.city()->map;
    return {static_cast<float>(p.x / (m.width * m.cellSize) * map.width), static_cast<float>(p.z / (m.depth * m.cellSize) * map.height)};
}

} // namespace

void MapViewport::strokes(std::vector<Stroke>& out) const {
    const auto grid = engine.grid();
    const auto map = std::dynamic_pointer_cast<Control>(parent());
    if (!grid || !grid->city() || !map) return;
    const auto size = grid->viewSize();
    if (!size) return;
    // The corners of the view on the ground; towards the sky, the farthest the
    // camera shows instead (assumed: the engine's outline is not documented).
    const std::array<std::pair<float, float>, 4> corners{{{0, 0}, {size->first, 0}, {size->first, size->second}, {0, size->second}}};
    std::array<std::pair<float, float>, 4> at{};
    for (std::size_t i = 0; i < corners.size(); ++i) {
        auto p = grid->ground(corners[i].first, corners[i].second);
        if (!p) p = grid->atHeight(corners[i].first, corners[i].second, 0);
        if (!p) return;
        at[i] = onMap(*grid, *map, *p);
    }
    for (std::size_t i = 0; i < at.size(); ++i) {
        const auto& a = at[i];
        const auto& b = at[(i + 1) % at.size()];
        out.push_back({a.first, a.second, b.first, b.second, 0xFFFFFFFF, 1});
    }
}

void MapRoute::strokes(std::vector<Stroke>& out) const {
    const auto grid = engine.grid();
    const auto map = std::dynamic_pointer_cast<Control>(parent());
    const auto line = std::dynamic_pointer_cast<GridLine>(kept(*this, "route").object());
    if (!grid || !grid->city() || !grid->simulation() || !map || !line || line->destroyed) return;
    const Transit::Line* l = line->line();
    if (!l || l->stops.empty()) return;
    // linepanel.script colours the path by the kind of line (pathMaterial.diffuse).
    std::uint32_t color = 0xC040A0FF;
    if (const auto material = std::dynamic_pointer_cast<Bag>(kept(*line, "pathMaterial").object()))
        if (const Value d = kept(*material, "diffuse"); d.isNumber()) color = static_cast<std::uint32_t>(d.toInt());
    const float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(engine.seconds() * 6.0));
    color = (static_cast<std::uint32_t>(static_cast<float>(color >> 24) * pulse) << 24) | (color & 0xFFFFFF);
    const RoadNetwork& network = grid->simulation()->network();
    const auto& sites = grid->simulation()->transit().sites();
    std::vector<Vec3> points;
    for (std::size_t i = 0; i < l->stops.size(); ++i) {
        points.push_back(sites[l->stops[i]].position);
        if (i < l->hops.size())
            for (const std::uint32_t segment : l->hops[i].route) points.push_back(network.segments()[segment].to);
    }
    if (l->closed) points.push_back(sites[l->stops.front()].position);
    for (std::size_t i = 1; i < points.size(); ++i) {
        const auto a = onMap(*grid, *map, points[i - 1]), b = onMap(*grid, *map, points[i]);
        out.push_back({a.first, a.second, b.first, b.second, color, 2});
    }
}

} // namespace ocim::ui
