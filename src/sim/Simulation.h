// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/City.h"
#include "game/CitizenRules.h"
#include "game/Palettes.h"
#include "game/Texts.h"
#include "formats/ObjectMesh.h"
#include "game/VehicleAnimation.h"
#include "game/WalkCycle.h"
#include "sim/Agent.h"
#include "sim/Citizens.h"
#include "sim/Company.h"
#include "sim/Metro.h"
#include "sim/Pedestrians.h"
#include "sim/Rails.h"
#include "sim/RoadNetwork.h"
#include "sim/Traffic.h"
#include "sim/Transit.h"
#include "sim/WorldVehicles.h"
#include "sim/WaterReservations.h"

#include <array>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ocim {

/// What a city sounds like around a point.
enum class Surroundings { Suburb, Countryside, Water, Industry, Harbour, DistantSuburb };

/// Everything that moves in a city, and its clock. Knows nothing of drawing.
class Simulation {
public:
    /// A model that agents refer to by index.
    struct Kind {
        const ObjectDef* def = nullptr;
        std::optional<WalkCycle> walk; ///< set for people
        bool fixed = false;            ///< a piece that stands (rails, tracks, stops, what the player built), not a vehicle
        /// Doors or a loop of a vehicle's skeleton; Agent::frame picks a pose of it.
        std::shared_ptr<const VehicleAnimation> motion = nullptr;
        /// A model made here, not read from the game files: the crossover of a tram terminus.
        std::shared_ptr<const ObjectMesh> mesh = nullptr;
    };

    /// The city must outlive the simulation.
    /// How the game's scripts start a city. `modelMask`: the eras of the cars
    /// and people (bit 0 era 1 ... bit 3 era 4), 0: those of the map's year.
    /// `presimulate`: let the city live as the game does while loading.
    struct Options {
        std::uint64_t seed = 1;
        unsigned modelMask = 0;
        bool presimulate = true;
        bool allDoors = false; ///< Remastered: people use every door of a vehicle at once
        bool servicesTraffic = false; ///< occasional emergency responses
        bool realisticCity = false;   ///< Remastered: real numbers of people, cars and walkers (RealisticCity.h)
        bool realisticWear = false;   ///< Remastered: upkeep repairs wear, breakdowns bounded (Company::realisticWear)
        /// Homes of the realistic city over the original's: the number of
        /// citizens a map saved grows as much.
        float populationScale = 1;
        bool realisticEconomy = false;
    };
    Simulation(const Vfs& vfs, const City& city) : Simulation(vfs, city, Options{1, 0, true}) {}
    Simulation(const Vfs& vfs, const City& city, const Options& options);

    /// Advances the world. Long intervals are cut into short steps.
    void update(float seconds);
    /// Number of citizens who drive. Only some are on the road at a time.
    void setDrivers(std::size_t count);
    void resetNativeTraffic();
    /// Share of the car owners who drive for economy.script's carMultiplier.
    float driverShare(float carMultiplier) const;
    static constexpr float kRealisticWalk = 800; ///< metres walked in view, realistic city

    const std::vector<Kind>& kinds() const { return kinds_; }
    /// People walking through a vehicle's door at the moment.
    std::size_t throughDoors() const;
    /// Since the start, by kind of way (RoadNetwork::Way): people who got on
    /// and off through a door, those who went down and up an entrance's
    /// stairs, those who found no door to use and those who found no stairs
    /// where they went down or came up, and those whose door was not on the
    /// side of the metro platform (none should).
    struct DoorCount { std::size_t on = 0, off = 0, down = 0, up = 0, doorless = 0, stairless = 0, offPlatform = 0; };
    const std::array<DoorCount, 7>& doorCounts() const { return doorCounts_; }
    /// People on the stairs of a metro entrance, and entrances whose stairs are known.
    std::size_t onStairs() const;
    std::size_t stairsKnown() const { return stairs_.size(); }
    /// Moving objects, as of the last update.
    const std::vector<Agent>& agents() const { return agents_; }
    /// A vehicle that may be heard: its model (the first unit's script gives
    /// the sounds), where it is and how it runs.
    struct VehicleSound {
        std::uint32_t id = 0;  ///< the car in traffic, or 0x80000000 | the city vehicle's number
        const ObjectDef* def = nullptr;
        Vec3 position;
        float speed = 0;       ///< m/s
        float load = 0;        ///< acceleration followed slowly, see Traffic::Car::load
        float waiting = 0;     ///< seconds standing in the traffic, not at a stop
        bool tunnel = false;   ///< under the ground: moveTunnelSound instead of moveSound
        bool steady = false;   ///< not a vehicle (a fire): its engineSound as it is, whatever the speed
        Visit siren = Visit::None; ///< emergency duty while responding, never on the return trip
        Vec3 velocity{}; ///< m/s for the siren's Doppler shift
        bool roadTyres = false; ///< travelling on a road lane
    };
    const std::vector<VehicleSound>& vehicleSounds() const { return vehicleSounds_; }
    struct BuildingSound {
        std::uint32_t item;
        Vec3 position;
        const ObjectDef::Sound* sound;
    };
    const std::vector<BuildingSound>& buildingSounds() const { return buildingSounds_; }
    /// Something a vehicle's script has a sound for: its doors opening or
    /// closing at a stop, its bell coming in (FUN_101152a0).
    struct SoundEvent {
        enum class Kind : std::uint8_t { DoorOpen, DoorClose, Bell } kind = Kind::DoorOpen;
        const ObjectDef* def = nullptr;
        Vec3 position;
        std::uint32_t source = Traffic::kNone;
    };
    std::vector<SoundEvent> takeSoundEvents() { return std::exchange(soundEvents_, {}); }
    /// A one-shot sound requested by a script on a grid object (e.g. a paid ticket).
    struct ScriptSound {
        ObjectDef::Sound sound;
        Vec3 position;
        std::uint32_t source = Traffic::kNone;
        bool focused = false;
        float pitch = 1;
    };
    void playSound(ScriptSound sound);
    std::vector<ScriptSound> takeScriptSounds() { return std::exchange(scriptSounds_, {}); }
    const std::string& region() const { return city_.location.region; }
    const RoadNetwork& network() const { return *network_; }
    /// The city's own trains and planes ($grid.vehicles).
    WorldVehicles& world() { return *world_; }
    const WorldVehicles& world() const { return *world_; }
    /// game.script's setPassengerTrains and the others: the models of each
    /// composition by name, "!" before a unit turned round. Unknown names are
    /// left out. Returns the compositions kept.
    std::size_t setWorldVehicles(WorldVehicles::Kind kind, const std::vector<std::vector<std::string>>& compositions);
    const Traffic& traffic() const { return *traffic_; }
    const Citizens& citizens() const { return *citizens_; }
    void setModelMask(unsigned mask) {
        citizens_->setModelMask(mask);
        pedestrians_->setModelMask(mask);
        serviceEraMask_ = mask;
    }

    /// A fire (GSystem.dll FUN_100c48c0): the fire-medium object over a
    /// building, burning 120 s, and up to three fire engines standing in the
    /// nearest streets as long, which hold up the traffic.
    struct Fire {
        std::uint32_t id = 0;
        std::uint32_t placement = 0; ///< the building, in City::placements
        Vec3 position;               ///< of the fire object's middle
        float left = 0;              ///< seconds still to burn
        std::vector<std::uint32_t> engines; ///< their cars in the traffic
        /// Services traffic (OpenCiM's): the engines drive from the nearest
        /// fire station and put the fire out. Where they still have to set
        /// out for, the seconds since it started, and since the first came.
        bool dispatched = false;
        std::vector<std::pair<std::uint32_t, float>> waiting; ///< segment and halt of the engines still in the station
        std::uint32_t station = 0;   ///< the segment they set out from
        float age = 0, fighting = -1; ///< fighting: -1 until an engine is there
    };
    const std::vector<Fire>& fires() const { return fires_; }
    struct Firefighter {
        Agent agent;
        Vec3 target;
        bool spraying = false;
        float elapsed = 0;
        Vec3 nozzle, hoseOrigin; ///< world-space hose attachments, matching the animated model
    };
    const std::vector<Firefighter>& firefighters() const { return firefighters_; }
    /// The fire's object (its sound), or null if the map's objects have none.
    const ObjectDef* fireObject() const { return fireDef_; }
    /// $grid.startFire: the next building looked at catches fire.
    void startFire() { fireForced_ = true; }
    /// No fire while the scripts disable events (the city behind the menus).
    void setFires(bool on) { firesOn_ = on; }
    /// Accidents, which $grid.disableEvents holds back too. The game's grid
    /// turns them on; off otherwise.
    void setAccidents(bool on) { traffic_->setAccidents(on); }
    /// Seconds a fire and its engines stay: the timers' 120 (0x78), counted
    /// down once a second, each cell of the grid being looked at once a second.
    static constexpr float kFireSeconds = 120;
    /// A building catches fire with this chance each second it is looked at:
    /// one in 2^20 (the engine's draw of (rand() & 0x1f) << 15 | (rand() & 0x7fff)).
    static constexpr double kFireChance = 1.0 / 1048576.0;
    /// Services traffic: seconds the engines work at the fire before it is out
    /// (OpenCiM's), and the longest a fire burns when they cannot come.
    static constexpr float kFightSeconds = 45, kLongestFire = 600;
    /// Engines on their way back to the station, by car.
    const std::vector<std::uint32_t>& returningEngines() const { return returningEngines_; }
    /// The debris of an accident (GSystem.dll FUN_10109d70): the crash object
    /// where a wreck came to rest, for 60 s, closing the lanes under it, and
    /// one time in four a police car standing in a street close by as long.
    struct Debris {
        Vec3 position;
        float left = 0;           ///< seconds
        std::uint32_t closed = 0; ///< of Traffic::block
        std::uint32_t police = Traffic::kNone;
        std::uint32_t accident = 0; ///< the one whose services clear it away, 0: its time does
    };
    /// Services traffic (OpenCiM's): an accident the emergency services come
    /// to. The harder the crash, the more of them: the police alone, an
    /// ambulance for the injured, the fire brigade to free them. The wrecks
    /// stay until their work is done.
    struct Accident {
        struct Unit {
            Visit duty = Visit::Police;
            std::uint32_t car = Traffic::kNone; ///< none: still at its station
            std::uint32_t base = 0;             ///< in the services' buildings
            float after = 0;                    ///< seconds to the alarm
            float work = 0;                     ///< seconds to work there
            enum Phase { Waiting, Coming, Working, Leaving, Done } phase = Waiting;
        };
        std::uint32_t id = 0;
        Vec3 position;
        std::uint32_t segment = 0; ///< where they are to stop,
        float halt = 0;            ///< and how far along
        std::vector<std::uint32_t> wrecks;
        std::vector<Unit> units;
        float age = 0;
        bool cleared = false; ///< the wrecks are gone
    };
    const std::vector<Accident>& accidents() const { return accidents_; }
    const std::vector<Debris>& debris() const { return debris_; }
    /// The wrecks' units, which smoke, with a number each keeps.
    struct WreckUnit { std::uint32_t id; std::uint16_t kind; Vec3 position; float yaw; };
    std::vector<WreckUnit> wrecks() const;
    static constexpr float kDebrisSeconds = 60;
    /// Off while the game fills the streets: tickets and repairs cost nothing.
    void setPaying(bool on) { paying_ = on; }
    void resetTrips() { citizens_->resetTrips(); }

    // The game's own scripts keep the accounts (the original's interface):
    // they set the prices, wear and repairs, and are told what happens.
    void setScripted(bool on) { scripted_ = on; }
    void setCompanyColor(Vec3 color) { companyColor_ = color; }
    Vec3 companyColor() const { return companyColor_; }
    struct Happened {
        std::vector<Transit::Boarding> boardings;
        std::vector<std::uint32_t> broken; ///< vehicles, by Transit::Vehicle::id
        std::vector<Citizens::Ride> rides;
        std::vector<Fire> firesStarted, firesEnded;
        std::vector<std::uint32_t> crashes; ///< cars that ran into someone
    };
    /// Since the last call, when scripted.
    Happened takeHappened();
    Transit& transit() { return *transit_; }
    Traffic& traffic() { return *traffic_; }
    Citizens& citizens() { return *citizens_; }
    /// Name of the stop's model, such as stop_bus01_small, or "".
    std::string stopModel(std::uint32_t site) const;
    /// The same for a stop that could be built there.
    std::string stopModel(std::uint32_t site, std::uint8_t look) const;
    /// Builds a bus or tram stop without asking for its price. False if there is one.
    bool placeStop(std::uint32_t site, std::uint8_t look, const std::string& name);
    /// The map's item that is the stop, or kNoItem.
    static constexpr std::uint32_t kNoItem = 0xFFFFFFFF;
    std::uint32_t stopItem(std::uint32_t site) const;
    /// Names of the models of a citizen and of a car, or "".
    std::string personModel(std::uint32_t citizen) const;
    /// Where a citizen waits for a line, and the mood of the wait (0 calm,
    /// 1 from half the patience, 2 from three quarters); none if not waiting.
    struct Waiting {
        Vec3 position;
        int mood = 0;
    };
    std::optional<Waiting> waiting(std::uint32_t citizen) const;
    std::string carModel(int model) const;
    /// Name of the model a walker has (Pedestrians::Person::model).
    std::string walkerModel(std::uint16_t model) const;
    /// Middle of a vehicle on the road and where it heads (yaw).
    std::optional<std::pair<Vec3, float>> vehiclePlace(std::uint32_t car) const;
    const Pedestrians& pedestrians() const { return *pedestrians_; }
    const Transit& transit() const { return *transit_; }
    const Company& company() const { return company_; }
    Company& company() { return company_; }

    // What the player does.
    static constexpr int kStopLooks = 3; ///< with a sign, with a shelter, luxury
    /// Is this vehicle sold at today's date?
    bool onSale(std::uint16_t vehicleType) const;
    /// Is this kind of stop built at today's date? As in game.script. `way`:
    /// 0 bus, 1 tram. Metro stations are not built yet.
    bool stopOnSale(std::uint8_t look, int way = 0) const;
    /// 0 bus, 1 tram, 2 metro.
    std::uint32_t createLine(int transport = 0) { return transit_->createLine(transport); }
    void removeLine(std::uint32_t line) { transit_->removeLine(line, *traffic_); }
    /// Builds and pays for the stop if needed, and adds it to the line.
    bool addStop(std::uint32_t line, std::uint32_t site, std::uint8_t look);
    /// Takes a stop off the line, and away if no other line uses it: half its price comes back.
    void removeStop(std::uint32_t line, std::size_t index);
    /// Buys a vehicle for the line.
    bool addVehicle(std::uint32_t line, std::uint16_t vehicleType);
    /// Sells the vehicle, for what its condition is worth.
    void removeVehicle(std::uint32_t line, std::size_t index);
    /// Buys a vehicle for the depot.
    bool buyToDepot(std::uint16_t vehicleType);
    void sellFromDepot(std::size_t index);
    /// Moves a vehicle between a line and the depot.
    bool park(std::uint32_t line, std::size_t index);
    bool dispatch(std::size_t index, std::uint32_t line);
    Money stopPrice(std::uint8_t look, int way = 0) const;
    Money vehiclePrice(std::uint16_t vehicleType) const;
    /// The vehicles' worth, for the company's value and its loans.
    Money fleetValue() const;
    Money companyValue() const { return company_.value(fleetValue()); }
    Money loanLimit(std::size_t bank) const { return company_.loanLimit(bank, fleetValue()); }
    bool borrow(std::size_t bank, Money amount);
    /// Pays back the rest of a loan at once.
    bool repay(std::size_t loan);
    /// What the month will cost if nothing changes, negative.
    Company::Ledger runningCosts() const;
    /// Why the last purchase was refused, or "".
    const std::string& refusal() const { return refusal_; }
    /// Tram rails between two points, as the build menu's rails tool lays
    /// them (GRIDMODE_LAY_RAILS, FUN_100f83e0): on the roads and off them,
    /// node by node. Laid and paid with buildMetro.
    MetroLayout::Plan planRails(Vec3 from, Vec3 to) const;
    /// The build menu's stop tool (FUN_100f7520): the place for a stop on the
    /// straight road (way 0) or rails (way 1) under the pointer, on the side of
    /// the pointer, or Transit::kNone.
    std::uint32_t stopSiteAt(Vec3 at, int way) const;
    bool layRails(Vec3 from, Vec3 to) { return buildMetro(planRails(from, to)); }

    /// Something that stands in the city, for the tools: an item of the map by
    /// its index in GridMap::items, or a number with one of these bits.
    using Thing = std::uint32_t;
    static constexpr Thing kBuiltThing = MetroLayout::kLaid; ///< a piece of buildMetro
    static constexpr Thing kStopThing = 0x20000000;          ///< a stop built since, by its place in the network
    static constexpr Thing kNothing = 0xFFFFFFFF;
    /// Its model and where it stands, or none when it is gone.
    std::optional<Placement> standing(Thing thing) const;
    /// What was built since the start and still stands, stops left out.
    std::vector<Thing> builtThings() const;
    /// The thing that a part belongs to (stairs, platforms), or itself.
    Thing wholeOf(Thing thing, bool bulldozer = false) const;
    /// What goes away with a thing: itself first, then its parts; with `all`, also what hangs on it. Tracks next
    /// to it only lose a connection, see demolish().
    std::vector<Thing> partsOf(Thing thing, bool all = false) const;
    /// The stop or platform that a thing is, or Transit::kNone.
    std::uint32_t siteOf(Thing thing) const;
    /// The thing that a stop is.
    Thing thingOf(std::uint32_t site) const;
    /// Takes a thing and its parts away, as the bulldozer of the original
    /// (FUN_100fa330): the tracks and rails next to it lose their connection, or
    /// go as well when no piece fits. Nothing is paid here. Refused while a
    /// line uses a stop that would go.
    bool demolish(Thing thing);
    /// Check a map object before the hover script charges for removal.
    MetroLayout::Plan planDemolition(Thing thing) const;
    /// Places of stops that became others when rails were replaced, since the last call: before and after.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> takeMovedStops() { return std::exchange(movedStops_, {}); }
    /// Marks in the city the ground covered and uncovered by what was built and demolished.
    void settleGround(City& city);
    /// The rails pieces the player laid that are still there.
    std::size_t railPieces() const;
    // Building the metro, as the build menu's metro tools do.
    MetroLayout::Plan planMetro(Vec3 from, Vec3 to, MetroLayout::Kind kind, int level = MetroLayout::kDefaultLevel) const {
        return named(metro_->plan(from, to, kind, level));
    }
    /// A station or the ramp between the tunnel and the ground, centred on a
    /// point. Also a dock ("dock", with its stairs and platform) or a heliport.
    MetroLayout::Plan planStation(const std::string& name, Vec3 centre, int rotation, int level = MetroLayout::kDefaultLevel) const;
    /// The map editor's roads, alleys, railways, bridges and tunnels (sim/Roads.cpp); laid with buildMetro.
    MetroLayout::Plan planRoad(Vec3 from, Vec3 to, const MetroLayout::RoadTool& tool) const { return named(metro_->planRoad(from, to, tool)); }
    const MetroLayout& layout() const { return *metro_; }
    Placement placeOf(const MetroLayout::Piece& piece) const { return metro_->place(piece); }
    /// What a plan costs today: each new item at its price after inflation,
    /// less the items it replaces (hoverinfo.script, onHoverConstruct).
    Money metroPrice(const MetroLayout::Plan& plan) const;
    /// Pays for the plan and builds it.
    bool buildMetro(const MetroLayout::Plan& plan);
    /// Metro items built since the start that are still there.
    std::size_t metroPieces() const;
    /// Items of the map taken away since the start, to hide: replaced tracks, trees.
    const std::vector<std::uint32_t>& removedItems() const { return removedItems_; }
    /// Level crossings (rail-props/double_cross_small.script): while a train
    /// holds one, its gates come down in 1 s and its bell rings; they go up
    /// again in 1 s (FUN_100eb5a0).
    struct LevelCrossing {
        std::uint32_t placement = 0;
        std::uint16_t kind = 0;
        std::size_t rails = 0, road = 0; ///< its numbers in WorldVehicles and Traffic
        bool closed = false;
        float gates = 0; ///< 0 up, 1 down
    };
    /// Items of the map that move, drawn among agents() and not in their place: the level crossings.
    const std::vector<std::uint32_t>& animatedItems() const { return animatedItems_; }
    const std::vector<LevelCrossing>& levelCrossings() const { return levelCrossings_; }
    /// The city as it stands now, for a saved game: what was built and taken
    /// away, stops and their names, lines and their vehicles' history/motion.
    /// Static citizen identities, queues and aboard passengers are retained;
    /// citizen walks and driving trips are retained; idle plans are not yet kept.
    /// The constructor brings its lines back.
    GridMap saveMap() const;
    void setLineActive(std::uint32_t line, bool active) { transit_->setActive(line, active, *traffic_); }
    /// The agent that shows a model at a place, or none when it is not one of kinds().
    std::optional<Agent> pieceAgent(const ObjectDef& def, Vec3 position, float yaw);
    /// The model of a stop, to show it before it is built. No kind: nothing to show.
    /// The $attractiveness of the stop model that a place gets with that look.
    float stopAppeal(std::uint32_t site, std::uint8_t look) const;
    std::optional<Agent> stopAgent(std::uint32_t site, std::uint8_t look) const;

    /// The map's timeline during the game (game.script's onDay, FUN_10105560 in
    /// mode 0): the changes of the days after timelineDay() up to `to`. What is
    /// added is laid as the player's pieces are, without paying; what is removed
    /// goes as with the bulldozer. Ground strokes and flags are left out (*assumed*).
    struct TimelineReport {
        std::size_t added = 0, removed = 0, labelled = 0, missing = 0, skipped = 0, leftOut = 0, strokes = 0, valued = 0;
        std::vector<std::uint32_t> droppedStops; ///< stops of the player that stood on what went
    };
    /// `ground`: the city this simulation runs, whose ground the timeline
    /// shapes as the engine does (the brush, and the ground under what is
    /// built, FUN_100e9730); without it the ground stays as it is.
    TimelineReport applyTimeline(const Timeline& timeline, std::uint32_t to, City* ground = nullptr);
    /// A stop of the player that a change of [from, to] will take away, each
    /// reported once: the engine's zoning conflict (FUN_10105560 in mode 1, which
    /// marks the planned items).
    std::optional<std::uint32_t> timelineConflict(const Timeline& timeline, std::uint32_t from, std::uint32_t to);
    /// The last day of the timeline in the city: the map's own at the start.
    std::uint32_t timelineDay() const { return timelineDay_; }
    /// Whether an item of the map was taken away.
    bool gone(std::uint32_t item) const { return item < itemGone_.size() && itemGone_[item]; }
    /// Where a laid piece stands, markers included, or none once removed.
    std::optional<Placement> laidPlace(Thing thing) const {
        const std::uint32_t i = thing & ~kBuiltThing;
        if (!(thing & kBuiltThing) || i >= metroLaid_.size() || metroLaid_[i].removed || !metroLaid_[i].place.def) return std::nullopt;
        return metroLaid_[i].place;
    }
    /// Labels the timeline gave since the start, by thing, in the order of the things.
    const std::map<Thing, std::string>& timelineLabels() const { return labels_; }
    /// The name of a thing of the map or one built since, as saved with the map (the editor's renaming).
    /// The editor's markers are drawn when built (they are not in the game).
    void showMarkers(bool shown) { showMarkers_ = shown; }
        void setLabel(Thing thing, std::string name) { labels_[thing] = std::move(name); }
    const std::string* label(Thing thing) const {
        const auto it = labels_.find(thing);
        return it == labels_.end() ? nullptr : &it->second;
    }

    std::size_t suggestedDrivers() const { return suggestedDrivers_; }

    float hour() const { return hour_; } ///< 0 to 24
    void setHour(float hour) {
        if (!std::isfinite(hour)) return;
        hour_ = hour - 24 * std::floor(hour / 24);
        if (transit_) transit_->setHour(hour_);
    }

    Surroundings surroundings(Vec3 point, float radius) const;

private:
    /// The k-th place of a stop's queue, and which way people look there.
    std::pair<Vec3, float> queueSpot(std::uint32_t stop, std::size_t k, std::uint32_t citizen) const;
    bool realistic_ = false;
    bool realisticEconomy_ = false;
    void step(float seconds);
    void createTransit(std::uint64_t seed, bool allDoors);
    void createServices(unsigned mask);
    void stepServices(float seconds);
    void stepFires(float seconds);
    /// Sets fire to a building of `fireCandidates_`, with its engines.
    bool ignite(std::uint32_t placement);
    /// The fire engine of the era (the first of game.script's list that runs then).
    std::uint16_t fireEngineModel() const;
    void loadLines();
    void restorePassengers();
    void restoreWalkers();
    void restoreDrivers();
    std::vector<std::string> carUnits(int model) const;
    void restoreNativeDrivers(const std::vector<GridMap::NativeCitizen>& citizens);
    void restoreNativePassengers();
    void restoreNativeWalkers();
    std::optional<VehicleMotion> nativeMotion(const GridMap::NativeVehicle& vehicle, std::uint32_t destination, float halt, RoadNetwork::Way way, std::uint32_t variety, bool recordedDestination = false);
    void restoreNativeLines();
    void restoreNativeWorld();
    bool nativeTrafficRestored_ = false;
    void restoreServices();
    WorldVehicles::Composition worldComposition(const std::vector<std::string>& names);
    void closeMonth();
    /// The rails of the tram termini's crossovers (RoadNetwork::crossovers),
    /// drawn along their lanes: over the slopes behind a dead end as well.
    struct Crossover {
        std::uint32_t lane = 0;
        float signature = 0; ///< of the lane's heights: made again when they change
        std::uint16_t kind = 0;
        Vec3 origin;
    };
    std::vector<Crossover> crossovers_;
    mutable std::deque<ObjectDef> madeDefs_; ///< of the models made here
    /// The way along a stop, `reach` metres each way: metres from its middle
    /// and height over it, at the ends of the lanes' segments.
    std::vector<std::pair<float, float>> stopProfile(const RoadNetwork::StopSite& site, float reach) const;
    /// The stop's model with its base along that way, its posts upright: the kind of each made so far.
    std::uint16_t bentStop(int kind, bool diagonal, const std::vector<std::pair<float, float>>& profile) const;
    mutable std::map<std::pair<int, std::vector<int>>, std::uint16_t> bentStops_;
    /// Stops of a loaded map that its flat models do not show well: drawn as those built in play.
    void settleStops();
    void crossoverAgents();
    void collectAgents();
    float density(float x, float z) const; ///< share of built ground around, 0 to 1

    const City& city_;
    Palettes palettes_;
    mutable std::vector<Kind> kinds_; ///< stopAgent adds the stops bent to a slope
    std::unique_ptr<RoadNetwork> network_;
    WaterReservations waterReservations_;
    std::unique_ptr<WorldVehicles> world_;
    std::unordered_map<const ObjectDef*, std::uint16_t> worldKinds_;
    CitizenRules rules_;
    std::unique_ptr<Traffic> traffic_;
    std::unique_ptr<Citizens> citizens_;
    std::unique_ptr<Pedestrians> pedestrians_;
    std::unique_ptr<Transit> transit_;
    struct ServiceModel { std::uint16_t model; Visit duty; unsigned eras; };
    struct ServiceBase { std::uint32_t placement, segment; Visit duty; };
    struct ServiceCall {
        std::uint32_t car, base, target;
        float age = 0, stopTime = 0;
        bool returning = false;
    };
    std::vector<ServiceModel> serviceModels_;
    std::vector<ServiceBase> serviceBases_;
    std::vector<std::uint32_t> serviceTargets_;
    std::vector<ServiceCall> serviceCalls_;
    Random serviceRandom_{1};
    unsigned serviceEraMask_ = 0;
    float nextServiceCall_ = 0;
    std::vector<LevelCrossing> levelCrossings_;
    std::vector<std::uint32_t> animatedItems_;
    void findLevelCrossings();
    void stepLevelCrossings(float seconds);
    /// The city's boats and those of the lines, each told where the others are.
    void meetBoats(bool reserve = true);
    void saveAccidents(GridMap& map, const std::function<bool(std::uint32_t)>& saveCar,
                       const std::function<std::uint32_t(std::uint32_t)>& itemOf) const;
    /// `cars`: the service cars by saved number; those taken back go into `used`.
    void restoreAccidents(const std::unordered_map<std::uint32_t, std::uint32_t>& cars, const std::vector<std::uint32_t>& placements,
                          std::unordered_set<std::uint32_t>& used);
    void stepAccidents(float seconds);
    /// Sends the services to it; false if none can come.
    bool raiseAlarm(const Traffic::Crash& crash);
    void stepAccident(Accident& accident, float seconds);
    std::vector<Accident> accidents_;
    std::uint32_t nextAccident_ = 1;
    std::vector<Debris> debris_;
    int debrisKind_ = -1; ///< the crash object's
    std::vector<std::pair<std::uint16_t, unsigned>> policeCars_; ///< by era, as fireEngines_
    Random accidentRandom_{1};
    std::vector<Fire> fires_;
    std::vector<std::uint32_t> returningEngines_;
    /// Buildings that may burn: more than 3 cells each way, with homes or jobs (FUN_100c48c0).
    std::vector<std::uint32_t> fireCandidates_;
    /// The fire engines by era, in game.script's order: the engine takes the first of the era.
    std::vector<std::pair<std::uint16_t, unsigned>> fireEngines_;
    const ObjectDef* fireDef_ = nullptr;
    std::uint16_t firefighterKind_ = 0;
    bool fireForced_ = false, firesOn_ = true;
    float fireClock_ = 0;
    std::uint32_t nextFire_ = 1;
    Random fireRandom_{1};
    std::array<int, 2 * kStopLooks * 6> stopKinds_{}; ///< by bus or tram, look, road and diagonal; -1: no model
    std::array<int, 2 * kStopLooks> stopPrices_{}, stopUpkeep_{}; ///< by bus or tram, and look
    std::unordered_map<std::uint32_t, int> platformUpkeep_; ///< metro platforms of the map, by stop: their $maintenanceCost

    std::unique_ptr<RailLayout> rails_;
    std::unordered_map<const ObjectDef*, std::uint16_t> railKinds_;

    struct LaidMetro {
        Placement place;
        std::uint16_t kind = 0;
        bool shown = false;
        std::uint32_t firstLane = 0, laneCount = 0;
        std::uint32_t site = Transit::kNone; ///< of a platform
        bool removed = false;
        std::optional<Timeline::ItemRef> ref; ///< as the timeline added it
    };
    std::unique_ptr<MetroLayout> metro_;
    std::vector<LaidMetro> metroLaid_; ///< by id, without MetroLayout::kLaid
    std::unordered_map<const ObjectDef*, std::uint16_t> metroKinds_;
    mutable std::unordered_map<const ObjectDef*, std::vector<RoadNetwork::TileLane>> metroLanes_;
    std::vector<std::uint32_t> removedItems_;
    std::vector<bool> itemGone_;
    std::uint32_t timelineDay_ = 0;
    std::map<Thing, std::string> labels_;
    bool showMarkers_ = false;
    std::unordered_set<std::uint32_t> conflicts_; ///< stops already reported by timelineConflict
    std::unordered_map<std::uint32_t, std::vector<Thing>> timelineCells_; ///< map items and the timeline's pieces, by cell
    void indexTimeline();
    /// The thing an action of the timeline names, among those still standing.
    std::optional<Thing> timelineFind(const Timeline::ItemRef& ref, bool exact, const std::unordered_set<Thing>* skip = nullptr) const;
    /// The kind that shows a model laid during the game, made if needed.
    std::optional<std::uint16_t> builtKind(const ObjectDef& def);
    std::vector<std::uint32_t> itemPlacement_; ///< index in City::placements by item, kNoItem if none
    void hideItem(std::uint32_t item);
    /// Takes away and adds the pieces of a plan, without paying.
    void build(const MetroLayout::Plan& plan);
    /// Built stops on the lanes of what a plan takes away: the stop, where it is and its way.
    std::vector<std::tuple<std::uint32_t, Vec3, RoadNetwork::Way>> stopsOnRemoved(const MetroLayout::Plan& plan) const;
    /// Does the plan lay a piece of that way where the stop is?
    bool replacedUnder(const MetroLayout::Plan& plan, Vec3 position, RoadNetwork::Way way) const;
    /// Stops that stand on a lane range.
    std::vector<std::uint32_t> stopsOn(std::uint32_t firstLane, std::uint32_t laneCount) const;
    void dropStop(std::uint32_t site);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> movedStops_;
    struct GroundChange {
        Placement place;
        bool covered = false;
    };
    std::vector<GroundChange> groundChanges_;
    const Vfs& vfs_;
    Texts texts_;
    /// A refusal naming an object by its text key ("$building_villa01") gets the English name.
    MetroLayout::Plan named(MetroLayout::Plan plan) const;
    const std::vector<RoadNetwork::TileLane>& metroLanes(const ObjectDef& def) const;
    /// How many lanes of a dock's platform meet a waterway, as the plan places it.
    int waterLinks(const MetroLayout::Plan& plan) const;

    Company company_;
    Vec3 companyColor_{1, 1, 1};
    std::string refusal_;
    bool paying_ = true, scripted_ = false;
    Happened happened_;
    std::unordered_map<std::uint32_t, std::uint32_t> stopItems_; ///< stops of the map, by site
    std::vector<Agent> agents_;
    struct Animal {
        GridMap::NativeWalker state;
        std::uint16_t walk=0, idle=0;
        bool flying=false;
    };
    std::vector<Animal> animals_;
    std::unordered_set<std::uint16_t> waitingAnimations_; ///< walking kinds whose idle clip has been attempted
    void updateAnimals(float seconds);
    std::vector<Firefighter> firefighters_;
    std::vector<VehicleSound> vehicleSounds_;
    std::vector<std::uint32_t> audibleBuildings_;
    std::vector<BuildingSound> buildingSounds_;
    std::vector<SoundEvent> soundEvents_;
    std::vector<ScriptSound> scriptSounds_;
    std::unordered_set<std::uint32_t> belled_; ///< cars that rang coming in to their stop
    double clock_ = 0;                         ///< seconds simulated, for the loops of the vehicles' skeletons
    /// The skeletons' animations of the kinds that have one and none loaded yet.
    void animateKinds();
    /// Door sounds and bells of the step, where the vehicles are now.
    void hearVehicles();
    /// Someone going in or out by a vehicle's door: from the queue to the
    /// door and in, or out of the door (the doors' paths of the model).
    struct DoorWalk {
        std::uint32_t citizen = 0;
        std::uint8_t kind = 0;
        std::vector<Vec3> points;
        float walked = 0, length = 0, speed = 1.4f;
        bool stairs = false; ///< down or up a metro entrance: below the ground on its way
        float delay = 0;     ///< seconds before setting out (out of a train, then up)
    };
    /// The door set a vehicle standing at a stop opens (FUN_101152a0): the
    /// second one if the path it came in by is flagged
    /// GRID_PATH_ALTERNATIVE_STOP, the first one otherwise.
    /// A unit facing against its way has its sides swapped: it opens the other set.
    /// Trams select the side facing the roadside stop in the unit's own coordinates.
    int openSet(const Traffic::Car& car, const Agent& unit, const VehicleAnimation* motion, std::uint32_t stop) const;
    /// The platform beside a metro stop: its middle line, ends inset, on
    /// its floor, and its width across.
    struct Platform { Vec3 start, end, across; };
    std::optional<Platform> platformOf(std::uint32_t site) const;
    mutable std::unordered_map<std::uint32_t, std::optional<Platform>> platforms_;
    mutable std::unordered_map<const ObjectDef*, std::pair<Vec3, Vec3>> meshBounds_;
    /// The stairs of a metro entrance, from the street to their foot, or of
    /// an elevated station, from the street up to the platform: the way
    /// along them from the street.
    struct Stairs { Vec3 position; std::vector<Vec3> points; };
    std::vector<Stairs> stairs_;
    /// The stairs whose entrance stands within `within` metres of `at`, the nearest.
    const Stairs* nearestStairs(Vec3 at, float within) const;
    /// Where the steps of an entrance model start and end, in its own metres (none: unknown).
    std::unordered_map<const ObjectDef*, std::optional<std::pair<Vec3, Vec3>>> stairShapes_;
    std::unordered_map<const ObjectDef*, std::optional<std::pair<Vec3, Vec3>>> flightShapes_;
    std::optional<std::pair<Vec3, Vec3>> stairShape(const ObjectDef& def);
    /// A flight of stairs going up from the street (Tokyo's monorail): its foot and its top, in its own metres.
    std::optional<std::pair<Vec3, Vec3>> flightShape(const ObjectDef& def);
    /// A walk on the stairs of the entrance at `at`, down or up; its seconds, 0 for none.
    float walkStairs(std::uint32_t citizen, std::uint8_t kind, Vec3 at, bool down, float delay = 0);
    std::vector<DoorWalk> doorWalks_;
    std::array<DoorCount, 7> doorCounts_{};
    /// The walks of those who went in or out by a door since the last step.
    void walkDoors();
    /// Where the stations' entrances are, for the walks to the platforms.
    void findEntrances();

    static constexpr std::uint32_t kBlock = 16; ///< cells
    struct Block { float built = 0, industry = 0, harbour = 0, water = 0; };
    std::uint32_t blocksX_ = 0, blocksZ_ = 0;
    std::vector<Block> blocks_;

    std::size_t suggestedDrivers_ = 0;
    float hour_ = 8.5f; ///< the original starts at 8:30
};

} // namespace ocim
