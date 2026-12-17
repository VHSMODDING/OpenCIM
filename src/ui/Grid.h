// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/City.h"
#include "sim/Simulation.h"
#include "ui/Scene.h"

#include <map>
#include <optional>
#include <memory>
#include <string>

namespace ocim::ui {

/// `new_grid(scene)`: the city of a game as the scripts see it, backed by
/// OpenCiM's City and Simulation. What OpenCiM does not have yet stays a
/// stand-in (Stub), so the scripts go on.
class Grid : public Stub {
public:
    Grid(UiEngine& engine);
    ~Grid() override;
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;

    /// The loaded city, or null before loadFromFile.
    City* city() const { return city_.get(); }
    Simulation* simulation() const { return sim_.get(); }
    /// Simulates `seconds` of the scene, times the speed of the game
    /// (`timeSpeed`: 0, 1, 4 or 10).
    void advance(double seconds);
    /// The eras of cars and people, kept until the map is loaded.
    void setModelMask(unsigned mask);
    unsigned modelMask() const { return modelMask_; }

    /// Where the main view of the game looks from, in OpenCiM's coordinates
    /// (metres from the map's corner): what MAIN.$camera says, the view
    /// turned by `orientation` around `position` at `offset` distance.
    struct View {
        Vec3 target;
        float tilt = 0.855f, direction = 0, distance = 150, fovDegrees = 40;
    };
    /// The view of the visible viewport that shows this grid's scene, if any.
    std::optional<View> view() const;

    /// Types given by loadGridObject: name, model, lower detail model.
    struct ObjectType {
        std::string model, lod;
        std::shared_ptr<Stub> object; ///< What loadGridObject and getGridObject give the scripts.
    };
    const std::map<std::string, ObjectType>& objectTypes() const { return types_; }

private:
    bool load(script::Interpreter& in, const std::string& path);
    void makeLines();

    std::unique_ptr<City> city_;
    std::unique_ptr<Simulation> sim_;
    std::shared_ptr<Stub> citizens_, lines_;
    std::map<std::string, ObjectType> types_;
    int width_ = 0, length_ = 0;
    double timeSpeed_ = 1;
    bool disableEvents_ = false;
    unsigned modelMask_ = 0;
};

/// One line of the grid (`$grid.lines.children()`).
class GridLine : public Stub {
public:
    GridLine(UiEngine& engine, Grid& grid, std::uint32_t id);
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::uint32_t id;

private:
    Grid& grid_;
};

/// `$grid.citizens`: counts from OpenCiM's citizens.
class GridCitizens : public Stub {
public:
    GridCitizens(UiEngine& engine, Grid& grid);
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;

private:
    Grid& grid_;
};

/// `new_gridPlayer(desktop)` and `new_editor(desktop)`: the control over the
/// whole view that the player builds and selects with (tools, GRIDMODE_*),
/// parent of the game's interface. Members OpenCiM does not have yet are
/// kept and reported as stand-ins.
class GridPlayer : public Control {
public:
    GridPlayer(UiEngine& engine, std::string name) : Control(engine, std::move(name)) {}
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
};

void installGrid(UiEngine& engine);

} // namespace ocim::ui
