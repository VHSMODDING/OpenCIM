// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/City.h"
#include "game/CitizenRules.h"
#include "game/Palettes.h"
#include "game/Texts.h"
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

#include <array>
#include <map>
#include <memory>
#include <optional>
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
        /// Homes of the realistic city over the original's: the number of
        /// citizens a map saved grows as much.
        float populationScale = 1;
    };
    Simulation(const Vfs& vfs, const City& city) : Simulation(vfs, city, Options{1, 0, true}) {}
    Simulation(const Vfs& vfs, const City& city, const Options& options);

    /// Advances the world. Long intervals are cut into short steps.
    void update(float seconds);
    /// Number of citizens who drive. Only some are on the road at a time.
    void setDrivers(std::size_t count);
    /// Share of the car owners who drive for economy.script's carMultiplier.
    float driverShare(float carMultiplier) const;
    static constexpr float kRealisticWalk = 800; ///< metres walked in view, realistic city

    const std::vector<Kind>& kinds() const { return kinds_; }
    /// Moving objects, as of the last update.
    const std::vector<Agent>& agents() const { return agents_; }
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
    /// Off while the game fills the streets: tickets and repairs cost nothing.
    void setPaying(bool on) { paying_ = on; }
    void resetTrips() { citizens_->resetTrips(); }

    // The game's own scripts keep the accounts (the original's interface):
    // they set the prices, wear and repairs, and are told what happens.
    void setScripted(bool on) { scripted_ = on; }
    struct Happened {
        std::vector<Transit::Boarding> boardings;
        std::vector<std::uint32_t> broken; ///< vehicles, by Transit::Vehicle::id
        std::vector<Citizens::Ride> rides;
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
    /// Tram rails along the roads between two points, as the build menu's
    /// "track" tool lays them. Pays for each new piece.
    RailLayout::Plan planRails(Vec3 from, Vec3 to) const { return rails_->plan(from, to); }
    const RailLayout& rails() const { return *rails_; }
    bool layRails(Vec3 from, Vec3 to) { return layRails(rails_->plan(from, to)); }
    /// Pays for the pieces and lays them. Stops on rails that get replaced go on on the new ones.
    bool layRails(const RailLayout::Plan& plan);

    /// Something that stands in the city, for the tools: an item of the map by
    /// its index in GridMap::items, or a number with one of these bits.
    using Thing = std::uint32_t;
    static constexpr Thing kBuiltThing = MetroLayout::kLaid; ///< a piece of buildMetro
    static constexpr Thing kRailThing = 0x40000000;          ///< a piece of layRails
    static constexpr Thing kStopThing = 0x20000000;          ///< a stop built since, by its place in the network
    static constexpr Thing kNothing = 0xFFFFFFFF;
    /// Its model and where it stands, or none when it is gone.
    std::optional<Placement> standing(Thing thing) const;
    /// What was built since the start and still stands, stops left out.
    std::vector<Thing> builtThings() const;
    /// The thing that a part belongs to (stairs, platforms), or itself.
    Thing wholeOf(Thing thing) const;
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
    /// Places of stops that became others when rails were replaced, since the last call: before and after.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> takeMovedStops() { return std::exchange(movedStops_, {}); }
    /// Marks in the city the ground covered and uncovered by what was built and demolished.
    void settleGround(City& city);
    /// 20.00 a piece in game.script, before inflation. That it is per piece is assumed.
    /// What rails cost today, as hoverinfo.script's onHoverConstruct: each new
    /// piece at the price of its class, less the price of the rails it replaces.
    /// The road stays: it is still under the rails in the saved games.
    Money railsPrice(const RailLayout::Plan& plan) const;
    /// The pieces the player laid that are still there.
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
    /// The city as it stands now, for a saved game: what was built and taken
    /// away, the stops and their names, the lines and their vehicles. The people
    /// and the traffic are not kept (assumed acceptable: the city fills again).
    /// The constructor brings its lines back.
    GridMap saveMap() const;
    void setLineActive(std::uint32_t line, bool active) { transit_->setActive(line, active, *traffic_); }
    /// The agent that shows a model at a place, or none when it is not one of kinds().
    std::optional<Agent> pieceAgent(const ObjectDef& def, Vec3 position, float yaw) const;
    /// The model of a stop, to show it before it is built. No kind: nothing to show.
    /// The $attractiveness of the stop model that a place gets with that look.
    float stopAppeal(std::uint32_t site, std::uint8_t look) const;
    std::optional<Agent> stopAgent(std::uint32_t site, std::uint8_t look) const;

    /// The map's timeline during the game (game.script's onDay, FUN_10105560 in
    /// mode 0): the changes of the days after timelineDay() up to `to`. What is
    /// added is laid as the player's pieces are, without paying; what is removed
    /// goes as with the bulldozer. Ground strokes and flags are left out (*assumed*).
    struct TimelineReport {
        std::size_t added = 0, removed = 0, labelled = 0, missing = 0, skipped = 0;
        std::vector<std::uint32_t> droppedStops; ///< stops of the player that stood on what went
    };
    TimelineReport applyTimeline(const Timeline& timeline, std::uint32_t to);
    /// A stop of the player that a removal of [from, to] will take away, each
    /// reported once: the engine's zoning conflict (FUN_10105560 in mode 1, which
    /// marks the planned items). Only removals are looked at (*assumed*).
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
    void setHour(float hour) { hour_ = hour - 24 * std::floor(hour / 24); }

    Surroundings surroundings(Vec3 point, float radius) const;

private:
    /// The k-th place of a stop's queue, and which way people look there.
    std::pair<Vec3, float> queueSpot(std::uint32_t stop, std::size_t k) const;
    bool realistic_ = false;
    void step(float seconds);
    void createTransit(std::uint64_t seed, bool allDoors);
    void createServices(unsigned mask);
    void stepServices(float seconds);
    void loadLines();
    void closeMonth();
    void collectAgents();
    float density(float x, float z) const; ///< share of built ground around, 0 to 1

    const City& city_;
    Palettes palettes_;
    std::vector<Kind> kinds_;
    std::unique_ptr<RoadNetwork> network_;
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
    std::array<int, 2 * kStopLooks * 6> stopKinds_{}; ///< by bus or tram, look, road and diagonal; -1: no model
    std::array<int, 2 * kStopLooks> stopPrices_{}, stopUpkeep_{}; ///< by bus or tram, and look
    std::unordered_map<std::uint32_t, int> platformUpkeep_; ///< metro platforms of the map, by stop: their $maintenanceCost

    struct LaidRail {
        RailPiece piece;
        std::uint16_t kind = 0;
        std::uint32_t firstLane = 0, laneCount = 0;
        bool removed = false;
    };
    std::unique_ptr<RailLayout> rails_;
    std::vector<LaidRail> laid_;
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
    std::optional<Thing> timelineFind(const Timeline::ItemRef& ref, bool exact) const;
    /// The kind that shows a model laid during the game, made if needed.
    std::optional<std::uint16_t> builtKind(const ObjectDef& def);
    std::vector<std::uint32_t> itemPlacement_; ///< index in City::placements by item, kNoItem if none
    void hideItem(std::uint32_t item);
    /// Takes away and adds the pieces of a plan, without paying.
    void build(const MetroLayout::Plan& plan);
    void build(const RailLayout::Plan& plan);
    /// Stops that stand on a lane range.
    std::vector<std::uint32_t> stopsOn(std::uint32_t firstLane, std::uint32_t laneCount) const;
    std::pair<std::uint32_t, std::uint32_t> railLanes(std::uint32_t tile) const;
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
    std::string refusal_;
    bool paying_ = true, scripted_ = false;
    Happened happened_;
    std::unordered_map<std::uint32_t, std::uint32_t> stopItems_; ///< stops of the map, by site
    std::vector<Agent> agents_;

    static constexpr std::uint32_t kBlock = 16; ///< cells
    struct Block { float built = 0, industry = 0, harbour = 0, water = 0; };
    std::uint32_t blocksX_ = 0, blocksZ_ = 0;
    std::vector<Block> blocks_;

    std::size_t suggestedDrivers_ = 0;
    float hour_ = 8.5f; ///< the original starts at 8:30
};

} // namespace ocim
