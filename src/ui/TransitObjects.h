// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sim/Simulation.h"
#include "ui/Scene.h"

#include <memory>
#include <optional>
#include <string>

namespace ocim::ui {

class Grid;

/// Lets an object a script kept know that its grid is gone.
struct GridLink {
    Grid* grid = nullptr;
};

/// Something of the city that the scripts hold: a stop, a vehicle, a
/// building, a citizen. Members OpenCiM lacks are stand-ins, but hasMember()
/// answers for the real ones only, as the scripts tell the kinds apart with it.
class GridThing : public Stub {
public:
    GridThing(UiEngine& engine, std::string name, std::shared_ptr<GridLink> link);
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    Value get(script::Interpreter& in, const std::string& name) override;
    /// Where it is, in OpenCiM's coordinates; none when it is not on the map.
    virtual std::optional<Vec3> place() const { return std::nullopt; }
    /// Name of its type (getModel), or "".
    virtual std::string model() const { return {}; }
    /// Is this a member of its own, besides those of every object?
    virtual bool has(const std::string& member) const { return member == "position" || member == "globalPos" || member == "name"; }

protected:
    Grid* grid() const { return link_->grid; }
    Simulation* sim() const;
    std::shared_ptr<GridLink> link_;
};

/// `$grid.lines`: the lines (its children) and all the stops.
class GridLines : public GridThing {
public:
    GridLines(UiEngine& engine, std::shared_ptr<GridLink> link) : GridThing(engine, "lines", std::move(link)) { visible = true; }
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
};

/// One line of the grid (`$grid.lines.children()`).
class GridLine : public GridThing {
public:
    GridLine(UiEngine& engine, std::shared_ptr<GridLink> link, std::uint32_t id) : GridThing(engine, "transportLine", std::move(link)), id(id) {}
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    /// The line goes with its vehicles; what becomes of those is up to the scripts.
    void destroy() override;
    const Transit::Line* line() const;
    std::uint32_t id;
    bool tentative = false; ///< a stop is only tried on it (the add stop tool)
};

/// A vehicle of a line.
class GridVehicle : public GridThing {
public:
    GridVehicle(UiEngine& engine, std::shared_ptr<GridLink> link, std::uint32_t id) : GridThing(engine, "transportVehicle", std::move(link)), id(id) { visible = true; }
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    void destroy() override;
    std::optional<Vec3> place() const override;
    std::string model() const override;
    bool has(const std::string& member) const override;
    /// Tells the scripts what changed since the last time: on the road or
    /// not, repaired, stuck, without a way.
    void report(double seconds);
    const Transit::Vehicle* vehicle() const;
    std::uint32_t id;

private:
    bool spawned_ = false, broken_ = false, jammed_ = false, lost_ = false;
    double still_ = 0;
    std::optional<Vec3> last_;
};

/// A stop, by its place in the network.
class GridStop : public GridThing {
public:
    GridStop(UiEngine& engine, std::shared_ptr<GridLink> link, std::uint32_t site) : GridThing(engine, "transportStop", std::move(link)), site(site) {}
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::optional<Vec3> place() const override;
    std::string model() const override;
    bool has(const std::string& member) const override;
    void report();
    std::uint32_t site;
    /// Not built yet: the stop the tool shows, with this look.
    std::optional<std::uint8_t> planned;

private:
    int mood_ = 0;
};

/// A building or another object of the map, by its index in City::placements.
class GridPlace : public GridThing {
public:
    GridPlace(UiEngine& engine, std::shared_ptr<GridLink> link, std::uint32_t index) : GridThing(engine, "gridItem", std::move(link)), index(index) { visible = true; }
    Value get(script::Interpreter& in, const std::string& name) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::optional<Vec3> place() const override;
    std::string model() const override;
    std::uint32_t index;
};

/// A piece the player's tools show or have built: a track, rails, a station or
/// one of its parts.
class GridPiece : public GridThing {
public:
    GridPiece(UiEngine& engine, std::shared_ptr<GridLink> link, const Placement& placement, std::uint32_t thing)
        : GridThing(engine, "gridItem", std::move(link)), placement(placement), thing(thing) { visible = true; }
    Value get(script::Interpreter& in, const std::string& name) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::optional<Vec3> place() const override { return placement.position; }
    std::string model() const override { return placement.def->name; }
    Placement placement;
    std::uint32_t thing; ///< Simulation::Thing, kNothing while only shown
};

/// A citizen.
class GridCitizen : public GridThing {
public:
    GridCitizen(UiEngine& engine, std::shared_ptr<GridLink> link, std::uint32_t id) : GridThing(engine, "citizen", std::move(link)), id(id) { visible = true; }
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    bool has(const std::string&) const override { return false; }
    /// The number the scripts draw a name and a portrait from (assumed: the
    /// engine's are spread over all the bits too).
    static std::int64_t idNumber(std::uint32_t id) { return (id * 1103515245u + 12345u) & 0x7FFFFFFF; }
    std::uint32_t id;
    /// While onCitizenArrive runs: the trip that ends.
    const Citizens::Ride* ride = nullptr;
};

} // namespace ocim::ui
