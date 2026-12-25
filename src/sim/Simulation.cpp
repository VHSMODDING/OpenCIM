// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdio>
#include "sim/Simulation.h"
#include "game/TramRoads.h"

#include "core/Log.h"
#include "core/Text.h"
#include "game/Texts.h"
#include "game/FirefighterModel.h"
#include "sim/MapPicture.h"

#include <algorithm>
#include <map>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace ocim {
namespace {

constexpr float kStep = 0.05f;         // seconds
constexpr float kLongestTrip = 1.5f;   // realistic time: hours of the day a car trip is seen at most
constexpr float kStanding = 60;        // realistic time: seconds a driver stands before leaving the car
constexpr float kCoarseStep = 0.1f;    // while nobody is watching
constexpr float kGameMinute = 1.0f;    // seconds of play for a minute on the clock

/// Parking lanes of the tiles, in world coordinates. Native garages have 33
/// access segments followed by their 40 parking lanes; street bays start at 0.
std::vector<ParkingSpot> parkingSpots(const Vfs& vfs, const City& city) {
    std::vector<ParkingSpot> spots;
    std::unordered_map<const ObjectDef*, std::vector<PathNode>> tiles;
    for (const Placement& p : city.placements) {
        if (!p.def->parking || p.def->generatedDiagonal) continue;
        const auto [it, added] = tiles.try_emplace(p.def);
        if (added) {
            try {
                it->second = ObjectMesh::parse(vfs.read(p.def->meshPath)).nodes;
                std::sort(it->second.begin(), it->second.end(), [](const PathNode& a, const PathNode& b) { return a.name < b.name; });
            } catch (const std::exception& e) {
                log::warning("parking " + p.def->name + ": " + e.what());
            }
        }
        const float c = std::cos(p.yaw), s = std::sin(p.yaw);
        const bool garage = p.def->name == "pgarage" || p.def->name == "pgarageb";
        std::uint32_t lane = garage ? 33 : 0;
        for (const PathNode& a : it->second) {
            if ((!a.name.starts_with("p-") && !(garage && a.name.starts_with("q-"))) || !a.name.ends_with("0")) continue;
            const std::string end = a.name.substr(0, a.name.size() - 1) + "1";
            for (const PathNode& b : it->second) {
                if (b.name != end) continue;
                const Vec3 m = (a.position + b.position) * 0.5f, d = b.position - a.position;
                const float dx = d.x * c + d.z * s, dz = d.z * c - d.x * s;
                const auto reference = ((p.item + 1) << 8) | lane++;
                spots.push_back({p.position + Vec3{m.x * c + m.z * s, m.y, m.z * c - m.x * s}, std::atan2(-dx, -dz), false, reference});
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
    metro_ = std::make_unique<MetroLayout>(city, &vfs);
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
    std::array<std::uint32_t, kCitizenKinds> nativeChoices{};
    for (const CitizenRules::Car& c : rules_.cars) {
        const Visit duty = visitKind(c.visit); // None: GRID_VISIT_GENERIC, their own car
        const auto nativeIndex = duty == Visit::None ? nativeChoices[c.citizen]++ : 0xffffffffu;
        if (c.weight <= 0) continue; // all the years: the mask may change
        if (c.models.empty()) {
            choices.push_back({-1, c.weight, duty, c.citizen, c.eras, nativeIndex});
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
                if (m.units.size() == 1 && (c.models.front().ends_with("-motorcycle") || c.models.front().ends_with("-scooter"))) {
                    const std::string parked = c.models.front() + "b";
                    if (const auto* def = city.catalog.find(parked)) {
                        const auto [kind, isNew] = kindOf.try_emplace(parked, static_cast<std::uint16_t>(kinds_.size()));
                        if (isNew) kinds_.push_back({def, {}});
                        m.parkedKind = kind->second;
                    }
                }
                it->second = static_cast<int>(cars.size());
                cars.push_back(std::move(m));
            }
        }
        if (it->second < 0) continue;
        choices.push_back({it->second, c.weight, duty, c.citizen, c.eras, nativeIndex});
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
    findLevelCrossings();
    // Fires (FUN_100c48c0): the fire-medium object of environment.script, the
    // engines of game.script's GRID_VISIT_EMERGENCY_FIRE cars and the
    // buildings big enough, with homes or jobs.
    serviceEraMask_ = mask;
    fireRandom_ = Random(seed + 23);
    fireDef_ = city.catalog.find("fire-medium");
    for (const Citizens::Choice& choice : choices)
        if (choice.model >= 0 && choice.duty == Visit::Fire) fireEngines_.push_back({static_cast<std::uint16_t>(choice.model), choice.eras});
    // Accidents: the debris and the police cars (GRID_VISIT_EMERGENCY_POLICE).
    accidentRandom_ = Random(seed + 31);
    if (const ObjectDef* def = city.catalog.find("crash")) {
        debrisKind_ = static_cast<int>(kinds_.size());
        kinds_.push_back({def, {}, true});
    }
    for (const Citizens::Choice& choice : choices)
        if (choice.model >= 0 && choice.duty == Visit::Police) policeCars_.push_back({static_cast<std::uint16_t>(choice.model), choice.eras});
    for (std::uint32_t i = 0; i < city.placements.size(); ++i) {
        const Placement& p = city.placements[i];
        if (p.def->type != "GRID_ITEM_BUILDING") continue;
        if (p.def->engineSound.any()) audibleBuildings_.push_back(i);
        const mappicture::Footprint f = mappicture::footprint(p, map.cellSize);
        if (f.width <= 3 || f.length <= 3) continue;
        const Places& places = p.def->places;
        const auto some = [](const auto& counts) { return std::any_of(counts.begin(), counts.end(), [](auto n) { return n > 0; }); };
        if (some(places.homes) || some(places.works)) fireCandidates_.push_back(i);
    }
    log::info("simulation: " + std::to_string(fireCandidates_.size()) + " buildings may catch fire, about " +
              std::to_string(static_cast<int>(static_cast<double>(fireCandidates_.size()) * kFireChance * 3600 + 0.5)) + " fires an hour of play");

    company_ = Company::load(vfs, city.path, seed, city.catalog.location());
    realisticEconomy_ = options.realisticEconomy;
    createTransit(seed, options.allDoors);
    transit_->setRealisticWear(options.realisticWear);
    if(map.services && map.services->runtime) setHour(map.services->runtime->hour);
    loadLines();

    // Citizens: the saved number, or everyone who has a home.
    std::size_t population = static_cast<std::size_t>(std::lround(static_cast<double>(map.citizens) * std::max(1.0f, options.populationScale)));
    if (!population) {
        float homes = 0;
        for (const Placement& p : city.placements)
            for (const std::uint16_t n : p.def->places.homes) homes += n;
        population = static_cast<std::size_t>(homes * rules_.homeMultiplier);
    }
    if(!map.citizenIdentities.empty()) population=map.citizenIdentities.size();
    const auto tint = [this](std::uint16_t model, std::uint32_t id) {
        const ObjectDef* def = kinds_[traffic_->models()[model].units[0].kind].def;
        return def->colorMap.empty() ? Vec3{1, 1, 1} : palettes_.pick(def->colorMap, id, 77);
    };
    citizens_ = std::make_unique<Citizens>(city, rules_, *network_, parkingSpots(vfs, city), std::move(choices), population, tint, seed + 2, mask);
    bool identitiesRestored=false;
    if(!map.citizenIdentities.empty()) {
        auto identities=map.citizenIdentities;
        std::vector<std::uint32_t> placement(map.items.size(),Citizens::kNowhere);
        for(std::uint32_t i=0;i<city.placements.size();++i) placement[city.placements[i].item]=i;
        for(auto& identity:identities)
            for(auto* item:{&identity.home,&identity.work})
                if(*item!=Citizens::kNowhere) *item=placement[*item];
        identitiesRestored=citizens_->restoreIdentities(identities);
        if(!identitiesRestored) log::warning("save: citizen identities could not be restored");
    }
    if (map.citizenIdentities.empty() && map.nativeCitizens.size() == population && population) {
        auto native = map.nativeCitizens;
        std::vector<std::uint32_t> placement(map.items.size(), Citizens::kNowhere);
        for (std::uint32_t i = 0; i < city.placements.size(); ++i) placement[city.placements[i].item] = i;
        for (auto& citizen : native)
            for (auto* item : {&citizen.home, &citizen.work, &citizen.start, &citizen.target})
                if (*item != Citizens::kNowhere) *item = placement[*item];
        if (citizens_->restoreNativeCitizens(native, !options.presimulate)) {
            if (options.presimulate) citizens_->resetNativeTraffic();
            else { restoreNativeDrivers(native); restoreNativeLines(); nativeTrafficRestored_ = true; }
        } else log::warning("save: native citizen identities could not be restored");
    }
    if(identitiesRestored) restoreDrivers();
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
            kinds_.push_back(std::move(kind));
            people.push_back(m);
        } catch (const std::exception& e) {
            log::warning("pedestrian " + name + ": " + e.what());
        }
    }
    std::unordered_map<std::string, std::pair<std::uint16_t, std::uint16_t>> animalKinds;
    auto animalPoses = map.animals ? *map.animals : map.nativeWalkers;
    if (!map.animals && map.nativeWalkers.empty() && map.nativeCitizens.empty())
        for (const auto& place : city.placements)
            if (place.def->meshPath.find("/animals/") != std::string::npos) {
                GridMap::NativeWalker pose;
                pose.model = place.def->name; pose.position = place.position; pose.yaw = place.yaw;
                if (place.def->meshPath.find("/birds/") != std::string::npos) pose.position.y += 20;
                animalPoses.push_back(pose);
            }
    for (auto pose : animalPoses) {
        const auto* def = city.catalog.find(pose.model);
        if (!def || def->meshPath.find("/animals/") == std::string::npos) continue;
        auto found = animalKinds.find(pose.model);
        if (found == animalKinds.end()) {
            try {
                const auto index = static_cast<std::uint16_t>(kinds_.size());
                kinds_.push_back({def, WalkCycle::load(vfs, def->meshPath)});
                auto idle = index;
                try {
                    auto animation = WalkCycle::load(vfs, def->meshPath, "idle");
                    idle = static_cast<std::uint16_t>(kinds_.size());
                    kinds_.push_back({def, std::move(animation)});
                } catch (const FormatError&) { /* Some birds have only a flight cycle. */ }
                found = animalKinds.emplace(pose.model, std::pair{index, idle}).first;
            } catch (const std::exception& e) {
                log::warning("animal " + pose.model + ": " + e.what());
                continue;
            }
        }
        if (!pose.runtime) {
            pose.origin = pose.target = pose.position;
            pose.random = Random(seed + animals_.size() + 13).state();
            pose.runtime = true;
            if (!pose.route.empty()) { pose.target = pose.route.back(); pose.moving = true; }
        }
        animals_.push_back({pose, found->second.first, found->second.second, def->meshPath.find("/birds/") != std::string::npos});
    }
    Pavements pavements = Pavements::build(city, *network_);
    // Crews have their own silhouette and hose poses, independent of the
    // civilians available in this location and era.
    ObjectDef& crewDef = madeDefs_.emplace_back();
    crewDef.name = "firefighter";
    crewDef.type = "GRID_ITEM_CHARACTER";
    crewDef.meshPath = "addons/opencim/generated/firefighter.object";
    crewDef.width = crewDef.length = 1;
    firefighterKind_ = static_cast<std::uint16_t>(kinds_.size());
    kinds_.push_back({&crewDef, FirefighterModel::make()});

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
    if (identitiesRestored || !map.nativeCitizens.empty()) {
        std::array<std::vector<int>, kCitizenKinds> characterChoices;
        for (const auto& character : rules_.characters) {
            int model = -1;
            for (std::size_t i = 0; i < pedestrians_->models().size(); ++i)
                if (walkerModel(static_cast<std::uint16_t>(i)) == character.model) { model = static_cast<int>(i); break; }
            characterChoices[character.citizen].push_back(model);
        }
        std::vector<int> nativeModels(citizens_->count(), -1);
        for (std::uint32_t i = 0; i < citizens_->count(); ++i) {
            const auto choice = citizens_->characterChoice(i);
            const auto& models = characterChoices[citizens_->info(i).kind];
            if (choice < models.size()) nativeModels[i] = models[choice];
        }
        pedestrians_->setNativeModels(std::move(nativeModels));
    }
    if(identitiesRestored) restoreWalkers();
    // The saved scenarios show about twice as many people as citizens on the
    // way somewhere. The others stand around attractions; here they stroll.
    if(map.strollers) {
        pedestrians_->restoreRandomState(map.pedestrianRandomState);
        std::unordered_map<std::string,std::uint16_t> models;
        for(std::size_t i=0;i<pedestrians_->models().size();++i) models.try_emplace(walkerModel(static_cast<std::uint16_t>(i)),static_cast<std::uint16_t>(i));
        for(const auto& saved:*map.strollers) {
            auto person=saved.person;
            const auto model=models.find(saved.model);
            if(model!=models.end()) {
                person.model=model->second;
                if(pedestrians_->restoreStroller(person)) continue;
            }
            log::warning("save: stroller could not be restored");
        }
    } else if (walkable > 0 && (!nativeTrafficRestored_ || map.nativeWalkers.empty())) pedestrians_->setStrollers(citizens_->count() / 50);
    findEntrances();
    if(identitiesRestored) restorePassengers();
    if (nativeTrafficRestored_) { restoreNativePassengers(); restoreNativeWalkers(); }
    if(identitiesRestored && !map.citizenSchedules.empty()) {
        auto schedules=map.citizenSchedules;
        std::vector<std::uint32_t> placement(map.items.size(),Citizens::kNowhere);
        for(std::uint32_t i=0;i<city.placements.size();++i) placement[city.placements[i].item]=i;
        for(auto& schedule:schedules)
            for(auto* item:{&schedule.trip.start,&schedule.trip.target})
                if(*item!=Citizens::kNowhere) *item=placement[*item];
        std::unordered_map<std::string,int> modelIndices;
        for(std::size_t i=0;i<traffic_->models().size();++i)
            modelIndices.try_emplace(carModel(static_cast<int>(i)),static_cast<int>(i));
        if(!citizens_->restoreSchedules(schedules,map.citizenDrivers,[&](const std::string& name) {
            const auto found=modelIndices.find(name);
            return found==modelIndices.end() ? -1 : found->second;
        })) log::warning("save: some citizen models or parking places could not be restored");
    } else if (nativeTrafficRestored_) citizens_->setDrivers(suggestedDrivers_, false);
    else setDrivers(suggestedDrivers_);
    // The game's presimulate.script turns events off meanwhile: nobody pays.
    if (options.presimulate && map.citizenSchedules.empty()) {
        paying_ = false;
        for (float t = 0; t < kPresimulated; t += kCoarseStep) step(kCoarseStep);
        paying_ = true;
    }
    if(map.services) restoreServices();
    if(map.world && !world_->restore(*map.world,[this](const auto& modelNames){return worldComposition(modelNames);}))
        log::warning("save: some autonomous vehicles could not be restored");
    if (!map.world && nativeTrafficRestored_) restoreNativeWorld();
    meetBoats(); // Also establish ownership while loading a paused game.
    settleStops();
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
        model.waterNodes = def->length;
        model.braking = def->braking;
        model.waterCell = city_.map.cellSize;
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
        int originalCapacity = 0;
        const auto add = [&](const ObjectDef* unit, bool turned) {
            const bool known = unit->frontOffset > 0 && unit->rearOffset > 0;
            model.units.push_back({static_cast<std::uint16_t>(kinds_.size()), known ? unit->frontOffset : 4.0f, known ? unit->rearOffset : 4.0f,
                                   known ? unit->frontAnchor : 0.0f, known ? unit->rearAnchor : 0.0f, turned});
            kinds_.push_back({unit, {}});
            type.capacity += unit->capacity;
            originalCapacity += unit->originalCapacity < 0 ? unit->capacity : unit->originalCapacity;
            if (allDoors) type.doors += unit->doors;
        };
        if (allDoors) type.doors = 0;
        add(def, false);
        for (std::size_t t = 0; t < def->trailers.size(); ++t)
            if (const ObjectDef* unit = city_.catalog.find(def->trailers[t])) add(unit, t < def->trailerTurned.size() && def->trailerTurned[t]);
        type.doors = std::max(type.doors, 1);
        if (realisticEconomy_) type.operatingPremium = Company::capacityPremium(originalCapacity, type.capacity);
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
            else if (saved.history || transit_->line(id)->stops.size() > 1) {
                // The map keeps the vehicle's attractiveness, which is the model's times its condition.
                const ObjectDef* def = city_.catalog.find(type->name);
                const float condition = def && def->attractiveness > 0 && v.attractiveness > 0 ? std::clamp(v.attractiveness / def->attractiveness, 0.0f, 1.0f) : 1.0f;
                if (transit_->addVehicle(id, static_cast<std::uint16_t>(type - types.begin()), v.lastStop, condition, v.distance) && v.history)
                    transit_->restoreVehicleHistory(id, transit_->line(id)->vehicles.size() - 1, *v.history);
            }
        }
        transit_->setServiceHours(id, saved.serviceStart, saved.serviceEnd);
        transit_->setActive(id, saved.active, *traffic_);
        if(saved.history) {
            const auto& h=*saved.history;
            std::map<std::uint32_t,Transit::Line::Use> use;
            for(const auto& u:h.use)
                if(const auto site=siteOf(city_.map.items[u.item]);site!=Transit::kNone)
                    use[site]={static_cast<std::size_t>(u.carried),u.waited};
            transit_->restoreLineHistory(id,h.closed,h.serviceOpen,h.customTicket?std::optional<float>(saved.ticket):std::nullopt,
                                         h.carried,h.changed,h.waited,std::move(use));
        }

        if (transit_->line(id)->vehicles.size() == saved.vehicles.size())
            for (std::size_t i=0; i<saved.vehicles.size(); ++i)
                if (saved.vehicles[i].motion && !transit_->restoreVehicleMotion(id,i,*saved.vehicles[i].motion,*traffic_))
                    log::warning("save: vehicle route could not be restored; restarting at its stop");
    }
}

void Simulation::restorePassengers() {
    const auto& map=city_.map;
    if(transit_->lines().size()!=map.lines.size()) {
        if(!map.passengers.empty()) log::warning("save: passenger line mapping is incomplete");
        return;
    }
    std::vector<std::uint32_t> placement(map.items.size(),Citizens::kNowhere), site(map.items.size(),Transit::kNone);
    for(std::uint32_t i=0;i<city_.placements.size();++i) placement[city_.placements[i].item]=i;
    for(const auto& [stop,item]:stopItems_) if(item<site.size()) site[item]=stop;
    for(const auto& saved:map.passengers) {
        auto p=saved;
        p.ride.start=placement[p.ride.start]; p.ride.target=placement[p.ride.target];
        if(!p.pendingArrival) p.line=transit_->lines()[p.line].id;
        p.destination=site[p.destination];
        if(p.stop!=Transit::kNone) p.stop=site[p.stop];
        for(auto& leg:p.rest) { leg.line=transit_->lines()[leg.line].id; leg.from=site[leg.from]; leg.to=site[leg.to]; }
        if(citizens_->restoreRide(p.ride,false) && transit_->restorePassenger(p,false)) {
            citizens_->restoreRide(p.ride);
            transit_->restorePassenger(p);
            for(const auto& savedWalk:p.walks) {
                DoorWalk walk; walk.citizen=p.ride.citizen; walk.kind=p.kind;
                walk.walked=savedWalk.walked; walk.length=savedWalk.length; walk.speed=savedWalk.speed;
                walk.delay=savedWalk.delay; walk.stairs=savedWalk.stairs;
                for(const auto& point:savedWalk.points) walk.points.push_back({point[0],point[1],point[2]});
                doorWalks_.push_back(std::move(walk));
            }
        } else log::warning("save: passenger journey could not be restored");
    }
}

void Simulation::restoreNativePassengers() {
    const auto& map = city_.map;
    if (map.lines.size() != transit_->lines().size()) return;
    struct StopRef { std::uint32_t line, site; };
    struct VehicleRef { std::uint32_t line, index; };
    std::vector<StopRef> stops;
    std::vector<VehicleRef> vehicles;
    for (std::size_t i = 0; i < map.lines.size(); ++i) {
        const auto& saved = map.lines[i];
        const auto& line = transit_->lines()[i];
        if (saved.stops.size() != line.stops.size() || saved.vehicles.size() != line.vehicles.size()) return;
        for (auto site : line.stops) stops.push_back({line.id, site});
        for (std::uint32_t j = 0; j < line.vehicles.size(); ++j) vehicles.push_back({line.id, j});
    }
    std::vector<std::uint32_t> placement(map.items.size(), Citizens::kNowhere);
    for (std::uint32_t i = 0; i < city_.placements.size(); ++i) placement[city_.placements[i].item] = i;
    std::unordered_map<std::string, std::uint16_t> walkerModels;
    for (std::size_t i = 0; i < pedestrians_->models().size(); ++i)
        walkerModels.try_emplace(walkerModel(static_cast<std::uint16_t>(i)), static_cast<std::uint16_t>(i));
    std::size_t aboard = 0, queued = 0, walking = 0, arriving = 0;
    for (std::uint32_t id = 0; id < map.nativeCitizens.size(); ++id) {
        auto record = map.nativeCitizens[id];
        const auto& path = record.routeStops;
        if ((record.flags & 0xf0) != 0x30 || path.empty() || record.routeCursor > path.size() ||
            record.lineVehicle > vehicles.size() || record.waitingStop > stops.size()) continue;
        if (std::any_of(path.begin(), path.end(), [&](auto s) { return !s || s > stops.size(); })) continue;
        if (record.start == Citizens::kNowhere || record.target == Citizens::kNowhere) continue;
        record.start = placement[record.start]; record.target = placement[record.target];
        if (record.home != Citizens::kNowhere) record.home = placement[record.home];
        if (record.work != Citizens::kNowhere) record.work = placement[record.work];
        const auto trip = Citizens::nativeTrip(id, record);
        if (!trip) continue;
        SavedPassenger passenger; passenger.ride = *trip;
        passenger.kind = static_cast<std::uint8_t>(record.flags & 7);
        const auto ref = [&](std::size_t index) -> const StopRef& { return stops[path[index] - 1]; };
        std::size_t cursor = record.routeCursor;
        const auto paidBefore = [&](std::size_t stopIndex) {
            std::uint8_t paid = 0;
            for (std::size_t j = 0; j < stopIndex; ++j)
                paid |= static_cast<std::uint8_t>(1u << transit_->line(ref(j).line)->transport);
            return paid;
        };
        const auto legsFrom = [&](std::size_t firstStop) {
            std::vector<SavedPassenger::Leg> legs;
            for (std::size_t j = firstStop; j < path.size();) {
                const auto first = j;
                while (j + 1 < path.size() && ref(j + 1).line == ref(first).line) ++j;
                if (j > first && ref(first).site != ref(j).site)
                    legs.push_back({ref(first).line, ref(first).site, ref(j).site});
                ++j;
            }
            return legs;
        };
        if (!record.lineVehicle && !record.waitingStop) {
            if (!record.walker || record.walker > map.nativeWalkers.size() || record.target == Citizens::kNowhere) continue;
            const auto& walker = map.nativeWalkers[record.walker - 1];
            const auto model = walkerModels.find(walker.model);
            if (model == walkerModels.end()) continue;
            SavedWalker saved; saved.trip = *trip; saved.kind = passenger.kind;
            saved.journey = legsFrom(cursor);
            if (saved.journey.size() > Transit::kMaxLegs) continue;
            saved.journeyPaid = paidBefore(cursor);
            Vec3 destination = city_.placements[record.target].position;
            if (saved.journey.empty()) {
                saved.state = static_cast<std::uint8_t>(Citizens::State::FromStop);
                saved.used = saved.journeyPaid;
            } else {
                saved.state = static_cast<std::uint8_t>(Citizens::State::ToStop);
                destination = transit_->walkPoint(saved.journey.front().from, walker.position);
                saved.stopPoint = destination;
            }
            if (!citizens_->restoreWalking(saved, false) ||
                !pedestrians_->resumeNativeWalk(id, model->second, walker.position, walker.yaw, destination, walker.route)) continue;
            citizens_->restoreWalking(saved);
            ++walking;
            continue;
        }
        if (record.lineVehicle) {
            const auto& vehicle = vehicles[record.lineVehicle - 1];
            passenger.line = vehicle.line; passenger.vehicle = vehicle.index;
            // Aboard, the cursor is after the last stop left. At a transfer
            // it may already point at the next line.
            if (cursor && ref(cursor - 1).line == passenger.line) --cursor;
            else if (cursor >= path.size() || ref(cursor).line != passenger.line) continue;
        } else {
            const auto& stop = stops[record.waitingStop - 1];
            passenger.line = stop.line; passenger.stop = stop.site;
            passenger.since = static_cast<float>(record.waited);
            if (cursor >= path.size() || path[cursor] != record.waitingStop) continue;
        }
        std::size_t end = cursor;
        while (end + 1 < path.size() && ref(end + 1).line == passenger.line) ++end;
        passenger.destination = ref(end).site;
        passenger.paid = paidBefore(cursor);
        if (record.lineVehicle) passenger.paid |= static_cast<std::uint8_t>(1u << transit_->line(passenger.line)->transport);
        passenger.restPaid = passenger.paid;
        passenger.rest = legsFrom(end + 1);
        if (passenger.rest.size() > Transit::kMaxLegs - 1) continue;
        if (!record.lineVehicle && passenger.stop == passenger.destination) {
            // Only the current stop remains on this leg: proceed to the next
            // walk or transfer instead of boarding a vehicle to the same stop.
            passenger.pendingArrival = true; passenger.line = Transit::kNone;
            if (record.walker && record.walker <= map.nativeWalkers.size()) {
                const auto& p = map.nativeWalkers[record.walker - 1].position;
                passenger.arrivalFrom = std::array<float, 3>{p.x, p.y, p.z};
            }
        }
        if (!citizens_->restoreRide(passenger.ride, false) || !transit_->restorePassenger(passenger, false)) continue;
        citizens_->restoreRide(passenger.ride);
        transit_->restorePassenger(passenger);
        if (record.lineVehicle) ++aboard; else if (passenger.pendingArrival) ++arriving; else ++queued;
    }
    log::info("save: resumed " + std::to_string(aboard) + " native aboard passengers and " + std::to_string(queued) + " waiting, " + std::to_string(walking) + " walking, " + std::to_string(arriving) + " arrivals");
}

void Simulation::restoreNativeWalkers() {
    const auto& map = city_.map;
    if (map.nativeCitizens.empty() && map.nativeWalkers.empty()) return;
    std::unordered_map<std::string, std::uint16_t> models;
    for (std::size_t i = 0; i < pedestrians_->models().size(); ++i)
        models.try_emplace(walkerModel(static_cast<std::uint16_t>(i)), static_cast<std::uint16_t>(i));
    std::vector<std::uint32_t> placement(map.items.size(), Citizens::kNowhere);
    for (std::uint32_t i = 0; i < city_.placements.size(); ++i) placement[city_.placements[i].item] = i;
    std::unordered_set<std::uint32_t> referenced;
    std::size_t walking = 0, strollers = 0;
    for (std::uint32_t id = 0; id < map.nativeCitizens.size(); ++id) {
        auto record = map.nativeCitizens[id];
        // A saved driver can already have parked, while still carrying the
        // driving bit until the trip's final walk is initiated.
        if ((record.flags & 0x3f0) == 0x20 && (record.flags & 0x100000)) {
            const auto parked = citizens_->parkingPosition(id);
            if (!parked || record.start == Citizens::kNowhere || record.target == Citizens::kNowhere) continue;
            record.start = placement[record.start]; record.target = placement[record.target];
            const auto trip = Citizens::nativeTrip(id, record);
            if (!trip || record.start == Citizens::kNowhere || record.target == Citizens::kNowhere) continue;
            SavedWalker saved; saved.trip = *trip; saved.kind = static_cast<std::uint8_t>(record.flags & 7);
            saved.state = static_cast<std::uint8_t>(Citizens::State::FromCar);
            if (!citizens_->restoreWalking(saved, false)) continue;
            if (!pedestrians_->departSoon(id, saved.kind, *parked, city_.placements[record.target].position)) {
                Pedestrians::Person arrival; arrival.citizen = id;
                if (!pedestrians_->restoreWalk(arrival, 2)) continue;
            }
            citizens_->restoreWalking(saved);
            ++walking;
            if (record.walker && record.walker <= map.nativeWalkers.size()) referenced.insert(record.walker);
            continue;
        }
        if (!record.walker || record.walker > map.nativeWalkers.size() || !referenced.insert(record.walker).second) continue;
        const auto state = record.flags & 0x3f0;
        if ((state != 0x10 && state != 0x120 && state != 0x220) || record.start == Citizens::kNowhere || record.target == Citizens::kNowhere) continue;
        const auto& walker = map.nativeWalkers[record.walker - 1];
        const auto model = models.find(walker.model);
        record.start = placement[record.start]; record.target = placement[record.target];
        if (record.home != Citizens::kNowhere) record.home = placement[record.home];
        if (record.work != Citizens::kNowhere) record.work = placement[record.work];
        const auto trip = Citizens::nativeTrip(id, record);
        if (!trip || model == models.end() || record.target == Citizens::kNowhere || record.start == Citizens::kNowhere) continue;
        SavedWalker saved; saved.trip = *trip; saved.kind = static_cast<std::uint8_t>(record.flags & 7);
        Vec3 destination = city_.placements[record.target].position;
        if (state == 0x120) {
            saved.state = static_cast<std::uint8_t>(Citizens::State::ToCar);
            const auto segment = citizens_->roadAccess(record.start);
            const Vec3 kerb = segment == RoadNetwork::kNone ? city_.placements[record.start].position : network_->segments()[segment].to;
            destination = citizens_->parkingPosition(id).value_or(kerb);
        } else if (state == 0x220) saved.state = static_cast<std::uint8_t>(Citizens::State::FromCar);
        if (!citizens_->restoreWalking(saved, false) ||
            !pedestrians_->resumeNativeWalk(id, model->second, walker.position, walker.yaw, destination, walker.route)) continue;
        citizens_->restoreWalking(saved);
        ++walking;
    }
    for (std::uint32_t i = 0; i < map.nativeWalkers.size(); ++i) {
        if (referenced.contains(i + 1)) continue;
        const auto& walker = map.nativeWalkers[i];
        const auto model = models.find(walker.model);
        if (model != models.end() && pedestrians_->resumeNativeStroller(model->second, walker.position, walker.yaw, walker.route)) ++strollers;
    }
    if (!strollers) pedestrians_->setStrollers(citizens_->count() / 50);
    log::info("save: resumed " + std::to_string(walking) + " native pedestrians and " + std::to_string(strollers) + " strollers");
}

void Simulation::restoreServices() {
    const auto& state=*city_.map.services;
    clock_=state.clock; fireClock_=state.fireClock; nextServiceCall_=state.nextCall;
    nextFire_=state.nextFire; fireForced_=state.forced;
    fireRandom_.restoreState(state.fireRandom); serviceRandom_.restoreState(state.serviceRandom);
    std::vector<std::uint32_t> placements(city_.map.items.size(),Citizens::kNowhere);
    for(std::uint32_t i=0;i<city_.placements.size();++i) placements[city_.placements[i].item]=i;
    std::unordered_map<std::string,std::uint16_t> models;
    for(std::size_t i=0;i<traffic_->models().size();++i) models.try_emplace(carModel(static_cast<int>(i)),static_cast<std::uint16_t>(i));
    std::unordered_map<std::uint32_t,std::uint32_t> cars;
    for(const auto& saved:state.cars) {
        const auto model=models.find(saved.model);
        if(model==models.end()) continue;
        const auto id=traffic_->restoreMotion(model->second,saved.motion,Traffic::kNone,saved.tint,true,saved.emergency);
        if(id!=Traffic::kNone) cars.emplace(saved.id,id);
    }
    std::unordered_set<std::uint32_t> used;
    for(const auto& saved:state.calls) {
        const auto base=std::find_if(serviceBases_.begin(),serviceBases_.end(),[&](const auto& b){
            return b.placement==placements[saved.base] && static_cast<unsigned>(b.duty)==saved.duty;
        });
        const auto car=cars.find(saved.car);
        if(base==serviceBases_.end() || car==cars.end() || placements[saved.target]==Citizens::kNowhere) continue;
        serviceCalls_.push_back({car->second,static_cast<std::uint32_t>(base-serviceBases_.begin()),placements[saved.target],saved.age,saved.stopTime,saved.returning});
        used.insert(car->second);
    }
    for(const auto& saved:state.fires) {
        if(placements[saved.building]==Citizens::kNowhere) continue;
        Fire fire; fire.id=saved.id; fire.placement=placements[saved.building]; fire.position=saved.position;
        fire.left=saved.left; fire.age=saved.age; fire.fighting=saved.fighting; fire.dispatched=saved.dispatched;
        if(fire.dispatched) {
            fire.station=traffic_->resolveSegment(saved.station);
            if(fire.station==Traffic::kNone) fire.dispatched=false;
        }
        for(const auto& [key,halt]:saved.waiting) {
            const auto segment=traffic_->resolveSegment(key);
            if(segment!=Traffic::kNone && halt>=0 && halt<=network_->segments()[segment].length)
                fire.waiting.emplace_back(segment,halt);
        }
        for(const auto old:saved.engines)
            if(const auto found=cars.find(old);found!=cars.end()) {
                fire.engines.push_back(found->second); used.insert(found->second);
            }
        fires_.push_back(std::move(fire));
    }
    for(const auto old:state.returning) if(const auto found=cars.find(old);found!=cars.end()) {
        returningEngines_.push_back(found->second); used.insert(found->second);
    }
    restoreAccidents(cars,placements,used);
    for(const auto& [old,id]:cars) if(!used.contains(id)) traffic_->remove(id);
    if(used.size()!=state.cars.size()) log::warning("save: some service vehicles could not be restored");
    if(state.runtime) {
        citizens_->setDate(state.runtime->citizenDate,state.runtime->dayLength);
        if(state.runtime->realisticTime) citizens_->restoreClock(hour_,dayInfo(state.runtime->citizenDate,city_.location.region));
        citizens_->restoreRandomState(state.runtime->citizensRandom);
        traffic_->restoreRandomState(state.runtime->trafficRandom);
        transit_->restoreRandomState(state.runtime->transitRandom);
    }
}

void Simulation::resetNativeTraffic() {
    if (!nativeTrafficRestored_) return;
    // The original presimulation script requests this only when beginning a
    // campaign. A resumed game keeps its imported road vehicles.
    std::vector<std::uint32_t> driving;
    for (const auto& car : traffic_->cars())
        if (car.driver != Traffic::kNone) driving.push_back(car.id);
    for (const auto id : driving) traffic_->remove(id);
    transit_->resetNativeTraffic(*traffic_, city_.map.lines);
    pedestrians_->resetNativeTraffic();
    pedestrians_->setStrollers(citizens_->count() / 50);
    citizens_->resetNativeTraffic(true);
    world_->clearNativeVehicles();
    nativeTrafficRestored_ = false;
}

std::optional<VehicleMotion> Simulation::nativeMotion(const GridMap::NativeVehicle& vehicle, std::uint32_t destination, float halt,
                                                       RoadNetwork::Way way, std::uint32_t variety, bool recordedDestination) {
    if (destination == RoadNetwork::kNone && !recordedDestination) return std::nullopt;
    auto path = network_->resolveNativePath(vehicle, way);
    std::optional<RoadNetwork::NativePath> continued;
    if (!path && recordedDestination && std::isfinite(vehicle.distance) && vehicle.distance >= 0) {
        // Native motion can be saved between crossing a segment boundary
        // and advancing the route cursor. Resolve its recorded direction
        // first, then carry the excess distance along the connected path.
        auto record = vehicle;
        record.distance = 0;
        auto candidate = network_->resolveNativePath(record, way, RoadNetwork::kNone, true);
        // Garage junctions may insert a short intermediate road segment
        // between the saved rear reference and the original entrance.
        if (!candidate && record.next) {
            record.next = 0;
            auto entrance = network_->resolveNativePath(record, way, RoadNetwork::kNone, true);
            if (entrance) {
                for (auto rear : network_->nativeTileSegments(vehicle.next)) {
                    const auto bridge = network_->route(rear, entrance->segments[entrance->at], 0);
                    if (bridge.size() < 2 || bridge.size() > 4) continue;
                    float distance = 0;
                    for (std::size_t i = 0; i + 1 < bridge.size(); ++i) distance += network_->segments()[bridge[i]].length;
                    if (distance > 18) continue;
                    entrance->segments.insert(entrance->segments.begin(), bridge.begin(), bridge.end() - 1);
                    entrance->at += bridge.size() - 1;
                    candidate = std::move(entrance);
                    break;
                }
            }
        }
        if (candidate && candidate->segments.size() - candidate->at - 1 == vehicle.routeAhead.size()) {
            float distance = vehicle.distance;
            while (candidate->at + 1 < candidate->segments.size() && distance > network_->segments()[candidate->segments[candidate->at]].length) {
                distance -= network_->segments()[candidate->segments[candidate->at]].length;
                ++candidate->at;
            }
            if (distance <= network_->segments()[candidate->segments[candidate->at]].length + 0.1f) {
                candidate->distance = std::min(distance, network_->segments()[candidate->segments[candidate->at]].length);
                continued = std::move(candidate);
                path = continued;
            }
        }
    }
    if (!path && way == RoadNetwork::Air) {
        const auto& map = city_.map;
        path = network_->resolveNativeHelicopter(vehicle,
            {map.width * map.cellSize * 0.5f, 0, map.depth * map.cellSize * 0.5f}, destination);
    }
    if (!path) return std::nullopt;
    std::vector<std::uint32_t> route;
    bool usingRecorded = false;
    if (destination != RoadNetwork::kNone) {
        route = network_->route(path->segments.back(), destination, variety);
        while (route.empty() && path->segments.size() > path->at + 1) {
            path->segments.pop_back();
            route = network_->route(path->segments.back(), destination, variety);
        }
    }
    if (route.empty() && recordedDestination) {
        // A native private driver can be on a valid road route even when
        // OpenCiM has no nearby road-access node for the destination building.
        // Resume the entire saved forward path if no continuation can be found.
        auto original = continued ? continued : network_->resolveNativePath(vehicle, way, RoadNetwork::kNone, true);
        if (original && (continued || original->segments.size() - original->at - 1 == vehicle.routeAhead.size())) {
            path = std::move(original);
            route.push_back(path->segments.back());
            usingRecorded = true;
        }
    }
    if (route.empty()) return std::nullopt;
    VehicleMotion state;
    const auto planned = usingRecorded ? std::min(path->segments.size(), path->at + 13) : path->segments.size();
    for (std::size_t i = 0; i < planned; ++i) state.path.push_back(traffic_->savedSegment(path->segments[i]));
    state.at = static_cast<std::uint32_t>(path->at);
    for (std::size_t i = path->at; i < path->segments.size(); ++i) state.route.push_back(traffic_->savedSegment(path->segments[i]));
    state.planned = static_cast<std::uint32_t>(planned - path->at);
    for (std::size_t i = 1; i < route.size(); ++i) state.route.push_back(traffic_->savedSegment(route[i]));
    state.s = path->distance;
    state.speed = vehicle.speed * city_.map.cellSize;
    state.halt = halt;
    return state;
}

void Simulation::restoreNativeLines() {
    const auto& map = city_.map;
    if (transit_->lines().size() != map.lines.size()) return;
    for (std::size_t i = 0; i < map.lines.size(); ++i) {
        const auto& saved = map.lines[i];
        const auto& line = transit_->lines()[i];
        if (line.vehicles.size() != saved.vehicles.size() || line.stops.size() != saved.stops.size() || line.stops.empty()) continue;
        std::map<std::uint32_t, Transit::Line::Use> use;
        for (const auto& u : saved.nativeHistory.use)
            if (const auto site = siteOf(u.item); site != Transit::kNone)
                use[site] = {static_cast<std::size_t>(u.carried), u.waited};
        transit_->restoreLineHistory(line.id, line.closed, line.serviceOpen,
            std::isfinite(saved.ticket) && saved.ticket >= 0 ? std::optional<float>(saved.ticket) : std::nullopt,
            saved.nativeHistory.carried, 0, saved.nativeHistory.waited, std::move(use));
        for (std::size_t j = 0; j < saved.vehicles.size(); ++j) {
            const auto& record = saved.vehicles[j];
            transit_->setCondition(line.id, j, line.vehicles[j].condition, std::nullopt, record.nativeCarried);
            if (!record.nativeVehicle || record.nativeVehicle > map.nativeVehicles.size() || !line.active) continue;
            const auto next = record.nativeStandingStop ? record.nativeStandingStop : record.nativeNextStop;
            if (!next || next > line.stops.size()) continue;
            const auto stop = line.stops[next - 1];
            const auto& site = transit_->sites()[stop];
            std::optional<VehicleMotion> motion;
            if (!record.nativeStandingStop) {
                const auto& vehicle = map.nativeVehicles[record.nativeVehicle - 1];
                motion = nativeMotion(vehicle, site.segment, site.halt, site.way, 0);
                if (!motion && site.alternative != RoadNetwork::kNone)
                    motion = nativeMotion(vehicle, site.alternative, site.alternativeHalt, site.way, 0);
            }
            transit_->restoreNativeVehicle(line.id, j, stop,
                std::isfinite(record.nativeTimer) ? record.nativeTimer : 0, motion, *traffic_);
        }
    }
}

void Simulation::restoreNativeWorld() {
    const auto& map = city_.map;
    world_->prepareNativeFlights(map);
    std::unordered_set<std::uint32_t> following;
    for (const auto& vehicle : map.nativeVehicles)
        if (vehicle.nextUnit) following.insert(vehicle.nextUnit);
    std::size_t resumed = 0, trains = 0, boats = 0, resumedBoats = 0, planes = 0, resumedPlanes = 0;
    for (std::uint32_t head = 1; head <= map.nativeVehicles.size(); ++head) {
        const auto& vehicle = map.nativeVehicles[head - 1];
        if (following.contains(head) || vehicle.leader) continue;
        if (vehicle.model.starts_with("aircraft")) {
            ++planes;
            if (world_->restoreNativePlane(map, head, worldComposition(map.nativeComposition(head)))) ++resumedPlanes;
            continue;
        }
        if ((vehicle.current >> 24) == 0x7f && (vehicle.model == "tug-01-a" || vehicle.model.starts_with("cargo-ship"))) {
            ++boats;
            if (world_->restoreNativeBoat(map, head, worldComposition(map.nativeComposition(head)))) ++resumedBoats;
            continue;
        }
        if (vehicle.model != "steam-locomotive" && vehicle.model != "diesel-locomotive" && vehicle.model != "eltrain-engine") continue;
        ++trains;
        auto names = map.nativeComposition(head);
        if (names.empty()) continue;
        const bool passenger = std::any_of(names.begin(), names.end(), [](const auto& name) {
            return name.starts_with("passenger-carriage") || name == "eltrain-carriage";
        });
        if (names.size() > 1 && names.front() == "eltrain-engine" && names.back() == names.front()) names.back().insert(0, "!");
        const auto kind = passenger ? WorldVehicles::Kind::PassengerTrain : WorldVehicles::Kind::CargoTrain;
        if (world_->restoreNativeTrain(map, head, kind, worldComposition(names))) ++resumed;
    }
    if (resumed || resumedBoats || resumedPlanes) world_->setEnabled(true);
    log::info("save: resumed " + std::to_string(resumed) + " of " + std::to_string(trains) + " native autonomous trains");
    log::info("save: resumed " + std::to_string(resumedBoats) + " of " + std::to_string(boats) + " native autonomous boats");
    log::info("save: resumed " + std::to_string(resumedPlanes) + " of " + std::to_string(planes) + " native autonomous aircraft");
}

void Simulation::restoreNativeDrivers(const std::vector<GridMap::NativeCitizen>& citizens) {
    const auto& vehicles = city_.map.nativeVehicles;
    if (vehicles.empty()) return;
    std::unordered_map<std::string, std::uint16_t> models;
    std::map<std::vector<std::string>, std::uint16_t> compositions;
    for (std::size_t i = 0; i < traffic_->models().size(); ++i) {
        models.try_emplace(carModel(static_cast<int>(i)), static_cast<std::uint16_t>(i));
        compositions.try_emplace(carUnits(static_cast<int>(i)), static_cast<std::uint16_t>(i));
    }
    std::unordered_set<std::uint32_t> used;
    std::size_t driving = 0;
    for (std::uint32_t id = 0; id < citizens.size(); ++id) {
        const auto& record = citizens[id];
        if ((record.flags & 0x3f0) != 0x20 || (record.flags & 0x100000) || !record.vehicle || record.vehicle > vehicles.size()) continue;
        ++driving;
        if (used.contains(record.vehicle)) continue;
        const auto& vehicle = vehicles[record.vehicle - 1];
        const auto model = compositions.find(city_.map.nativeComposition(record.vehicle));
        const auto trip = Citizens::nativeTrip(id, record);
        if (model == compositions.end() || !trip || !citizens_->restoreDriving(*trip, model->second, -1, false)) continue;
        const auto state = nativeMotion(vehicle, citizens_->roadAccess(record.target), 0, RoadNetwork::Road, record.id, true);
        if (!state) continue;
        const auto& def = *kinds_[traffic_->models()[model->second].units.front().kind].def;
        const Vec3 tint = def.colorMap.empty() ? Vec3{1, 1, 1} : palettes_.pick(def.colorMap, id, 77);
        const int ownedModel = citizens_->info(id).car;
        if (traffic_->restoreMotion(model->second, *state, id, tint) == Traffic::kNone) continue;
        citizens_->restoreDriving(*trip, model->second, ownedModel);
        used.insert(record.vehicle);
    }
    log::info("save: resumed " + std::to_string(used.size()) + " of " + std::to_string(driving) + " native drivers");
    std::size_t parked = 0, parking = 0;
    for (std::size_t i = 0; i < traffic_->models().size(); ++i)
        if (const auto kind = traffic_->models()[i].parkedKind)
            models.try_emplace(kinds_[*kind].def->name, static_cast<std::uint16_t>(i));
    for (std::uint32_t id = 0; id < citizens.size(); ++id) {
        const auto& record = citizens[id];
        if (!(record.flags & 0x100000) || !record.vehicle || record.vehicle > vehicles.size()) continue;
        ++parking;
        if (used.contains(record.vehicle)) continue;
        const auto& vehicle = vehicles[record.vehicle - 1];
        const auto model = models.find(vehicle.model);
        if (model != models.end() && !vehicle.next && citizens_->restoreNativeParking(id, model->second, vehicle.current)) {
            ++parked;
            used.insert(record.vehicle);
        }
    }
    log::info("save: resumed " + std::to_string(parked) + " of " + std::to_string(parking) + " native parked vehicles");
}

void Simulation::restoreDrivers() {
    const auto& map=city_.map;
    std::vector<std::uint32_t> placement(map.items.size(),Citizens::kNowhere);
    for(std::uint32_t i=0;i<city_.placements.size();++i) placement[city_.placements[i].item]=i;
    std::unordered_map<std::string,int> models;
    std::map<std::vector<std::string>, int> compositions;
    for(std::size_t i=0;i<traffic_->models().size();++i) {
        models.try_emplace(carModel(static_cast<int>(i)),static_cast<int>(i));
        compositions.try_emplace(carUnits(static_cast<int>(i)),static_cast<int>(i));
    }
    for(const auto& saved:map.drivers) {
        auto trip=saved.trip;
        trip.start=placement[trip.start]; trip.target=placement[trip.target];
        const auto head=models.find(saved.model), own=models.find(saved.ownedModel);
        const auto composition = compositions.find(saved.units);
        const int model = saved.units.empty() ? (head == models.end() ? -1 : head->second) :
            (composition == compositions.end() ? -1 : composition->second);
        const int owned=own==models.end() ? -1 : own->second;
        if(model<0 || (!saved.ownedModel.empty() && owned<0) ||
           !citizens_->restoreDriving(trip,model,owned,false)) {
            log::warning("save: driver identity could not be restored");
            continue;
        }
        if(saved.motion && traffic_->restoreMotion(static_cast<std::uint16_t>(model),*saved.motion,trip.citizen,saved.tint)==Traffic::kNone) {
            log::warning("save: private vehicle route could not be restored");
            continue;
        }
        citizens_->restoreDriving(trip,model,owned);
        if(!saved.motion) traffic_->restoreArrival(trip.citizen);
    }
}

void Simulation::restoreWalkers() {
    const auto& map=city_.map;
    std::vector<std::uint32_t> placement(map.items.size(),Citizens::kNowhere), site(map.items.size(),Transit::kNone);
    for(std::uint32_t i=0;i<city_.placements.size();++i) placement[city_.placements[i].item]=i;
    for(const auto& [stop,item]:stopItems_) if(item<site.size()) site[item]=stop;
    for(const auto& saved:map.walkers) {
        auto walker=saved;
        walker.trip.start=placement[walker.trip.start]; walker.trip.target=placement[walker.trip.target];
        bool valid=walker.journey.empty() || transit_->lines().size()==map.lines.size();
        for(auto& leg:walker.journey) {
            if(!valid || leg.line>=transit_->lines().size()) { valid=false; break; }
            leg.line=transit_->lines()[leg.line].id; leg.from=site[leg.from]; leg.to=site[leg.to];
            const auto* line=transit_->line(leg.line);
            if(std::find(line->stops.begin(),line->stops.end(),leg.from)==line->stops.end() || std::find(line->stops.begin(),line->stops.end(),leg.to)==line->stops.end()) { valid=false; break; }
        }
        if(walker.phase!=2) {
            bool modelFound=false;
            for(std::size_t i=0;i<pedestrians_->models().size();++i) if(walkerModel(static_cast<std::uint16_t>(i))==walker.model) {
                walker.person.model=static_cast<std::uint16_t>(i); modelFound=true; break;
            }
            valid=valid && modelFound;
        }
        if(valid && citizens_->restoreWalking(walker,false) && pedestrians_->restoreWalk(walker.person,walker.phase,false)) {
            citizens_->restoreWalking(walker); pedestrians_->restoreWalk(walker.person,walker.phase);
        } else log::warning("save: pedestrian journey could not be restored");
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
            vehicles.push_back({t.price, t.fuel, t.electricity, t.transport, t.operatingPremium});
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
    if (const auto place = standing(item); place && (place->def->covers || place->def->paved)) groundChanges_.push_back({*place, false});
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

Simulation::Thing Simulation::wholeOf(Thing thing, bool bulldozer) const {
    if (thing == kNothing || (!(thing & kBuiltThing) && (thing & kStopThing))) return thing;
    return metro_->rootOf(thing, bulldozer);
}

std::vector<Simulation::Thing> Simulation::partsOf(Thing thing, bool every) const {
    thing = wholeOf(thing, true);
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
    thing = wholeOf(thing, true);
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
    const auto plan = planDemolition(thing);
    refusal_ = plan.refusal;
    if (!refusal_.empty()) return false;
    build(plan);
    return true;
}

MetroLayout::Plan Simulation::planDemolition(Thing thing) const {
    auto plan = metro_->planRemoval(thing);
    for (const std::uint32_t id : plan.removed)
        if (const auto site = siteOf(id); site != Transit::kNone && transit_->used(site)) plan.refusal = "A line stops there.";
    // A stop of a line on rails or a road that goes without another piece in its place.
    for (const auto& [stop, position, way] : stopsOnRemoved(plan))
        if (transit_->used(stop) && !replacedUnder(plan, position, way)) plan.refusal = "A line stops there.";
    return plan;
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
    // A neighbouring straight can become a buffer with no stop sites.
    // Use the same tile geometry and two-metre reach as build() when
    // relocating a stop, so an active line cannot retain a retired site.
    RoadNetwork replacement;
    for (const auto& piece : plan.pieces) {
        const auto& def = *piece.def;
        if (def.generatedDiagonal || !(isCarRoad(def) || isTramTrack(def) || isMetroTrack(def) || isMonorail(def))) continue;
        const auto place = metro_->place(piece);
        replacement.addObject(def, metroLanes(def), place.position, place.yaw, city_.map.cellSize);
    }
    for (const auto& site : replacement.stopSites())
        if (site.way == way && length(site.position - position) < 2.0f) return true;
    return false;
}

void Simulation::build(const MetroLayout::Plan& plan) {
    // Stops on rails or roads that are replaced move onto the new pieces, as
    // with layRails; those left without any go.
    const auto kept = stopsOnRemoved(plan);
    bool removedStreet = false;
    for (const std::uint32_t id : plan.removed) {
        if (const auto* def = metro_->defOf(id); def && isCarRoad(*def)) removedStreet = true;
        if (const std::uint32_t site = siteOf(id); site != Transit::kNone) dropStop(site);
        if (id & MetroLayout::kLaid) {
            LaidMetro& m = metroLaid_[id & ~MetroLayout::kLaid];
            if (m.laneCount) network_->removeLanes(m.firstLane, m.laneCount);
            m.removed = true;
            if (m.place.def && (m.place.def->covers || m.place.def->paved)) groundChanges_.push_back({m.place, false});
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
        if (piece.def->covers || piece.def->paved) groundChanges_.push_back({m.place, true});
        const std::uint32_t index = ids[i] & ~MetroLayout::kLaid;
        if (metroLaid_.size() <= index) metroLaid_.resize(index + 1);
        metroLaid_[index] = m;
    }
    network_->addFlights(city_.map.cellSize);
    network_->connect();
    traffic_->grow();
    if (removedStreet || std::any_of(plan.pieces.begin(), plan.pieces.end(), [](const auto& p) { return isTramRoad(p.def->variation); })) {
        traffic_->reconcileRemovedLanes();
        citizens_->refreshRoadAccess(*network_);
    }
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

std::optional<Simulation::Thing> Simulation::timelineFind(const Timeline::ItemRef& ref, bool exact, const std::unordered_set<Thing>* skip) const {
    const auto it = timelineCells_.find(cellKey(ref.x, ref.z));
    if (it == timelineCells_.end()) return std::nullopt;
    for (const Thing t : it->second) {
        if (skip && skip->contains(t)) continue; // going already: the next one of that name there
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

Simulation::TimelineReport Simulation::applyTimeline(const Timeline& timeline, std::uint32_t to, City* ground) {
    TimelineReport report;
    if (to <= timelineDay_) return report;
    const auto actions = timeline.ordered(timelineDay_ + 1, to);
    timelineDay_ = to;
    if (actions.empty()) return report;
    const GridMap& map = city_.map;
    indexTimeline();
    const auto alive = [&](Thing t) {
        if (t & kBuiltThing) return (t & ~kBuiltThing) < metroLaid_.size() && !metroLaid_[t & ~kBuiltThing].removed;
        return t < map.items.size() && !itemGone_[t];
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
    // The ground under what comes is shaped and locked as it is created
    // (FUN_100e9730), before what it deletes is looked for.
    const auto fit = [&](const MetroLayout::Piece& piece, std::uint32_t flags) {
        if (!ground) return false;
        MetroLayout::Held h;
        h.def = piece.def;
        h.x = piece.x, h.z = piece.z, h.rotation = piece.rotation & 3, h.height = piece.height;
        h.flags = piece.def->flags | flags;
        std::uint32_t lock = h.flags;
        bool onBridge = false;
        const ObjectDef* up = piece.parent != MetroLayout::kNone ? plan.pieces[piece.parent].def
                              : piece.parentId != MetroLayout::kNone ? metro_->defOfId(piece.parentId) : nullptr;
        if (up) {
            if (piece.def->typeCode >= 10 && piece.def->typeCode <= 12) lock = (lock | 0xc000) & up->flags;
            onBridge = (up->flags & 0xc000) != 0;
        }
        std::uint32_t x0 = UINT32_MAX, z0 = UINT32_MAX, x1 = 0, z1 = 0;
        MetroLayout::fitGround(h, lock, onBridge, ground->map, [&](std::uint32_t x, std::uint32_t z) {
            x0 = std::min(x0, x), z0 = std::min(z0, z), x1 = std::max(x1, x + 1), z1 = std::max(z1, z + 1);
        });
        // A corner moves the cells round it.
        if (!x1) return false;
        ground->changedCells.push_back({x0 ? x0 - 1 : 0, z0 ? z0 - 1 : 0, std::min(x1 + 1, ground->map.width), std::min(z1 + 1, ground->map.depth)});
        return true;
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
            // FUN_10105a50: a road, a rail or a building takes the place of what
            // stands there, the player's things too; anything else is left out.
            MetroLayout::Piece piece{def, a->item.x, a->item.z, a->item.height, a->item.rotation & 3};
            const auto hang = [&] {
                piece.parent = piece.parentId = MetroLayout::kNone;
                if (!a->parent) return true;
                if (const auto k = pending(*a->parent, false)) piece.parent = *k;
                else if (const auto t = timelineFind(*a->parent, false); t && !going.contains(*t)) piece.parentId = *t;
                else return false; // the engine skips it too
                return true;
            };
            if (!hang()) {
                ++report.missing;
                break;
            }
            MetroLayout::Arrival arrival = metro_->arrival(piece, a->item.flags, plan.pieces, going);
            if (arrival.planned && !arrival.leftOut) {
                flush(); // what the same day brought before goes again
                hang();
                arrival = metro_->arrival(piece, a->item.flags, plan.pieces, going);
            }
            if (arrival.leftOut) {
                ++report.leftOut;
                break;
            }
            piece.texture = static_cast<int>(a->item.flags & 3);
            piece.flags = a->item.flags & ~3u;
            piece.loose = !(a->item.flags & kPartFlag); // FUN_10105a50 goes up to the whole only through parts
            // What it deletes is looked for on the ground as it is now.
            if (fit(piece, a->item.flags)) {
                arrival = metro_->arrival(piece, a->item.flags, plan.pieces, going);
                // The ground it shaped may let it delete a piece of the day's plan too.
                if (arrival.planned) {
                    flush();
                    hang();
                    arrival = metro_->arrival(piece, a->item.flags, plan.pieces, going);
                }
            }
            for (const std::uint32_t id : arrival.taken) take(id);
            // The optional items round it stand on the ground as it is now: a
            // piece of the plan moves; another item is laid again at that height.
            for (const auto& [id, height] : arrival.settled) {
                if (id >= MetroLayout::kPlanned) {
                    plan.pieces[id - MetroLayout::kPlanned].height = height;
                    refs[id - MetroLayout::kPlanned].height = static_cast<std::int16_t>(height);
                    continue;
                }
                if (going.contains(id) || !alive(id)) continue;
                const auto at = metro_->held(id);
                // Alone: what hangs on something, or has something hanging on it, stays.
                if (!at.def || at.parent != MetroLayout::kNone || metro_->familyOf(id, true).size() > 1) continue;
                Timeline::ItemRef ref = metro_->refOf(id);
                if (!(id & kBuiltThing)) ref.flags = city_.map.items[id].flags;
                else if (metroLaid_[id & ~kBuiltThing].ref) ref = *metroLaid_[id & ~kBuiltThing].ref;
                going.insert(id);
                plan.removed.push_back(id);
                MetroLayout::Piece moved{at.def, at.x, at.z, height, at.rotation};
                moved.texture = static_cast<int>(ref.flags & 3);
                moved.flags = ref.flags & ~3u;
                ref.height = static_cast<std::int16_t>(height);
                plan.pieces.push_back(moved);
                refs.push_back(ref);
            }
            plan.pieces.push_back(piece);
            refs.push_back(a->item);
            ++report.added;
            break;
        }
        case Timeline::Value: {
            // FUN_101041e0: the item's own flags, its texture variation among
            // them; the editor records it after the item it paints.
            if (const auto k = pending(a->item, true)) {
                plan.pieces[*k].texture = static_cast<int>(a->value & 3);
                ++report.valued;
            } else if (const auto t = timelineFind(a->item, true); t && (*t & kBuiltThing)) {
                metroLaid_[*t & ~kBuiltThing].place.variation = a->value & 3;
                ++report.valued;
            } else {
                ++report.skipped; // an item of the map keeps the texture it was drawn with
            }
            break;
        }
        case Timeline::WaterProfile:
            if (!ground || a->value > 2) {
                ++report.skipped;
                break;
            }
            flush();
            if (const auto area = ground->map.setWaterKind(a->item.x, a->item.z, static_cast<GridMap::WaterKind>(a->value))) {
                ground->changedCells.push_back(*area);
                ++report.strokes;
            }
            break;
        case Timeline::Ground:
            if (!ground) {
                ++report.skipped;
                break;
            }
            // The brush works on the ground as the pieces before it left it.
            flush();
            if (const auto area = Timeline::stroke(ground->map, *a); area[2] > area[0] && area[3] > area[1]) ground->changedCells.push_back(area);
            ++report.strokes;
            break;
        case Timeline::Remove: {
            if (pending(a->item, false)) flush();
            if (const auto t = timelineFind(a->item, false, &going)) {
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
            ++report.skipped; // water: not during the game here
            break;
        }
    }
    flush();
    // What a new road or building took the place of goes as it is (FUN_10105a50
    // removes it, FUN_100bff60): the roads that led there are not closed.
    return report;
}

std::optional<std::uint32_t> Simulation::timelineConflict(const Timeline& timeline, std::uint32_t from, std::uint32_t to) {
    indexTimeline();
    for (const auto& [day, a] : timeline.ordered(from, to)) {
        std::vector<std::uint32_t> going;
        if (a->type == Timeline::Remove) {
            if (const auto t = timelineFind(a->item, false)) going = metro_->familyOf(*t, true);
        } else if (a->type == Timeline::Add) {
            const ObjectDef* def = city_.catalog.find(a->item.name);
            if (!def) continue;
            for (const std::uint32_t id : metro_->arrival({def, a->item.x, a->item.z, a->item.height, a->item.rotation & 3}, a->item.flags, {}, {}).taken)
                for (const std::uint32_t part : metro_->familyOf(id, true)) going.push_back(part);
        }
        for (const std::uint32_t id : going) {
            if (const std::uint32_t site = siteOf(id); site != Transit::kNone && !transit_->stops()[site].original && conflicts_.insert(site).second) return site;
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
    // As far as the models go: 5 m for a bus shelter, 7, 10 and 14 m for the
    // tram platforms (the diagonal ones reach a little further).
    const float reach = s.way != RoadNetwork::Tram ? 6.0f : s.road == RoadNetwork::StopSite::Road::Avenue ? 14.0f : s.road == RoadNetwork::StopSite::Road::Large ? (s.diagonal ? 14.0f : 10.0f) : 8.5f;
    const auto profile = stopProfile(s, reach);
    const bool flat = std::all_of(profile.begin(), profile.end(), [](const auto& p) { return std::abs(p.second) < 0.02f; });
    a.kind = flat ? static_cast<std::uint16_t>(kind) : bentStop(kind, s.diagonal, profile);
    a.position = s.position;
    a.yaw = s.yaw;
    return a;
}

namespace {
/// Height of a stop's profile `at` metres along it.
float profileHeight(const std::vector<std::pair<float, float>>& profile, float at) {
    if (profile.empty()) return 0;
    if (at <= profile.front().first) return profile.front().second;
    for (std::size_t i = 1; i < profile.size(); ++i)
        if (at <= profile[i].first) {
            const auto &a = profile[i - 1], &b = profile[i];
            return a.second + (b.second - a.second) * (at - a.first) / std::max(b.first - a.first, 1e-4f);
        }
    return profile.back().second;
}
} // namespace

std::vector<std::pair<float, float>> Simulation::stopProfile(const RoadNetwork::StopSite& site, float reach) const {
    const auto& segments = network_->segments();
    const RoadNetwork::Segment& start = segments[site.segment];
    const float n = std::max(std::hypot(start.fromTangent.x, start.fromTangent.z), 1e-4f);
    const float dx = start.fromTangent.x / n, dz = start.fromTangent.z / n;
    const auto along = [&](Vec3 p) { return (p.x - site.position.x) * dx + (p.z - site.position.z) * dz; };
    std::vector<std::pair<float, float>> out{{along(start.from), start.from.y}};
    // On along the lane, the straightest way, then back.
    for (const bool ahead : {true, false}) {
        std::uint32_t at = site.segment;
        if (!ahead) std::reverse(out.begin(), out.end());
        for (int k = 0; k < 16; ++k) {
            const RoadNetwork::Segment* s = &segments[at];
            if (ahead || k) {
                const Vec3 end = ahead ? s->to : s->from;
                const float x = along(end);
                if (ahead ? x > out.back().first + 0.05f : x < out.back().first - 0.05f) out.emplace_back(x, end.y);
                else if (k) break; // it turns away
                if (std::abs(x) > reach) break;
            }
            std::uint32_t best = RoadNetwork::kNone;
            float straightest = 0.8f;
            for (std::uint32_t i = 0; i < (ahead ? s->nextCount : s->previousCount); ++i) {
                const std::uint32_t j = ahead ? network_->next(*s, i) : network_->previous(*s, i);
                const Vec3 t = ahead ? segments[j].fromTangent : segments[j].toTangent;
                if (const float d = t.x * dx + t.z * dz; d > straightest) straightest = d, best = j;
            }
            if (best == RoadNetwork::kNone) break;
            at = best;
        }
    }
    std::reverse(out.begin(), out.end());
    const float middle = profileHeight(out, 0);
    const std::pair first{-reach, profileHeight(out, -reach)}, last{reach, profileHeight(out, reach)};
    std::erase_if(out, [&](const auto& p) { return std::abs(p.first) >= reach - 0.05f; });
    out.insert(out.begin(), first);
    out.push_back(last);
    for (auto& p : out) p.second -= middle;
    return out;
}

std::uint16_t Simulation::bentStop(int kind, bool diagonal, const std::vector<std::pair<float, float>>& profile) const {
    std::vector<int> shape;
    for (const auto& [x, y] : profile) shape.insert(shape.end(), {static_cast<int>(std::lround(x * 10)), static_cast<int>(std::lround(y * 50))});
    const auto [it, made] = bentStops_.try_emplace({kind, std::move(shape)}, static_cast<std::uint16_t>(kind));
    if (!made) return it->second;
    const ObjectDef& flat = *kinds_[static_cast<std::size_t>(kind)].def;
    auto mesh = std::make_shared<ObjectMesh>();
    try {
        *mesh = ObjectMesh::parse(vfs_.read(flat.meshPath));
    } catch (const std::exception& e) {
        log::warning("stop on a slope: " + std::string(e.what()));
        return it->second;
    }
    mesh->secondary = {};
    // The vehicle passes towards the model's +x, between +x and -z on a diagonal.
    const float ax = diagonal ? std::sqrt(0.5f) : 1.0f, az = diagonal ? -ax : 0.0f;
    const auto along = [&](const Vertex& v) { return v.position.x * ax + v.position.z * az; };
    Mesh& m = mesh->mesh;
    m.skin.clear();
    // Cut where the way bends, for a platform that goes on past its tile.
    for (std::size_t p = 1; p + 1 < profile.size(); ++p) {
        const float before = (profile[p].second - profile[p - 1].second) / (profile[p].first - profile[p - 1].first);
        const float after = (profile[p + 1].second - profile[p].second) / (profile[p + 1].first - profile[p].first);
        if (std::abs(before - after) < 0.01f) continue;
        const float x = profile[p].first;
        std::vector<std::uint32_t> indices;
        for (SubMesh& part : m.subMeshes) {
            const auto first = static_cast<std::uint32_t>(indices.size());
            for (std::uint32_t i = part.firstIndex; i + 2 < part.firstIndex + part.indexCount; i += 3) {
                // Each side of the cut as a fan, in the triangle's own order.
                for (const float side : {-1.0f, 1.0f}) {
                    std::vector<std::uint32_t> kept;
                    for (std::uint32_t k = 0; k < 3; ++k) {
                        const std::uint32_t a = m.indices[i + k], b = m.indices[i + (k + 1) % 3];
                        const float da = (along(m.vertices[a]) - x) * side, db = (along(m.vertices[b]) - x) * side;
                        if (da >= 0) kept.push_back(a);
                        if ((da > 0 && db < 0) || (da < 0 && db > 0)) {
                            const float t = da / (da - db);
                            const Vertex va = m.vertices[a], vb = m.vertices[b];
                            Vertex cut = va;
                            cut.position = va.position + (vb.position - va.position) * t;
                            cut.normal = normalize(va.normal + (vb.normal - va.normal) * t);
                            cut.uv = {va.uv.x + (vb.uv.x - va.uv.x) * t, va.uv.y + (vb.uv.y - va.uv.y) * t};
                            cut.uv2 = {va.uv2.x + (vb.uv2.x - va.uv2.x) * t, va.uv2.y + (vb.uv2.y - va.uv2.y) * t};
                            kept.push_back(static_cast<std::uint32_t>(m.vertices.size()));
                            m.vertices.push_back(cut);
                        }
                    }
                    // A triangle lying on the cut goes with one side only.
                    const bool inside = std::any_of(kept.begin(), kept.end(), [&](std::uint32_t v) { return (along(m.vertices[v]) - x) * side > 1e-5f; });
                    if (!inside && side > 0) continue;
                    if (!inside && std::any_of(m.indices.begin() + i, m.indices.begin() + i + 3, [&](std::uint32_t v) { return along(m.vertices[v]) - x > 1e-5f; })) continue;
                    for (std::size_t k = 2; k < kept.size(); ++k) indices.insert(indices.end(), {kept[0], kept[k - 1], kept[k]});
                }
            }
            part.firstIndex = first;
            part.indexCount = static_cast<std::uint32_t>(indices.size()) - first;
            part.firstVertex = 0;
        }
        m.indices = std::move(indices);
        for (SubMesh& part : m.subMeshes) part.vertexCount = static_cast<std::uint32_t>(m.vertices.size());
    }
    Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
    for (Vertex& v : m.vertices) {
        v.position.y += profileHeight(profile, along(v));
        low = {std::min(low.x, v.position.x), std::min(low.y, v.position.y), std::min(low.z, v.position.z)};
        high = {std::max(high.x, v.position.x), std::max(high.y, v.position.y), std::max(high.z, v.position.z)};
    }
    mesh->boundsMin = low;
    mesh->boundsMax = high;
    // Beside the flat model, whose materials it uses; the same stop by its name.
    ObjectDef& def = madeDefs_.emplace_back(flat);
    def.meshPath = stripExtension(flat.meshPath) + "@" + std::to_string(madeDefs_.size()) + ".object";
    it->second = static_cast<std::uint16_t>(kinds_.size());
    kinds_.push_back({&def, {}, true, nullptr, std::move(mesh)});
    return it->second;
}

void Simulation::settleStops() {
    std::vector<std::uint32_t> flat;
    for (const auto& [site, item] : stopItems_) {
        const RoadNetwork::StopSite& s = transit_->sites()[site];
        const auto a = stopAgent(site, transit_->stops()[site].look);
        const ObjectDef* def = city_.catalog.find(city_.map.names[city_.map.items[item].name]);
        if (!a || !def || kinds_[a->kind].def->name != def->name) continue;
        const float y = placeItem(city_.map.items[item], *def, city_.map.cellSize).position.y;
        if (kinds_[a->kind].mesh || std::abs(y - s.position.y) > 0.05f) flat.push_back(site);
    }
    for (const std::uint32_t site : flat) {
        hideItem(stopItems_[site]);
        stopItems_.erase(site);
        transit_->drawAnew(site);
    }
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
    // Keep half the population reduction with realistic economy. Difficulty
    // remains proportional and smaller towns keep their full share.
    const float share = shrink > 0 ? carMultiplier / shrink : carMultiplier;
    return std::clamp(realisticEconomy_ ? share * (1 + shrink) * 0.5f : share, 0.0f, 1.0f);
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
        if (!fire.dispatched && !fire.waiting.empty()) {
            const auto [segment, halt] = fire.waiting.front();
            const auto car = traffic_->launch(fireEngineModel(), segment, halt, {1, 1, 1}, true);
            if (car != Traffic::kNone) {
                fire.engines.push_back(car);
                fire.waiting.erase(fire.waiting.begin());
            }
        }
        if (fire.fighting < 0 && std::any_of(fire.engines.begin(), fire.engines.end(), [&](std::uint32_t id) {
                const auto* car = traffic_->find(id);
                return car && car->halted;
            })) fire.fighting = 0;
        if (!fire.dispatched && fire.fighting >= 0) fire.fighting += seconds;
        if (fire.dispatched) {
            // The engines still in the station set out one after the other.
            if (!fire.waiting.empty()) {
                const auto [segment, halt] = fire.waiting.front();
                const std::uint32_t car = traffic_->launch(fireEngineModel(), fire.station, network_->segments()[fire.station].length, {1, 1, 1}, true);
                if (car != Traffic::kNone) {
                    if (traffic_->proceed(car, segment, halt)) {
                        fire.waiting.erase(fire.waiting.begin());
                        fire.engines.push_back(car);
                    } else traffic_->remove(car);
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
        if (fire.left > 0 || (fire.fighting >= 0 && fire.fighting < kFightSeconds)) return false;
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

void Simulation::findLevelCrossings() {
    std::unordered_map<const ObjectDef*, std::uint16_t> kinds;
    for (std::uint32_t i = 0; i < city_.placements.size(); ++i) {
        const Placement& p = city_.placements[i];
        if (!p.def || !(p.def->flags & 0x1000)) continue; // GRID_ITEM_CROSS_TRACK
        // The road lanes of its square of 4 cells.
        const float half = 2 * city_.map.cellSize;
        std::vector<std::uint32_t> lanes;
        for (const auto& s : network_->segments()) {
            const Vec3 d = (s.from + s.to) * 0.5f - p.position;
            if (s.way != RoadNetwork::Road || std::abs(d.x) >= half || std::abs(d.z) >= half || std::abs(d.y) >= 2) continue;
            if (std::find(lanes.begin(), lanes.end(), s.lane) == lanes.end()) lanes.push_back(s.lane);
        }
        if (lanes.empty()) continue;
        const auto [kind, added] = kinds.try_emplace(p.def, static_cast<std::uint16_t>(kinds_.size()));
        if (added) {
            Kind k{p.def, {}, true};
            if (auto motion = VehicleAnimation::load(vfs_, *p.def)) k.motion = std::make_shared<const VehicleAnimation>(std::move(*motion));
            kinds_.push_back(std::move(k));
        }
        levelCrossings_.push_back({i, kind->second, world_->addCrossing(p.position), traffic_->addLevelCrossing(std::move(lanes))});
        animatedItems_.push_back(p.item);
    }
}

void Simulation::stepLevelCrossings(float seconds) {
    for (const LevelCrossing& c : levelCrossings_) world_->setCrossingUsed(c.rails, traffic_->levelCrossingUsed(c.road));
    world_->step(seconds,true);
    for (LevelCrossing& c : levelCrossings_) {
        c.closed = world_->crossingTaken(c.rails);
        traffic_->closeLevelCrossing(c.road, c.closed);
        c.gates = std::clamp(c.gates + (c.closed ? seconds : -seconds), 0.0f, 1.0f);
    }
}

void Simulation::meetBoats(bool reserve) {
    traffic_->setWaterReservations(&waterReservations_);
    world_->setWaterReservations(&waterReservations_);
    std::vector<Vec3> ferryPaths;
    float ferryLength = 0;
    const auto addPath = [&](const std::vector<std::uint32_t>& path) {
        for (auto segment : path) {
            const auto& s = network_->segments()[segment];
            if (s.way != RoadNetwork::Water) continue;
            const int steps = std::max(1, static_cast<int>(std::ceil(s.length / city_.map.cellSize)));
            for (int k = 0; k <= steps; ++k)
                ferryPaths.push_back(network_->position(segment, s.length * static_cast<float>(k) / static_cast<float>(steps)));
        }
    };
    for (const auto& line : transit_->lines()) {
        if (line.transport != 3 || !line.active || !line.serviceOpen || line.vehicles.empty()) continue;
        for (const auto& vehicle : line.vehicles)
            ferryLength = std::max(ferryLength, traffic_->models()[transit_->types()[vehicle.type].model].length());
        for (const auto& hop : line.hops) addPath(hop.route);
    }
    for (const auto& car : traffic_->cars()) if (network_->segments()[car.path[car.at]].way == RoadNetwork::Water) {
        addPath(car.route);
        addPath(car.path);
        ferryLength = std::max(ferryLength, traffic_->models()[car.model].length());
    }
    world_->setFerryPaths(std::move(ferryPaths), ferryLength);
    if (reserve) {
        std::vector<WaterVessel> vessels;
        traffic_->waterVessels(vessels);
        world_->waterVessels(vessels);
        waterReservations_.update(std::move(vessels));
    }
    std::vector<WorldVehicles::Hull> lines;
    for (const Traffic::Car& c : traffic_->cars()) {
        if (network_->segments()[c.path[c.at]].way != RoadNetwork::Water) continue;
        // At its dock it asks for no way.
        lines.push_back({traffic_->bodyPoints(c), c.halted ? std::vector<Vec3>{} : traffic_->wayPoints(c),
                         network_->direction(c.path[c.at], c.s) * c.speed, Traffic::kBeam});
    }
    std::vector<Traffic::Hull> city;
    if (!lines.empty())
        for (WorldVehicles::Hull& hull : world_->boats()) city.push_back({std::move(hull.body), hull.velocity, hull.beam});
    world_->setLineBoats(std::move(lines));
    traffic_->setHulls(std::move(city));
}

void Simulation::saveAccidents(GridMap& map, const std::function<bool(std::uint32_t)>& saveCar,
                       const std::function<std::uint32_t(std::uint32_t)>& itemOf) const {
    using Saved = SavedAccidents;
    const auto vehicle = [&](std::uint32_t id) -> std::optional<Saved::Vehicle> {
        const Traffic::Car* car = traffic_->find(id);
        if (!car) return std::nullopt;
        if (car->driver != Traffic::kNone) return Saved::Vehicle{Saved::Vehicle::Driver, car->driver, 0};
        const auto& lines = transit_->lines();
        for (std::uint32_t l = 0; l < lines.size(); ++l)
            for (std::uint32_t v = 0; v < lines[l].vehicles.size(); ++v)
                if (lines[l].vehicles[v].car == id) return Saved::Vehicle{Saved::Vehicle::Line, l, v};
        if (saveCar(id)) return Saved::Vehicle{Saved::Vehicle::Service, id, 0};
        return std::nullopt;
    };
    const auto vehicles = [&](const std::vector<std::uint32_t>& ids) {
        std::vector<Saved::Vehicle> out;
        for (const std::uint32_t id : ids)
            if (const auto v = vehicle(id)) out.push_back(*v);
        return out;
    };
    Saved out;
    out.next = nextAccident_;
    out.random = accidentRandom_.state();
    out.trafficRandom = traffic_->accidentRandomState();
    for (const Accident& a : accidents_) {
        Saved::Accident saved;
        saved.id = a.id;
        saved.position = a.position;
        saved.segment = traffic_->savedSegment(a.segment);
        saved.halt = a.halt;
        saved.age = a.age;
        saved.cleared = a.cleared;
        saved.wrecks = vehicles(a.wrecks);
        for (const Accident::Unit& u : a.units) {
            const std::uint32_t base = itemOf(serviceBases_[u.base].placement);
            if (base == kNoItem) continue;
            const bool drives = u.car != Traffic::kNone && saveCar(u.car);
            saved.units.push_back({static_cast<std::uint32_t>(u.duty), drives ? u.car : Saved::kNone, base, static_cast<std::uint32_t>(u.phase), u.after, u.work});
        }
        out.accidents.push_back(std::move(saved));
    }
    for (const Debris& d : debris_)
        out.debris.push_back({d.position, d.left, d.police != Traffic::kNone && saveCar(d.police) ? d.police : Saved::kNone, d.accident});
    for (const Traffic::Crash& c : traffic_->pendingCrashes())
        if (const auto car = vehicle(c.car)) out.crashes.push_back({*car, c.speed, vehicles(c.wrecks)});
    for (const Traffic::Wreck& w : traffic_->pendingWrecks())
        if (const auto car = vehicle(w.car)) out.rests.push_back({*car, w.position});
    if (!out.accidents.empty() || !out.debris.empty() || !out.crashes.empty() || !out.rests.empty()) map.accidents = std::move(out);
}

void Simulation::restoreAccidents(const std::unordered_map<std::uint32_t, std::uint32_t>& cars, const std::vector<std::uint32_t>& placements,
                                  std::unordered_set<std::uint32_t>& used) {
    if (!city_.map.accidents) return;
    using Saved = SavedAccidents;
    const Saved& state = *city_.map.accidents;
    const auto service = [&](std::uint32_t saved) {
        const auto found = saved == Saved::kNone ? cars.end() : cars.find(saved);
        if (found == cars.end()) return Traffic::kNone;
        used.insert(found->second);
        return found->second;
    };
    const auto vehicle = [&](const Saved::Vehicle& v) {
        if (v.kind == Saved::Vehicle::Service) return service(v.index);
        if (v.kind == Saved::Vehicle::Line) {
            const auto& lines = transit_->lines();
            return v.index < lines.size() && v.vehicle < lines[v.index].vehicles.size() ? lines[v.index].vehicles[v.vehicle].car : Traffic::kNone;
        }
        const auto& all = traffic_->cars();
        const auto car = std::find_if(all.begin(), all.end(), [&](const Traffic::Car& c) { return c.driver == v.index; });
        return v.index == Traffic::kNone || car == all.end() ? Traffic::kNone : car->id;
    };
    const auto vehicles = [&](const std::vector<Saved::Vehicle>& saved) {
        std::vector<std::uint32_t> out;
        for (const auto& v : saved)
            if (const std::uint32_t id = vehicle(v); id != Traffic::kNone) out.push_back(id);
        return out;
    };
    nextAccident_ = state.next;
    accidentRandom_.restoreState(state.random);
    for (const Saved::Accident& saved : state.accidents) {
        Accident a;
        a.id = saved.id;
        a.position = saved.position;
        a.segment = traffic_->resolveSegment(saved.segment);
        a.age = saved.age;
        a.cleared = saved.cleared;
        if (a.segment == Traffic::kNone) continue;
        a.halt = std::min(saved.halt, network_->segments()[a.segment].length);
        for (const Saved::Unit& u : saved.units) {
            const auto base = std::find_if(serviceBases_.begin(), serviceBases_.end(), [&](const ServiceBase& b) {
                return u.base < placements.size() && b.placement == placements[u.base] && static_cast<std::uint32_t>(b.duty) == u.duty;
            });
            // Without the services traffic option there are no stations: as in the original.
            if (base == serviceBases_.end()) continue;
            Accident::Unit unit{static_cast<Visit>(u.duty), service(u.car), static_cast<std::uint32_t>(base - serviceBases_.begin()), u.after, u.work,
                                static_cast<Accident::Unit::Phase>(u.phase)};
            if (unit.car == Traffic::kNone && unit.phase != Accident::Unit::Waiting) {
                const bool needed = !a.cleared && (unit.phase == Accident::Unit::Coming || unit.phase == Accident::Unit::Working);
                unit.phase = needed ? Accident::Unit::Waiting : Accident::Unit::Done;
            }
            a.units.push_back(unit);
        }
        if (a.units.empty()) continue;
        a.wrecks = vehicles(saved.wrecks);
        if (!a.cleared)
            for (const std::uint32_t car : a.wrecks) traffic_->keepWreck(car, true);
        accidents_.push_back(std::move(a));
    }
    for (const Saved::Debris& saved : state.debris) {
        Debris d;
        d.position = saved.position;
        d.left = saved.left;
        d.police = service(saved.police);
        d.closed = traffic_->block(d.position);
        if (std::any_of(accidents_.begin(), accidents_.end(), [&](const Accident& a) { return a.id == saved.accident; })) d.accident = saved.accident;
        debris_.push_back(d);
    }
    std::vector<Traffic::Crash> crashes;
    for (const Saved::Crash& c : state.crashes)
        if (const std::uint32_t car = vehicle(c.car); car != Traffic::kNone) crashes.push_back({car, c.speed, vehicles(c.wrecks)});
    std::vector<Traffic::Wreck> rests;
    for (const Saved::Rest& r : state.rests)
        if (const std::uint32_t car = vehicle(r.car); car != Traffic::kNone) rests.push_back({car, r.position});
    traffic_->restoreAccidents(std::move(crashes), std::move(rests), state.trafficRandom);
}

void Simulation::stepAccidents(float seconds) {
    for (const Traffic::Crash& crash : traffic_->takeCrashes()) {
        if (scripted_) happened_.crashes.push_back(crash.car);
        raiseAlarm(crash);
    }
    for (Accident& a : accidents_) stepAccident(a, seconds);
    std::erase_if(accidents_, [](const Accident& a) {
        return a.cleared && std::all_of(a.units.begin(), a.units.end(), [](const Accident::Unit& u) { return u.phase == Accident::Unit::Done; });
    });
    std::erase_if(debris_, [&](Debris& d) {
        if (d.accident) {
            const auto a = std::find_if(accidents_.begin(), accidents_.end(), [&](const Accident& x) { return x.id == d.accident; });
            if (a != accidents_.end() && !a->cleared) return false;
        } else if ((d.left -= seconds) > 0) return false;
        traffic_->unblock(d.closed);
        if (d.police != Traffic::kNone) traffic_->remove(d.police);
        return true;
    });
    for (const Traffic::Wreck& wreck : traffic_->takeWrecks()) {
        // On the grid, 4 cells square.
        const float cell = city_.map.cellSize;
        const auto snap = [&](float v) { return std::floor(v / cell + 0.5f) * cell; };
        Debris d;
        d.position = {snap(wreck.position.x), wreck.position.y, snap(wreck.position.z)};
        d.left = kDebrisSeconds;
        d.closed = traffic_->block(d.position);
        for (const Accident& a : accidents_)
            if (!a.cleared && std::find(a.wrecks.begin(), a.wrecks.end(), wreck.car) != a.wrecks.end()) d.accident = a.id;
        const auto police = std::find_if(policeCars_.begin(), policeCars_.end(), [&](const auto& p) { return (p.second & serviceEraMask_) != 0; });
        if (!d.accident && accidentRandom_.below(4) == 0 && police != policeCars_.end()) {
            // In the street nearest to the debris with room for it (FUN_100e24f0).
            // OpenCiM's: along its lane, where the original turns it a random quarter.
            std::vector<std::pair<float, std::uint32_t>> streets;
            const auto& segments = network_->segments();
            for (std::uint32_t i = 0; i < segments.size(); ++i) {
                const RoadNetwork::Segment& s = segments[i];
                const RoadNetwork::Lane& lane = network_->lanes()[s.lane];
                if (s.way != RoadNetwork::Road || s.length < 0.1f || lane.intersection || lane.laneChange || lane.removed) continue;
                const Vec3 v = (s.from + s.to) * 0.5f - d.position;
                const float d2 = v.x * v.x + 16 * v.y * v.y + v.z * v.z;
                if (d2 < 60 * 60) streets.push_back({d2, i});
            }
            std::sort(streets.begin(), streets.end());
            for (const auto& [d2, i] : streets) {
                d.police = traffic_->launch(police->first, i, std::min(segments[i].length, segments[i].length * 0.5f + 2.5f), {1, 1, 1}, true);
                if (d.police != Traffic::kNone) break;
            }
        }
        debris_.push_back(d);
    }
}

bool Simulation::raiseAlarm(const Traffic::Crash& crash) {
    if (serviceBases_.empty() || accidents_.size() >= 6) return false;
    const auto place = vehiclePlace(crash.car);
    if (!place) return false;
    Accident a;
    a.id = nextAccident_++;
    a.position = place->first;
    a.wrecks = crash.wrecks;
    std::tie(a.segment, a.halt) = traffic_->behind(crash.car, traffic_->models()[traffic_->find(crash.car)->model].length() + 7);
    if (a.segment == Traffic::kNone) return false;
    // By the speed of the crash (OpenCiM's): hardly anyone is hurt in a bump,
    // almost always someone at full speed.
    const float hurt = std::clamp((crash.speed - 3) / 20, 0.05f, 0.9f);
    const auto call = [&](Visit duty, float after, float work) {
        a.units.push_back({duty, Traffic::kNone, 0, after, work, Accident::Unit::Waiting});
    };
    call(Visit::Police, accidentRandom_.range(4, 9), accidentRandom_.range(25, 40));
    if (accidentRandom_.unit() < hurt) {
        call(Visit::Injury, accidentRandom_.range(3, 7), accidentRandom_.range(15, 25));
        if (accidentRandom_.unit() < hurt * 0.6f) call(Visit::Fire, accidentRandom_.range(3, 8), accidentRandom_.range(25, 40));
    }
    // Each from the nearest of its stations with a way there.
    std::erase_if(a.units, [&](Accident::Unit& u) {
        if (std::none_of(serviceModels_.begin(), serviceModels_.end(), [&](const ServiceModel& m) { return m.duty == u.duty && (m.eras & serviceEraMask_); })) return true;
        std::vector<std::pair<float, std::uint32_t>> bases;
        for (std::uint32_t i = 0; i < serviceBases_.size(); ++i)
            if (serviceBases_[i].duty == u.duty && !gone(city_.placements[serviceBases_[i].placement].item))
                bases.push_back({length(city_.placements[serviceBases_[i].placement].position - a.position), i});
        std::sort(bases.begin(), bases.end());
        for (const auto& [distance, i] : bases)
            if (network_->route(serviceBases_[i].segment, a.segment).size() >= 2) {
                u.base = i;
                return false;
            }
        return true;
    });
    if (a.units.empty()) return false; // nobody: as in the original
    for (const std::uint32_t car : a.wrecks) traffic_->keepWreck(car, true);
    accidents_.push_back(std::move(a));
    return true;
}

void Simulation::stepAccident(Accident& a, float seconds) {
    using Unit = Accident::Unit;
    a.age += seconds;
    int ahead = 0; // those already in the queue before the wrecks
    for (Unit& u : a.units) {
        const Traffic::Car* car = u.car == Traffic::kNone ? nullptr : traffic_->find(u.car);
        if (u.car != Traffic::kNone && !car) {
            const bool needed = !a.cleared && (u.phase == Unit::Coming || u.phase == Unit::Working);
            u.phase = needed ? Unit::Waiting : Unit::Done;
            u.car = Traffic::kNone;
        }
        const ServiceBase& base = serviceBases_[u.base];
        const float exit = network_->segments()[base.segment].length;
        switch (u.phase) {
        case Unit::Waiting: {
            if (a.cleared) { // too late
                u.phase = Unit::Done;
                break;
            }
            if ((u.after -= seconds) > 0) break;
            const auto model = std::find_if(serviceModels_.begin(), serviceModels_.end(),
                [&](const ServiceModel& m) { return m.duty == u.duty && (m.eras & serviceEraMask_); });
            if (model == serviceModels_.end()) {
                u.phase = Unit::Done;
                break;
            }
            const std::uint32_t id = traffic_->launch(model->model, base.segment, exit, {1, 1, 1}, true);
            if (id == Traffic::kNone) break; // the way out is taken
            // One behind the other, on the lane that leads to the wrecks.
            std::uint32_t segment = a.segment;
            float halt = a.halt - 9.0f * static_cast<float>(ahead);
            while (halt < 0 && network_->segments()[segment].previousCount) {
                segment = network_->previous(network_->segments()[segment], 0);
                halt += network_->segments()[segment].length;
            }
            if (!traffic_->proceed(id, segment, std::max(0.0f, halt)) && !traffic_->proceed(id, a.segment, a.halt)) {
                traffic_->remove(id);
                u.after = 5; // retry dispatch; a failed route is not an intervention
                break;
            }
            u.car = id;
            u.phase = Unit::Coming;
            break;
        }
        case Unit::Coming: {
            const auto at = vehiclePlace(u.car);
            const float distance = at ? length(at->first - a.position) : 1e9f;
            // Close enough on foot when the street is full.
            if (!car->halted && ((distance < 45 && car->waiting > 4) || (distance < 120 && car->waiting > 25))) traffic_->haltHere(u.car);
            if (car->halted) u.phase = Unit::Working;
            break;
        }
        case Unit::Working: {
            u.work -= seconds;
            // The police leave last, once the street is clear.
            if (u.work > 0 || (u.duty == Visit::Police && !a.cleared)) break;
            // The ambulance takes the injured to its hospital, siren on.
            if (u.duty != Visit::Injury) traffic_->setEmergency(u.car, false);
            if (!traffic_->proceed(u.car, base.segment, exit)) traffic_->remove(u.car);
            u.phase = Unit::Leaving;
            break;
        }
        case Unit::Leaving:
            if (car && (car->halted || car->waiting > 120 || car->age > 900)) {
                traffic_->remove(u.car);
                u.phase = Unit::Done;
            }
            break;
        case Unit::Done: break;
        }
        ahead += u.phase != Unit::Done;
    }
    if (a.cleared) return;
    const bool working = std::any_of(a.units.begin(), a.units.end(), [](const Unit& u) {
        return u.phase == Unit::Waiting || u.phase == Unit::Coming || (u.phase == Unit::Working && u.work > 0);
    });
    // Keep the scene until the dispatched services have actually worked here,
    // even when a long trip or a traffic jam delays their arrival.
    if (working) return;
    a.cleared = true;
    for (const std::uint32_t car : a.wrecks) traffic_->keepWreck(car, false);
}

std::vector<Simulation::WreckUnit> Simulation::wrecks() const {
    std::vector<WreckUnit> out;
    std::vector<Agent> units;
    for (const Traffic::Car& c : traffic_->cars()) {
        if (!c.crashed) continue;
        units.clear();
        traffic_->appendAgents(c, units);
        for (std::size_t i = 0; i < units.size(); ++i)
            out.push_back({c.id * 64 + static_cast<std::uint32_t>(i), units[i].kind, units[i].position, units[i].yaw});
    }
    return out;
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
    // Keep short road segments too: many Amsterdam streets are made entirely
    // of pieces under 8 m. Filtering them sent the crews several blocks away.
    // Engines stand along the lane, with their front bumper at the chosen halt.
    struct Spot { std::uint32_t segment; Vec3 middle; float d2, halt; };
    std::vector<Spot> spots;
    const auto& segments = network_->segments();
    const auto& lanes = network_->lanes();
    // Gather the engines in front of the street-facing facade, independently
    // of the randomly placed flames. The building's road access identifies it.
    const auto access = citizens_->roadAccess(placement);
    Vec3 street = p.position + Vec3{-std::sin(p.yaw), 0, -std::cos(p.yaw)} * 100.0f;
    if (access != RoadNetwork::kNone) street = segments[access].to;
    const Vec3 frontage{std::clamp(street.x, f.x * cell, (f.x + f.width) * cell), p.position.y,
                        std::clamp(street.z, f.z * cell, (f.z + f.length) * cell)};
    float nearest = 200.0f * 200.0f;
    for (std::uint32_t i = 0; i < segments.size(); ++i) {
        const RoadNetwork::Segment& s = segments[i];
        if (s.way != RoadNetwork::Road || s.length < 0.1f || ((s.flags | s.endFlags) & RoadNetwork::kPathExternal)) continue;
        const RoadNetwork::Lane& lane = lanes[s.lane];
        if (lane.intersection || lane.laneChange || lane.removed) continue;
        // Find the closest usable place along the curve, including long tiles.
        const int steps = std::max(1, static_cast<int>(std::ceil(s.length / 2.0f)));
        float closest = 1e30f, halt = 0;
        Vec3 middle;
        for (int step = 0; step <= steps; ++step) {
            const float at = s.length * static_cast<float>(step) / static_cast<float>(steps);
            const Vec3 point = network_->position(i, at);
            const Vec3 d = point - frontage;
            const float d2 = d.x * d.x + 16 * d.y * d.y + d.z * d.z;
            if (d2 < closest) { closest = d2; halt = at; middle = point; }
        }
        if (closest > nearest * 1.5f) continue;
        nearest = std::min(nearest, closest);
        spots.push_back({i, middle, closest, halt});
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
    if (station) std::erase_if(spots, [&](const Spot& spot) {
        return network_->route(*station, spot.segment).empty();
    });
    for (int n = 0; n < 3 && !spots.empty(); ++n) {
        const Spot& s = spots[fireRandom_.below(static_cast<std::uint32_t>(spots.size()))];
        const bool close = std::any_of(placed.begin(), placed.end(), [&](Vec3 o) {
            return std::abs(o.x - s.middle.x) < 3 * cell && std::abs(o.z - s.middle.z) < 3 * cell;
        });
        if (close) continue;
        if (station) {
            fire.waiting.push_back({s.segment, s.halt});
            placed.push_back(s.middle);
            continue;
        }
        const std::uint32_t car = traffic_->launch(engine->first, s.segment, s.halt, {1, 1, 1}, true);
        if (car == Traffic::kNone) fire.waiting.push_back({s.segment, s.halt});
        else fire.engines.push_back(car);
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
        const Transit::Vehicle& vehicle = l->vehicles[b.vehicle];
        const int transport = transit_->types()[vehicle.type].transport;
        const Money paid = company_.board(static_cast<Citizen>(std::min<std::uint8_t>(b.kind, kCitizenKinds - 1)), transport);
        transit_->credit(b, paid);
        if (paid > 0)
            if (const auto at = vehiclePlace(vehicle.car))
                playSound({{"metro/sounds/2. Menu button click positive1 (long).wav", 0.6f, 50, 300}, at->first, vehicle.car});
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
    stepAccidents(seconds);
    meetBoats();
    stepLevelCrossings(seconds);
    // The autonomous ships have just moved. Traffic must see their new hulls.
    meetBoats(false);
    traffic_->step(seconds,true);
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
        updateAnimals(step);
        this->step(step);
        for (int months = company_.advance(step); months > 0; --months)
            if (!scripted_) closeMonth();
        seconds -= step;
    }
    collectAgents();
    hearVehicles();
}

void Simulation::updateAnimals(float seconds) {
    const auto& map = city_.map;
    for (auto& animal : animals_) {
        auto& state = animal.state;
        const auto* def = kinds_[animal.walk].def;
        const auto safe = [&](Vec3 point) {
            const int x = static_cast<int>(std::floor(point.x / map.cellSize));
            const int z = static_cast<int>(std::floor(point.z / map.cellSize));
            if (x < 0 || z < 0 || x >= static_cast<int>(map.width) || z >= static_cast<int>(map.depth)) return animal.flying;
            if (animal.flying) return point.y > city_.groundHeight(point.x, point.z) + 2;
            const auto& cell = map.cells[static_cast<std::size_t>(z) * map.width + static_cast<std::size_t>(x)];
            const int ox = std::clamp(static_cast<int>(state.origin.x / map.cellSize), 0, static_cast<int>(map.width) - 1);
            const int oz = std::clamp(static_cast<int>(state.origin.z / map.cellSize), 0, static_cast<int>(map.depth) - 1);
            const auto& origin = map.cells[static_cast<std::size_t>(oz) * map.width + static_cast<std::size_t>(ox)];
            return !cell.water() && cell.field() == origin.field() && cell.yard() == origin.yard() &&
                cell.coverMask() == origin.coverMask() && std::abs(city_.groundHeight(point.x, point.z) - state.origin.y) < 1.5f;
        };
        state.phase = std::fmod(state.phase + seconds, 3600.0f);
        if (!state.route.empty()) {
            float budget = std::max(0.1f, def->speed) * seconds;
            while (!state.route.empty()) {
                state.target = state.route.back();
                const Vec3 delta = state.target - state.position;
                const float distance = length(delta);
                if (distance > 1e-4f) {
                    if (budget <= 0) break;
                    const float used = std::min(distance, budget);
                    state.position = state.position + delta * (used / distance);
                    state.yaw = std::atan2(-delta.x, -delta.z);
                    budget -= used;
                    if (used < distance) break;
                }
                state.position = state.target;
                state.route.pop_back();
            }
            state.moving = !state.route.empty();
            if (!state.moving) { state.origin = state.position; state.pause = animal.flying ? 0 : 1; }
            continue;
        }
        if (state.pause > 0) { state.pause = std::max(0.0f, state.pause - seconds); continue; }
        Random random(1); random.restoreState(state.random);
        if (!state.moving) {
            const float radius = animal.flying ? 40.0f : 6.0f;
            for (int attempt = 0; attempt < 12; ++attempt) {
                const float angle = random.range(0, 6.2831853f), distance = random.range(radius * 0.25f, radius);
                Vec3 target = state.origin + Vec3{std::sin(angle) * distance, 0, std::cos(angle) * distance};
                if (!animal.flying) target.y = city_.groundHeight(target.x, target.z);
                if (safe(target) && length(target - state.position) > 0.5f) { state.target = target; state.moving = true; break; }
            }
            if (!state.moving) state.pause = 1;
        }
        if (state.moving) {
            const Vec3 delta = state.target - state.position;
            const float distance = length(delta), speed = std::max(0.1f, def->speed);
            const Vec3 next = distance > 0 ? state.position + delta * (std::min(distance, speed * seconds) / distance) : state.target;
            if (safe(next)) {
                if (distance > 0.01f) state.yaw = std::atan2(-delta.x, -delta.z);
                state.position = next;
            } else state.moving = false;
            if (!state.moving || distance <= speed * seconds) {
                state.moving = false; state.pause = animal.flying ? 0 : random.range(1, 5);
            }
        }
        state.random = random.state();
    }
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
            soundEvents_.push_back({e.closing ? SoundEvent::Kind::DoorClose : SoundEvent::Kind::DoorOpen, it->second->def, it->second->position, e.car});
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
            if (left < bellAt && belled_.insert(v.car).second) soundEvents_.push_back({SoundEvent::Kind::Bell, it->second->def, it->second->position, v.car});
        }
    // Keep only the last few seconds of a long pause.
    if (soundEvents_.size() > 256) soundEvents_.erase(soundEvents_.begin(), soundEvents_.end() - 256);
}

void Simulation::playSound(ScriptSound sound) {
    if (!sound.sound.any() || sound.sound.volume <= 0 || sound.sound.maxDistance <= 0) return;
    // Several passengers can pay the same vehicle during one simulation step.
    if (sound.source != Traffic::kNone) {
        const auto same = [&](const ScriptSound& s) { return s.source == sound.source && s.sound.path == sound.sound.path; };
        if (auto it = std::find_if(scriptSounds_.begin(), scriptSounds_.end(), same); it != scriptSounds_.end()) {
            *it = std::move(sound);
            return;
        }
    }
    if (scriptSounds_.size() >= 256) scriptSounds_.erase(scriptSounds_.begin());
    scriptSounds_.push_back(std::move(sound));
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

std::vector<std::string> Simulation::carUnits(int model) const {
    std::vector<std::string> units;
    const auto& models = traffic_->models();
    if (model < 0 || static_cast<std::size_t>(model) >= models.size()) return units;
    for (const auto& unit : models[model].units) units.push_back(kinds_[unit.kind].def->name);
    return units;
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

WorldVehicles::Composition Simulation::worldComposition(const std::vector<std::string>& names) {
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
        u.length = def->length;
        u.braking = def->braking;
        c.push_back(u);
    }
    return c;
}

std::size_t Simulation::setWorldVehicles(WorldVehicles::Kind kind, const std::vector<std::vector<std::string>>& compositions) {
    std::vector<WorldVehicles::Composition> made;
    for(const auto& names:compositions) {
        auto c=worldComposition(names);
        if(!c.empty()) made.push_back(std::move(c));
    }
    const auto kept=made.size();
    world_->setCompositions(kind,std::move(made));
    animateKinds();
    return kept;
}

void Simulation::crossoverAgents() {
    // The strip of tram.dds that the rails pieces use, 1.4 m wide, one
    // texture length every 6 m (as scripts/make_tram_terminus.py draws the
    // straight rails of the terminus).
    constexpr float kHalfWidth = 0.7f, kVOut = -0.8125f, kVIn = -0.9375f, kUMetres = 6.0f, kLift = 0.03f;
    const auto& segments = network_->segments();
    for (const std::uint32_t l : network_->crossovers()) {
        const RoadNetwork::Lane& lane = network_->lanes()[l];
        if (lane.removed || !lane.segmentCount) continue;
        float signature = static_cast<float>(l);
        for (std::uint32_t i = lane.firstSegment; i < lane.firstSegment + lane.segmentCount; ++i) signature += segments[i].from.y + segments[i].to.y * 3;
        auto it = std::find_if(crossovers_.begin(), crossovers_.end(), [&](const Crossover& c) { return c.lane == l; });
        if (it == crossovers_.end()) it = crossovers_.insert(crossovers_.end(), Crossover{l, signature + 1, 0, {}});
        if (it->signature != signature) {
            // Each segment as a Hermite curve along its tangents, in 4 steps.
            std::vector<Vec3> points;
            for (std::uint32_t i = lane.firstSegment; i < lane.firstSegment + lane.segmentCount; ++i) {
                const RoadNetwork::Segment& g = segments[i];
                const Vec3 m0 = g.fromTangent * g.length, m1 = g.toTangent * g.length;
                for (int k = i == lane.firstSegment ? 0 : 1; k <= 4; ++k) {
                    const float t = static_cast<float>(k) / 4, t2 = t * t, t3 = t2 * t;
                    points.push_back(g.from * (2 * t3 - 3 * t2 + 1) + m0 * (t3 - 2 * t2 + t) + g.to * (-2 * t3 + 3 * t2) + m1 * (t3 - t2));
                }
            }
            auto mesh = std::make_shared<ObjectMesh>();
            mesh->name = "tram crossover";
            const Vec3 origin = points.front();
            float u = 0;
            Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
            for (std::size_t i = 0; i < points.size(); ++i) {
                if (i) u += length(points[i] - points[i - 1]) / kUMetres;
                const Vec3 d = points[std::min(i + 1, points.size() - 1)] - points[i ? i - 1 : 0];
                const float n = std::max(std::hypot(d.x, d.z), 1e-4f);
                const Vec3 across{-d.z / n * kHalfWidth, 0, d.x / n * kHalfWidth};
                for (const auto& [side, v] : {std::pair{across, kVOut}, std::pair{across * -1.0f, kVIn}}) {
                    Vertex vertex;
                    vertex.position = points[i] - origin + side + Vec3{0, kLift, 0};
                    vertex.normal = {0, 1, 0};
                    vertex.color = 0x80808080;
                    vertex.uv = {u, v};
                    mesh->mesh.vertices.push_back(vertex);
                    low = {std::min(low.x, vertex.position.x), std::min(low.y, vertex.position.y), std::min(low.z, vertex.position.z)};
                    high = {std::max(high.x, vertex.position.x), std::max(high.y, vertex.position.y), std::max(high.z, vertex.position.z)};
                }
            }
            for (std::uint32_t i = 0; i + 1 < points.size(); ++i) {
                const std::uint32_t p = 2 * i;
                mesh->mesh.indices.insert(mesh->mesh.indices.end(), {p, p + 2, p + 1, p + 1, p + 2, p + 3});
            }
            SubMesh part;
            part.material = "/metro/objects/tracks/tram";
            part.vertexCount = static_cast<std::uint32_t>(mesh->mesh.vertices.size());
            part.indexCount = static_cast<std::uint32_t>(mesh->mesh.indices.size());
            mesh->mesh.subMeshes.push_back(part);
            mesh->boundsMin = low;
            mesh->boundsMax = high;
            ObjectDef& def = madeDefs_.emplace_back();
            def.name = "tram crossover";
            def.type = "GRID_ITEM_SMALL_TRAM";
            def.meshPath = "addons/opencim/generated/crossover-" + std::to_string(madeDefs_.size()) + ".object";
            const float reach = std::max({std::abs(low.x), std::abs(high.x), std::abs(low.z), std::abs(high.z)});
            def.width = def.length = static_cast<int>(std::ceil(2 * reach / city_.map.cellSize)) + 1;
            it->signature = signature;
            it->origin = origin;
            it->kind = static_cast<std::uint16_t>(kinds_.size());
            kinds_.push_back({&def, {}, true, nullptr, std::move(mesh)});
        }
        Agent a;
        a.kind = it->kind;
        a.position = it->origin;
        agents_.push_back(a);
    }
}

void Simulation::collectAgents() {
    agents_.clear();
    firefighters_.clear();
    vehicleSounds_.clear();
    buildingSounds_.clear();
    for (auto index : audibleBuildings_) {
        const Placement& p = city_.placements[index];
        if (!gone(p.item)) buildingSounds_.push_back({p.item, p.position, &p.def->engineSound});
    }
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
    const auto sound = [&](std::uint32_t id, std::size_t first, float speed, float load, float waiting, Visit siren, bool roadTyres) {
        if (first >= agents_.size()) return;
        const ObjectDef* def = kinds_[agents_[first].kind].def;
        if (!def) return;
        Vec3 middle;
        for (std::size_t i = first; i < agents_.size(); ++i) middle = middle + agents_[i].position;
        middle = middle * (1.0f / static_cast<float>(agents_.size() - first));
        const bool tunnel = middle.y < city_.groundHeight(middle.x, middle.z) - 3; // the engine reads its lane's tunnel flag
        vehicleSounds_.push_back({id, def, middle, speed, load, waiting, tunnel, false, siren, {}, roadTyres});
        if (siren != Visit::None) {
            const Agent& a = agents_[first];
            const Vec3 front{-std::sin(a.yaw) * std::cos(a.pitch), std::sin(a.pitch), -std::cos(a.yaw) * std::cos(a.pitch)};
            vehicleSounds_.back().velocity = front * (a.backwards ? -speed : speed);
        }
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
            const int set = openSet(c, a, motion, it->second.stop);
            a.frame = VehicleAnimation::doorFrame(set, it->second.doors.closing, it->second.doors.fraction);
        }
        Visit siren = Visit::None;
        if (c.emergencyService && c.emergency) {
            if (!c.halted) {
                const auto service = std::find_if(serviceModels_.begin(), serviceModels_.end(),
                    [&](const ServiceModel& m) { return m.model == c.model; });
                if (service != serviceModels_.end()) siren = service->duty;
                else if (std::any_of(fireEngines_.begin(), fireEngines_.end(),
                    [&](const auto& model) { return model.first == c.model; })) siren = Visit::Fire;
            } else if (std::any_of(fires_.begin(), fires_.end(), [&](const Fire& fire) {
                // The original fire mode spawns engines at the scene.
                return !fire.dispatched && fire.age < 4 &&
                    std::find(fire.engines.begin(), fire.engines.end(), c.id) != fire.engines.end();
            })) siren = Visit::Fire;
        }
        sound(c.id, first, c.speed, c.load, lineCars.count(c.id) && c.halted ? 0 : c.waiting, siren,
              !c.halted && !c.crashed && network_->segments()[c.path[c.at]].way == RoadNetwork::Road);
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
    for (const LevelCrossing& c : levelCrossings_) {
        const Placement& p = city_.placements[c.placement];
        if (gone(p.item)) continue;
        Agent a;
        a.kind = c.kind;
        a.position = p.position;
        a.yaw = p.yaw;
        const VehicleAnimation* motion = kinds_[c.kind].motion.get();
        if (motion && c.gates > 0) a.frame = VehicleAnimation::doorFrame(0, !c.closed, c.closed ? c.gates : 1 - c.gates);
        agents_.push_back(a);
        // Its bell, as long as a train holds it.
        if (c.closed && kinds_[c.kind].def->moveSound.any())
            vehicleSounds_.push_back({0x20000000u | p.item, kinds_[c.kind].def, p.position, 0, 1, 0, false, true});
    }
    if (debrisKind_ >= 0)
        for (const Debris& d : debris_) {
            Agent a;
            a.kind = static_cast<std::uint16_t>(debrisKind_);
            a.position = d.position;
            a.yaw = kPi; // placed unturned, as placeItem
            agents_.push_back(a);
        }
    // Three crew members leave the first engine to arrive at each incident.
    for (const Fire& fire : fires_) {
        const Traffic::Car* truck = nullptr;
        for (auto id : fire.engines) {
            const auto* car = traffic_->find(id);
            if (car && car->halted) { truck = car; break; }
        }
        if (!truck) continue;
        std::vector<Agent> units;
        traffic_->appendAgents(*truck, units);
        if (units.empty()) continue;
        const Vec3 origin = units.front().position;
        // Aim at the street-facing wall, rather than at the fire effect's
        // random point inside the building. Keep the crew outside its footprint.
        const auto footprint = mappicture::footprint(city_.placements[fire.placement], city_.map.cellSize);
        const float cell = city_.map.cellSize;
        const Vec3 target{std::clamp(origin.x, footprint.x * cell, (footprint.x + footprint.width) * cell),
                          city_.placements[fire.placement].position.y + 4.0f,
                          std::clamp(origin.z, footprint.z * cell, (footprint.z + footprint.length) * cell)};
        Vec3 toward = target - origin;
        toward.y = 0;
        const float reach = length(toward);
        if (reach < 0.1f) continue;
        toward = toward * (1.0f / reach);
        const Vec3 side{toward.z, 0, -toward.x};
        for (int n = 0; n < 3; ++n) {
            const float distance = std::min(3.5f + static_cast<float>(n) * 0.6f, std::max(0.0f, reach - 1.2f));
            const float walked = std::clamp(fire.fighting - static_cast<float>(n) * 0.6f, 0.0f, distance);
            const bool ready = walked >= distance;
            const Vec3 pos = origin + toward * walked + side * (static_cast<float>(n) - 1) * 1.6f;
            Agent a;
            a.kind = firefighterKind_;
            a.position = pos;
            a.yaw = std::atan2(-toward.x, -toward.z);
            const float phase = std::max(0.0f, fire.fighting - static_cast<float>(n) * 0.6f);
            const float workAge = std::max(0.0f, phase - distance);
            // Finish a whole stride at the deployment point, so the feet do
            // not jump when the crew plants them and raises the nozzle.
            const float strides = std::max(1.0f, std::round(distance / FirefighterModel::kWalkSeconds));
            const float walkPhase = distance > 0 ? walked / distance * strides * FirefighterModel::kWalkSeconds : 0;
            a.frame = static_cast<std::uint16_t>(FirefighterModel::frame(ready ? workAge : walkPhase, ready));
            a.position.y = city_.groundHeight(pos.x, pos.z);
            a.lights = 32; // use the crew mesh's own material colours
            agents_.push_back(a);
            const Vec3 local = FirefighterModel::nozzle(a.frame);
            const float c = std::cos(a.yaw), sn = std::sin(a.yaw);
            const Vec3 nozzle = a.position + Vec3{c * local.x + sn * local.z, local.y, -sn * local.x + c * local.z};
            // The coupling is on the engine's side, facing the crew.
            const Vec3 coupling = origin + toward * 1.15f + Vec3{0, 0.65f, 0};
            firefighters_.push_back({a, target, ready && workAge >= FirefighterModel::kDeploySeconds, phase, nozzle, coupling});
        }
    }
    citizens_->appendParked(*traffic_, agents_);
    for (const auto& animal : animals_) {
        Agent agent;
        agent.kind = animal.state.moving || animal.flying ? animal.walk : animal.idle;
        agent.position = animal.state.position; agent.yaw = animal.state.yaw;
        const auto& cycle = kinds_[agent.kind].walk;
        if (cycle) agent.frame = static_cast<std::uint16_t>(std::fmod(animal.state.phase, cycle->seconds) / cycle->seconds * WalkCycle::kFrames);
        agents_.push_back(agent);
    }
    for (const auto& p : pedestrians_->people()) {
        Agent a = pedestrians_->agent(p);
        if (!p.nativeRoute) a.position.y = city_.groundHeight(a.position.x, a.position.z);
        agents_.push_back(a);
    }
    crossoverAgents();
    for (std::uint32_t index = 0; index < metroLaid_.size(); ++index) {
        const LaidMetro& m = metroLaid_[index];
        if (!m.removed && m.shown) {
            if (m.place.def && m.place.def->type == "GRID_ITEM_BUILDING" && m.place.def->engineSound.any())
                buildingSounds_.push_back({kBuiltThing | index, m.place.position, &m.place.def->engineSound});
            Agent a;
            a.kind = m.kind;
            a.builtItem = kBuiltThing | index;
            a.position = m.place.position;
            a.yaw = m.place.yaw;
            agents_.push_back(a);
        }
    }
    for (const DoorWalk& w : doorWalks_) {
        if (w.delay > 0) continue;
        float left = w.walked;
        for (std::size_t i = 1; i < w.points.size(); ++i) {
            const Vec3 a = w.points[i - 1], b = w.points[i];
            const float d = length(b - a);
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
            // Idle clips are longer than walks. Load only the models that
            // actually wait, rather than every character of every era.
            const auto& passenger = stop.queue[k];
            const int walk = pedestrians_->kindOf(passenger.citizen, passenger.kind);
            if (walk >= 0 && waitingAnimations_.insert(static_cast<std::uint16_t>(walk)).second) {
                const auto* def = kinds_[static_cast<std::size_t>(walk)].def;
                try {
                    auto idle = WalkCycle::load(vfs_, def->meshPath, "idle", 25);
                    pedestrians_->setIdle(static_cast<std::uint16_t>(walk), static_cast<std::uint16_t>(kinds_.size()),
                                          static_cast<std::uint16_t>(idle.frames.size()), idle.seconds);
                    kinds_.push_back({def, std::move(idle)});
                } catch (const FormatError&) { /* Add-on characters may provide only a walk. */ }
            }
            const auto [p, yaw] = queueSpot(i, k, stop.queue[k].citizen);
            agents_.push_back(pedestrians_->standing(stop.queue[k].citizen, stop.queue[k].kind, p, yaw, clock_));
        }
    }
}

namespace {
// Heights of the walking surfaces of the native sign, shelter and luxury stops.
float tramDeckHeight(std::uint8_t look) { return look == 2 ? 0.11f : 0.533f; }
}

void Simulation::walkDoors() {
    std::vector<Agent> units;
    std::vector<Vec3> boardingDoors;
    for (const Transit::DoorUse& use : transit_->takeDoorUses()) {
        const Traffic::Car* car = traffic_->find(use.car);
        if (!car) continue;
        units.clear();
        traffic_->appendAgents(*car, units);
        // The doors of the set the vehicle opens there (FUN_101152a0 picks it
        // by the stop flag of the path it came in by), the way in or the way
        // out: the outer end of their paths. A model without door animation
        // uses the doors nearest to the stop.
        struct Door { Vec3 outside, inside; std::optional<Vec3> sill; float outerHeight; };
        std::vector<Door> doors;
        const Vec3 site = transit_->sites()[use.stop].position;
        float nearest = 1e30f;
        std::vector<std::pair<Door, float>> all;
        for (const Agent& unit : units) {
            const ObjectDef* def = kinds_[unit.kind].def;
            if (!def) continue;
            const VehicleAnimation* motion = kinds_[unit.kind].motion.get();
            const bool sided = motion && !motion->loopFrames && motion->sets > 0;
            const int side = sided ? motion->side[static_cast<std::size_t>(openSet(*car, unit, motion, use.stop))] : 0;
            const float c = std::cos(unit.yaw), s = std::sin(unit.yaw);
            const float cp = std::cos(unit.pitch), sp = std::sin(unit.pitch);
            const auto at = [&](Vec3 v) {
                const float z = v.z * cp + v.y * sp;
                return Vec3{v.x * c + z * s, v.y * cp - v.z * sp, z * c - v.x * s} + unit.position;
            };
            const bool hasSide = side != 0 && std::any_of(def->doorPaths.begin(), def->doorPaths.end(), [&](const ObjectDef::DoorPath& p) {
                return p.enter == use.enter && ((use.enter ? p.from : p.to).x > 0 ? 1 : -1) == side;
            });
            for (ObjectDef::DoorPath path : def->doorPaths) {
                if (path.enter != use.enter) continue;
                if (motion && motion->tramDoors && !hasSide) {
                    path.from.x = -path.from.x;
                    path.to.x = -path.to.x;
                }
                Vec3 outer = use.enter ? path.from : path.to;
                Vec3 inner = use.enter ? path.to : path.from;
                const bool selected = hasSide || (side != 0 && motion && motion->tramDoors);
                if (selected && (outer.x > 0 ? 1 : -1) != side) continue;
                // Some scripts put the entire walk at street level, or even
                // list a door that never opens. Follow the animated aperture.
                std::optional<Vec3> sill;
                if (motion && !motion->tramSills.empty()) {
                    const auto& edge = *std::min_element(motion->tramSills.begin(), motion->tramSills.end(),
                        [&](Vec3 a, Vec3 b) { return std::abs(a.z-outer.z) < std::abs(b.z-outer.z); });
                    if (std::abs(edge.z-outer.z) > 1.f && motion->tramSills.size() > 1) continue;
                    outer.z = inner.z = edge.z;
                    inner.y = edge.y;
                    sill = at({std::copysign(std::max(0.9f, edge.x) + 0.12f, outer.x), edge.y, edge.z});
                }
                if (transit_->sites()[use.stop].way == RoadNetwork::Road && std::abs(outer.x) > 1.5f) {
                    // The bus script starts at floor height. Approach on
                    // the pavement and step up only at the door.
                    sill = at({std::copysign(1.35f, outer.x), inner.y, outer.z});
                    outer.y = site.y - network_->position(transit_->sites()[use.stop].segment,
                                                          transit_->sites()[use.stop].halt).y;
                }
                const Door d{at(outer), at(inner), sill, outer.y};
                if (selected) {
                    all.push_back({d, 0.0f});
                    nearest = 0;
                    continue;
                }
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
        // Prefer the nearest free opening when several people board together.
        const auto taken = [&](const Door& d) {
            return std::any_of(boardingDoors.begin(), boardingDoors.end(),
                [&](Vec3 p) { return length(p - d.outside) < 0.4f; });
        };
        const Vec3 waitedAt = use.enter ? queueSpot(use.stop, use.queued, use.citizen).first : Vec3{};
        const Door& door = use.enter ? *std::min_element(doors.begin(), doors.end(), [&](const Door& a, const Door& b) {
            if (taken(a) != taken(b)) return !taken(a);
            return Transit::distance(a.outside, waitedAt) < Transit::distance(b.outside, waitedAt);
        }) : doors[static_cast<std::size_t>(use.door) % doors.size()];
        if (use.enter) boardingDoors.push_back(door.outside);
        DoorWalk w;
        w.citizen = use.citizen;
        w.kind = use.kind;
        w.speed = pedestrians_->speedOf(use.citizen, use.kind);
        const auto& stop = transit_->sites()[use.stop];
        const bool tram = stop.way == RoadNetwork::Tram && !transit_->climbs(use.stop);
        const Vec3 way = network_->direction(stop.segment, stop.halt);
        const Vec3 right = normalize(Vec3{-way.z, 0, way.x});
        const float curb = dot(site - network_->position(stop.segment, stop.halt), right);
        const bool crossing = tram && stop.road == RoadNetwork::StopSite::Road::Large && curb >= 2.6f;
        Vec3 outside = door.outside;
        if (use.enter || crossing) {
            Vec3 queue = use.enter ? waitedAt : queueSpot(use.stop, use.door % 8, use.citizen).first;
            const Vec3 across = outside - door.inside;
            const float beyond = (queue.x - door.inside.x) * across.x + (queue.z - door.inside.z) * across.z;
            if (beyond < 0) {
                const float len2 = std::max(1e-4f, across.x * across.x + across.z * across.z);
                queue = queue - Vec3{across.x, 0, across.z} * (2 * beyond / len2);
            }
            w.points.push_back(queue);
            if (crossing) {
                // Step off the kerb, cross at road height, then step up at
                // the door. Never interpolate through the platform itself.
                const float near = dot(queue-site, right), far = dot(site-outside, right);
                if (near > 0 && far > 0.5f) {
                    Vec3 edge = queue + (outside-queue)*(near/(near+far));
                    edge.y = queue.y;
                    w.points.push_back(edge);
                    Vec3 street = edge + (outside-edge)*(0.45f/far);
                    street.y = queue.y - tramDeckHeight(transit_->stops()[use.stop].look);
                    w.points.push_back(street);
                    outside.y -= door.outerHeight;
                }
            }
        }
        if (tram && !crossing)
            outside.y += tramDeckHeight(transit_->stops()[use.stop].look) - door.outerHeight;
        w.points.push_back(outside);
        if (door.sill) w.points.push_back(*door.sill);
        w.points.push_back(door.inside);
        if (!use.enter) std::reverse(w.points.begin(), w.points.end());
        for (std::size_t i = 1; i < w.points.size(); ++i) w.length += length(w.points[i] - w.points[i - 1]);
        float seconds = w.length / std::max(0.1f, w.speed);
        // Keep the entire closing animation after the last walker.
        if (crossing) traffic_->holdTramCrossing(use.car, seconds + kStep);
        transit_->holdVehicle(use.car, seconds + Transit::kLastBoarding);
        Vec3 toward = transit_->sites()[use.stop].position;
        if (!use.enter && transit_->climbs(use.stop)) {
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
            for (std::size_t i = 1; i < w.points.size(); ++i) w.length += length(w.points[i] - w.points[i - 1]);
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
            transit_->delayArrival(use.citizen, held, transit_->climbs(use.stop) ? std::nullopt : std::optional(w.points.back()));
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

int Simulation::openSet(const Traffic::Car& car, const Agent& unit, const VehicleAnimation* motion, std::uint32_t stop) const {
    if (!motion || motion->sets <= 0) return 0;
    if (motion->tramDoors && stop < transit_->sites().size()) {
        const Vec3 offset = transit_->sites()[stop].position - unit.position;
        const float localX = offset.x * std::cos(unit.yaw) - offset.z * std::sin(unit.yaw);
        if (std::abs(localX) > 0.05f) {
            const int side = localX > 0 ? 1 : -1;
            return motion->side[0] == side ? 0 : 1;
        }
    }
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
        Stairs* nearestEntrance = nullptr;
        for (Stairs& st : stairs_)
            if (!st.points.empty() && st.points.back().y > chain.back().y - 3 &&
                flatDistance(st.points.back(), chain.back()) < 35 &&
                (!nearestEntrance || flatDistance(st.points.back(), chain.back()) < flatDistance(nearestEntrance->points.back(), chain.back())))
                nearestEntrance = &st;
        if (!nearestEntrance) continue;
        const Vec3 top = chain.back() + up * 3.0f + Vec3{0, 1.5f, 0};
        nearestEntrance->points.push_back({top.x, top.y, top.z});
        for (std::size_t i = chain.size(); i-- > 0;) nearestEntrance->points.push_back(chain[i]);
        nearestEntrance->points.push_back(chain.front() - up * 2.0f);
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
    if (site.way == RoadNetwork::Tram && site.road == RoadNetwork::StopSite::Road::Large) {
        const float curb = dot(site.position - front, right);
        if (curb >= 2.6f) {
            const float row = 0.4f + 0.65f * static_cast<float>(k / 8 % 3);
            p = p + right * (curb + row - dot(p - front, right));
        }
    }
    const float n = std::max(std::hypot(way.x, way.z), 1e-4f);
    p.y = site.position.y + profileHeight(stopProfile(site, 12), ((p.x - site.position.x) * way.x + (p.z - site.position.z) * way.z) / n);
    if (site.way == RoadNetwork::Tram && !transit_->climbs(stop)) p.y += tramDeckHeight(transit_->stops()[stop].look);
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
    map.waterKinds = old.waterKinds;
    map.roadAccess = old.usesRoadAccess();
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
        saved.history.emplace();
        auto& history=*saved.history;
        history.closed=l.closed; history.serviceOpen=l.serviceOpen; history.customTicket=l.ticket.has_value();
        history.carried=l.carried; history.changed=l.changed; history.waited=l.waited;
        for(const auto& [site,use]:l.use) if(const auto found=siteItem.find(site);found!=siteItem.end())
            history.use.push_back({found->second,use.carried,use.waited});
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
            out.history = static_cast<const VehicleHistory&>(v);
            out.motion = traffic_->saveMotion(v.car);
            if (out.motion) {
                auto& m=*out.motion;
                m.standing=v.standing; m.finishingService=v.finishingService; m.failing=v.failing;
                m.timer=v.timer; m.exchange=v.exchange; m.stood=v.stood; m.broken=v.broken;
            }
            saved.vehicles.push_back(std::move(out));
        }
        map.lines.push_back(std::move(saved));
    }
    // Rider identities and their remaining journeys use saved item/line indices.
    std::unordered_map<std::uint32_t,std::uint32_t> savedLine;
    for(std::uint32_t i=0;i<transit_->lines().size();++i) savedLine[transit_->lines()[i].id]=i;
    const auto savePassenger=[&](SavedPassenger p,const Transit::Journey& rest) {
        const auto ride=citizens_->saveRide(p.ride.citizen);
        if(!ride) return;
        p.ride=*ride;
        for(auto* placement:{&p.ride.start,&p.ride.target}) {
            const auto item=city_.placements[*placement].item;
            if(item>=kept.size() || kept[item]==kNoItem) return;
            *placement=kept[item];
        }
        const auto stopItem=[&](std::uint32_t& stop) {
            const auto found=siteItem.find(stop);
            if(found==siteItem.end()) return false;
            stop=found->second; return true;
        };
        if(!stopItem(p.destination) || (p.stop!=Transit::kNone && !stopItem(p.stop))) return;
        if(!p.pendingArrival) {
            if(!savedLine.contains(p.line)) return;
            p.line=savedLine.at(p.line);
        }
        p.restPaid=rest.paid;
        for(std::size_t i=0;i<rest.count;++i) {
            SavedPassenger::Leg leg{rest.legs[i].line,rest.legs[i].from,rest.legs[i].to};
            if(!savedLine.contains(leg.line) || !stopItem(leg.from) || !stopItem(leg.to)) return;
            leg.line=savedLine.at(leg.line); p.rest.push_back(leg);
        }
        for(const auto& walk:doorWalks_) if(walk.citizen==p.ride.citizen) {
            SavedPassenger::Walk out;
            out.walked=walk.walked; out.length=walk.length; out.speed=walk.speed; out.delay=walk.delay; out.stairs=walk.stairs;
            for(const auto point:walk.points) out.points.push_back({point.x,point.y,point.z});
            p.walks.push_back(std::move(out));
        }
        map.passengers.push_back(std::move(p));
    };
    for(std::uint32_t stop=0;stop<transit_->stops().size();++stop)
        for(const auto& waiting:transit_->stops()[stop].queue) {
            SavedPassenger p; p.ride.citizen=waiting.citizen; p.line=waiting.line; p.stop=stop;
            p.destination=waiting.to; p.kind=waiting.kind; p.paid=waiting.paid; p.since=waiting.since;
            savePassenger(p,waiting.rest);
        }
    for(const auto& line:transit_->lines())
        for(std::uint32_t vehicle=0;vehicle<line.vehicles.size();++vehicle)
            for(const auto& aboard:line.vehicles[vehicle].aboard) {
                SavedPassenger p; p.ride.citizen=aboard.citizen; p.line=line.id; p.vehicle=vehicle;
                p.destination=aboard.to; p.kind=aboard.kind; p.paid=aboard.paid;
                savePassenger(p,aboard.rest);
            }
    for(const auto& pending:transit_->pendingArrivals()) {
        const auto& arrival=pending.arrival;
        SavedPassenger p; p.ride.citizen=arrival.citizen; p.line=Transit::kNone;
        p.pendingArrival=true; p.arrivalHeld=pending.delayed; p.arrivalDelay=pending.left; p.stop=p.destination=arrival.stop;
        p.kind=citizens_->info(arrival.citizen).kind; p.paid=arrival.used;
        if(arrival.from) p.arrivalFrom=std::array<float,3>{arrival.from->x,arrival.from->y,arrival.from->z};
        savePassenger(p,arrival.next);
    }
    for(const auto& [person,phase]:pedestrians_->saveWalks()) {
        const auto saved=citizens_->saveWalking(person.citizen);
        if(!saved) continue;
        auto walker=*saved; walker.person=person; walker.phase=phase;
        if(phase!=2) walker.model=walkerModel(person.model);
        bool valid=true;
        for(auto* placement:{&walker.trip.start,&walker.trip.target}) {
            const auto item=city_.placements[*placement].item;
            if(item>=kept.size() || kept[item]==kNoItem) { valid=false; break; }
            *placement=kept[item];
        }
        for(auto& leg:walker.journey) {
            const auto from=siteItem.find(leg.from), to=siteItem.find(leg.to);
            if(!savedLine.contains(leg.line) || from==siteItem.end() || to==siteItem.end()) { valid=false; break; }
            leg.line=savedLine.at(leg.line); leg.from=from->second; leg.to=to->second;
        }
        if(valid) map.walkers.push_back(std::move(walker));
    }
    const auto saveDriver=[&](std::uint32_t id,const Traffic::Car* car) {
        const auto trip=citizens_->saveDriving(id);
        if(!trip) return;
        SavedDriver driver; driver.trip=*trip;
        for(auto* placement:{&driver.trip.start,&driver.trip.target}) {
            const auto item=city_.placements[*placement].item;
            if(item>=kept.size() || kept[item]==kNoItem) return;
            *placement=kept[item];
        }
        driver.model=carModel(car ? car->model : citizens_->drivingModel(id));
        driver.ownedModel=carModel(citizens_->info(id).car);
        auto units = carUnits(car ? car->model : citizens_->drivingModel(id));
        if (units.size() > 1) driver.units = std::move(units);
        if(driver.model.empty()) return;
        if(car) {
            driver.motion=traffic_->saveMotion(car->id);
            if(!driver.motion) return;
            driver.tint=car->tint;
        }
        map.drivers.push_back(std::move(driver));
    };
    for(const auto& car:traffic_->cars())
        if(!car.service && car.driver!=Traffic::kNone) saveDriver(car.driver,&car);
    for(const auto driver:traffic_->pendingArrivals()) saveDriver(driver,nullptr);
    map.citizenSchedules=citizens_->saveSchedules([this](int model){return carModel(model);});
    map.citizenDrivers=static_cast<std::uint32_t>(citizens_->drivers());
    for(auto& schedule:map.citizenSchedules)
        for(auto* placement:{&schedule.trip.start,&schedule.trip.target}) {
            if(*placement==Citizens::kNowhere) continue;
            const auto item=city_.placements[*placement].item;
            *placement=item<kept.size() ? kept[item] : kNoItem;
        }
    map.services.emplace();
    auto& services=*map.services;
    services.runtime=SavedServices::Runtime{hour_,citizens_->randomState(),traffic_->randomState(),transit_->randomState(),
        citizens_->realisticTime(),static_cast<std::uint32_t>(citizens_->gameDate()),citizens_->dayLength()};
    services.clock=clock_; services.fireClock=fireClock_; services.nextCall=nextServiceCall_;
    services.nextFire=nextFire_; services.forced=fireForced_;
    services.fireRandom=fireRandom_.state(); services.serviceRandom=serviceRandom_.state();
    std::unordered_set<std::uint32_t> savedCars;
    const auto saveServiceCar=[&](std::uint32_t id) {
        if(savedCars.contains(id)) return true;
        const auto* car=traffic_->find(id);
        if(!car) return false;
        const auto motion=traffic_->saveMotion(id);
        if(!motion) return false;
        services.cars.push_back({id,carModel(car->model),*motion,car->tint,car->emergency});
        savedCars.insert(id); return true;
    };
    const auto itemOfPlacement=[&](std::uint32_t placement) {
        const auto item=city_.placements[placement].item;
        return item<kept.size() ? kept[item] : kNoItem;
    };
    for(const auto& call:serviceCalls_) {
        const auto& base=serviceBases_[call.base];
        const auto from=itemOfPlacement(base.placement), target=itemOfPlacement(call.target);
        if(from!=kNoItem && target!=kNoItem && saveServiceCar(call.car))
            services.calls.push_back({call.car,from,target,static_cast<std::uint32_t>(base.duty),call.age,call.stopTime,call.returning});
    }
    for(const auto& fire:fires_) {
        SavedServices::Fire saved; saved.building=itemOfPlacement(fire.placement);
        if(saved.building==kNoItem) continue;
        saved.id=fire.id; saved.position=fire.position; saved.left=fire.left; saved.age=fire.age;
        saved.fighting=fire.fighting; saved.dispatched=fire.dispatched;
        if(fire.dispatched) {
            saved.station=traffic_->savedSegment(fire.station);
        }
        for(const auto& [segment,halt]:fire.waiting) saved.waiting.emplace_back(traffic_->savedSegment(segment),halt);
        for(const auto id:fire.engines) if(saveServiceCar(id)) saved.engines.push_back(id);
        services.fires.push_back(std::move(saved));
    }
    for(const auto id:returningEngines_) if(saveServiceCar(id)) services.returning.push_back(id);
    saveAccidents(map,saveServiceCar,itemOfPlacement);
    map.strollers.emplace();
    map.pedestrianRandomState=pedestrians_->randomState();
    for(const auto& person:pedestrians_->people()) if(person.citizen==Pedestrians::kStroller) {
        SavedWalker stroller; stroller.trip.citizen=Pedestrians::kStroller;
        stroller.person=person; stroller.model=walkerModel(person.model);
        map.strollers->push_back(std::move(stroller));
    }
    map.world=world_->save([this](std::uint16_t kind){return kinds_[kind].def->name;});
    map.citizenIdentities=citizens_->saveIdentities();
    for(auto& identity:map.citizenIdentities)
        for(auto* placement:{&identity.home,&identity.work}) {
            if(*placement==Citizens::kNowhere) continue;
            const auto item=city_.placements[*placement].item;
            *placement=item<kept.size() ? kept[item] : kNoItem;
        }
    map.animals.emplace();
    for (const auto& animal : animals_) map.animals->push_back(animal.state);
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
