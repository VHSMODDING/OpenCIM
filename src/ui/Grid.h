// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/Calendar.h"
#include "game/City.h"
#include "game/Terrain.h"
#include "sim/Simulation.h"
#include "ui/Scene.h"
#include "ui/TransitObjects.h"
#include "ui/UiEngine.h"

#include <map>
#include <optional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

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
    /// The timeline of the map (`$timeline.applyChanges`): while the city has not
    /// run yet, it is loaded again as it is on that day. Returns whether it was.
    bool timelineTo(script::Interpreter& in, std::uint32_t day);
    /// Once the city runs: the changes up to `to` happen in it (game.script's
    /// onDay). The stops they take away fire forcedDemolish. With `ahead`, also
    /// where the plans of the next days meet a stop of the player, or undefined.
    script::Value applyTimeline(script::Interpreter& in, const Timeline& timeline, std::uint32_t to, std::uint32_t ahead);
    /// The editor's way, the clock standing still: the days [from, to] of
    /// the timeline applied to the map as it is now (Timeline::apply), which
    /// is then loaded again. False when those days change nothing.
    bool applyToMap(script::Interpreter& in, const Timeline& timeline, std::uint32_t from, std::uint32_t to);
    bool running() const { return ran_; }
    /// The speed of the game: 0 while paused.
    double timeSpeed() const { return timeSpeed_; }
    /// Simulates `seconds` of the scene, times the speed of the game
    /// (`timeSpeed`: 0, 1, 4 or 10).
    void advance(double seconds);
    /// Realistic time (sandbox games with the option): the date runs with the
    /// day and night cycle, and the citizens keep hours (Citizens::setClock).
    bool realisticTime() const { return realisticTime_; }
    /// The main clock as last read: hour of the day (0 to 24) and date.
    float clockHour() const { return clockHour_; }
    long clockDate() const { return clockDate_; }
    const DayInfo& day() const { return day_; }

    /// The eras of cars and people, kept until the map is loaded.
    void setModelMask(unsigned mask);
    unsigned modelMask() const { return modelMask_; }

    /// Where the main view of the game looks from, in OpenCiM's coordinates
    /// (metres from the map's corner): what MAIN.$camera says, the view
    /// turned by `orientation` around `position` at `offset` distance.
    struct View {
        Vec3 target;
        float tilt = 0.855f, direction = 0, distance = 150, fovDegrees = 40, farPlane = 0;
    };
    /// The view of the visible viewport that shows this grid's scene, if any.
    std::optional<View> view() const;
    /// The vehicle followed by the visible secondary camera, if any.
    std::uint32_t focusedSoundVehicle() const;
    /// What a camera of the scripts sees (new_floatingCamera), in map metres.
    std::optional<View> cameraView(const Stub& camera) const;

    /// Types given by loadGridObject: name, model, lower detail model.
    struct ObjectType {
        std::string model, lod;
        std::shared_ptr<Stub> object; ///< What loadGridObject and getGridObject give the scripts.
    };
    const std::map<std::string, ObjectType>& objectTypes() const { return types_; }

    /// The scripts count metres from the middle of the map, OpenCiM from its corner.
    Vec3 toScript(Vec3 p) const;
    Vec3 toMap(Vec3 p) const;
    /// The particle emitters of the fire object's script (fire-medium.script).
    std::vector<EmitterDef> fireEffect() const;
    /// The smoke of a wreck of that model: the emitters its script has for GRIDVEHICLE_CRASHED.
    std::vector<EmitterDef> wreckEffect(const std::string& model) const;
    /// What getGridObject gives for a type, or null.
    Value type(const std::string& name) const;
    /// The name of a type given as its object or as text.
    static std::string typeName(const Value& type);

    // The objects the scripts hold; each thing always has the same one.
    std::shared_ptr<GridLine> line(std::uint32_t id) const;
    /// The ways of the lines shown (their eye button), as the engine draws
    /// them with the lines' path materials (FUN_101119d0).
    std::vector<LinePath> linePaths() const;
    std::shared_ptr<GridVehicle> vehicle(std::uint32_t id);
    std::shared_ptr<GridStop> stop(std::uint32_t site);
    std::shared_ptr<GridPlace> building(std::uint32_t placement);
    std::shared_ptr<GridCitizen> citizen(std::uint32_t id);
    /// A citizen's car on the road, by its id in Traffic; null when gone.
    std::shared_ptr<GridCar> car(std::uint32_t id);
    std::shared_ptr<GridWorldVehicle> worldVehicle(std::uint32_t id);
    /// Someone walking, by Pedestrians::Person::serial; null when gone.
    std::shared_ptr<GridCharacter> character(std::uint32_t serial);
    /// The car a citizen drives, or the walk under way, if any.
    std::shared_ptr<GridCar> carOf(std::uint32_t citizen);
    std::shared_ptr<GridCharacter> walkerOf(std::uint32_t citizen);
    /// The citizen standing in the queue of a stop, or null.
    std::shared_ptr<GridCharacter> waiterOf(std::uint32_t citizen);
    /// The stops, in the order the scripts count them.
    const std::vector<std::shared_ptr<GridStop>>& stops() const { return stops_; }

    /// Names for a stop there, the best first: those given to the streets and
    /// buildings around, and the kinds of the larger buildings. `station`:
    /// the streets come first instead of last (FUN_100c62b0).
    std::vector<std::string> findNames(Vec3 point, bool station) const;
    /// Builds a stop and tells the scripts.
    bool buildStop(std::uint32_t site, std::uint8_t look, const std::string& name);
    /// A stop that is only shown, for the tool that builds it.
    std::shared_ptr<GridStop> plannedStop(std::uint32_t site, std::uint8_t look);
    /// What the player's tool would build, to show it in the view.
    std::vector<Agent> preview;
    std::unordered_set<std::uint32_t> previewReplaced;
    /// What the player's tool would take away of the map, to mark it in the view: indices in GridMap::items.
    std::vector<std::uint32_t> marked;
    /// The stops the player's tool would build (kind and position): the
    /// catchment view shows their reach as they move.
    std::vector<std::pair<int, Vec3>> plannedStops;
    /// In a data mode of `viewMode`, the colour laid over each object of the
    /// map that has a value: items and 0xAARRGGBB. Brought up to date once a second.
    const std::vector<std::pair<std::uint32_t, std::uint32_t>>& dataOverlay();
    /// A piece that is only shown, for the tool that builds it.
    std::shared_ptr<GridPiece> plannedPiece(const Placement& placement);
    /// The object of something that stands in the city, or null.
    std::shared_ptr<GridThing> thing(Simulation::Thing thing);
    /// After something was built or demolished: objects of the stops that
    /// moved, went or came. `names`: for the stops and pieces at these places.
    void changed(const std::vector<std::pair<Vec3, std::string>>& names = {});
    /// `viewMode` is GRID_VIEW_UNDERGROUND: tunnels show, the ground above does not.
    bool underground() const;

    /// Where a point of the map (OpenCiM's coordinates) shows in the main
    /// view, in window pixels, or none if it is behind the camera.
    std::optional<std::pair<float, float>> project(Vec3 point) const;
    /// Where the main view looks from, in map metres.
    std::optional<Vec3> eye() const {
        const auto p = projection();
        return p ? std::optional<Vec3>(p->eye) : std::nullopt;
    }
    /// Point of the ground under a place of the window.
    std::optional<Vec3> ground(float x, float y) const;
    /// Where the line of sight crosses that height.
    std::optional<Vec3> atHeight(float x, float y, float height) const;
    /// What the bulldozer points at: the closest object whose box the line of
    /// sight goes through.
    /// `allWays` includes railway tracks and tram beds for editing and renaming.
    Simulation::Thing pickThing(float x, float y, bool allWays = false) const;
    /// Under the ground (GSystem.dll FUN_100b8020 with a height given): the
    /// closest underground item whose box the line of sight goes through, the
    /// point taken into its cells and at its height. The metro tools lay their
    /// tracks from there.
    std::optional<Vec3> pickUnderground(float x, float y) const;
    /// What the player points at: a vehicle, a stop or a building.
    std::shared_ptr<GridThing> pick(float x, float y, bool stopsOnly, int transport = -1);
    /// Size of the main view in window points, if there is one.
    std::optional<std::pair<float, float>> viewSize() const;

private:
    /// `made`: a city already made (the editor's new map) instead of the file.
    bool load(script::Interpreter& in, const std::string& path, std::optional<std::uint32_t> day = std::nullopt, std::unique_ptr<City> made = nullptr);
    void makeLines();
    /// Makes the objects of new stops and tells the scripts (transportStopCreated).
    void makeStops();
    /// Tells the scripts what happened in the simulation.
    void report(double seconds);
    struct Projection {
        Mat4 matrix;
        Vec3 eye, right, up, forward;
        float width = 0, height = 0, tanY = 0;
    };
    std::optional<Projection> projection() const;
    std::optional<Vec3> sight(float x, float y) const; ///< direction of the line of sight
    /// Runs the script next to a mesh, which describes the type.
    void describe(script::Interpreter& in, const std::shared_ptr<Stub>& type, const std::string& model, const std::string& source, const std::vector<Value>& args);

    std::unique_ptr<City> city_;
    std::string path_;  ///< the map loaded
    bool ran_ = false;  ///< whether the city has lived since it was loaded
    std::vector<std::pair<std::uint32_t, std::uint32_t>> overlay_;
    std::int64_t overlayMode_ = 0;
    double overlayTime_ = -1;
    std::vector<std::pair<int, Vec3>> overlayStops_;
    std::unique_ptr<Simulation> sim_;
    std::shared_ptr<GridLink> link_;
    std::shared_ptr<Stub> citizens_;
    std::shared_ptr<Stub> world_; ///< $grid.vehicles
    std::shared_ptr<GridLines> lines_;
    std::vector<std::shared_ptr<GridStop>> stops_;
    std::unordered_map<std::uint32_t, std::shared_ptr<GridVehicle>> vehicles_;
    std::unordered_map<std::uint32_t, std::shared_ptr<GridPlace>> places_;
    std::unordered_map<std::uint32_t, std::weak_ptr<GridCitizen>> people_;
    std::unordered_map<std::uint32_t, std::weak_ptr<GridCar>> cars_;             ///< by Traffic id
    std::unordered_map<std::uint32_t, std::weak_ptr<GridWorldVehicle>> worldVehicles_; ///< by WorldVehicles id
    std::unordered_map<std::uint32_t, std::weak_ptr<GridCharacter>> characters_; ///< by serial
    std::unordered_map<std::uint32_t, int> moods_; ///< citizens with a mood, as last told (onCitizenMood)
    /// The fires burning, as told to fire-medium.script (its $instance), by Simulation::Fire::id.
    std::unordered_map<std::uint32_t, std::shared_ptr<Stub>> fireInstances_;
    std::unordered_map<std::uint32_t, std::shared_ptr<GridPiece>> pieces_; ///< by Simulation::Thing
    std::unordered_map<std::uint32_t, std::shared_ptr<GridPiece>> markers_; ///< by item
    mutable std::uint64_t projected_ = 0; ///< the frame projection_ is for
    mutable std::optional<Projection> projection_;
    mutable Vec3 projectedAt_;            ///< where the camera looked then
    std::map<std::string, ObjectType> types_;
    int width_ = 0, length_ = 0;
    double timeSpeed_ = 1;
    bool realisticTime_ = false;
    bool initialLockYear_ = false, clockSettingsPending_ = false;
    bool hasClockDate_ = false;
    float dayLength_ = 8.64f; ///< seconds a day lasts at normal speed
    float clockHour_ = 8.5f;
    long clockDate_ = 0;
    long dayOf_ = -1; ///< the date day_ is for
    DayInfo day_;
    /// Reads MAIN.$mainClock (the clock of `citizens`) and passes it on.
    void readClock(script::Interpreter& in);
    bool disableEvents_ = false;
    unsigned modelMask_ = 0;
    std::uint32_t draw_ = 1; ///< random draws of getRandomItem
};

/// A type of object a map may use (loadGridObject): its size, places and
/// prices, as the script next to its mesh sets them.
class GridType : public Stub {
public:
    using Stub::Stub;
    std::string model;       ///< its mesh, as loadGridObject gives it
    std::uint32_t color = 0; ///< colorize, ARGB; 0: none
    Value get(script::Interpreter& in, const std::string& name) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;

private:
    std::array<std::int64_t, kCitizenKinds> homes_{}, works_{};
    std::array<std::int64_t, 13> visits_{}; ///< by GRID_VISIT_*
};

/// `$grid.citizens`: counts from OpenCiM's citizens.
/// `$grid.vehicles`: the city's own trains, planes and boats (WorldVehicles).
/// game.script's updateERA gives their models; `enabled` lets them come.
class GridWorldVehicles : public Stub {
public:
    GridWorldVehicles(UiEngine& engine, Grid& grid);
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    /// Gives the simulation what the scripts have set.
    void apply();

    void adopt(const SavedWorld& snapshot) { enabled_=snapshot.enabled; compositions_=snapshot.compositions; }

private:
    Grid& grid_;
    bool enabled_ = false;
    std::array<std::vector<std::vector<std::string>>, WorldVehicles::kKinds> compositions_;
};

class GridCitizens : public Stub {
public:
    GridCitizens(UiEngine& engine, Grid& grid);
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;

    /// Gives the simulation what the scripts have set.
    void apply();

private:
    Grid& grid_;
    Random random_{7};
    std::vector<std::uint8_t> clusters_; ///< setClusterData until the map is there
    std::uint32_t clustersWidth_ = 0;
    std::array<std::optional<float>, kCitizenKinds> significance_;
    std::array<std::optional<CitizenRules::Reasons>, kCitizenKinds> reasons_;
    std::array<std::optional<float>, kVisitKinds> duties_;
};

/// `new_gridTimeline()`: the changes a map goes through over the years
/// (`<map>.timeline`, see docs/formats/timeline.md). The game applies them as
/// days pass; in the editor, the player records what it does in it (its
/// `timeline`, set by timebar.script) and the time bar lists, takes away and
/// saves the actions of the day it is at.
class GridTimeline : public Stub {
public:
    explicit GridTimeline(UiEngine& engine) : Stub(engine, "gridTimeline") { visible = true; }
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;

    // What the editor records on currentDay, as the engine's player does.
    /// FUN_10102c60: a group named for the tool ("%8" a road, "%9 <object>"...)
    /// that the next actions go in until end(); groups opened inside it count.
    void begin(const std::string& name);
    /// FUN_10102350: an action, in the open group or else on its own in the
    /// day (then onChange). The newest comes first, as in the files.
    void add(Timeline::Action action);
    /// FUN_101015d0: closes the group; one left empty goes away. onChange.
    void end();
    /// FUN_10102480: a cell of a ground brush stroke. It goes on the stroke
    /// under way when kind, radius and strength are the same.
    void stroke(int kind, int radius, int x, int strength, int z);

private:
    /// The day the editor is at, made when `make`.
    Timeline::Day* today(bool make);
    void changed();

    std::int64_t currentDay_ = 0;
    std::optional<Timeline> timeline_;
    bool edited_ = false;   ///< changed since read: applyChanges works on the map
    bool open_ = false;     ///< a group is open, the first of today's
    int nested_ = 0;        ///< groups opened inside it
    bool stroking_ = false; ///< the newest action is a stroke that goes on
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
    void pointerMoved() override;
    void pointerLeft() override;
    void pressed(int button) override;
    void released(int button) override;
    int stopTransport() const;
    bool addingStops() const { return mode_ == kAddStop; }
    /// Turns the object the place tool puts by a quarter turn each way, as the
    /// right button does (OpenCiM: the keys ";" and ":").
    void turnPlaced(int step);

private:
    enum Mode : std::int64_t {
        kSelect = 1, kShift = 2, kLevel = 3, kSoften = 4, kLayRoad = 5, kLayTrack = 6, kPlace = 7, kRemove = 8, kAddStop = 9, kCreateStop = 10,
        kBridge = 11, kTunnel = 12, kWater = 13, kTrees = 14, kPave = 15, kField = 16, kLayRails = 17, kLayAlley = 18, kRuin = 19, kRename = 20
    }; ///< GRIDMODE_*
    /// The traffic menu's tools: roads, alleys, the railway (GRIDMODE_LAY_TRACK
    /// with GRIDTRACK_DOUBLE), bridges and tunnels.
    bool laysWays() const {
        return mode_ == kLayRoad || mode_ == kLayAlley || mode_ == kBridge || mode_ == kTunnel || (mode_ == kLayTrack && toolMode() == 6);
    }
    std::int64_t toolMode() const;
    bool builds() const { return mode_ == kLayTrack || mode_ == kPlace || mode_ == kCreateStop || mode_ == kLayRails || laysWays(); }
    /// The map editor's ground tools (game/Terrain.h).
    bool shapes() const {
        return mode_ == kShift || mode_ == kLevel || mode_ == kSoften || mode_ == kWater || mode_ == kTrees || mode_ == kPave || mode_ == kField || mode_ == kRuin;
    }
    /// A ground tool where the pointer is (FUN_100fb460): shows its brush
    /// there and, while a button is down, works. `again`: also on the same cell.
    void shape(bool again = false);
    /// Takes the brush away from the ground.
    void hideBrush();
    /// Raise and lower, ruin: done again from where the button went down,
    /// by how far the pointer went up or down since.
    void reshape();
    /// GRIDMODE_GROW_TREES: plants (dragging up) or fells (down) trees of toolObject around where the button went down.
    void growTrees(int strength);
    /// The cells of the ground tools changed: the view draws them again.
    void reshaped(const terrain::Area& area);
    /// Another tool starts with nothing chosen, then onModeChange is fired.
    void setMode(std::int64_t mode);
    /// What the tool is on, null: nothing. The add stop tool tries the stop on its line.
    void hover(const std::shared_ptr<GridThing>& thing);
    /// Takes a tried stop off the line again.
    void untry();
    bool apply();
    /// The editor's timeline the tools record in (`timeline`, set by timebar.script), or null.
    std::shared_ptr<GridTimeline> timeline() const;
    /// The name of the group of actions the tool records; `removed`: what the bulldozer took.
    std::string actionName(const std::string& removed) const;
    /// What a tool would do where the pointer is, and what it shows.
    struct Project {
        std::uint32_t site = Transit::kNone;     ///< create stop
        MetroLayout::Plan metro;                 ///< tracks and stations
        Simulation::Thing thing = Simulation::kNothing; ///< bulldozer
        std::vector<std::shared_ptr<GridThing>> added, replaced;
        bool valid = false; ///< applyTool would do it
        bool empty() const { return added.empty() && replaced.empty(); }
    };
    /// Forgets what was planned; the scripts hear of the new project with onHoverConstruct or onHoverDemolish.
    void plan(Project project);
    /// The tools that build or demolish: looks where the pointer is now.
    /// `always`: also when nothing seems to have changed.
    void aim(bool always = false);
    Project projectStop() const;
    Project projectRails() const;
    Project projectTracks() const;
    Project projectRoad() const;
    Project projectStation() const;
    Project projectRemoval(Simulation::Thing thing) const;
    /// The renaming tool: the object under the pointer, told with onHoverRename.
    void aimRename();
    /// The object the place tool puts and its quarter turns: with a second
    /// object (toolObject2), an odd toolMode takes it and the turns are
    /// toolMode / 2 (FUN_100f7060), otherwise toolMode & 3.
    std::pair<std::string, int> placed() const;
    void show(Project& project, const MetroLayout::Plan& plan) const;
    /// Where the pointer is on the ground, or on the level of the tool underground.
    std::optional<Vec3> pointed() const;
    void cancel();

    Project project_;
    std::array<std::int64_t, 4> aimed_{}; ///< what the project was made for: cells and tool
    std::string lastRefusal_;             ///< the reason last written to the log for a refused plan
    std::optional<Vec3> start_;           ///< where the button went down
    bool dragging_ = false;
    bool removedRails_ = false; ///< protect exposed streets until the bulldozer button is released
    /// The scripts asked canApplyTool and have not decided yet: they may be
    /// waiting for an answer to a dialog. What was planned stays as it is.
    bool deciding_ = false;
    bool told_ = false; ///< the scripts last heard of a project that was not empty
    std::int64_t mode_ = kSelect; ///< the engine starts with the selection, the toolbar's default tool
    std::shared_ptr<GridThing> hovered_;
    std::shared_ptr<GridLine> line_; ///< toolLine
    bool tried_ = false;
    std::vector<std::uint32_t> stopsBefore_;
    bool closedBefore_ = false;
    // The ground tools.
    std::optional<std::pair<int, int>> brush_; ///< the cell the brush is shown on
    int brushSize_ = 0;
    std::pair<int, int> pressCell_{};          ///< where the left button went down
    float pressY_ = 0, lastY_ = 0;             ///< the pointer's height then, and at the last move
    bool rightDown_ = false;
    int level_ = 0;                            ///< the height the levelling tool brings the ground to
    int strength_ = 0;                         ///< of the raise and lower or ruin stroke under way
    std::vector<GridMap::Cell> before_;        ///< the ground before that stroke
    std::array<int, 4> beforeArea_{};          ///< x0, z0, x1, z1 of before_
    std::unordered_map<std::uint64_t, Simulation::Thing> trees_; ///< by cell, while growing trees
    Random terrainRandom_{20};
};

/// `new_tracerControl` and `new_pinControl`: a control that follows a thing
/// of the city (targetModule) in the view, at targetPosition from it. anchorX
/// and anchorY are the point of the control put there, 0.5 its middle.
/// With no targetModule, targetPosition is a fixed script position on the map.
class TracerControl : public Control {
public:
    TracerControl(UiEngine& engine, std::string name) : Control(engine, std::move(name)) {}
    void follow() override;
    void pointerMoved() override;
    /// enableFade(a, b, c, d): seen only between a and d metres from the
    /// camera, fading in from a to b and out from c to d (ui.script, the
    /// moods over people: 0, 10, 300, 320).
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    /// With `rotate`, the angle its picture is turned by on the screen, in
    /// radians: its downward side along `targetDirection` (stop-direction.dds).
    std::optional<float> turn() const { return turn_; }

private:
    std::optional<std::array<float, 4>> fade_;
    std::optional<float> turn_;
};

/// `new_mapControl`: the small map. Its picture shows the whole city.
class MapControl : public Control {
public:
    MapControl(UiEngine& engine, std::string name) : Control(engine, std::move(name)) {}
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
};

/// `new_mapViewport(map)`: on the small map, the outline of the ground its
/// `viewport` (the main view) shows.
class MapViewport : public Control {
public:
    MapViewport(UiEngine& engine) : Control(engine, "mapViewport") {}
    void strokes(std::vector<Stroke>& out) const override;
};

/// `new_mapRoute(map)`: on the small map, the way of its `route`, a line, in
/// the colour of the line's path, blinking (metro/shaders/path/route.vertex).
class MapRoute : public Control {
public:
    MapRoute(UiEngine& engine) : Control(engine, "mapRoute") {}
    void strokes(std::vector<Stroke>& out) const override;
};

/// `new_mapItem(map)`: a pin on the small map, on targetModule or targetPos.
class MapItem : public Control {
public:
    MapItem(UiEngine& engine, std::string name) : Control(engine, std::move(name)) {}
    void follow() override;
};

/// What renderViewport draws: the models of the viewport's scene (its own
/// objects, and the types of the grid lent to it as `owner`) seen from its
/// camera, into the picture of its effect. False when there is nothing to draw.
bool sceneShot(UiEngine& engine, const Viewport& viewport, UiEngine::SceneShot& shot);

void installGrid(UiEngine& engine);

} // namespace ocim::ui
