// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Simulation.h"

#include "core/Log.h"
#include "core/Text.h"
#include "game/Texts.h"
#include "sim/MapPicture.h"

#include <algorithm>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace ocim {
namespace {

constexpr float kStep = 0.05f;         // seconds
constexpr float kLongestTrip = 1.5f;   // realistic time: hours of the day a car trip is seen at most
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
        kinds_.push_back({def, {}, true});
    }
    // Everything the metro tools can build, with what it brings.
    metro_ = std::make_unique<MetroLayout>(city);
    const auto addMetroKind = [&](const ObjectDef* def) {
        if (def && metroKinds_.try_emplace(def, static_cast<std::uint16_t>(kinds_.size())).second) kinds_.push_back({def, {}, true});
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
                m.units.push_back({kind->second, known_size ? def->frontOffset : 2.0f, known_size ? def->rearOffset : 2.0f,
                                   known_size ? def->frontAnchor : 0.0f, known_size ? def->rearAnchor : 0.0f});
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
    // Fires (FUN_100c48c0): the fire-medium object of environment.script, the
    // engines of game.script's GRID_VISIT_EMERGENCY_FIRE cars and the
    // buildings big enough, with homes or jobs.
    serviceEraMask_ = mask;
    fireRandom_ = Random(seed + 23);
    fireDef_ = city.catalog.find("fire-medium");
    for (const Citizens::Choice& choice : choices)
        if (choice.model >= 0 && choice.duty == Visit::Fire) fireEngines_.push_back({static_cast<std::uint16_t>(choice.model), choice.eras});
    for (std::uint32_t i = 0; i < city.placements.size(); ++i) {
        const Placement& p = city.placements[i];
        if (p.def->type != "GRID_ITEM_BUILDING") continue;
        const mappicture::Footprint f = mappicture::footprint(p, map.cellSize);
        if (f.width <= 3 || f.length <= 3) continue;
        const Places& places = p.def->places;
        const auto some = [](const auto& counts) { return std::any_of(counts.begin(), counts.end(), [](auto n) { return n > 0; }); };
        if (some(places.homes) || some(places.works)) fireCandidates_.push_back(i);
    }
    log::info("simulation: " + std::to_string(fireCandidates_.size()) + " buildings may catch fire, about " +
              std::to_string(static_cast<int>(static_cast<double>(fireCandidates_.size()) * kFireChance * 3600 + 0.5)) + " fires an hour of play");

    company_ = Company::load(vfs, city.path, seed, city.catalog.location());
    createTransit(seed, options.allDoors);
    transit_->setRealisticWear(options.realisticWear);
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
    findEntrances();
    setDrivers(suggestedDrivers_);
    // The game's presimulate.script turns events off meanwhile: nobody pays.
    if (options.presimulate) {
        paying_ = false;
        for (float t = 0; t < kPresimulated; t += kCoarseStep) step(kCoarseStep);
        paying_ = true;
    }
    animateKinds();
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
        const auto add = [&](const ObjectDef* unit, bool turned) {
            const bool known = unit->frontOffset > 0 && unit->rearOffset > 0;
            model.units.push_back({static_cast<std::uint16_t>(kinds_.size()), known ? unit->frontOffset : 4.0f, known ? unit->rearOffset : 4.0f,
                                   known ? unit->frontAnchor : 0.0f, known ? unit->rearAnchor : 0.0f, turned});
            kinds_.push_back({unit, {}});
            type.capacity += unit->capacity;
            if (allDoors) type.doors += unit->doors;
        };
        if (allDoors) type.doors = 0;
        add(def, false);
        for (std::size_t t = 0; t < def->trailers.size(); ++t)
            if (const ObjectDef* unit = city_.catalog.find(def->trailers[t])) add(unit, t < def->trailerTurned.size() && def->trailerTurned[t]);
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
            if (def) kinds_.push_back({def, {}, true});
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
        transit_->setServiceHours(id, saved.serviceStart, saved.serviceEnd);
        transit_->setActive(id, saved.active, *traffic_);
    }
}

bool Simulation::onSale(std::uint16_t vehicleType) const {
    if (vehicleType >= transit_->types().size()) return false;
    const CivilDate date = company_.date();
    for (const PlayerVehicle& v : city_.catalog.playerVehicles())
        if (v.name == transit_->types()[vehicleType].name) {
            const auto today = std::tuple{date.year, date.month, date.day};
            return std::tuple{v.from, v.fromMonth, v.fromDay} <= today && today < std::tuple{v.to, v.toMonth, v.toDay};
        }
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

std::vector<std::uint32_t> Simulation::stopsOn(std::uint32_t firstLane, std::uint32_t laneCount) const {
    std::vector<std::uint32_t> found;
    for (std::uint32_t i = 0; i < transit_->stops().size(); ++i) {
        const std::uint32_t lane = network_->segments()[transit_->sites()[i].segment].lane;
        if (transit_->stops()[i].built && lane >= firstLane && lane < firstLane + laneCount) found.push_back(i);
    }
    return found;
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
    return things;
}

Simulation::Thing Simulation::wholeOf(Thing thing) const {
    if (thing == kNothing || (!(thing & kBuiltThing) && (thing & kStopThing))) return thing;
    return metro_->rootOf(thing);
}

std::vector<Simulation::Thing> Simulation::partsOf(Thing thing, bool every) const {
    thing = wholeOf(thing);
    if (!standing(thing)) return {};
    if (!(thing & kBuiltThing) && (thing & kStopThing)) return {thing};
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
    const MetroLayout::Plan plan = metro_->planRemoval(thing);
    refusal_ = plan.refusal;
    for (const std::uint32_t id : plan.removed)
        if (serves(siteOf(id))) refusal_ = kServed;
    // A stop of a line on rails or a road that goes without another piece in its place.
    for (const auto& [stop, position, way] : stopsOnRemoved(plan))
        if (transit_->used(stop) && !replacedUnder(plan, position, way)) refusal_ = kServed;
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

MetroLayout::Plan Simulation::planRails(Vec3 from, Vec3 to) const {
    MetroLayout::RoadTool tool;
    tool.road = MetroLayout::Road::Tram;
    return named(metro_->planRoad(from, to, tool));
}

std::uint32_t Simulation::stopSiteAt(Vec3 at, int way) const {
    const float cs = city_.map.cellSize;
    const std::uint32_t id = metro_->stopWayAt(static_cast<int>(std::floor(at.x / cs)), static_cast<int>(std::floor(at.z / cs)), way == RoadNetwork::Tram);
    const auto cells = id == MetroLayout::kNone ? std::nullopt : metro_->cellsOf(id);
    if (!cells) return Transit::kNone;
    const auto [x, z, w, l] = *cells;
    // The places of that piece; the nearest is on the half under the pointer.
    std::uint32_t best = Transit::kNone;
    float nearest = 1e30f;
    const auto& sites = transit_->sites();
    for (std::uint32_t i = 0; i < sites.size(); ++i) {
        const auto& site = sites[i];
        if (site.way != way || site.removed) continue;
        const float sx = site.position.x / cs, sz = site.position.z / cs;
        if (sx < static_cast<float>(x) - 0.5f || sz < static_cast<float>(z) - 0.5f || sx > static_cast<float>(x + w) + 0.5f || sz > static_cast<float>(z + l) + 0.5f) continue;
        const float d = std::hypot(site.position.x - at.x, site.position.z - at.z);
        if (d < nearest) {
            nearest = d;
            best = i;
        }
    }
    return best;
}

MetroLayout::Plan Simulation::planStation(const std::string& name, Vec3 centre, int rotation, int level) const {
    const ObjectDef* def = city_.catalog.find(name);
    if (!def) {
        MetroLayout::Plan p;
        p.refusal = "This map has no " + name + ".";
        return p;
    }
    const auto [x, z] = MetroLayout::stationCorner(*def, centre, rotation, city_.map.cellSize);
    // FUN_100f7030: the place tool puts a dock where the pointer is, its corner
    // snapped to the 4-cell grid of the waterways (GRID_ITEM_ALIGN_4), and
    // nowhere else.
    MetroLayout::Plan plan = metro_->planStation(*def, x, z, rotation, level);
    // A dock that meets no waterway would never see a boat (*assumed* refusal).
    if (def->type == "GRID_ITEM_DOCK" && plan.refusal.empty() && waterLinks(plan) < 2) plan.refusal = "No waterway reaches the platform.";
    return named(std::move(plan));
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

std::vector<std::tuple<std::uint32_t, Vec3, RoadNetwork::Way>> Simulation::stopsOnRemoved(const MetroLayout::Plan& plan) const {
    std::vector<std::tuple<std::uint32_t, Vec3, RoadNetwork::Way>> found;
    for (const std::uint32_t id : plan.removed) {
        std::pair<std::uint32_t, std::uint32_t> lanes{0, 0};
        if (id & MetroLayout::kLaid) {
            const std::uint32_t i = id & ~MetroLayout::kLaid;
            if (i < metroLaid_.size() && !metroLaid_[i].removed) lanes = {metroLaid_[i].firstLane, metroLaid_[i].laneCount};
        } else {
            lanes = network_->itemLanes(id);
        }
        const std::uint32_t own = siteOf(id); // a platform's own stop goes with it
        for (const std::uint32_t stop : stopsOn(lanes.first, lanes.second))
            if (stop != own) found.emplace_back(stop, transit_->sites()[stop].position, transit_->sites()[stop].way);
    }
    return found;
}

bool Simulation::replacedUnder(const MetroLayout::Plan& plan, Vec3 position, RoadNetwork::Way way) const {
    // A new piece of the same way within a few metres: the stop moves onto it.
    for (const MetroLayout::Piece& piece : plan.pieces) {
        const bool fits = way == RoadNetwork::Tram ? isTramTrack(*piece.def) : isCarRoad(*piece.def) || isMetroTrack(*piece.def) || isMonorail(*piece.def);
        if (!fits) continue;
        const Placement place = metro_->place(piece);
        const float reach = static_cast<float>(std::max(piece.def->width, piece.def->length)) * city_.map.cellSize;
        if (std::hypot(place.position.x - position.x, place.position.z - position.z) < reach) return true;
    }
    return false;
}

void Simulation::build(const MetroLayout::Plan& plan) {
    // Stops on rails or roads that are replaced move onto the new pieces, as
    // with layRails; those left without any go.
    const auto kept = stopsOnRemoved(plan);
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
    bool moved = false;
    for (const auto& [stop, position, way] : kept) {
        const std::uint32_t now = transit_->nearestSite(position, 2, way);
        if (now == Transit::kNone || now == stop || transit_->stops()[now].built) {
            if (now != stop) dropStop(stop);
            continue;
        }
        transit_->moveStop(stop, now);
        citizens_->moveStop(stop, now);
        if (const auto item = stopItems_.extract(stop)) stopItems_[now] = item.mapped();
        if (const auto up = platformUpkeep_.extract(stop)) platformUpkeep_[now] = up.mapped();
        movedStops_.emplace_back(stop, now);
        moved = true;
    }
    if (moved) transit_->rerouted();
    transit_->leaveRemoved(*traffic_);
    findEntrances();
    collectAgents();
}

std::optional<std::uint16_t> Simulation::builtKind(const ObjectDef& def) {
    if (const auto it = metroKinds_.find(&def); it != metroKinds_.end()) return it->second;
    if (def.meshPath.empty() || (def.type == "GRID_ITEM_MARKER" && !showMarkers_) || def.type == "GRID_ITEM_SPAWNPOINT" || def.type == "GRID_ITEM_TIMER") return std::nullopt;
    const auto kind = static_cast<std::uint16_t>(kinds_.size());
    metroKinds_.emplace(&def, kind);
    kinds_.push_back({&def, {}, true});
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
    return static_cast<std::size_t>(std::count_if(metroLaid_.begin(), metroLaid_.end(), [](const LaidMetro& m) { return !m.removed && m.place.def && isTramTrack(*m.place.def); }));
}

float Simulation::stopAppeal(std::uint32_t site, std::uint8_t look) const {
    const RoadNetwork::StopSite& s = transit_->sites()[site];
    if (look >= kStopLooks || s.way >= RoadNetwork::Metro) return 0.7f;
    const int kind = stopKinds_[((s.way == RoadNetwork::Tram ? kStopLooks : 0) + static_cast<std::size_t>(look)) * 6 + static_cast<std::size_t>(s.road) * 2 + s.diagonal];
    return kind < 0 ? 0.7f : kinds_[static_cast<std::size_t>(kind)].def->attractiveness;
}

std::optional<Agent> Simulation::pieceAgent(const ObjectDef& def, Vec3 position, float yaw) {
    // Roads and the editor's objects get their model the first time they are shown,
    // so that what a tool plans is drawn before anything of its kind was built.
    const auto rail = railKinds_.find(&def);
    const auto kind = rail != railKinds_.end() ? std::optional<std::uint16_t>(rail->second) : builtKind(def);
    if (!kind) return std::nullopt;
    Agent a;
    a.kind = *kind;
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

void Simulation::stepFires(float seconds) {
    // Engines back at their station leave the streets.
    std::erase_if(returningEngines_, [&](std::uint32_t id) {
        const Traffic::Car* car = traffic_->find(id);
        if (car && !car->halted && car->age < 900 && car->waiting < 120) return false;
        if (car) traffic_->remove(id);
        return true;
    });
    // The fires that are over, and their engines.
    std::erase_if(fires_, [&](Fire& fire) {
        fire.left -= seconds;
        fire.age += seconds;
        if (fire.dispatched) {
            // The engines still in the station set out one after the other.
            if (!fire.waiting.empty()) {
                const auto [segment, halt] = fire.waiting.front();
                const std::uint32_t car = traffic_->launch(fireEngineModel(), fire.station, network_->segments()[fire.station].length, {1, 1, 1}, true);
                if (car != Traffic::kNone) {
                    fire.waiting.erase(fire.waiting.begin());
                    if (traffic_->proceed(car, segment, halt)) fire.engines.push_back(car);
                    else traffic_->remove(car);
                }
            }
            std::erase_if(fire.engines, [&](std::uint32_t id) { return !traffic_->find(id); });
            if (fire.fighting < 0 && std::any_of(fire.engines.begin(), fire.engines.end(), [&](std::uint32_t id) {
                    const Traffic::Car* car = traffic_->find(id);
                    return car && car->halted;
                }))
                fire.fighting = 0;
            if (fire.fighting >= 0) fire.fighting += seconds;
            // Out when it has burnt its time and the engines have worked long
            // enough, or burnt out when they cannot come.
            const bool out = fire.left <= 0 && fire.fighting >= kFightSeconds;
            if (!out && fire.age < kLongestFire && (!fire.engines.empty() || !fire.waiting.empty() || fire.fighting >= 0)) return false;
            if (!out && fire.left > 0) return false;
            for (const std::uint32_t id : fire.engines) {
                const Traffic::Car* car = traffic_->find(id);
                if (!car) continue;
                if (car->halted) {
                    traffic_->setEmergency(id, false);
                    if (traffic_->proceed(id, fire.station, network_->segments()[fire.station].length)) {
                        returningEngines_.push_back(id);
                        continue;
                    }
                }
                traffic_->remove(id); // stuck on its way, or no way back
            }
            fire.engines.clear();
            if (scripted_) happened_.firesEnded.push_back(fire);
            return true;
        }
        if (fire.left > 0) return false;
        for (const std::uint32_t car : fire.engines) traffic_->remove(car);
        if (scripted_) happened_.firesEnded.push_back(fire);
        return true;
    });
    // The engine looks at every cell of the grid once a second (the number
    // of cells times the elapsed time each frame) and draws a number for it:
    // its first suitable building burns on 0, the next on 1... So each
    // building has one chance in 2^20 a second. Not in the editor, nor while
    // events are off; not either without a fire engine for the era.
    fireClock_ += seconds;
    const auto engine = std::find_if(fireEngines_.begin(), fireEngines_.end(),
        [&](const auto& e) { return (e.second & serviceEraMask_) != 0; });
    const bool possible = firesOn_ && !showMarkers_ && fireDef_ && engine != fireEngines_.end() && !fireCandidates_.empty();
    for (; fireClock_ >= 1; fireClock_ -= 1) {
        if (!possible) continue;
        const bool forced = std::exchange(fireForced_, false);
        if (!forced && fireRandom_.unit() >= static_cast<double>(fireCandidates_.size()) * kFireChance) continue;
        for (int attempt = 0; attempt < 8; ++attempt)
            if (ignite(fireCandidates_[fireRandom_.below(static_cast<std::uint32_t>(fireCandidates_.size()))])) break;
    }
}

std::uint16_t Simulation::fireEngineModel() const {
    const auto engine = std::find_if(fireEngines_.begin(), fireEngines_.end(),
        [&](const auto& e) { return (e.second & serviceEraMask_) != 0; });
    return engine == fireEngines_.end() ? fireEngines_.front().first : engine->first;
}

bool Simulation::ignite(std::uint32_t placement) {
    const Placement& p = city_.placements[placement];
    if (gone(p.item)) return false;
    for (const Fire& f : fires_)
        if (f.placement == placement) return false;
    const auto engine = std::find_if(fireEngines_.begin(), fireEngines_.end(),
        [&](const auto& e) { return (e.second & serviceEraMask_) != 0; });
    if (engine == fireEngines_.end()) return false;
    // The fire, 6 cells square: somewhere on the building when it is wider
    // than that, else on its corner, one cell out.
    const float cell = city_.map.cellSize;
    const mappicture::Footprint f = mappicture::footprint(p, cell);
    const int x = f.width > 6 ? f.x + static_cast<int>(fireRandom_.below(static_cast<std::uint32_t>(f.width - 6))) : f.x - 1;
    const int z = f.length > 6 ? f.z + static_cast<int>(fireRandom_.below(static_cast<std::uint32_t>(f.length - 6))) : f.z - 1;
    Fire fire;
    fire.id = nextFire_++;
    fire.placement = placement;
    fire.position = {(static_cast<float>(x) + 3) * cell, p.position.y, (static_cast<float>(z) + 3) * cell};
    fire.left = kFireSeconds;
    // Three draws among the road ways nearest to the fire (FUN_100e21e0:
    // those within 1.5 times the nearest squared distance, heights counting
    // 16 times), each kept if no engine stands within 3 cells already.
    // OpenCiM's: the engine stands along the lane, as a car does, where the
    // original turns it a random quarter.
    struct Spot { std::uint32_t segment; Vec3 middle; float d2; };
    std::vector<Spot> spots;
    const auto& segments = network_->segments();
    const auto& lanes = network_->lanes();
    float nearest = 200.0f * 200.0f;
    for (std::uint32_t i = 0; i < segments.size(); ++i) {
        const RoadNetwork::Segment& s = segments[i];
        if (s.way != RoadNetwork::Road || s.length < 8 || ((s.flags | s.endFlags) & RoadNetwork::kPathExternal)) continue;
        const RoadNetwork::Lane& lane = lanes[s.lane];
        if (lane.intersection || lane.laneChange || lane.removed) continue;
        const Vec3 middle = (s.from + s.to) * 0.5f;
        const Vec3 d = middle - fire.position;
        const float d2 = d.x * d.x + 16 * d.y * d.y + d.z * d.z;
        if (d2 > nearest * 1.5f) continue;
        nearest = std::min(nearest, d2);
        spots.push_back({i, middle, d2});
    }
    std::erase_if(spots, [&](const Spot& s) { return s.d2 > nearest * 1.5f; });
    std::vector<Vec3> placed;
    // Services traffic (OpenCiM's): the engines come from the nearest staffed
    // fire station that has a way to the fire, one after the other.
    std::optional<std::uint32_t> station;
    if (!spots.empty()) {
        float best = 1e30f;
        for (const ServiceBase& base : serviceBases_) {
            if (base.duty != Visit::Fire || gone(city_.placements[base.placement].item)) continue;
            const Vec3 d = city_.placements[base.placement].position - fire.position;
            const float d2 = d.x * d.x + d.z * d.z;
            if (d2 < best && network_->route(base.segment, spots.front().segment).size() >= 2) {
                best = d2;
                station = base.segment;
            }
        }
    }
    for (int n = 0; n < 3 && !spots.empty(); ++n) {
        const Spot& s = spots[fireRandom_.below(static_cast<std::uint32_t>(spots.size()))];
        const bool close = std::any_of(placed.begin(), placed.end(), [&](Vec3 o) {
            return std::abs(o.x - s.middle.x) < 3 * cell && std::abs(o.z - s.middle.z) < 3 * cell;
        });
        if (close) continue;
        const float length = segments[s.segment].length;
        if (station) {
            fire.waiting.push_back({s.segment, std::min(length, length * 0.5f + 4.0f)});
            placed.push_back(s.middle);
            continue;
        }
        const std::uint32_t car = traffic_->launch(engine->first, s.segment, std::min(length, length * 0.5f + 4.0f), {1, 1, 1}, true);
        if (car == Traffic::kNone) continue;
        fire.engines.push_back(car);
        placed.push_back(s.middle);
    }
    if (station) {
        fire.dispatched = true;
        fire.station = *station;
    }
    if (scripted_) happened_.firesStarted.push_back(fire);
    fires_.push_back(std::move(fire));
    return true;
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
    for (const Citizens::Descent& d : citizens_->takeDescents()) walkStairs(d.citizen, d.kind, d.at, true);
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
    for (DoorWalk& w : doorWalks_) {
        const float go = std::max(0.0f, seconds - w.delay);
        w.delay = std::max(0.0f, w.delay - seconds);
        w.walked += w.speed * go;
    }
    std::erase_if(doorWalks_, [](const DoorWalk& w) { return w.walked >= w.length; });
    walkDoors();
    stepServices(seconds);
    stepFires(seconds);
    world_->step(seconds);
    traffic_->step(seconds);
    pedestrians_->step(seconds, [this](Vec3 p) {
        return traffic_->crossingDanger(p);
    });
    // The ways looked for beside the step are taken before anything changes.
    traffic_->takeDetours();
    citizens_->finishLeaving(*traffic_, *pedestrians_, *transit_);
}

void Simulation::update(float seconds) {
    setHour(hour_ + seconds / kGameMinute / 60);
    // Realistic time, where a second of play is about a minute of the day: a
    // jam would last hours. Limit car trips and standing time, but let
    // visible pedestrians finish their paths: a deadline made them disappear
    // in the middle of the street, especially on the realistic city's walks.
    if (citizens_->realisticTime()) {
        const float longest = citizens_->secondsOf(kLongestTrip);
        traffic_->setLimits(kStanding, longest);
    } else {
        traffic_->setLimits(150, 1e30f);
    }
    clock_ += static_cast<double>(seconds);
    while (seconds > 1e-5f) {
        const float step = std::min(seconds, kStep);
        this->step(step);
        for (int months = company_.advance(step); months > 0; --months)
            if (!scripted_) closeMonth();
        seconds -= step;
    }
    collectAgents();
    hearVehicles();
}

void Simulation::animateKinds() {
    std::unordered_map<const ObjectDef*, std::shared_ptr<const VehicleAnimation>> loaded;
    for (const Kind& k : kinds_)
        if (k.motion) loaded.emplace(k.def, k.motion);
    for (Kind& k : kinds_) {
        if (k.motion || k.fixed || k.walk || !k.def || k.def->skeleton.empty()) continue;
        auto [it, added] = loaded.try_emplace(k.def);
        if (added)
            if (auto a = VehicleAnimation::load(vfs_, *k.def)) it->second = std::make_shared<const VehicleAnimation>(std::move(*a));
        k.motion = it->second;
    }
}

void Simulation::hearVehicles() {
    std::unordered_map<std::uint32_t, const VehicleSound*> byCar;
    for (const VehicleSound& v : vehicleSounds_)
        if (!(v.id & 0x80000000u)) byCar.emplace(v.id, &v);
    for (const Transit::DoorEvent& e : transit_->takeDoorEvents())
        if (const auto it = byCar.find(e.car); it != byCar.end())
            soundEvents_.push_back({e.closing ? SoundEvent::Kind::DoorClose : SoundEvent::Kind::DoorOpen, it->second->def, it->second->position});
    // The bell rings as a vehicle comes in to its stop: the engine rings it
    // 8 path nodes before (FUN_101152a0), taken here as 8 cells.
    const float bellAt = 8 * city_.map.cellSize;
    std::unordered_set<std::uint32_t> coming;
    for (const Transit::Line& l : transit_->lines())
        for (const Transit::Vehicle& v : l.vehicles) {
            if (v.car == Transit::kNone) continue;
            if (v.standing) {
                belled_.erase(v.car);
                continue;
            }
            const Traffic::Car* car = traffic_->find(v.car);
            const auto it = byCar.find(v.car);
            if (!car || it == byCar.end() || !it->second->def->bellSound.any() || car->planned < car->route.size() || car->path.empty()) continue;
            float left = car->halt - car->s;
            for (std::size_t i = car->at; i + 1 < car->path.size(); ++i) left += network_->segments()[car->path[i]].length;
            if (left < bellAt && belled_.insert(v.car).second) soundEvents_.push_back({SoundEvent::Kind::Bell, it->second->def, it->second->position});
        }
    // Keep only the last few seconds of a long pause.
    if (soundEvents_.size() > 256) soundEvents_.erase(soundEvents_.begin(), soundEvents_.end() - 256);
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
            if (!def) {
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
            u.frontAnchor = def->frontAnchor;
            u.rearAnchor = def->rearAnchor;
            u.height = def->height;
            c.push_back(u);
        }
        if (!c.empty()) made.push_back(std::move(c));
    }
    const std::size_t kept = made.size();
    world_->setCompositions(kind, std::move(made));
    animateKinds();
    return kept;
}

void Simulation::collectAgents() {
    agents_.clear();
    vehicleSounds_.clear();
    // Doors of the line vehicles standing at a stop, by car.
    struct Standing { Transit::Doors doors; std::uint32_t stop; };
    std::unordered_map<std::uint32_t, Standing> standing;
    std::unordered_set<std::uint32_t> lineCars;
    for (const Transit::Line& l : transit_->lines())
        for (const Transit::Vehicle& v : l.vehicles) {
            if (v.car == Transit::kNone) continue;
            lineCars.insert(v.car);
            if (const auto d = Transit::doors(v)) standing.emplace(v.car, Standing{*d, v.stop});
        }
    const auto sound = [&](std::uint32_t id, std::size_t first, float speed, float load, float waiting) {
        if (first >= agents_.size()) return;
        const ObjectDef* def = kinds_[agents_[first].kind].def;
        if (!def) return;
        Vec3 middle;
        for (std::size_t i = first; i < agents_.size(); ++i) middle = middle + agents_[i].position;
        middle = middle * (1.0f / static_cast<float>(agents_.size() - first));
        const bool tunnel = middle.y < city_.groundHeight(middle.x, middle.z) - 3; // the engine reads its lane's tunnel flag
        vehicleSounds_.push_back({id, def, middle, speed, load, waiting, tunnel});
    };
    for (const auto& c : traffic_->cars()) {
        const std::size_t first = agents_.size();
        traffic_->appendAgents(c, agents_);
        if (first < agents_.size() && lineCars.contains(c.id) && kinds_[agents_[first].kind].def &&
            kinds_[agents_[first].kind].def->transport == 3)
            agents_[first].wake = std::clamp((c.speed - 0.1f) / 2.0f, 0.0f, 1.0f);
        const auto it = standing.find(c.id);
        for (std::size_t i = first; i < agents_.size(); ++i) {
            Agent& a = agents_[i];
            a.speed = c.speed;
            a.effectId = c.id * 257u + static_cast<std::uint32_t>(i - first) + 1u;
            if (lineCars.contains(c.id)) a.tint = companyColor_, a.companyPaint = true;
            const VehicleAnimation* motion = kinds_[a.kind].motion.get();
            if (!motion) continue;
            if (motion->loopFrames) {
                if (c.speed > 0.1f) a.frame = motion->loopFrame(static_cast<float>(clock_));
                continue;
            }
            if (it == standing.end()) continue;
            const int set = openSet(c, a, motion);
            a.frame = VehicleAnimation::doorFrame(set, it->second.doors.closing, it->second.doors.fraction);
        }
        sound(c.id, first, c.speed, c.load, lineCars.count(c.id) && c.halted ? 0 : c.waiting);
    }
    {
        const std::size_t before = agents_.size();
        world_->appendAgents(agents_);
        // The city's vehicles, unit by unit in the same order.
        std::size_t at = before;
        for (const WorldVehicles::Vehicle& v : world_->vehicles()) {
            const std::size_t first = at;
            at += v.units.size();
            if (at > agents_.size()) break;
            if (first < at && v.kind == WorldVehicles::Kind::Boat)
                agents_[first].wake = std::clamp((v.speed - 0.1f) / 2.0f, 0.0f, 1.0f);
            for (std::size_t i = first; i < at; ++i)
                if (const VehicleAnimation* motion = kinds_[agents_[i].kind].motion.get(); motion && motion->loopFrames && v.speed > 0.1f)
                    agents_[i].frame = motion->loopFrame(static_cast<float>(clock_));
            const ObjectDef* def = kinds_[agents_[first].kind].def;
            if (!def) continue;
            Vec3 middle;
            for (std::size_t i = first; i < at; ++i) middle = middle + agents_[i].position;
            middle = middle * (1.0f / static_cast<float>(at - first));
            vehicleSounds_.push_back({0x80000000u | v.id, def, middle, v.speed, 0, 0, middle.y < city_.groundHeight(middle.x, middle.z) - 3});
        }
    }
    // The fires' crackling loop (fire-medium.script's engineSound).
    if (fireDef_ && fireDef_->engineSound.any())
        for (const Fire& f : fires_) vehicleSounds_.push_back({0x40000000u | f.id, fireDef_, f.position, 0, 1, 0, false, true});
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
    for (const DoorWalk& w : doorWalks_) {
        if (w.delay > 0) continue;
        float left = w.walked;
        for (std::size_t i = 1; i < w.points.size(); ++i) {
            const Vec3 a = w.points[i - 1], b = w.points[i];
            const float d = Transit::distance(a, b);
            if (left > d && i + 1 < w.points.size()) {
                left -= d;
                continue;
            }
            const float t = d > 0 ? std::min(1.0f, left / d) : 1.0f;
            Vec3 p = a + (b - a) * t;
            const float ground = city_.groundHeight(p.x, p.z);
            if (p.y > ground - 2 && !w.stairs) p.y = std::max(p.y, ground); // on the street, not under it
            agents_.push_back(pedestrians_->walking(w.citizen, w.kind, p, std::atan2(-(b.x - a.x), -(b.z - a.z)), w.walked));
            break;
        }
    }
    for (std::uint32_t i = 0; i < transit_->stops().size(); ++i) {
        const Transit::Stop& stop = transit_->stops()[i];
        if (!stop.built) continue;
        if (!stop.original)
            if (const auto a = stopAgent(i, stop.look)) agents_.push_back(*a);
        for (std::size_t k = 0; k < stop.queue.size(); ++k) {
            const auto [p, yaw] = queueSpot(i, k, stop.queue[k].citizen);
            agents_.push_back(pedestrians_->standing(stop.queue[k].citizen, stop.queue[k].kind, p, yaw));
        }
    }
}

void Simulation::walkDoors() {
    std::vector<Agent> units;
    for (const Transit::DoorUse& use : transit_->takeDoorUses()) {
        const Traffic::Car* car = traffic_->find(use.car);
        if (!car) continue;
        units.clear();
        traffic_->appendAgents(*car, units);
        // The doors of the set the vehicle opens there (FUN_101152a0 picks it
        // by the stop flag of the path it came in by), the way in or the way
        // out: the outer end of their paths. A model without door animation
        // uses the doors nearest to the stop.
        struct Door { Vec3 outside, inside; };
        std::vector<Door> doors;
        const Vec3 site = transit_->sites()[use.stop].position;
        float nearest = 1e30f;
        std::vector<std::pair<Door, float>> all;
        for (const Agent& unit : units) {
            const ObjectDef* def = kinds_[unit.kind].def;
            if (!def) continue;
            const VehicleAnimation* motion = kinds_[unit.kind].motion.get();
            const bool sided = motion && !motion->loopFrames && motion->sets > 0;
            const int side = sided ? motion->side[static_cast<std::size_t>(openSet(*car, unit, motion))] : 0;
            const float c = std::cos(unit.yaw), s = std::sin(unit.yaw);
            const auto at = [&](Vec3 v) { return Vec3{v.x * c + v.z * s, v.y, v.z * c - v.x * s} + unit.position; };
            for (const ObjectDef::DoorPath& path : def->doorPaths) {
                if (path.enter != use.enter) continue;
                const Vec3 outer = use.enter ? path.from : path.to;
                if (side != 0 && std::any_of(def->doorPaths.begin(), def->doorPaths.end(), [&](const ObjectDef::DoorPath& p) {
                        return p.enter == use.enter && ((use.enter ? p.from : p.to).x > 0 ? 1 : -1) == side;
                    })) {
                    if ((outer.x > 0 ? 1 : -1) != side) continue;
                    all.push_back({use.enter ? Door{at(path.from), at(path.to)} : Door{at(path.to), at(path.from)}, 0.0f});
                    nearest = 0;
                    continue;
                }
                const Door d = use.enter ? Door{at(path.from), at(path.to)} : Door{at(path.to), at(path.from)};
                const float far = Transit::distance(d.outside, site) - Transit::distance(d.inside, site);
                all.push_back({d, far});
                nearest = std::min(nearest, far);
            }
        }
        for (const auto& [d, far] : all)
            if (far < nearest + 0.5f) doors.push_back(d);
        DoorCount& count = doorCounts_[std::min<std::size_t>(transit_->sites()[use.stop].way, 6)];
        if (doors.empty()) {
            ++count.doorless;
            continue;
        }
        ++(use.enter ? count.on : count.off);
        // On a metro platform only the doors alongside it: a train longer
        // than its station has cars beyond its ends.
        const std::optional<Platform> platform =
            transit_->climbs(use.stop) ? platformOf(use.stop) : std::nullopt;
        if (platform) {
            const Vec3 axis = platform->end - platform->start;
            const float len2 = std::max(1e-4f, axis.x * axis.x + axis.z * axis.z);
            std::vector<Door> beside;
            for (const Door& d : doors) {
                const float t = ((d.outside.x - platform->start.x) * axis.x + (d.outside.z - platform->start.z) * axis.z) / len2;
                if (t > -0.02f && t < 1.02f) beside.push_back(d);
            }
            if (!beside.empty()) doors = std::move(beside);
            // And only those that open onto the platform: the line of its
            // middle lies outside them. Otherwise people went round to the
            // track side and into the car through its side.
            std::vector<Door> facing;
            for (const Door& d : doors) {
                const float t = std::clamp(((d.inside.x - platform->start.x) * axis.x + (d.inside.z - platform->start.z) * axis.z) / len2, 0.0f, 1.0f);
                const Vec3 out = d.outside - d.inside, mid = platform->start + axis * t - d.inside;
                if (out.x * mid.x + out.z * mid.z > 0) facing.push_back(d);
            }
            if (facing.empty()) ++count.offPlatform;
            else doors = std::move(facing);
        }
        // Those getting on go to the door nearest to where they wait.
        const Vec3 waitedAt = use.enter ? queueSpot(use.stop, use.queued, use.citizen).first : Vec3{};
        const Door& door = use.enter ? *std::min_element(doors.begin(), doors.end(), [&](const Door& a, const Door& b) {
            return Transit::distance(a.outside, waitedAt) < Transit::distance(b.outside, waitedAt);
        }) : doors[static_cast<std::size_t>(use.door) % doors.size()];
        DoorWalk w;
        w.citizen = use.citizen;
        w.kind = use.kind;
        w.speed = pedestrians_->speedOf(use.citizen, use.kind);
        if (use.enter) {
            // From the queue, on the side of the doors that open.
            Vec3 queue = waitedAt;
            const Vec3 across = door.outside - door.inside;
            const float beyond = (queue.x - door.inside.x) * across.x + (queue.z - door.inside.z) * across.z;
            if (beyond < 0) {
                const float len2 = std::max(1e-4f, across.x * across.x + across.z * across.z);
                queue = queue - Vec3{across.x, 0, across.z} * (2 * beyond / len2);
            }
            w.points = {queue, door.outside, door.inside};
        }
        else w.points = {door.inside, door.outside};
        for (std::size_t i = 1; i < w.points.size(); ++i) w.length += Transit::distance(w.points[i - 1], w.points[i]);
        float seconds = w.length / std::max(0.1f, w.speed);
        // The vehicle waits for them (OpenCiM: the engine's own waiting time
        // for its walkers is not known).
        transit_->holdVehicle(use.car, seconds);
        Vec3 toward = transit_->sites()[use.stop].position;
        if (!use.enter) {
            const Citizens::Info info = citizens_->info(use.citizen);
            if (info.target < city_.placements.size()) toward = city_.placements[info.target].position;
        }
        if (!use.enter && platform) {
            // Off the train, along the platform to its end on the side of the
            // way out, where they go into the station (OpenCiM: the original's
            // walk there is not known; before, they vanished at the door).
            const Vec3 axis = platform->end - platform->start;
            const float len2 = std::max(1e-4f, axis.x * axis.x + axis.z * axis.z);
            const auto along = [&](Vec3 v) {
                return std::clamp(((v.x - platform->start.x) * axis.x + (v.z - platform->start.z) * axis.z) / len2, 0.0f, 1.0f);
            };
            const auto onLine = [&](float t) { return platform->start + axis * t; };
            Vec3 exit = transit_->walkPoint(use.stop, toward);
            if (const Stairs* foot = nearestStairs(exit, 3)) exit = foot->points.back();
            w.points.push_back(onLine(along(door.outside)));
            w.points.push_back(onLine(along(exit)));
            w.length = 0;
            for (std::size_t i = 1; i < w.points.size(); ++i) w.length += Transit::distance(w.points[i - 1], w.points[i]);
            seconds = w.length / std::max(0.1f, w.speed);
        }
        // Under the ground they come up by the station's entrance, otherwise
        // they set out from the door.
        if (!use.enter) {
            float held = seconds;
            if (transit_->climbs(use.stop)) {
                // Up the stairs of the entrance they will come out by, after
                // the platform.
                held += walkStairs(use.citizen, use.kind, transit_->walkPoint(use.stop, toward), false, seconds);
            }
            transit_->delayArrival(use.citizen, held, transit_->climbs(use.stop) ? std::nullopt : std::optional(door.outside));
        }
        doorWalks_.push_back(std::move(w));
    }
}

std::size_t Simulation::throughDoors() const { return doorWalks_.size(); }

std::size_t Simulation::onStairs() const {
    return static_cast<std::size_t>(std::count_if(doorWalks_.begin(), doorWalks_.end(), [](const DoorWalk& w) { return w.stairs && w.delay <= 0; }));
}

std::optional<std::pair<Vec3, Vec3>> Simulation::stairShape(const ObjectDef& def) {
    const auto [it, added] = stairShapes_.try_emplace(&def);
    if (!added) return it->second;
    try {
        const ObjectMesh o = ObjectMesh::parse(vfs_.read(def.meshPath));
        const auto& v = o.mesh.vertices;
        if (v.empty()) return std::nullopt;
        // The foot of the stairs is the lowest point; the flight runs from
        // there along the axis on which the steps near the street lie
        // farthest, on the same side of the middle wall.
        const Vec3 foot = std::min_element(v.begin(), v.end(), [](const Vertex& a, const Vertex& b) { return a.position.y < b.position.y; })->position;
        if (foot.y > -1) return std::nullopt;
        float spanX = 0, spanZ = 0;
        for (const Vertex& x : v)
            if (x.position.y > -0.7f && x.position.y < -0.1f) {
                spanX = std::max(spanX, std::abs(x.position.x - foot.x));
                spanZ = std::max(spanZ, std::abs(x.position.z - foot.z));
            }
        const bool alongX = spanX >= spanZ;
        const auto across = [&](Vec3 p) { return alongX ? std::abs(p.z - foot.z) : std::abs(p.x - foot.x); };
        Vec3 low, high;
        float lows = 0, highs = 0;
        for (const Vertex& x : v) {
            if (across(x.position) > 0.8f) continue;
            if (x.position.y < foot.y + 0.3f) low = low + x.position, ++lows;
            else if (x.position.y > -0.7f && x.position.y < -0.1f) high = high + x.position, ++highs;
        }
        if (!lows || !highs) return std::nullopt;
        low = low * (1 / lows);
        high = high * (1 / highs);
        // Up to the street's level, on the same slope.
        const Vec3 top = low + (high - low) * (-low.y / std::max(0.1f, high.y - low.y));
        it->second = std::pair{top, low};
    } catch (const std::exception&) {
    }
    return it->second;
}

std::optional<std::pair<Vec3, Vec3>> Simulation::flightShape(const ObjectDef& def) {
    // A flight going up from the street: its foot, the middle of its lowest
    // vertices, and its top, the middle of its highest ones, in its own metres.
    const auto [it, added] = flightShapes_.try_emplace(&def);
    if (!added) return it->second;
    try {
        const ObjectMesh o = ObjectMesh::parse(vfs_.read(def.meshPath));
        const auto& v = o.mesh.vertices;
        if (v.empty()) return std::nullopt;
        float lo = v.front().position.y, hi = lo;
        for (const Vertex& x : v) lo = std::min(lo, x.position.y), hi = std::max(hi, x.position.y);
        if (hi - lo < 2) return std::nullopt;
        Vec3 low, high;
        float lows = 0, highs = 0;
        for (const Vertex& x : v) {
            if (x.position.y < lo + 0.5f) low = low + x.position, ++lows;
            else if (x.position.y > hi - 0.5f) high = high + x.position, ++highs;
        }
        low = low * (1 / lows);
        high = high * (1 / highs);
        low.y = std::max(low.y, 0.0f);
        it->second = std::pair{low, high};
    } catch (const std::exception&) {
    }
    return it->second;
}

const Simulation::Stairs* Simulation::nearestStairs(Vec3 at, float within) const {
    const Stairs* best = nullptr;
    for (const Stairs& s : stairs_)
        if (!s.points.empty() && Transit::distance(s.position, at) < within &&
            (!best || Transit::distance(s.position, at) < Transit::distance(best->position, at))) best = &s;
    return best;
}

float Simulation::walkStairs(std::uint32_t citizen, std::uint8_t kind, Vec3 at, bool down, float delay) {
    const Stairs* best = nearestStairs(at, 3);
    if (!best) {
        ++doorCounts_[RoadNetwork::Metro].stairless;
        return 0;
    }
    DoorWalk w;
    w.citizen = citizen;
    w.kind = kind;
    w.speed = pedestrians_->speedOf(citizen, kind);
    w.stairs = true;
    w.delay = delay;
    w.points = best->points;
    if (!down) std::reverse(w.points.begin(), w.points.end());
    for (std::size_t i = 1; i < w.points.size(); ++i) w.length += length(w.points[i] - w.points[i - 1]);
    ++(down ? doorCounts_[RoadNetwork::Metro].down : doorCounts_[RoadNetwork::Metro].up);
    doorWalks_.push_back(w);
    return w.length / std::max(0.1f, w.speed);
}

int Simulation::openSet(const Traffic::Car& car, const Agent& unit, const VehicleAnimation* motion) const {
    if (!motion || motion->sets <= 0) return 0;
    // The flag of the path it came in by: the last flagged segment of its
    // way up to where its front stands.
    bool alternative = false;
    const auto& segments = network_->segments();
    for (std::size_t i = std::min(car.at, car.path.size() - 1) + 1; i-- > 0 && !car.path.empty();)
        if (car.path[i] < segments.size() && segments[car.path[i]].stop) {
            alternative = segments[car.path[i]].stop == 2;
            break;
        }
    if (motion->sets < 2) return 0;
    return alternative != unit.backwards ? 1 : 0;
}

void Simulation::findEntrances() {
    platforms_.clear();
    std::vector<Vec3> entrances;
    const auto entrance = [](const ObjectDef* def) { return def && def->displayName == "$station_metroEntrance"; };
    stairs_.clear();
    const auto add = [&](const Placement& p) {
        entrances.push_back(p.position);
        if (const auto shape = stairShape(*p.def)) {
            const float c = std::cos(p.yaw), s = std::sin(p.yaw);
            const auto at = [&](Vec3 v) { return Vec3{v.x * c + v.z * s, v.y, v.z * c - v.x * s} + p.position; };
            stairs_.push_back({p.position, {at(shape->first), at(shape->second)}});
        }
    };
    // An elevated station's stairs (metroe_station0.script): a landing on the
    // street (stairs_metroe0b), then a flight of pieces of one cell, each
    // 1.5 m higher (stairs_metroe0a05), up to the platform.
    std::vector<Vec3> landings, flights, escalators;
    std::vector<Placement> monoStairs;
    const auto elevated = [&](const Placement& p) {
        if (!p.def) return;
        if (p.def->name == "stairs_metroe0b") landings.push_back(p.position);
        else if (p.def->name == "stairs_metroe0a05") flights.push_back(p.position);
        else if (p.def->name == "stairs_metrou0a05") escalators.push_back(p.position);
        else if (p.def->name == "stairs_mono") monoStairs.push_back(p);
    };
    for (const Placement& p : city_.placements)
        if (!(p.item < itemGone_.size() && itemGone_[p.item])) {
            if (entrance(p.def)) add(p);
            elevated(p);
        }
    for (const LaidMetro& m : metroLaid_)
        if (!m.removed) {
            if (entrance(m.place.def)) add(m.place);
            elevated(m.place);
        }
    const auto flatDistance = [](Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.z - b.z); };
    std::vector<bool> used(flights.size(), false);
    for (const Vec3& landing : landings) {
        std::vector<Vec3> chain;
        Vec3 at = landing;
        for (;;) {
            std::size_t best = flights.size();
            for (std::size_t i = 0; i < flights.size(); ++i) {
                const float d = flatDistance(flights[i], at);
                if (!used[i] && d < (chain.empty() ? 7.0f : 3.5f) && d > 0.5f && flights[i].y > at.y - 0.1f &&
                    (best == flights.size() || d < flatDistance(flights[best], at)))
                    best = i;
            }
            if (best == flights.size()) break;
            used[best] = true;
            chain.push_back(flights[best]);
            at = flights[best];
        }
        if (chain.empty()) continue;
        Vec3 way = chain.front() - landing;
        way.y = 0;
        way = normalize(way);
        std::vector<Vec3> points{landing, chain.front() - way * 1.5f};
        for (const Vec3& piece : chain) points.push_back(piece + way * 1.5f + Vec3{0, 1.5f, 0});
        points.push_back(points.back() + way * 1.5f);
        entrances.push_back(landing);
        stairs_.push_back({landing, std::move(points)});
    }
    // An underground station (metrou_station0.script): from the platform a
    // flight of pieces of one cell, each 1.5 m higher (stairs_metrou0a05), up
    // to the hall (service_metrou0), and the entrance on the street
    // (stairs_metrou0b) comes down into the hall. Its stairs go on through
    // the hall and down the flight to the platform, so that people are seen
    // all the way (OpenCiM: the models have no walk paths).
    std::vector<bool> taken(escalators.size(), false);
    for (std::size_t first = 0; first < escalators.size(); ++first) {
        if (taken[first]) continue;
        // The lowest piece of its flight: none adjacent below it.
        bool lowest = true;
        for (std::size_t j = 0; j < escalators.size() && lowest; ++j)
            if (j != first && flatDistance(escalators[j], escalators[first]) < 3.5f && escalators[j].y < escalators[first].y - 0.1f) lowest = false;
        if (!lowest) continue;
        std::vector<Vec3> chain{escalators[first]};
        taken[first] = true;
        for (;;) {
            std::size_t next = escalators.size();
            for (std::size_t j = 0; j < escalators.size(); ++j)
                if (!taken[j] && flatDistance(escalators[j], chain.back()) < 3.5f && escalators[j].y > chain.back().y + 0.1f) next = j;
            if (next == escalators.size()) break;
            taken[next] = true;
            chain.push_back(escalators[next]);
        }
        if (chain.size() < 2) continue;
        Vec3 up = chain.back() - chain.front();
        up.y = 0;
        up = normalize(up);
        // The entrance whose foot is nearest the top of the flight.
        Stairs* entrance = nullptr;
        for (Stairs& st : stairs_)
            if (!st.points.empty() && st.points.back().y > chain.back().y - 3 &&
                flatDistance(st.points.back(), chain.back()) < 35 &&
                (!entrance || flatDistance(st.points.back(), chain.back()) < flatDistance(entrance->points.back(), chain.back())))
                entrance = &st;
        if (!entrance) continue;
        const Vec3 top = chain.back() + up * 3.0f + Vec3{0, 1.5f, 0};
        entrance->points.push_back({top.x, top.y, top.z});
        for (std::size_t i = chain.size(); i-- > 0;) entrance->points.push_back(chain[i]);
        entrance->points.push_back(chain.front() - up * 2.0f);
    }
    // A monorail station (Tokyo's mono-station.script): one flight of stairs
    // (stairs_mono) from the street up to its platforms. People climb it
    // from its foot, the lowest end of the model, to its top.
    std::vector<std::uint32_t> raised;
    for (const Placement& p : monoStairs) {
        const auto flight = flightShape(*p.def);
        if (!flight) continue;
        const float c = std::cos(p.yaw), s = std::sin(p.yaw);
        const auto at = [&](Vec3 v) { return Vec3{v.x * c + v.z * s, v.y, v.z * c - v.x * s} + p.position; };
        const Vec3 foot = at(flight->first), top = at(flight->second);
        Vec3 way = top - foot;
        way.y = 0;
        way = normalize(way);
        Vec3 street = foot - way * 2.0f;
        street.y = std::max(foot.y, city_.groundHeight(street.x, street.z));
        entrances.push_back(street);
        stairs_.push_back({street, {street, foot, top, top + way * 2.0f}});
        for (std::uint32_t i = 0; i < transit_->sites().size(); ++i) {
            const RoadNetwork::StopSite& site = transit_->sites()[i];
            if (site.way == RoadNetwork::Tram && !site.removed && std::hypot(site.position.x - p.position.x, site.position.z - p.position.z) < 20 &&
                site.position.y > top.y - 3)
                raised.push_back(i);
        }
    }
    transit_->setRaised(std::move(raised));
    transit_->setEntrances(std::move(entrances));
}

std::optional<Simulation::Platform> Simulation::platformOf(std::uint32_t site) const {
    if (const auto it = platforms_.find(site); it != platforms_.end()) return it->second;
    const RoadNetwork::StopSite& stop = transit_->sites()[site];
    std::optional<Platform> best;
    float nearest = 1e30f;
    // The stop item (GRID_ITEM_STOP) along the track, beside it: the platform
    // whose middle line is the closest to the track.
    const Vec3 on = network_->position(stop.segment, stop.halt);
    const auto look = [&](const Placement& p) {
        if (!p.def || !p.def->stop || p.def->meshPath.empty()) return;
        auto [b, added] = meshBounds_.try_emplace(p.def);
        if (added) try {
                const ObjectMesh o = ObjectMesh::parse(vfs_.read(p.def->meshPath));
                b->second = {o.boundsMin, o.boundsMax};
            } catch (const std::exception&) {
            }
        const auto& [lo, hi] = b->second;
        if (hi.x - lo.x < 10) return; // a shelter, a sign: not a platform
        const float c = std::cos(p.yaw), s = std::sin(p.yaw);
        const Vec3 d = on - p.position;
        const float lx = d.x * c - d.z * s, lz = d.x * s + d.z * c; // the model's own x and z
        if (lx < lo.x - 2 || lx > hi.x + 2 || std::abs(d.y) > 4) return;
        const float mz = (lo.z + hi.z) / 2;
        const float off = std::abs(lz - mz);
        if (off > 6 || off >= nearest) return;
        nearest = off;
        Platform f;
        const auto at = [&](float x, float z) { return Vec3{x * c + z * s, 0, z * c - x * s} + Vec3{p.position.x, p.position.y + hi.y, p.position.z}; };
        f.start = at(lo.x + 1.5f, mz);
        f.end = at(hi.x - 1.5f, mz);
        f.across = at(lo.x + 1.5f, hi.z) - at(lo.x + 1.5f, lo.z);
        best = f;
    };
    for (const Placement& p : city_.placements)
        if (!(p.item < itemGone_.size() && itemGone_[p.item])) look(p);
    for (const LaidMetro& m : metroLaid_)
        if (!m.removed) look(m.place);
    platforms_[site] = best;
    return best;
}

std::pair<Vec3, float> Simulation::queueSpot(std::uint32_t stop, std::size_t k, std::uint32_t citizen) const {
    // On a metro platform people stand along it, as in the original's
    // underground view, on the half beside the track of their stop, facing it:
    // on a platform between two tracks, those of each way stand on its side.
    // The place is the person's own, kept while they wait (by their number,
    // not their rank in the queue, which changes as others get on).
    if (transit_->climbs(stop))
        if (const auto f = platformOf(stop)) {
            const std::uint32_t h = (citizen + 0x9E3779B9u * (stop + 1)) * 2654435761u;
            const float along = static_cast<float>(h >> 8 & 0xFFFF) / 65535.0f, across = static_cast<float>(h >> 24) / 255.0f;
            const Vec3 line = f->start + (f->end - f->start) * along;
            const Vec3 track = network_->position(transit_->sites()[stop].segment, transit_->sites()[stop].halt) - line;
            const float side = (track.x * f->across.x + track.z * f->across.z) > 0 ? 1.0f : -1.0f;
            const Vec3 p = line + f->across * (side * (0.08f + 0.28f * across));
            return {p, std::atan2(f->across.x * side, f->across.z * side)};
        }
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
            if (queue[k].citizen == citizen) return Waiting{queueSpot(i, k, citizen).first, queue[k].mood()};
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
        if (!item.parent && isTramTrack(*m.place.def))
            if (const std::uint32_t road = roadUnder(m.place.position); road != kNoItem) item.parent = road + 1;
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
        saved.serviceStart = l.serviceStart;
        saved.serviceEnd = l.serviceEnd;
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
