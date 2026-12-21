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
    /// The sound source in Simulation::vehicleSounds(), if this is a vehicle.
    virtual std::uint32_t soundSource() const { return Traffic::kNone; }
    bool forceSounds() const;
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
    /// Where that stop went in the line's stops (the stop count: it closes
    /// the line); the ways to and from it show in tempPathMaterial.
    std::size_t tried = 0;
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
    std::uint32_t soundSource() const override;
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
    /// The scripts were told of it (transportStopCreated): ui.script gives it its label then.
    bool announced = false;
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
    /// A name given (the renaming tool) is saved with the map.
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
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
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::optional<Vec3> place() const override { return placement.position; }
    std::string model() const override { return placement.def->name; }
    Placement placement;
    std::uint32_t thing; ///< Simulation::Thing, kNothing while only shown
};

/// A car of a citizen on the road (the query tool picks it; the secondary
/// view follows it), by its id in Traffic. Gone when the trip ends.
class GridCar : public GridThing {
public:
    GridCar(UiEngine& engine, std::shared_ptr<GridLink> link, std::uint32_t id, std::uint32_t driver)
        : GridThing(engine, "vehicle", std::move(link)), id(id), driver(driver) { visible = true; }
    Value get(script::Interpreter& in, const std::string& name) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::optional<Vec3> place() const override;
    std::uint32_t soundSource() const override { return id; }
    std::string model() const override;
    bool has(const std::string& member) const override { return member == "isVehicle" || GridThing::has(member); }
    std::uint32_t id, driver;
};

/// A train, plane or ship of the city's own (WorldVehicles), by its number.
/// The query tool picks it as the original's does: a vehicle without
/// passengers, whose secondary view gives its model's name and info text
/// (secondaryview.script, updateInfoItems). Gone when it leaves the map.
class GridWorldVehicle : public GridThing {
public:
    GridWorldVehicle(UiEngine& engine, std::shared_ptr<GridLink> link, std::uint32_t id)
        : GridThing(engine, "vehicle", std::move(link)), id(id) { visible = true; }
    Value get(script::Interpreter& in, const std::string& name) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::optional<Vec3> place() const override;
    std::uint32_t soundSource() const override { return 0x80000000u | id; }
    std::string model() const override;
    bool has(const std::string& member) const override { return member == "isVehicle" || GridThing::has(member); }
    std::uint32_t id;
};

/// Someone on foot, by the number of the walk (Pedestrians::Person::serial).
/// A passer-by has no citizen. Gone when the walk ends. With kWaiting and the
/// citizen as its number, someone standing in the queue of a stop, gone when
/// they get on or leave.
class GridCharacter : public GridThing {
public:
    static constexpr std::uint32_t kWaiting = 0x80000000u;
    GridCharacter(UiEngine& engine, std::shared_ptr<GridLink> link, std::uint32_t serial, std::uint32_t citizen)
        : GridThing(engine, "character", std::move(link)), serial(serial), citizen(citizen) { visible = true; }
    Value get(script::Interpreter& in, const std::string& name) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::optional<Vec3> place() const override;
    std::string model() const override;
    bool has(const std::string& member) const override { return member == "isCharacter" || GridThing::has(member); }
    std::uint32_t serial, citizen;

private:
    const Pedestrians::Person* person() const;
};

/// A citizen.
class GridCitizen : public GridThing {
public:
    GridCitizen(UiEngine& engine, std::shared_ptr<GridLink> link, std::uint32_t id) : GridThing(engine, "citizen", std::move(link)), id(id) { visible = true; }
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    bool has(const std::string&) const override { return false; }
    std::uint32_t id;
    /// While onCitizenArrive runs: the trip that ends.
    const Citizens::Ride* ride = nullptr;
    /// What carries the citizen now: the walker, the car, the vehicle of a
    /// line, or null. The scripts hear when it changes (onSpawnCharacter,
    /// onSpawnVehicle, onIdle; secondaryview.script, bubbletarget.script).
    std::shared_ptr<GridThing> carrier();
    void report();

private:
    /// What carried the citizen at the last report: kind (1 on foot, 2 by
    /// car, 3 by line) and id, 0 for nothing; ~0 before the first.
    std::uint64_t carrierKey_ = ~0ull;
};

} // namespace ocim::ui
