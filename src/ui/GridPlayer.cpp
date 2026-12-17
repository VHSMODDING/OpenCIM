// SPDX-License-Identifier: GPL-3.0-or-later
// The player's tools over the view, and the controls that follow the city.
#include "ui/Grid.h"
#include "ui/UiEngine.h"

#include <algorithm>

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

constexpr double kAway = -10000; ///< where controls without a place in the view go

} // namespace

// GridPlayer

Value GridPlayer::get(Interpreter& in, const std::string& name) {
    if (name == "editMode") return Value(mode_);
    if (name == "hoverObject") return object(hovered_);
    if (name == "toolLine") return object(line_);
    if (name == "toolMode" || name == "toolType" || name == "toolSize") {
        const auto it = props.find(name);
        return it == props.end() ? Value(std::int64_t{0}) : it->second;
    }
    if (name == "toolObject" || name == "toolObject2") return kept(*this, name.c_str());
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
        result = Value(apply());
    } else if (name == "canApplyTool") {
        result = Value(mode_ == kAddStop ? tried_ : mode_ == kCreateStop ? planned_ != nullptr : mode_ == kSelect);
    } else if (name == "resetTool") {
        hover(nullptr);
        plan(Transit::kNone);
    } else if (name == "mouseMove") {
        // The scripts ask for it after they set hoverObject, which already did the work.
    } else if (name == "getNewItems" || name == "getNewObjects" || name == "getReplacedItems" || name == "getReplacedObjects") {
        // What the tool would build and take away: items are types, objects
        // the things themselves. Nothing is replaced yet.
        auto list = std::make_shared<script::List>();
        if (planned_ && engine.grid()) {
            if (name == "getNewItems") list->items.push_back(engine.grid()->type(planned_->model()));
            if (name == "getNewObjects") list->items.push_back(object(planned_));
        }
        result = Value(list);
    } else if (!Control::call(in, name, a, result)) {
        engine.stub(className() + "." + name + "()");
        result = Value();
    }
    return true;
}

void GridPlayer::setMode(std::int64_t mode) {
    hover(nullptr);
    plan(Transit::kNone);
    line_.reset();
    for (const char* tool : {"toolMode", "toolType", "toolObject", "toolObject2"}) props.erase(tool);
    const std::int64_t old = std::exchange(mode_, mode);
    if (mode != kSelect && mode != kAddStop && mode != kCreateStop) engine.stub(className() + ".editMode " + std::to_string(mode));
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
    if (mode_ == kCreateStop) {
        const auto grid = engine.grid();
        if (!planned_ || !grid) return false;
        const std::uint32_t site = planned_->site;
        const std::uint8_t look = *planned_->planned;
        const std::string name = kept(*planned_, "name").isNull() ? std::string() : kept(*planned_, "name").toString();
        plan(Transit::kNone);
        return grid->buildStop(site, look, name);
    }
    if (mode_ == kSelect) {
        in.fire(self, "onSelectObject", Value(), {object(hovered_)});
        return true;
    }
    engine.stub(className() + ".applyTool() " + std::to_string(mode_));
    return false;
}

void GridPlayer::plan(std::uint32_t site) {
    if (planned_ ? planned_->site == site : site == Transit::kNone) return;
    Interpreter& in = engine.interpreter();
    const auto grid = engine.grid();
    if (planned_) {
        const auto old = std::exchange(planned_, nullptr);
        in.fire(old, "onDestroy");
        old->destroy();
    }
    if (grid) grid->preview.reset();
    if (site != Transit::kNone && grid && grid->simulation()) {
        const auto look = static_cast<std::uint8_t>(std::clamp<std::int64_t>(kept(*this, "toolType").toInt(), 0, Simulation::kStopLooks - 1));
        planned_ = grid->plannedStop(site, look);
        grid->preview = grid->simulation()->stopAgent(site, look);
        in.fire(grid, "transportStopCreated", Value(), {object(planned_)});
    }
    in.fire(shared_from_this(), "onHoverConstruct");
}

void GridPlayer::aim() {
    constexpr float kReach = 15; // metres from the pointer to the stop (assumed)
    const auto grid = engine.grid();
    if (!grid || !grid->simulation()) return;
    std::uint32_t site = Transit::kNone;
    if (const auto at = grid->ground(engine.mouseX(), engine.mouseY())) {
        const Transit& transit = grid->simulation()->transit();
        site = transit.nearestSite(*at, kReach, static_cast<int>(kept(*this, "toolMode").toInt()));
        if (site != Transit::kNone && transit.stops()[site].built) site = Transit::kNone;
    }
    plan(site);
}

void GridPlayer::pointerMoved() {
    if (mode_ == kCreateStop) aim();
    if (mode_ != kSelect && mode_ != kAddStop) return;
    if (const auto grid = engine.grid()) hover(grid->pick(engine.mouseX(), engine.mouseY(), mode_ == kAddStop));
}

void GridPlayer::pointerLeft() {
    if (mode_ == kSelect || mode_ == kAddStop) hover(nullptr);
    plan(Transit::kNone);
}

void GridPlayer::pressed(int button) {
    if (button != 0 || (!hovered_ && !planned_)) return;
    engine.interpreter().fire(shared_from_this(), "onTryApplyTool");
}

// TracerControl

void TracerControl::follow() {
    const auto grid = engine.grid();
    const Value target = kept(*this, "targetModule");
    if (!grid || target.isNull()) return;
    double x = kAway, y = kAway;
    if (const auto p = placeOf(*grid, target))
        if (const auto at = grid->project(*p + vectorOf(kept(*this, "targetPosition")))) {
            // 0.5 by default, as the engine's constructor sets them.
            x = std::round(at->first - real(*this, "anchorX", 0.5) * width);
            y = std::round(at->second - real(*this, "anchorY", 0.5) * height);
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

} // namespace ocim::ui
