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

#include <array>
#include <memory>
#include <optional>
#include <unordered_map>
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
    };
    Simulation(const Vfs& vfs, const City& city) : Simulation(vfs, city, Options{1, 0, true}) {}
    Simulation(const Vfs& vfs, const City& city, const Options& options);

    /// Advances the world. Long intervals are cut into short steps.
    void update(float seconds);
    /// Number of citizens who drive. Only some are on the road at a time.
    void setDrivers(std::size_t count);

    const std::vector<Kind>& kinds() const { return kinds_; }
    /// Moving objects, as of the last update.
    const std::vector<Agent>& agents() const { return agents_; }
    const RoadNetwork& network() const { return *network_; }
    const Traffic& traffic() const { return *traffic_; }
    const Citizens& citizens() const { return *citizens_; }
    void setModelMask(unsigned mask) {
        citizens_->setModelMask(mask);
        pedestrians_->setModelMask(mask);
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
    std::string carModel(int model) const;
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
    bool layRails(Vec3 from, Vec3 to);
    /// 20.00 a piece in game.script, before inflation. That it is per piece is assumed.
    /// What rails cost today, as hoverinfo.script's onHoverConstruct: each new
    /// piece at the price of its class, less the price of the piece it replaces
    /// (the road, or rails laid before). Below 0 the company gets money back.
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
    /// What a plan costs today: each new item at its price after inflation,
    /// less the items it replaces (hoverinfo.script, onHoverConstruct).
    Money metroPrice(const MetroLayout::Plan& plan) const;
    /// Pays for the plan and builds it.
    bool buildMetro(const MetroLayout::Plan& plan);
    /// Metro items built since the start that are still there.
    std::size_t metroPieces() const;
    /// Items of the map taken away since the start, to hide: replaced tracks, trees.
    const std::vector<std::uint32_t>& removedItems() const { return removedItems_; }
    void setLineActive(std::uint32_t line, bool active) { transit_->setActive(line, active, *traffic_); }
    /// The model of a stop, to show it before it is built. No kind: nothing to show.
    /// The $attractiveness of the stop model that a place gets with that look.
    float stopAppeal(std::uint32_t site, std::uint8_t look) const;
    std::optional<Agent> stopAgent(std::uint32_t site, std::uint8_t look) const;

    std::size_t suggestedDrivers() const { return suggestedDrivers_; }

    float hour() const { return hour_; } ///< 0 to 24
    void setHour(float hour) { hour_ = hour - 24 * std::floor(hour / 24); }

    Surroundings surroundings(Vec3 point, float radius) const;

private:
    void step(float seconds);
    void createTransit(std::uint64_t seed);
    void loadLines();
    void closeMonth();
    void collectAgents();
    float density(float x, float z) const; ///< share of built ground around, 0 to 1

    const City& city_;
    Palettes palettes_;
    std::vector<Kind> kinds_;
    std::unique_ptr<RoadNetwork> network_;
    CitizenRules rules_;
    std::unique_ptr<Traffic> traffic_;
    std::unique_ptr<Citizens> citizens_;
    std::unique_ptr<Pedestrians> pedestrians_;
    std::unique_ptr<Transit> transit_;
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
        bool removed = false;
    };
    std::unique_ptr<MetroLayout> metro_;
    std::vector<LaidMetro> metroLaid_; ///< by id, without MetroLayout::kLaid
    std::unordered_map<const ObjectDef*, std::uint16_t> metroKinds_;
    mutable std::unordered_map<const ObjectDef*, std::vector<RoadNetwork::TileLane>> metroLanes_;
    std::vector<std::uint32_t> removedItems_;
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
