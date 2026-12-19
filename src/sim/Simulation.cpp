// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Simulation.h"

#include "core/Log.h"
#include "core/Text.h"
#include "game/Texts.h"

#include <algorithm>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace ocim {
namespace {

constexpr float kStep = 0.05f;         // seconds
constexpr float kLongestTrip = 1.5f;   // realistic time: hours of the day a trip is seen at most
constexpr float kStanding = 60;        // realistic time: seconds a driver stands before leaving the car
constexpr float kCoarseStep = 0.1f;    // while nobody is watching
constexpr float kGameMinute = 1.0f;    // seconds of play for a minute on the clock

/// The p-a0, p-a1 ... nodes of the parking tiles, in world coordinates.
std::vector<ParkingSpot> parkingSpots(const Vfs& vfs, const City& city) {
    std::vector<ParkingSpot> spots;
    std::unordered_map<const ObjectDef*, std::vector<PathNode>> tiles;
    for (const Placement& p : city.placements) {
        if (!p.def->parking || p.def->generatedDiagonal) continue;
        const auto [it, added] = tiles.try_emplace(p.def);
        if (added) {
            try {
                it->second = ObjectMesh::parse(vfs.read(p.def->meshPath)).nodes;
            } catch (const std::exception& e) {
                log::warning("parking " + p.def->name + ": " + e.what());
            }
        }
        const float c = std::cos(p.yaw), s = std::sin(p.yaw);
        for (const PathNode& a : it->second) {
            if (!a.name.starts_with("p-") || !a.name.ends_with("0")) continue;
            const std::string end = a.name.substr(0, a.name.size() - 1) + "1";
            for (const PathNode& b : it->second) {
                if (b.name != end) continue;
                const Vec3 m = (a.position + b.position) * 0.5f, d = b.position - a.position;
                const float dx = d.x * c + d.z * s, dz = d.z * c - d.x * s;
                spots.push_back({p.position + Vec3{m.x * c + m.z * s, m.y, m.z * c - m.x * s}, std::atan2(-dx, -dz), false});
            }
        }
    }
    return spots;
}

constexpr float kPresimulated = 125; // seconds, as the game does on loading

} // namespace

Simulation::Simulation(const Vfs& vfs, const City& city, const Options& options) : city_(city), palettes_(vfs), vfs_(vfs), texts_(Texts::load(vfs)) {
    const std::uint64_t seed = options.seed;
    const GridMap& map = city.map;
    blocksX_ = (map.width + kBlock - 1) / kBlock;
    blocksZ_ = (map.depth + kBlock - 1) / kBlock;
    blocks_.resize(std::size_t(blocksX_) * blocksZ_);
    const float cells = kBlock * kBlock;
    for (std::uint32_t z = 0; z < map.depth; ++z)
        for (std::uint32_t x = 0; x < map.width; ++x) {
            Block& b = blocks_[std::size_t(z / kBlock) * blocksX_ + x / kBlock];
            b.water += map.cell(x, z).water() ? 1 / cells : 0;
        }
    for (const Placement& p : city.placements) {
        if (p.def->category.empty() && p.def->type != "GRID_ITEM_BUILDING") continue;
        const auto x = static_cast<std::uint32_t>(std::max(0.0f, p.position.x / map.cellSize)) / kBlock;
        const auto z = static_cast<std::uint32_t>(std::max(0.0f, p.position.z / map.cellSize)) / kBlock;
        if (x >= blocksX_ || z >= blocksZ_) continue;
        Block& b = blocks_[std::size_t(z) * blocksX_ + x];
        const float area = static_cast<float>(p.def->width * p.def->length) / cells;
        if (p.def->type == "GRID_ITEM_BUILDING") (p.def->category == "industry" ? b.industry : b.built) += area;
        if (p.def->category.find("harbour") != std::string::npos) b.harbour += area;
    }

    timelineDay_ = city.day;
    itemPlacement_.assign(map.items.size(), kNoItem);
    for (std::uint32_t i = 0; i < city.placements.size(); ++i) itemPlacement_[city.placements[i].item] = i;

    network_ = std::make_unique<RoadNetwork>(RoadNetwork::build(vfs, city));
    world_ = std::make_unique<WorldVehicles>(vfs, city, options.seed * 31 + 5);
    rails_ = std::make_unique<RailLayout>(vfs, city);
    for (const ObjectDef* def : rails_->set().pieces()) {
        railKinds_[def] = static_cast<std::uint16_t>(kinds_.size());
        kinds_.push_back({def, {}});
    }
    // Everything the metro tools can build, with what it brings.
    metro_ = std::make_unique<MetroLayout>(city);
    const auto addMetroKind = [&](const ObjectDef* def) {
        if (def && metroKinds_.try_emplace(def, static_cast<std::uint16_t>(kinds_.size())).second) kinds_.push_back({def, {}});
    };
    // Tokyo's monorail station and passing place are GRID_ITEM_SMALL_TRAM.
    for (const char* type : {"GRID_ITEM_GROUND_METRO", "GRID_ITEM_SUBWAY_METRO", "GRID_ITEM_ELEVATED_METRO", "GRID_ITEM_METRO_STATION", "GRID_ITEM_DOCK", "GRID_ITEM_HELIPORT",
                             "GRID_ITEM_SMALL_TRAM"})
        for (const ObjectDef* def : city.catalog.ofType(type)) {
            if (def->generatedDiagonal || (def->type == "GRID_ITEM_SMALL_TRAM" && !isMonorail(*def))) continue;
            addMetroKind(def);
            for (const ObjectDef::Child& c : def->children)
                if (!c.track) addMetroKind(city.catalog.find(c.name));
        }
    for (const char* name : {"stairs_metrou0a05", "service_metrou0", "stairs_metrou0b", "stairs_metroe0a05", "stairs_metroe0b"})
        addMetroKind(city.catalog.find(name));
    rules_ = CitizenRules::load(vfs);
    const unsigned mask = options.modelMask ? options.modelMask : vehicleEraMask(city.location.year);

    // Models are shared between the kinds of citizens that use them.
    std::vector<Traffic::Model> cars;
    std::vector<Citizens::Choice> choices;
    std::map<std::vector<std::string>, int> known; // -1: cannot be loaded
    std::map<std::string, std::uint16_t> kindOf;
    for (const CitizenRules::Car& c : rules_.cars) {
        if (c.weight <= 0) continue; // all the years: the mask may change
        const Visit duty = visitKind(c.visit); // None: GRID_VISIT_GENERIC, their own car
        if (c.models.empty()) {
            choices.push_back({-1, c.weight, duty, c.citizen, c.eras});
            continue;
        }
        const auto [it, added] = known.try_emplace(c.models, -1);
        if (added) {
            Traffic::Model m;
            for (const std::string& name : c.models) {
                const ObjectDef* def = city.catalog.find(name);
                if (!def) break;
                const auto [kind, isNew] = kindOf.try_emplace(name, static_cast<std::uint16_t>(kinds_.size()));
                if (isNew) kinds_.push_back({def, {}});
                const bool known_size = def->frontOffset > 0 && def->rearOffset > 0;
                m.units.push_back({kind->second, known_size ? def->frontOffset : 2.0f, known_size ? def->rearOffset : 2.0f});
                if (m.units.size() == 1) {
                    m.speed = def->speed;
                    m.acceleration = def->acceleration * map.cellSize; // cells/s^2 in the scripts
                }
            }
            if (m.units.size() == c.models.size()) {
                it->second = static_cast<int>(cars.size());
                cars.push_back(std::move(m));
            }
        }
        if (it->second < 0) continue;
        choices.push_back({it->second, c.weight, duty, c.citizen, c.eras});
    }
    traffic_ = std::make_unique<Traffic>(*network_, std::move(cars), seed);
    if (options.servicesTraffic) {
        serviceRandom_ = Random(seed + 17);
        for (const Citizens::Choice& choice : choices) {
            if (choice.model < 0 || (choice.duty != Visit::Injury && choice.duty != Visit::Fire && choice.duty != Visit::Police)) continue;
            const auto model = static_cast<std::uint16_t>(choice.model);
            const auto existing = std::find_if(serviceModels_.begin(), serviceModels_.end(), [&](const ServiceModel& entry) {
                return entry.model == model && entry.duty == choice.duty;
            });
            if (existing == serviceModels_.end()) serviceModels_.push_back({model, choice.duty, choice.eras});
            else existing->eras |= choice.eras;
        }
    }

    company_ = Company::load(vfs, city.path, seed, city.catalog.location());
    createTransit(seed, options.allDoors);
    loadLines();

    // Citizens: the saved number, or everyone who has a home.
    std::size_t population = static_cast<std::size_t>(std::lround(static_cast<double>(map.citizens) * std::max(1.0f, options.populationScale)));
    if (!population) {
        float homes = 0;
        for (const Placement& p : city.placements)
            for (const std::uint16_t n : p.def->places.homes) homes += n;
        population = static_cast<std::size_t>(homes * rules_.homeMultiplier);
    }
    const auto tint = [this](std::uint16_t model, std::uint32_t id) {
        const ObjectDef* def = kinds_[traffic_->models()[model].units[0].kind].def;
        return def->colorMap.empty() ? Vec3{1, 1, 1} : palettes_.pick(def->colorMap, id, 77);
    };
    citizens_ = std::make_unique<Citizens>(city, rules_, *network_, parkingSpots(vfs, city), std::move(choices), population, tint, seed + 2, mask);
    if (options.servicesTraffic) createServices(mask);
    realistic_ = options.realisticCity;
    suggestedDrivers_ = static_cast<std::size_t>(static_cast<float>(citizens_->owners()) * driverShare(CitizenRules::carMultiplier(population)));
    // A walk of 15 minutes is still a walk: people are seen all the way (RealisticCity.h).
    if (realistic_) citizens_->setWalkShown(kRealisticWalk);
    // Many more drivers: their ways are searched less thoroughly (*assumed* harmless, a few percent longer at most).
    if (realistic_) network_->setRouteGreed(2.0f);

    std::vector<Pedestrians::Model> people;
    std::map<std::string, std::array<std::uint8_t, 4>> names; // model, kinds of citizens in each era
    for (const CitizenRules::Character& c : rules_.characters)
        if (city.catalog.find(c.model))
            for (unsigned e = 0; e < 4; ++e)
                if (c.eras >> e & 1u) names[c.model][e] |= static_cast<std::uint8_t>(1u << c.citizen);
    for (const auto& [name, users] : names) {
        const ObjectDef* def = city.catalog.find(name);
        try {
            Kind kind{def, WalkCycle::load(vfs, def->meshPath)};
            Pedestrians::Model m;
            m.kind = static_cast<std::uint16_t>(kinds_.size());
            m.speed = def->speed;
            m.cycleSeconds = kind.walk->seconds;
            m.frames = static_cast<std::uint16_t>(WalkCycle::kFrames);
            m.citizens = users;
            people.push_back(m);
            kinds_.push_back(std::move(kind));
        } catch (const std::exception& e) {
            log::warning("pedestrian " + name + ": " + e.what());
        }
    }
    Pavements pavements = Pavements::build(city, *network_);
    std::vector<float> cellWeights(pavements.walkable.size());
    float walkable = 0;
    for (std::uint32_t z = 0; z < map.depth; ++z)
        for (std::uint32_t x = 0; x < map.width; ++x) {
            const std::size_t i = std::size_t(z) * map.width + x;
            if (!pavements.walkable[i]) continue;
            cellWeights[i] = density((static_cast<float>(x) + 0.5f) * map.cellSize, (static_cast<float>(z) + 0.5f) * map.cellSize);
            walkable += cellWeights[i];
        }
    pedestrians_ = std::make_unique<Pedestrians>(std::move(pavements), std::move(people), std::move(cellWeights), seed + 1);

    pedestrians_->setModelMask(mask);
    // The saved scenarios show about twice as many people as citizens on the
    // way somewhere. The others stand around attractions; here they stroll.
    if (walkable > 0) pedestrians_->setStrollers(citizens_->count() / 50);
    setDrivers(suggestedDrivers_);
    // The game's presimulate.script turns events off meanwhile: nobody pays.
    if (options.presimulate) {
        paying_ = false;
        for (float t = 0; t < kPresimulated; t += kCoarseStep) step(kCoarseStep);
        paying_ = true;
    }
    collectAgents();
    log::info("simulation: " + std::to_string(network_->lanes().size()) + " lanes, " + std::to_string(static_cast<int>(network_->connectedShare() * 1000) / 10.0).substr(0, 4) +
              "% connected, " + std::to_string(citizens_->count()) + " citizens, " + std::to_string(citizens_->drivers()) + " drivers, " +
              std::to_string(traffic_->cars().size()) + " on the road, " + std::to_string(citizens_->parked()) + " parked, " +
              std::to_string(pedestrians_->people().size()) + " people on foot, year " + std::to_string(city.location.year));
}

namespace {
/// The way a platform's line runs on.
int platformWay(const ObjectDef& def) {
    if (isDockPlatform(def)) return RoadNetwork::Water;
    if (isHeliport(def)) return RoadNetwork::Air;
    return isMonorail(def) ? RoadNetwork::Tram : RoadNetwork::Metro;
}
} // namespace

void Simulation::createTransit(std::uint64_t seed, bool allDoors) {
    const Texts& texts = texts_;
    std::vector<Transit::VehicleType> types;
    for (const PlayerVehicle& v : city_.catalog.playerVehicles()) {
        const ObjectDef* def = city_.catalog.find(v.name);
        // Buses, trams, metro trains, boats and helicopters. The American "trolleys" ($type 7) run on tram lines and rails;
        // Tokyo's monorail trains ($type 6) on tram lines too, as its game.script makes them (type 1), on their own tracks.
        if (!def || ((def->transport < 0 || def->transport > 4) && def->transport != 6 && def->transport != 7) || def->capacity <= 0) continue;
        Traffic::Model model;
        model.speed = def->speed;
        model.acceleration = def->acceleration * city_.map.cellSize;
        Transit::VehicleType type;
        type.name = v.name;
        type.title = texts.find(def->displayName);
        if (type.title.empty()) type.title = v.name;
        type.price = def->price;
        type.speed = def->speed;
        type.transport = def->transport == 6 || def->transport == 7 ? 1 : def->transport;
        type.fuel = def->fuel;
        type.electricity = def->electricity;
        type.reliability = def->reliability;
        type.attractiveness = def->attractiveness;
        const auto add = [&](const ObjectDef* unit) {
            const bool known = unit->frontOffset > 0 && unit->rearOffset > 0;
            model.units.push_back({static_cast<std::uint16_t>(kinds_.size()), known ? unit->frontOffset : 4.0f, known ? unit->rearOffset : 4.0f});
            kinds_.push_back({unit, {}});
            type.capacity += unit->capacity;
            if (allDoors) type.doors += unit->doors;
        };
        if (allDoors) type.doors = 0;
        add(def);
        for (const std::string& trailer : def->trailers)
            if (const ObjectDef* unit = city_.catalog.find(trailer)) add(unit);
        type.doors = std::max(type.doors, 1);
        type.model = traffic_->addModel(std::move(model));
        types.push_back(std::move(type));
    }
    transit_ = std::make_unique<Transit>(*network_, std::move(types), seed);

    constexpr const char* kRoads[] = {"small", "large", "avenue"};
    constexpr const char* kModes[] = {"stop_bus0", "stop_tram0"};
    for (std::size_t mode = 0; mode < 2; ++mode)
        for (std::size_t i = 0; i < kStopLooks * 6; ++i) {
            const std::string name = kModes[mode] + std::to_string(i / 6 + 1) + "_" + kRoads[i / 2 % 3] + (i % 2 ? "b" : "");
            const ObjectDef* def = city_.catalog.find(name);
            const std::size_t at = mode * kStopLooks * 6 + i;
            stopKinds_[at] = def ? static_cast<int>(kinds_.size()) : -1;
            if (def) kinds_.push_back({def, {}});
            if (def && i % 6 == 0) {
                stopPrices_[mode * kStopLooks + i / 6] = def->price;
                stopUpkeep_[mode * kStopLooks + i / 6] = def->maintenance;
            }
        }
}

void Simulation::loadLines() {
    // Stops that the map already shows.
    // A metro line stops at the platforms of a station (GRID_ITEM_STOP), one per track.
    // Boats stop at the platform of a dock, helicopters on a heliport; Tokyo's monorail at the platforms of its station.
    const auto platform = [&](const ObjectDef& def) { return ((isMetroTrack(def) || isMonorail(def)) && def.stop) || isDockPlatform(def) || isHeliport(def); };
    const auto siteOf = [&](const GridMap::Item& item) {
        const std::string& name = city_.map.names[item.name];
        const ObjectDef* def = city_.catalog.find(name);
        if (def && platform(*def)) {
            const int way = platformWay(*def);
            const std::uint32_t site = transit_->nearestSite(placeItem(item, *def, city_.map.cellSize).position, 8, way);
            if (site == Transit::kNone) log::warning("no lane for the platform " + name);
            return site;
        }
        const bool tram = name.starts_with("stop_tram") || name.starts_with("stop_trolley");
        if (!def || (!tram && !name.starts_with("stop_bus"))) return Transit::kNone;
        return transit_->nearestSite(placeItem(item, *def, city_.map.cellSize).position, 2, tram ? RoadNetwork::Tram : RoadNetwork::Road);
    };
    for (const GridMap::Item& item : city_.map.items)
        if (const std::uint32_t site = siteOf(item); site != Transit::kNone) {
            const auto index = static_cast<std::uint32_t>(&item - city_.map.items.data());
            stopItems_[site] = index;
            // The names given to the stops of a saved game.
            if (city_.map.labels.size() == city_.map.items.size()) transit_->setStopName(site, city_.map.labels[index]);
            const std::string& name = city_.map.names[item.name]; // stop_bus02_large, stop_tram02_small
            if (transit_->sites()[site].way >= RoadNetwork::Metro) {
                transit_->buildStop(site, 0, true, city_.catalog.find(name)->attractiveness);
                platformUpkeep_[site] = city_.catalog.find(name)->maintenance;
                continue;
            }
            const std::size_t digit = name.starts_with("stop_trolley") ? 13 : name.starts_with("stop_tram") ? 10 : 9;
            const int look = name.size() > digit ? std::clamp(name[digit] - '1', 0, kStopLooks - 1) : 0;
            transit_->buildStop(site, static_cast<std::uint8_t>(look), true, stopAppeal(site, static_cast<std::uint8_t>(look)));
        }

    for (const GridMap::SavedLine& saved : city_.map.lines) {
        if (saved.type > 4) continue;
        const std::uint32_t id = transit_->createLine(static_cast<int>(saved.type));
        std::size_t lost = 0;
        for (const std::uint32_t item : saved.stops) lost += !transit_->addStop(id, siteOf(city_.map.items[item]));
        if (lost) log::warning(std::to_string(lost) + " stops of a saved line were not found");
        for (const auto& v : saved.vehicles) {
            const auto& types = transit_->types();
            const auto type = std::find_if(types.begin(), types.end(), [&](const auto& t) { return !v.units.empty() && t.name == v.units.front(); });
            if (type == types.end()) log::warning("a saved line uses an unknown vehicle: " + (v.units.empty() ? std::string("none") : v.units.front()));
            else if (transit_->line(id)->stops.size() > 1) {
                // The map keeps the vehicle's attractiveness, which is the model's times its condition.
                const ObjectDef* def = city_.catalog.find(type->name);
                const float condition = def && def->attractiveness > 0 && v.attractiveness > 0 ? std::clamp(v.attractiveness / def->attractiveness, 0.0f, 1.0f) : 1.0f;
                transit_->addVehicle(id, static_cast<std::uint16_t>(type - types.begin()), v.lastStop, condition, v.distance);
            }
        }
        transit_->setActive(id, saved.active, *traffic_);
    }
}

bool Simulation::onSale(std::uint16_t vehicleType) const {
    const int year = company_.date().year;
    for (const PlayerVehicle& v : city_.catalog.playerVehicles())
        if (v.name == transit_->types()[vehicleType].name) return v.from <= year && year <= v.to;
    return false;
}

bool Simulation::stopOnSale(std::uint8_t look, int way) const {
    // game.script: the build menu's dates.
    constexpr int kFrom[2][kStopLooks] = {{0, 1931, 1981}, {0, 1926, 1965}};
    if (way != RoadNetwork::Road && way != RoadNetwork::Tram) return false;
    const auto mode = static_cast<std::size_t>(way);
    return look < kStopLooks && stopKinds_[(mode * kStopLooks + look) * 6u] >= 0 && company_.date().year >= kFrom[mode][look];
}

Money Simulation::stopPrice(std::uint8_t look, int way) const {
    if (way != RoadNetwork::Road && way != RoadNetwork::Tram) return 0;
    return look < kStopLooks ? company_.price(stopPrices_[(way == RoadNetwork::Tram ? kStopLooks : 0) + look]) : 0;
}

Money Simulation::vehiclePrice(std::uint16_t type) const {
    return type < transit_->types().size() ? company_.price(transit_->types()[type].price) : 0;
}

bool Simulation::addStop(std::uint32_t line, std::uint32_t site, std::uint8_t look) {
    refusal_.clear();
    if (!transit_->line(line) || site >= transit_->stops().size()) return false;
    const int way = transit_->sites()[site].way, transport = transit_->line(line)->transport;
    if (way != transport) {
        constexpr const char* kOnly[] = {"Buses stop only on roads.", "Trams stop only on rails.", "Metro trains stop only in metro stations.",
                                         "Boats stop only at docks.", "Helicopters land only on heliports."};
        refusal_ = kOnly[std::clamp(transport, 0, 4)];
        return false;
    }
    if (!transit_->stops()[site].built) {
        if (way >= RoadNetwork::Metro) {
            refusal_ = "Build the station first.";
            return false;
        }
        if (!company_.buy(stopPrice(look, way))) {
            refusal_ = "Not enough money for this stop.";
            return false;
        }
        transit_->buildStop(site, look, false, stopAppeal(site, look));
    }
    const bool added = transit_->addStop(line, site);
    collectAgents();
    return added;
}

void Simulation::removeStop(std::uint32_t line, std::size_t index) {
    const Transit::Line* l = transit_->line(line);
    if (!l || index >= l->stops.size()) return;
    const std::uint32_t stop = l->stops[index];
    transit_->takeStopOff(line, index);
    const std::uint8_t look = transit_->stops()[stop].look;
    // The campaign's demolishCost of -50: half the price comes back.
    // A metro station stays when no line stops there any more.
    const int way = transit_->sites()[stop].way;
    if (way < RoadNetwork::Metro && transit_->removeStop(stop)) company_.sell(stopPrice(look, way) / 2);
    collectAgents();
}

bool Simulation::addVehicle(std::uint32_t line, std::uint16_t type) {
    refusal_.clear();
    const Transit::Line* l = transit_->line(line);
    if (!l || l->stops.size() < 2 || type >= transit_->types().size()) return false;
    if (transit_->types()[type].transport != l->transport) {
        refusal_ = "This vehicle does not run on this line.";
        return false;
    }
    if (!company_.buy(vehiclePrice(type))) {
        refusal_ = "Not enough money for this vehicle.";
        return false;
    }
    return transit_->addVehicle(line, type);
}

bool Simulation::buyToDepot(std::uint16_t type) {
    refusal_.clear();
    if (type >= transit_->types().size()) return false;
    if (transit_->inDepot(transit_->types()[type].transport) >= Transit::kDepotPlaces) {
        refusal_ = "The depot is full.";
        return false;
    }
    if (!company_.buy(vehiclePrice(type))) {
        refusal_ = "Not enough money for this vehicle.";
        return false;
    }
    return transit_->store(type);
}

void Simulation::sellFromDepot(std::size_t index) {
    if (index >= transit_->depot().size()) return;
    const Transit::Vehicle& v = transit_->depot()[index];
    company_.sell(company_.resale(transit_->types()[v.type].price, v.condition));
    transit_->removeFromDepot(index);
}

bool Simulation::park(std::uint32_t line, std::size_t index) {
    refusal_.clear();
    if (transit_->park(line, index, *traffic_)) return true;
    refusal_ = "The depot is full.";
    return false;
}

bool Simulation::dispatch(std::size_t index, std::uint32_t line) {
    refusal_.clear();
    if (transit_->dispatch(index, line)) return true;
    refusal_ = "This vehicle does not run on this line, or the line has fewer than two stops.";
    return false;
}

void Simulation::removeVehicle(std::uint32_t line, std::size_t index) {
    const Transit::Line* l = transit_->line(line);
    if (!l || index >= l->vehicles.size()) return;
    const Transit::Vehicle& v = l->vehicles[index];
    company_.sell(company_.resale(transit_->types()[v.type].price, v.condition));
    transit_->removeVehicle(line, index, *traffic_);
}

Company::Ledger Simulation::runningCosts() const {
    std::vector<Company::InService> vehicles;
    for (const Transit::Line& l : transit_->lines())
        for (const Transit::Vehicle& v : l.vehicles) {
            const Transit::VehicleType& t = transit_->types()[v.type];
            vehicles.push_back({t.price, t.fuel, t.electricity, t.transport});
        }
    std::vector<Company::Owned> stops;
    for (std::size_t i = 0; i < transit_->stops().size(); ++i) {
        const Transit::Stop& s = transit_->stops()[i];
        const int way = transit_->sites()[i].way;
        if (!s.built) continue;
        if (way >= RoadNetwork::Metro) {
            const auto upkeep = platformUpkeep_.find(static_cast<std::uint32_t>(i));
            stops.push_back({upkeep == platformUpkeep_.end() ? 0 : upkeep->second, way});
        } else {
            stops.push_back({stopUpkeep_[(way == RoadNetwork::Tram ? kStopLooks : 0) + std::min<std::size_t>(s.look, kStopLooks - 1)], way});
        }
    }
    return company_.runningCosts(vehicles, stops);
}

void Simulation::closeMonth() {
    const Company::Ledger costs = runningCosts();
    transit_->closeMonth(company_.policy.vehicleCare);
    company_.closeMonth(costs);
}

Money Simulation::fleetValue() const {
    // player.script, updateCompanyValue: the catalogue price, without inflation, at the vehicle's condition.
    Money sum = 0;
    for (const Transit::Line& l : transit_->lines())
        for (const Transit::Vehicle& v : l.vehicles) sum += static_cast<Money>(transit_->types()[v.type].price * v.condition);
    for (const Transit::Vehicle& v : transit_->depot()) sum += static_cast<Money>(transit_->types()[v.type].price * v.condition);
    return sum;
}

bool Simulation::borrow(std::size_t bank, Money amount) {
    refusal_.clear();
    if (company_.borrow(bank, amount, fleetValue())) return true;
    refusal_ = "The bank refuses this loan.";
    return false;
}

bool Simulation::repay(std::size_t loan) {
    refusal_.clear();
    if (company_.repay(loan)) return true;
    refusal_ = "Not enough money to pay this loan back.";
    return false;
}

Money Simulation::railsPrice(const RailLayout::Plan& plan) const {
    Money sum = 0;
    for (const auto& change : plan.changes) {
        sum += company_.price(MetroLayout::price(*change.piece.def));
        const std::uint32_t old = rails_->laidOn(change.tile);
        const std::uint32_t item = rails_->itemOn(change.tile);
        const ObjectDef* replaced = old != RailLayout::kNone ? laid_[old].piece.def : item != RailLayout::kNone ? city_.placements[itemPlacement_[item]].def : nullptr;
        if (replaced) sum -= company_.price(MetroLayout::price(*replaced));
    }
    return sum;
}

std::pair<std::uint32_t, std::uint32_t> Simulation::railLanes(std::uint32_t tile) const {
    if (const std::uint32_t old = rails_->laidOn(tile); old != RailLayout::kNone) return {laid_[old].firstLane, laid_[old].laneCount};
    if (const std::uint32_t item = rails_->itemOn(tile); item != RailLayout::kNone) return network_->itemLanes(item);
    return {0, 0};
}

std::vector<std::uint32_t> Simulation::stopsOn(std::uint32_t firstLane, std::uint32_t laneCount) const {
    std::vector<std::uint32_t> found;
    for (std::uint32_t i = 0; i < transit_->stops().size(); ++i) {
        const std::uint32_t lane = network_->segments()[transit_->sites()[i].segment].lane;
        if (transit_->stops()[i].built && lane >= firstLane && lane < firstLane + laneCount) found.push_back(i);
    }
    return found;
}

bool Simulation::layRails(const RailLayout::Plan& plan) {
    refusal_.clear();
    if (!plan.refusal.empty()) {
        refusal_ = plan.refusal;
        return false;
    }
    for (const auto& change : plan.changes) {
        // Not on a piece where trams cannot stop.
        const auto [first, count] = railLanes(change.tile);
        const auto& lanes = rails_->set().lanes(*change.piece.def);
        const bool stops = std::any_of(lanes.begin(), lanes.end(), [](const auto& l) { return std::any_of(l.stops.begin(), l.stops.end(), [](auto f) { return f != 0; }); });
        if (!stops && !stopsOn(first, count).empty()) {
            refusal_ = "A stop stands on these rails.";
            return false;
        }
    }
    const Money price = scripted_ ? 0 : railsPrice(plan); // the scripts pay themselves
    if (price > 0 && !company_.buy(price)) {
        refusal_ = "Not enough money for these rails.";
        return false;
    }
    if (price < 0) company_.sell(-price);
    build(plan);
    return true;
}

void Simulation::build(const RailLayout::Plan& plan) {
    std::vector<std::pair<std::uint32_t, Vec3>> stops; // on rails that are replaced
    for (const auto& change : plan.changes) {
        const auto [oldFirst, oldCount] = railLanes(change.tile);
        for (const std::uint32_t stop : stopsOn(oldFirst, oldCount)) {
            if (change.piece.def) stops.emplace_back(stop, transit_->sites()[stop].position);
            else dropStop(stop);
        }
        if (oldCount) network_->removeLanes(oldFirst, oldCount);
        if (const std::uint32_t old = rails_->laidOn(change.tile); old != RailLayout::kNone) laid_[old].removed = true;
        else if (const std::uint32_t item = rails_->itemOn(change.tile); item != RailLayout::kNone) hideItem(item);
        if (!change.piece.def) {
            rails_->apply(change, RailLayout::kNone);
            continue;
        }
        const ObjectDef& def = *change.piece.def;
        const auto [first, count] = network_->addObject(def, rails_->set().lanes(def), change.piece.position, change.piece.yaw, city_.map.cellSize);
        laid_.push_back({change.piece, railKinds_.at(&def), first, count, false});
        rails_->apply(change, static_cast<std::uint32_t>(laid_.size() - 1));
    }
    network_->connect();
    traffic_->grow();
    transit_->rerouted();
    for (const auto& [stop, position] : stops) {
        const std::uint32_t now = transit_->nearestSite(position, 2, RoadNetwork::Tram);
        if (now == Transit::kNone || transit_->stops()[now].built) {
            log::warning("a tram stop lost its rails");
            continue;
        }
        transit_->moveStop(stop, now);
        citizens_->moveStop(stop, now);
        if (const auto item = stopItems_.extract(stop)) stopItems_[now] = item.mapped();
        movedStops_.emplace_back(stop, now);
    }
    if (!stops.empty()) transit_->rerouted();
    transit_->leaveRemoved(*traffic_);
    collectAgents();
}

void Simulation::dropStop(std::uint32_t site) {
    if (const auto item = stopItems_.find(site); item != stopItems_.end()) {
        hideItem(item->second);
        stopItems_.erase(item);
    }
    platformUpkeep_.erase(site);
    transit_->removeStop(site, true);
}

void Simulation::hideItem(std::uint32_t item) {
    if (itemGone_.size() < city_.map.items.size()) itemGone_.resize(city_.map.items.size());
    if (item >= itemGone_.size() || itemGone_[item]) return;
    if (const auto place = standing(item); place && place->def->covers && !isTramTrack(*place->def)) groundChanges_.push_back({*place, false});
    itemGone_[item] = true;
    removedItems_.push_back(item);
    if (const std::uint32_t at = itemPlacement_[item]; at != kNoItem) citizens_->removeBuilding(at);
}

void Simulation::settleGround(City& city) {
    for (const GroundChange& c : groundChanges_) city.cover(c.place, c.covered);
    groundChanges_.clear();
}

std::optional<Placement> Simulation::standing(Thing thing) const {
    if (thing == kNothing) return std::nullopt;
    if (thing & kBuiltThing) {
        const std::uint32_t i = thing & ~kBuiltThing;
        return i < metroLaid_.size() && !metroLaid_[i].removed && metroLaid_[i].place.def ? std::optional(metroLaid_[i].place) : std::nullopt;
    }
    if (thing & kRailThing) {
        const std::uint32_t i = thing & ~kRailThing;
        if (i >= laid_.size() || laid_[i].removed) return std::nullopt;
        Placement p;
        p.def = laid_[i].piece.def;
        p.position = laid_[i].piece.position;
        p.yaw = laid_[i].piece.yaw;
        return p;
    }
    if (thing & kStopThing) {
        const std::uint32_t site = thing & ~kStopThing;
        if (site >= transit_->stops().size() || !transit_->stops()[site].built) return std::nullopt;
        const auto a = stopAgent(site, transit_->stops()[site].look);
        if (!a) return std::nullopt;
        Placement p;
        p.def = kinds_[a->kind].def;
        p.position = a->position;
        p.yaw = a->yaw;
        return p;
    }
    if (thing >= itemPlacement_.size() || itemPlacement_[thing] == kNoItem || (thing < itemGone_.size() && itemGone_[thing])) return std::nullopt;
    return city_.placements[itemPlacement_[thing]];
}

std::vector<Simulation::Thing> Simulation::builtThings() const {
    std::vector<Thing> things;
    for (std::uint32_t i = 0; i < metroLaid_.size(); ++i)
        if (!metroLaid_[i].removed && metroLaid_[i].place.def) things.push_back(kBuiltThing | i);
    for (std::uint32_t i = 0; i < laid_.size(); ++i)
        if (!laid_[i].removed) things.push_back(kRailThing | i);
    return things;
}

Simulation::Thing Simulation::wholeOf(Thing thing) const {
    if (thing == kNothing || (!(thing & kBuiltThing) && (thing & (kRailThing | kStopThing)))) return thing;
    return metro_->rootOf(thing);
}

std::vector<Simulation::Thing> Simulation::partsOf(Thing thing, bool every) const {
    thing = wholeOf(thing);
    if (!standing(thing)) return {};
    if (!(thing & kBuiltThing) && (thing & (kRailThing | kStopThing))) return {thing};
    std::vector<Thing> all = metro_->familyOf(thing, every);
    std::erase_if(all, [&](Thing t) { return !standing(t); });
    return all;
}

std::uint32_t Simulation::siteOf(Thing thing) const {
    if (thing == kNothing) return Transit::kNone;
    if (thing & kBuiltThing) {
        const std::uint32_t i = thing & ~kBuiltThing;
        return i < metroLaid_.size() ? metroLaid_[i].site : Transit::kNone;
    }
    if (thing & kStopThing) return thing & ~kStopThing;
    for (const auto& [site, item] : stopItems_)
        if (item == thing) return site;
    return Transit::kNone;
}

Simulation::Thing Simulation::thingOf(std::uint32_t site) const {
    if (const auto it = stopItems_.find(site); it != stopItems_.end()) return it->second;
    for (std::uint32_t i = 0; i < metroLaid_.size(); ++i)
        if (metroLaid_[i].site == site && !metroLaid_[i].removed) return kBuiltThing | i;
    return kStopThing | site;
}

bool Simulation::demolish(Thing thing) {
    refusal_.clear();
    thing = wholeOf(thing);
    const auto place = standing(thing);
    if (!place) {
        refusal_ = "Nothing there.";
        return false;
    }
    const auto serves = [&](std::uint32_t site) { return site != Transit::kNone && transit_->used(site); };
    const char* const kServed = "A line stops there.";
    if (!(thing & kBuiltThing) && (thing & kStopThing)) {
        if (serves(thing & ~kStopThing)) {
            refusal_ = kServed;
            return false;
        }
        dropStop(thing & ~kStopThing);
        collectAgents();
        return true;
    }
    const bool laidRail = !(thing & kBuiltThing) && (thing & kRailThing);
    const std::uint32_t tile = laidRail ? rails_->tileOfLaid(thing & ~kRailThing) : thing & kBuiltThing ? RailLayout::kNone : rails_->tileOfItem(thing);
    if (tile != RailLayout::kNone) {
        const RailLayout::Plan plan = rails_->planRemoval(tile);
        refusal_ = plan.refusal;
        for (const auto& change : plan.changes) {
            const auto [first, count] = railLanes(change.tile);
            for (const std::uint32_t stop : stopsOn(first, count))
                if (!change.piece.def && serves(stop)) refusal_ = kServed;
        }
        if (!refusal_.empty()) return false;
        build(plan);
        return true;
    }
    const MetroLayout::Plan plan = metro_->planRemoval(thing);
    refusal_ = plan.refusal;
    for (const std::uint32_t id : plan.removed)
        if (serves(siteOf(id))) refusal_ = kServed;
    if (!refusal_.empty()) return false;
    build(plan);
    return true;
}

const std::vector<RoadNetwork::TileLane>& Simulation::metroLanes(const ObjectDef& def) const {
    const auto [it, added] = metroLanes_.try_emplace(&def);
    if (added) {
        try {
            const std::string script = stripExtension(def.meshPath) + ".script";
            it->second = RoadNetwork::tileLanes(ObjectMesh::parse(vfs_.read(def.meshPath)).nodes, vfs_.exists(script) ? stripComments(vfs_.readText(script)) : "");
        } catch (const std::exception& e) {
            log::warning("lanes of " + def.name + ": " + e.what());
        }
    }
    return it->second;
}

MetroLayout::Plan Simulation::planStation(const std::string& name, Vec3 centre, int rotation, int level) const {
    const ObjectDef* def = city_.catalog.find(name);
    if (!def) {
        MetroLayout::Plan p;
        p.refusal = "This map has no " + name + ".";
        return p;
    }
    const auto [x, z] = MetroLayout::stationCorner(*def, centre, rotation, city_.map.cellSize);
    if (def->type != "GRID_ITEM_DOCK") return named(metro_->planStation(*def, x, z, rotation, level));
    // A dock goes where the lanes of its platform meet the waterways, which run
    // on a grid of 4 cells (the script asks GRID_ITEM_ALIGN_4): the nearest
    // such place around the cursor.
    MetroLayout::Plan best;
    int bestDistance = 1 << 30;
    for (int radius : {2, 8}) {
        for (int dz = -radius; dz <= radius; ++dz)
        for (int dx = -radius; dx <= radius; ++dx) {
            if (radius == 8 && std::abs(dx) <= 2 && std::abs(dz) <= 2) continue;
            MetroLayout::Plan plan = metro_->planStation(*def, x + dx, z + dz, rotation, level);
            if (waterLinks(plan) < 2 || !plan.refusal.empty()) continue;
            const int d = dx * dx + dz * dz;
            if (d < bestDistance) {
                bestDistance = d;
                best = std::move(plan);
            }
        }
        if (!best.pieces.empty()) break;
    }
    if (best.pieces.empty()) {
        best = metro_->planStation(*def, x, z, rotation, level);
        if (best.refusal.empty()) best.refusal = "No waterway reaches the platform.";
    }
    return named(std::move(best));
}

int Simulation::waterLinks(const MetroLayout::Plan& plan) const {
    int links = 0;
    for (const MetroLayout::Piece& piece : plan.pieces) {
        if (!isDockPlatform(*piece.def)) continue;
        const Placement place = metro_->place(piece);
        const float c = std::cos(place.yaw), s = std::sin(place.yaw);
        const auto at = [&](Vec3 v) { return Vec3{v.x * c + v.z * s, v.y, v.z * c - v.x * s} + place.position; };
        for (const RoadNetwork::TileLane& lane : metroLanes(*piece.def)) {
            if (lane.points.size() < 2) continue;
            links += network_->onWaterway(at(lane.points.front().position)) + network_->onWaterway(at(lane.points.back().position));
        }
    }
    return links;
}

MetroLayout::Plan Simulation::named(MetroLayout::Plan plan) const {
    std::string& why = plan.refusal;
    const std::size_t dollar = why.find('$');
    if (dollar == std::string::npos) return plan;
    std::size_t end = dollar;
    while (end < why.size() && why[end] != '.' && why[end] != ' ') ++end;
    const std::string title = texts_.find(why.substr(dollar, end - dollar));
    if (!title.empty()) why.replace(dollar, end - dollar, title);
    return plan;
}

Money Simulation::metroPrice(const MetroLayout::Plan& plan) const {
    // Each item's price goes through the economy on its own, as in onHoverConstruct.
    Money sum = 0;
    for (const Money p : plan.prices) sum += p < 0 ? -company_.price(-p) : company_.price(p);
    return sum;
}

bool Simulation::buildMetro(const MetroLayout::Plan& plan) {
    refusal_.clear();
    if (!plan.refusal.empty() || plan.pieces.empty()) {
        refusal_ = plan.refusal.empty() ? "Nothing to build." : plan.refusal;
        return false;
    }
    // A stop on a track that gets replaced stays where it is in the original
    // (the platforms are separate items); here the platforms keep their lanes.
    const Money price = scripted_ ? 0 : metroPrice(plan); // the scripts pay themselves
    if (price > 0 && !company_.buy(price)) {
        refusal_ = "Not enough money.";
        return false;
    }
    if (price < 0) company_.sell(-price);
    build(plan);
    return true;
}

void Simulation::build(const MetroLayout::Plan& plan) {
    for (const std::uint32_t id : plan.removed) {
        if (const std::uint32_t site = siteOf(id); site != Transit::kNone) dropStop(site);
        if (id & MetroLayout::kLaid) {
            LaidMetro& m = metroLaid_[id & ~MetroLayout::kLaid];
            if (m.laneCount) network_->removeLanes(m.firstLane, m.laneCount);
            m.removed = true;
            if (m.place.def && m.place.def->covers) groundChanges_.push_back({m.place, false});
        } else {
            const auto [first, count] = network_->itemLanes(id);
            if (count) network_->removeLanes(first, count);
            hideItem(id);
        }
    }
    const std::vector<std::uint32_t> ids = metro_->apply(plan);
    std::vector<std::uint32_t> platforms;
    for (std::size_t i = 0; i < plan.pieces.size(); ++i) {
        const MetroLayout::Piece& piece = plan.pieces[i];
        LaidMetro m;
        m.place = metro_->place(piece);
        // Anything the tools place is drawn, buildings and props of the editor too.
        const auto kind = builtKind(*piece.def);
        m.shown = kind.has_value();
        if (m.shown) m.kind = *kind;
        else if (!piece.def->meshPath.empty() && piece.def->type != "GRID_ITEM_MARKER") log::warning("metro: no model for " + piece.def->name);
        if ((isMetroTrack(*piece.def) || isMonorail(*piece.def) || isDockPlatform(*piece.def) || isHeliport(*piece.def) || isCarRoad(*piece.def) ||
             isTramTrack(*piece.def)) &&
            !piece.def->generatedDiagonal) {
            std::tie(m.firstLane, m.laneCount) = network_->addObject(*piece.def, metroLanes(*piece.def), m.place.position, m.place.yaw, city_.map.cellSize);
            if (piece.def->stop) platforms.push_back(ids[i] & ~MetroLayout::kLaid);
        }
        if (piece.def->covers) groundChanges_.push_back({m.place, true});
        const std::uint32_t index = ids[i] & ~MetroLayout::kLaid;
        if (metroLaid_.size() <= index) metroLaid_.resize(index + 1);
        metroLaid_[index] = m;
    }
    network_->addFlights(city_.map.cellSize);
    network_->connect();
    traffic_->grow();
    transit_->rerouted();
    for (const std::uint32_t index : platforms) {
        const Vec3 position = metroLaid_[index].place.position;
        const ObjectDef* def = metroLaid_[index].place.def;
        const std::uint32_t site = transit_->nearestSite(position, 8, platformWay(*def));
        if (site == Transit::kNone) {
            log::warning("no track for the new platform " + def->name);
            continue;
        }
        transit_->buildStop(site, 0, true, def->attractiveness);
        platformUpkeep_[site] = def->maintenance;
        metroLaid_[index].site = site;
    }
    transit_->leaveRemoved(*traffic_);
    collectAgents();
}

std::optional<std::uint16_t> Simulation::builtKind(const ObjectDef& def) {
    if (const auto it = metroKinds_.find(&def); it != metroKinds_.end()) return it->second;
    if (def.meshPath.empty() || (def.type == "GRID_ITEM_MARKER" && !showMarkers_) || def.type == "GRID_ITEM_SPAWNPOINT" || def.type == "GRID_ITEM_TIMER") return std::nullopt;
    const auto kind = static_cast<std::uint16_t>(kinds_.size());
    metroKinds_.emplace(&def, kind);
    kinds_.push_back({&def, {}});
    return kind;
}

namespace {
constexpr std::uint32_t kPartFlag = 0x2000000;
std::uint32_t cellKey(int x, int z) { return std::uint32_t(static_cast<std::uint16_t>(x)) << 16 | static_cast<std::uint16_t>(z); }
bool sameItem(const Timeline::ItemRef& a, const Timeline::ItemRef& b, bool exact) {
    if (a.name != b.name || a.x != b.x || a.z != b.z || (a.rotation & 3) != (b.rotation & 3)) return false;
    return !exact || (a.height == b.height && (a.flags & kPartFlag) == (b.flags & kPartFlag));
}
} // namespace

void Simulation::indexTimeline() {
    const GridMap& map = city_.map;
    if (itemGone_.size() < map.items.size()) itemGone_.resize(map.items.size());
    if (!timelineCells_.empty()) return;
    for (std::uint32_t i = 0; i < map.items.size(); ++i) timelineCells_[cellKey(map.items[i].x, map.items[i].z)].push_back(i);
}

std::optional<Simulation::Thing> Simulation::timelineFind(const Timeline::ItemRef& ref, bool exact) const {
    const auto it = timelineCells_.find(cellKey(ref.x, ref.z));
    if (it == timelineCells_.end()) return std::nullopt;
    for (const Thing t : it->second) {
        Timeline::ItemRef have;
        if (t & kBuiltThing) {
            const LaidMetro& m = metroLaid_[t & ~kBuiltThing];
            if (m.removed || !m.ref) continue;
            have = *m.ref;
        } else {
            if (t < itemGone_.size() && itemGone_[t]) continue;
            const GridMap::Item& item = city_.map.items[t];
            have = {city_.map.names[item.name], static_cast<std::int16_t>(item.x), item.height, static_cast<std::int16_t>(item.z), item.rotation, item.flags};
        }
        if (sameItem(have, ref, exact)) return t;
    }
    return std::nullopt;
}

Simulation::TimelineReport Simulation::applyTimeline(const Timeline& timeline, std::uint32_t to) {
    TimelineReport report;
    if (to <= timelineDay_) return report;
    const auto actions = timeline.ordered(timelineDay_ + 1, to);
    timelineDay_ = to;
    if (actions.empty()) return report;
    const GridMap& map = city_.map;
    indexTimeline();
    const Timeline::Shapes shapes = timelineShapes(city_.catalog);
    const auto alive = [&](Thing t) {
        if (t & kBuiltThing) return (t & ~kBuiltThing) < metroLaid_.size() && !metroLaid_[t & ~kBuiltThing].removed;
        return t < map.items.size() && !itemGone_[t];
    };
    const auto nameOf = [&](Thing t) -> const std::string& {
        return t & kBuiltThing ? metroLaid_[t & ~kBuiltThing].ref->name : map.names[map.items[t].name];
    };

    // What a day brings is laid at once, as one plan: what goes, then what comes.
    MetroLayout::Plan plan;
    std::vector<Timeline::ItemRef> refs; // by piece of the plan
    std::unordered_set<Thing> going;
    const auto pending = [&](const Timeline::ItemRef& ref, bool exact) -> std::optional<std::uint32_t> {
        for (std::size_t i = refs.size(); i-- > 0;)
            if (sameItem(refs[i], ref, exact)) return static_cast<std::uint32_t>(i);
        return std::nullopt;
    };
    const auto take = [&](Thing t) {
        for (const std::uint32_t id : metro_->familyOf(t, true))
            if (alive(id) && going.insert(id).second) plan.removed.push_back(id);
    };
    const auto flush = [&] {
        if (plan.pieces.empty() && plan.removed.empty()) return;
        // The stops on what goes: the engine warns of a zoning conflict and
        // demolishes them (forcedDemolish, FUN_10105560 in mode 1).
        for (const std::uint32_t id : plan.removed) {
            std::vector<std::uint32_t> sites;
            if (const std::uint32_t site = siteOf(id); site != Transit::kNone) sites.push_back(site);
            const auto [first, count] = id & kBuiltThing ? std::pair{metroLaid_[id & ~kBuiltThing].firstLane, metroLaid_[id & ~kBuiltThing].laneCount}
                                                         : network_->itemLanes(id);
            if (count)
                for (const std::uint32_t site : stopsOn(first, count)) sites.push_back(site);
            for (const std::uint32_t site : sites) {
                if (std::find(report.droppedStops.begin(), report.droppedStops.end(), site) != report.droppedStops.end()) continue;
                if (site < transit_->stops().size() && transit_->stops()[site].built) report.droppedStops.push_back(site);
                if (siteOf(id) != site) dropStop(site);
            }
        }
        for (const MetroLayout::Piece& piece : plan.pieces) builtKind(*piece.def);
        const std::uint32_t first = metro_->nextLaid() & ~MetroLayout::kLaid;
        build(plan);
        for (std::size_t i = 0; i < refs.size(); ++i) {
            metroLaid_[first + i].ref = refs[i];
            timelineCells_[cellKey(refs[i].x, refs[i].z)].push_back(kBuiltThing | static_cast<std::uint32_t>(first + i));
        }
        plan = {};
        refs.clear();
        going.clear();
    };
    // FUN_10105a50: a new road or building takes the place of the trees under it.
    const auto clearTrees = [&](const Timeline::ItemRef& ref) {
        const auto shape = shapes(ref.name);
        if (!shape || (shape->kind != Timeline::Shape::Way && shape->kind != Timeline::Shape::Building)) return;
        const auto cells = [](const Timeline::Shape& s, int rotation) {
            if (s.diagonal) return std::pair{s.width + s.length, s.width + s.length};
            return rotation & 1 ? std::pair{s.length, s.width} : std::pair{s.width, s.length};
        };
        const auto [w, l] = cells(*shape, ref.rotation);
        for (int z = ref.z - 1; z < ref.z + l; ++z)
            for (int x = ref.x - 1; x < ref.x + w; ++x) {
                const auto it = timelineCells_.find(cellKey(x, z));
                if (it == timelineCells_.end()) continue;
                for (const Thing t : it->second) {
                    if (!alive(t) || (t & kBuiltThing && !metroLaid_[t & ~kBuiltThing].ref)) continue;
                    const auto tree = shapes(nameOf(t));
                    if (!tree || tree->kind != Timeline::Shape::Tree) continue;
                    const Timeline::ItemRef other = t & kBuiltThing ? *metroLaid_[t & ~kBuiltThing].ref
                                                                     : Timeline::ItemRef{{}, static_cast<std::int16_t>(map.items[t].x), map.items[t].height,
                                                                                         static_cast<std::int16_t>(map.items[t].z), map.items[t].rotation, 0};
                    if (std::abs(other.height - ref.height) > 256) continue;
                    const auto [tw, tl] = cells(*tree, other.rotation);
                    if (other.x < ref.x + w && ref.x < other.x + tw && other.z < ref.z + l && ref.z < other.z + tl) take(t);
                }
            }
    };

    std::uint32_t day = actions.front().first;
    for (const auto& [when, a] : actions) {
        if (when != day) {
            flush();
            day = when;
        }
        switch (a->type) {
        case Timeline::Add:
        case Timeline::AddChild: {
            const ObjectDef* def = city_.catalog.find(a->item.name);
            if (!def) {
                ++report.skipped;
                break;
            }
            MetroLayout::Piece piece{def, a->item.x, a->item.z, a->item.height, a->item.rotation & 3};
            if (a->parent) {
                if (const auto k = pending(*a->parent, false)) {
                    piece.parent = *k;
                } else if (const auto t = timelineFind(*a->parent, false)) {
                    piece.parentId = *t;
                } else {
                    ++report.missing; // the engine skips it too
                    break;
                }
            }
            clearTrees(a->item);
            plan.pieces.push_back(piece);
            refs.push_back(a->item);
            ++report.added;
            break;
        }
        case Timeline::Remove: {
            if (pending(a->item, false)) flush();
            if (const auto t = timelineFind(a->item, false); t && !going.contains(*t)) {
                take(*t);
                ++report.removed;
            } else {
                ++report.missing;
            }
            break;
        }
        case Timeline::Label8:
        case Timeline::Label16:
            if (pending(a->item, true)) flush();
            if (const auto t = timelineFind(a->item, true)) {
                labels_[*t] = a->label;
                ++report.labelled;
            } else {
                ++report.missing;
            }
            break;
        default:
            ++report.skipped; // ground strokes, water and flags: not during the game here
            break;
        }
    }
    flush();
    return report;
}

std::optional<std::uint32_t> Simulation::timelineConflict(const Timeline& timeline, std::uint32_t from, std::uint32_t to) {
    indexTimeline();
    for (const auto& [day, a] : timeline.ordered(from, to)) {
        if (a->type != Timeline::Remove) continue;
        const auto t = timelineFind(a->item, false);
        if (!t) continue;
        for (const std::uint32_t id : metro_->familyOf(*t, true)) {
            const auto [first, count] = id & kBuiltThing ? std::pair{metroLaid_[id & ~kBuiltThing].firstLane, metroLaid_[id & ~kBuiltThing].laneCount}
                                                         : network_->itemLanes(id);
            if (!count) continue;
            for (const std::uint32_t site : stopsOn(first, count))
                if (!transit_->stops()[site].original && conflicts_.insert(site).second) return site;
        }
    }
    return std::nullopt;
}

std::size_t Simulation::metroPieces() const {
    return static_cast<std::size_t>(std::count_if(metroLaid_.begin(), metroLaid_.end(), [](const LaidMetro& m) { return !m.removed; }));
}

std::size_t Simulation::railPieces() const {
    return static_cast<std::size_t>(std::count_if(laid_.begin(), laid_.end(), [](const LaidRail& r) { return !r.removed; }));
}

float Simulation::stopAppeal(std::uint32_t site, std::uint8_t look) const {
    const RoadNetwork::StopSite& s = transit_->sites()[site];
    if (look >= kStopLooks || s.way >= RoadNetwork::Metro) return 0.7f;
    const int kind = stopKinds_[((s.way == RoadNetwork::Tram ? kStopLooks : 0) + static_cast<std::size_t>(look)) * 6 + static_cast<std::size_t>(s.road) * 2 + s.diagonal];
    return kind < 0 ? 0.7f : kinds_[static_cast<std::size_t>(kind)].def->attractiveness;
}

std::optional<Agent> Simulation::pieceAgent(const ObjectDef& def, Vec3 position, float yaw) const {
    const auto& kinds = railKinds_.contains(&def) ? railKinds_ : metroKinds_;
    const auto it = kinds.find(&def);
    if (it == kinds.end()) return std::nullopt;
    Agent a;
    a.kind = it->second;
    a.position = position;
    a.yaw = yaw;
    return a;
}

std::optional<Agent> Simulation::stopAgent(std::uint32_t site, std::uint8_t look) const {
    const RoadNetwork::StopSite& s = transit_->sites()[site];
    if (look >= kStopLooks || s.way >= RoadNetwork::Metro) return {};
    const int kind = stopKinds_[((s.way == RoadNetwork::Tram ? kStopLooks : 0) + static_cast<std::size_t>(look)) * 6 + static_cast<std::size_t>(s.road) * 2 + s.diagonal];
    if (kind < 0) return {};
    Agent a;
    a.kind = static_cast<std::uint16_t>(kind);
    a.position = s.position;
    a.yaw = s.yaw;
    return a;
}

float Simulation::density(float x, float z) const {
    const float size = kBlock * city_.map.cellSize;
    const int bx = static_cast<int>(x / size), bz = static_cast<int>(z / size);
    float sum = 0;
    for (int j = std::max(0, bz - 1); j <= std::min(bz + 1, static_cast<int>(blocksZ_) - 1); ++j)
        for (int i = std::max(0, bx - 1); i <= std::min(bx + 1, static_cast<int>(blocksX_) - 1); ++i) {
            const Block& b = blocks_[static_cast<std::size_t>(j) * blocksX_ + static_cast<std::size_t>(i)];
            sum += (b.built + b.industry * 0.4f) * (i == bx && j == bz ? 2.0f : 1.0f);
        }
    return std::min(1.0f, sum / 10 * 2.5f);
}

float Simulation::driverShare(float carMultiplier) const {
    if (!realistic_) return carMultiplier;
    // economy.script makes fewer car owners drive as the city grows, to keep
    // the original's streets clear: the realistic city takes that out and
    // keeps only the game's "private cars" setting (80 % normally).
    const float shrink = CitizenRules::carMultiplier(citizens_->count(), 100);
    return std::clamp(shrink > 0 ? carMultiplier / shrink : carMultiplier, 0.0f, 1.0f);
}

void Simulation::setDrivers(std::size_t count) {
    citizens_->setDrivers(count);
    collectAgents();
}

void Simulation::createServices(unsigned mask) {
    serviceEraMask_ = mask;
    nextServiceCall_ = serviceRandom_.range(15, 40);
    for (std::uint32_t i = 0; i < city_.placements.size(); ++i) {
        const Placement& p = city_.placements[i];
        if (p.def->type != "GRID_ITEM_BUILDING") continue;
        const std::uint32_t segment = citizens_->roadAccess(i);
        if (segment == RoadNetwork::kNone) continue;
        serviceTargets_.push_back(i);
        for (Visit duty : {Visit::Injury, Visit::Fire, Visit::Police}) {
            if (p.def->places.visitors(duty) == 0) continue;
            const bool staffed = std::any_of(p.def->places.duties.begin(), p.def->places.duties.end(),
                [&](const Places::Duty& jobs) { return jobs.visit == duty && jobs.jobs > 0; });
            if (staffed) serviceBases_.push_back({i, segment, duty});
        }
    }
}

void Simulation::stepServices(float seconds) {
    if (serviceBases_.empty() || serviceModels_.empty() || serviceTargets_.empty()) return;
    const auto available = [&](std::uint32_t placement) {
        return !gone(city_.placements[placement].item);
    };
    const auto haltAt = [&](std::uint32_t segment) { return network_->segments()[segment].length; };
    std::erase_if(serviceCalls_, [&](ServiceCall& call) {
        const Traffic::Car* car = traffic_->find(call.car);
        if (!car) return true;
        const ServiceBase& base = serviceBases_[call.base];
        call.age += seconds;
        if (!available(base.placement) || call.age > 480 || car->waiting > 120) {
            traffic_->remove(call.car);
            return true;
        }
        if (!car->halted) return false;
        if (call.returning) {
            traffic_->remove(call.car);
            return true;
        }
        call.stopTime -= seconds;
        if (call.stopTime > 0 && available(call.target)) return false;
        traffic_->setEmergency(call.car, false);
        if (traffic_->proceed(call.car, base.segment, haltAt(base.segment))) call.returning = true;
        else {
            traffic_->setEmergency(call.car, true);
            call.stopTime = 5;
        }
        return false;
    });

    nextServiceCall_ -= seconds;
    if (nextServiceCall_ > 0) return;
    nextServiceCall_ = serviceRandom_.range(35, 95);
    if (serviceCalls_.size() >= std::min<std::size_t>(6, serviceBases_.size())) return;
    // Pick an idle service building and a nearby reachable incident site.
    for (int attempt = 0; attempt < 8; ++attempt) {
        const auto baseIndex = serviceRandom_.below(static_cast<std::uint32_t>(serviceBases_.size()));
        const ServiceBase& base = serviceBases_[baseIndex];
        if (!available(base.placement) || std::any_of(serviceCalls_.begin(), serviceCalls_.end(),
            [&](const ServiceCall& call) { return call.base == baseIndex; })) continue;
        std::vector<std::uint16_t> models;
        for (const ServiceModel& model : serviceModels_)
            if (model.duty == base.duty && (model.eras & serviceEraMask_)) models.push_back(model.model);
        if (models.empty()) continue;
        const auto target = serviceTargets_[serviceRandom_.below(static_cast<std::uint32_t>(serviceTargets_.size()))];
        if (!available(target) || target == base.placement) continue;
        const Vec3 delta = city_.placements[target].position - city_.placements[base.placement].position;
        const float distance = std::sqrt(delta.x * delta.x + delta.z * delta.z);
        if (distance < 90 || distance > 1400) continue;
        const std::uint32_t destination = citizens_->roadAccess(target);
        if (destination == base.segment || destination == RoadNetwork::kNone) continue;
        if (network_->route(destination, base.segment).size() < 2 || network_->route(base.segment, destination).size() < 2) continue;
        const auto model = models[serviceRandom_.below(static_cast<std::uint32_t>(models.size()))];
        const std::uint32_t car = traffic_->launch(model, base.segment, haltAt(base.segment), {1, 1, 1}, true);
        if (car == Traffic::kNone) continue;
        if (!traffic_->proceed(car, destination, haltAt(destination))) {
            traffic_->remove(car);
            continue;
        }
        serviceCalls_.push_back({car, baseIndex, target, 0, serviceRandom_.range(12, 32), false});
        return;
    }
    // The station may have been blocked by traffic. Try again soon.
    nextServiceCall_ = serviceRandom_.range(8, 18);
}

void Simulation::step(float seconds) {
    if (!scripted_) {
        std::array<float, 5> tickets{};
        for (std::size_t i = 0; i < tickets.size(); ++i) tickets[i] = static_cast<float>(company_.policy.tickets[i]);
        transit_->setFares(tickets, company_.policy.stopCare);
        citizens_->setPriceMultiplier(1.7f - company_.history(7) * 0.14f); // economy.script
        const float hardship = 3.0f - company_.history(1) * 0.6f;
        citizens_->setJoblessRate(static_cast<int>(1 + hardship * hardship));
    }
    citizens_->step(seconds, *traffic_, *pedestrians_, *transit_);
    transit_->step(seconds, *traffic_);
    if (scripted_) {
        for (const Transit::Boarding& b : transit_->takeBoardings()) happened_.boardings.push_back(b);
        for (const Transit::Breakdown& b : transit_->takeBreakdowns()) {
            const Transit::Line* l = transit_->line(b.line);
            if (l && b.vehicle < l->vehicles.size()) happened_.broken.push_back(l->vehicles[b.vehicle].id);
        }
        for (const Citizens::Ride& r : citizens_->takeRides()) happened_.rides.push_back(r);
    }
    for (const Transit::Boarding& b : transit_->takeBoardings()) {
        if (!paying_ || b.alreadyPaid) continue;
        const Transit::Line* l = transit_->line(b.line);
        if (!l || b.vehicle >= l->vehicles.size()) continue;
        const int transport = transit_->types()[l->vehicles[b.vehicle].type].transport;
        transit_->credit(b, company_.board(static_cast<Citizen>(std::min<std::uint8_t>(b.kind, kCitizenKinds - 1)), transport));
    }
    for (const Transit::Breakdown& b : transit_->takeBreakdowns()) {
        const Transit::Line* l = transit_->line(b.line);
        if (!l || b.vehicle >= l->vehicles.size()) continue;
        const Transit::Vehicle& v = l->vehicles[b.vehicle];
        if (paying_) company_.repair(company_.repairCost(transit_->types()[v.type].price, v.condition));
        transit_->repair(b, company_.repairTime());
    }
    stepServices(seconds);
    world_->step(seconds);
    traffic_->step(seconds);
    pedestrians_->step(seconds, [this](Vec3 p) {
        return traffic_->crossingDanger(p);
    });
}

void Simulation::update(float seconds) {
    setHour(hour_ + seconds / kGameMinute / 60);
    // Realistic time, where a second of play is about a minute of the day: a
    // jam would last hours. A driver standing a minute leaves the car, and a
    // trip seen for an hour and a half of the day ends at once, as the
    // original ends the walks it does not show (OpenCiM's own limits).
    if (citizens_->realisticTime()) {
        const float longest = citizens_->secondsOf(kLongestTrip);
        traffic_->setLimits(kStanding, longest);
        pedestrians_->setLongest(longest);
    } else {
        traffic_->setLimits(150, 1e30f);
        pedestrians_->setLongest(1e30f);
    }
    while (seconds > 1e-5f) {
        const float step = std::min(seconds, kStep);
        this->step(step);
        for (int months = company_.advance(step); months > 0; --months)
            if (!scripted_) closeMonth();
        seconds -= step;
    }
    collectAgents();
}

Simulation::Happened Simulation::takeHappened() { return std::exchange(happened_, {}); }

std::string Simulation::stopModel(std::uint32_t site) const {
    if (const auto it = stopItems_.find(site); it != stopItems_.end()) return city_.map.names[city_.map.items[it->second].name];
    if (const Thing t = thingOf(site); t != kNothing && (t & kBuiltThing)) return metroLaid_[t & ~kBuiltThing].place.def->name;
    return stopModel(site, transit_->stops()[site].look);
}

std::string Simulation::stopModel(std::uint32_t site, std::uint8_t look) const {
    const auto a = stopAgent(site, look);
    return a ? kinds_[a->kind].def->name : std::string();
}

bool Simulation::placeStop(std::uint32_t site, std::uint8_t look, const std::string& name) {
    if (site >= transit_->stops().size() || stopModel(site, look).empty()) return false;
    if (transit_->stops()[site].built) {
        // Another kind of stop takes the place of the one there, which keeps its passengers and name (FUN_100f7520).
        if (transit_->stops()[site].look == look || transit_->sites()[site].way >= RoadNetwork::Metro) return false;
        if (const auto item = stopItems_.find(site); item != stopItems_.end()) {
            hideItem(item->second);
            stopItems_.erase(item);
        }
        transit_->changeLook(site, look, stopAppeal(site, look));
        collectAgents();
        return true;
    }
    transit_->buildStop(site, look, false, stopAppeal(site, look));
    transit_->setStopName(site, name);
    collectAgents();
    return true;
}

std::uint32_t Simulation::stopItem(std::uint32_t site) const {
    const auto it = stopItems_.find(site);
    return it == stopItems_.end() ? kNoItem : it->second;
}

std::string Simulation::personModel(std::uint32_t citizen) const {
    const int kind = pedestrians_->kindOf(citizen, citizens_->info(citizen).kind);
    return kind < 0 ? std::string() : kinds_[static_cast<std::size_t>(kind)].def->name;
}

std::string Simulation::carModel(int model) const {
    const auto& models = traffic_->models();
    if (model < 0 || static_cast<std::size_t>(model) >= models.size()) return {};
    return kinds_[models[static_cast<std::size_t>(model)].units.front().kind].def->name;
}

std::string Simulation::walkerModel(std::uint16_t model) const {
    const auto& models = pedestrians_->models();
    return model < models.size() ? kinds_[models[model].kind].def->name : std::string();
}

std::optional<std::pair<Vec3, float>> Simulation::vehiclePlace(std::uint32_t id) const {
    for (const Traffic::Car& c : traffic_->cars()) {
        if (c.id != id) continue;
        std::vector<Agent> parts;
        traffic_->appendAgents(c, parts);
        if (parts.empty()) return {};
        // Keep the same physical vehicle as the camera's target when a
        // metro changes its driving cab at a terminus.
        const Agent& reference = c.reversed ? parts.back() : parts.front();
        return std::pair{reference.position, reference.yaw};
    }
    return {};
}

std::size_t Simulation::setWorldVehicles(WorldVehicles::Kind kind, const std::vector<std::vector<std::string>>& compositions) {
    std::vector<WorldVehicles::Composition> made;
    for (const auto& names : compositions) {
        WorldVehicles::Composition c;
        for (const std::string& written : names) {
            const bool reversed = written.starts_with("!");
            const ObjectDef* def = city_.catalog.find(reversed ? written.substr(1) : written);
            // Paris has an inland river, not a seaport. Keep the tug/barge
            // compositions supplied by game.script, without its ocean ships.
            const bool seaShip = kind == WorldVehicles::Kind::Boat && city_.location.region == "france" &&
                                 def && def->name.starts_with("cargo-ship-");
            if (!def || seaShip) {
                c.clear();
                break;
            }
            const auto [it, added] = worldKinds_.try_emplace(def, static_cast<std::uint16_t>(kinds_.size()));
            if (added) kinds_.push_back({def, {}});
            WorldVehicles::Unit u;
            u.kind = it->second;
            // Models without bumpers in their script: half their length each way (*assumed*).
            const float half = std::max(1.0f, static_cast<float>(def->length) * city_.map.cellSize / 2);
            u.front = def->frontOffset > 0 ? def->frontOffset : half;
            u.rear = def->rearOffset > 0 ? def->rearOffset : half;
            u.speed = def->speed;
            u.acceleration = def->acceleration;
            u.reversed = reversed;
            c.push_back(u);
        }
        if (!c.empty()) made.push_back(std::move(c));
    }
    const std::size_t kept = made.size();
    world_->setCompositions(kind, std::move(made));
    return kept;
}

void Simulation::collectAgents() {
    agents_.clear();
    for (const auto& c : traffic_->cars()) traffic_->appendAgents(c, agents_);
    world_->appendAgents(agents_);
    citizens_->appendParked(*traffic_, agents_);
    for (const auto& p : pedestrians_->people()) {
        Agent a = pedestrians_->agent(p);
        a.position.y = city_.groundHeight(a.position.x, a.position.z);
        agents_.push_back(a);
    }
    for (const LaidMetro& m : metroLaid_)
        if (!m.removed && m.shown) {
            Agent a;
            a.kind = m.kind;
            a.position = m.place.position;
            a.yaw = m.place.yaw;
            agents_.push_back(a);
        }
    for (const LaidRail& r : laid_)
        if (!r.removed) {
            Agent a;
            a.kind = r.kind;
            a.position = r.piece.position;
            a.yaw = r.piece.yaw;
            agents_.push_back(a);
        }
    for (std::uint32_t i = 0; i < transit_->stops().size(); ++i) {
        const Transit::Stop& stop = transit_->stops()[i];
        if (!stop.built) continue;
        if (!stop.original)
            if (const auto a = stopAgent(i, stop.look)) agents_.push_back(*a);
        for (std::size_t k = 0; k < stop.queue.size(); ++k) {
            const auto [p, yaw] = queueSpot(i, k);
            agents_.push_back(pedestrians_->standing(stop.queue[k].citizen, stop.queue[k].kind, p, yaw));
        }
    }
}

std::pair<Vec3, float> Simulation::queueSpot(std::uint32_t stop, std::size_t k) const {
    // People queue on the kerb behind the shelter, in rows, and look at the road.
    const RoadNetwork::StopSite& site = transit_->sites()[stop];
    const Vec3 front = network_->position(site.segment, site.halt), way = network_->direction(site.segment, site.halt);
    const Vec3 right = normalize(Vec3{-way.z, 0, way.x});
    Vec3 p = front - way * (5.4f + 0.7f * static_cast<float>(k % 8)) + right * (2.2f + 0.8f * static_cast<float>(k / 8 % 4));
    p.y = site.position.y;
    return {p, std::atan2(right.x, right.z)};
}

std::optional<Simulation::Waiting> Simulation::waiting(std::uint32_t citizen) const {
    const auto& stops = transit_->stops();
    for (std::uint32_t i = 0; i < stops.size(); ++i) {
        if (!stops[i].built) continue;
        const auto& queue = stops[i].queue;
        for (std::size_t k = 0; k < queue.size(); ++k)
            if (queue[k].citizen == citizen) return Waiting{queueSpot(i, k).first, queue[k].mood()};
    }
    return std::nullopt;
}

GridMap Simulation::saveMap() const {
    const GridMap& old = city_.map;
    GridMap map;
    map.width = old.width;
    map.depth = old.depth;
    map.cellSize = old.cellSize;
    map.cells = old.cells; // settleGround() keeps them up to date
    map.names = old.names;
    std::unordered_map<std::string, std::uint16_t> nameIndex;
    for (std::size_t i = 0; i < map.names.size(); ++i) nameIndex.emplace(map.names[i], static_cast<std::uint16_t>(i));
    const auto named = [&](const std::string& n) {
        const auto [it, added] = nameIndex.emplace(n, static_cast<std::uint16_t>(map.names.size()));
        if (added) map.names.push_back(n);
        return it->second;
    };
    const bool labelled = old.labels.size() == old.items.size();
    const auto add = [&](GridMap::Item item, std::string label) {
        map.items.push_back(item);
        map.labels.push_back(std::move(label));
        return static_cast<std::uint32_t>(map.items.size() - 1);
    };

    // What the map had and still stands.
    std::vector<std::uint32_t> kept(old.items.size(), kNoItem);
    for (std::size_t i = 0; i < old.items.size(); ++i) {
        if (i < itemGone_.size() && itemGone_[i]) continue;
        GridMap::Item item = old.items[i];
        if (item.parent) {
            const std::uint32_t parent = kept[item.parent - 1];
            item.parent = parent == kNoItem ? 0 : parent + 1;
        }
        const auto given = labels_.find(static_cast<Thing>(i)); // the timeline's, since the start
        kept[i] = add(item, given != labels_.end() ? given->second : labelled ? old.labels[i] : std::string());
    }

    // Rails belong to the road under them, as in the original's saved games.
    std::vector<std::uint32_t> roadAt;
    const auto roadUnder = [&](Vec3 p) -> std::uint32_t {
        if (roadAt.empty()) {
            roadAt.assign(std::size_t(map.width) * map.depth, kNoItem);
            for (std::size_t i = 0; i < old.items.size(); ++i) {
                if (kept[i] == kNoItem) continue;
                const ObjectDef* def = city_.catalog.find(old.names[old.items[i].name]);
                if (!def || !def->type.ends_with("_ROAD") || def->generatedDiagonal) continue;
                const GridMap::Item& it = old.items[i];
                const int w = it.rotation & 1 ? def->length : def->width, l = it.rotation & 1 ? def->width : def->length;
                for (int z = it.z; z < it.z + l && z < static_cast<int>(map.depth); ++z)
                    for (int x = it.x; x < it.x + w && x < static_cast<int>(map.width); ++x) roadAt[std::size_t(z) * map.width + static_cast<std::size_t>(x)] = kept[i];
            }
        }
        const auto x = static_cast<std::uint32_t>(std::clamp(p.x / map.cellSize, 0.0f, static_cast<float>(map.width - 1)));
        const auto z = static_cast<std::uint32_t>(std::clamp(p.z / map.cellSize, 0.0f, static_cast<float>(map.depth - 1)));
        return roadAt[std::size_t(z) * map.width + x];
    };
    for (const LaidRail& r : laid_) {
        if (r.removed || !r.piece.def) continue;
        Placement place;
        place.def = r.piece.def;
        place.position = r.piece.position;
        place.yaw = r.piece.yaw;
        GridMap::Item item = itemOf(place, map.cellSize);
        item.name = named(r.piece.def->name);
        if (const std::uint32_t road = roadUnder(r.piece.position); road != kNoItem) item.parent = road + 1;
        add(item, {});
    }

    // The metro, docks and heliports built since, with the pieces they came with.
    std::unordered_map<std::uint32_t, std::uint32_t> laidItem; // by id, without kLaid
    std::unordered_map<std::uint32_t, std::uint32_t> siteItem; // stops and platforms, by site
    for (std::uint32_t k = 0; k < metroLaid_.size(); ++k) {
        const LaidMetro& m = metroLaid_[k];
        if (m.removed || !m.place.def) continue;
        GridMap::Item item = itemOf(m.place, map.cellSize);
        if (m.ref) { // as the timeline gave it
            item.x = static_cast<std::uint16_t>(m.ref->x);
            item.z = static_cast<std::uint16_t>(m.ref->z);
            item.height = m.ref->height;
            item.rotation = static_cast<std::uint8_t>(m.ref->rotation & 3);
            item.flags = m.ref->flags;
        }
        item.name = named(m.place.def->name);
        const std::uint32_t parent = metro_->parentOf(k | MetroLayout::kLaid);
        if (parent != MetroLayout::kNone) {
            const auto p = parent & MetroLayout::kLaid ? laidItem.find(parent & ~MetroLayout::kLaid) : laidItem.end();
            const std::uint32_t at = p != laidItem.end() ? p->second : parent & MetroLayout::kLaid || parent >= kept.size() ? kNoItem : kept[parent];
            if (at != kNoItem) {
                item.parent = at + 1;
                if (!m.ref) item.flags |= GridMap::Item::kPart;
            }
        }
        const auto given = labels_.find(kBuiltThing | k);
        laidItem[k] = add(item, given != labels_.end() ? given->second : std::string());
        if (m.site != Transit::kNone) siteItem[m.site] = laidItem[k];
    }

    // Stops: those of the map keep their item, the others get one. Their names go in the labels.
    for (const auto& [site, item] : stopItems_)
        if (item < kept.size() && kept[item] != kNoItem) siteItem[site] = kept[item];
    const auto& stops = transit_->stops();
    for (std::uint32_t site = 0; site < stops.size(); ++site) {
        const Transit::Stop& s = stops[site];
        if (!s.built) continue;
        if (!s.original) {
            const ObjectDef* def = city_.catalog.find(stopModel(site));
            const auto agent = stopAgent(site, s.look);
            if (!def || !agent) continue;
            Placement place;
            place.def = def;
            place.position = agent->position;
            place.yaw = agent->yaw;
            GridMap::Item item = itemOf(place, map.cellSize);
            item.name = named(def->name);
            siteItem[site] = add(item, {});
        }
        if (const auto it = siteItem.find(site); it != siteItem.end()) map.labels[it->second] = s.name;
    }

    for (const Transit::Line& l : transit_->lines()) {
        GridMap::SavedLine saved;
        saved.type = static_cast<std::uint32_t>(l.transport);
        saved.active = l.active;
        saved.ticket = l.ticket.value_or(0);
        for (const std::uint32_t stop : l.stops) {
            const auto it = siteItem.find(stop);
            if (it != siteItem.end()) saved.stops.push_back(it->second);
            else log::warning("save: a stop of a line has no object to keep it");
        }
        for (const Transit::Vehicle& v : l.vehicles) {
            GridMap::SavedLine::Vehicle out;
            const Transit::VehicleType& type = transit_->types()[v.type];
            out.units.push_back(type.name);
            if (const ObjectDef* def = city_.catalog.find(type.name))
                out.units.insert(out.units.end(), def->trailers.begin(), def->trailers.end());
            const auto at = std::find(l.stops.begin(), l.stops.end(), v.stop);
            out.lastStop = at == l.stops.end() ? 0 : static_cast<std::uint32_t>(at - l.stops.begin());
            out.attractiveness = type.attractiveness * v.condition;
            out.distance = static_cast<float>(v.metres);
            saved.vehicles.push_back(std::move(out));
        }
        map.lines.push_back(std::move(saved));
    }
    return map;
}

Surroundings Simulation::surroundings(Vec3 point, float radius) const {
    const float size = kBlock * city_.map.cellSize;
    Block sum;
    float n = 0;
    for (std::uint32_t z = 0; z < blocksZ_; ++z)
        for (std::uint32_t x = 0; x < blocksX_; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) * size - point.x, dz = (static_cast<float>(z) + 0.5f) * size - point.z;
            if (dx * dx + dz * dz > radius * radius) continue;
            const Block& b = blocks_[std::size_t(z) * blocksX_ + x];
            sum.built += b.built;
            sum.industry += b.industry;
            sum.harbour += b.harbour;
            sum.water += b.water;
            ++n;
        }
    if (n == 0) return Surroundings::Countryside;
    if (sum.harbour / n > 0.02f) return Surroundings::Harbour;
    if (sum.water / n > 0.5f) return Surroundings::Water;
    if (sum.industry > sum.built && sum.industry / n > 0.04f) return Surroundings::Industry;
    return sum.built / n > 0.05f ? Surroundings::Suburb : Surroundings::Countryside;
}

} // namespace ocim
