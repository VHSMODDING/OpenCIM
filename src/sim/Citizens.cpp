// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Citizens.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <unordered_map>

namespace ocim {
namespace {

constexpr float kReach = 75;      // metres from a building to its street
constexpr float kParkReach = 45;  // metres from the destination to a parking spot
constexpr float kSlowRoad = 25;   // m/s; nobody stops on faster roads
constexpr float kRetry = 5;       // seconds before another attempt to leave
constexpr float kAnyCost = 1e9f;
constexpr int kMaxTries = 4;

// FUN_100ce420, FUN_100ce5d0: places are drawn at random, up to 32 times, and
// taken with the chance n / (n + distance^2), distance from home in cells.
constexpr int kDraws = 32;
constexpr float kNear2 = 131072;

float flat2(Vec3 a, Vec3 b) { return (a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z); }

} // namespace

void Citizens::Pool::add(std::uint32_t building, float places) {
    if (places <= 0) return;
    buildings.push_back(building);
    cumulative.push_back(total() + places);
}

std::uint32_t Citizens::Pool::pick(Random& random) const {
    if (buildings.empty()) return kNone;
    const auto it = std::upper_bound(cumulative.begin(), cumulative.end(), random.unit() * cumulative.back());
    return buildings[std::min<std::size_t>(static_cast<std::size_t>(it - cumulative.begin()), buildings.size() - 1)];
}

Citizens::Citizens(const City& city, const CitizenRules& rules, const RoadNetwork& network, std::vector<ParkingSpot> parking, std::vector<Choice> choices,
                   std::size_t count, Tint tint, std::uint64_t seed, unsigned modelMask)
    : rules_(rules), tint_(std::move(tint)), parking_(std::move(parking)), choices_(std::move(choices)), modelMask_(modelMask), random_(seed) {
    std::vector<std::pair<std::uint32_t, std::uint8_t>> homes; // building, kind
    cellSize_ = city.map.cellSize;
    // Lanes where a car can stop: ordinary road, which leads on.
    constexpr float kTile = 40;
    const auto key = [](Vec3 p, int dx, int dz) {
        return (static_cast<std::int64_t>(std::floor(p.x / kTile)) + dx) * 100003 + static_cast<std::int64_t>(std::floor(p.z / kTile)) + dz;
    };
    std::unordered_map<std::int64_t, std::vector<std::uint32_t>> stops;
    for (std::uint32_t i = 0; i < network.segments().size(); ++i) {
        const auto& s = network.segments()[i];
        if (s.way != RoadNetwork::Road) continue;
        const auto& lane = network.lanes()[s.lane];
        if (lane.intersection || lane.laneChange || !s.nextCount || !s.previousCount || s.speedLimit > kSlowRoad) continue;
        stops[key(s.to, 0, 0)].push_back(i);
    }
    for (const Placement& p : city.placements) {
        if (!p.def->places.any()) continue;
        Building b;
        b.position = p.position;
        const float reach = kReach + static_cast<float>(std::max(p.def->width, p.def->length)) * city.map.cellSize / 2;
        float best = reach * reach;
        for (int dx = -2; dx <= 2; ++dx)
            for (int dz = -2; dz <= 2; ++dz)
                if (const auto it = stops.find(key(p.position, dx, dz)); it != stops.end())
                    for (const std::uint32_t i : it->second)
                        if (const float d = flat2(network.segments()[i].to, p.position); d < best) {
                            best = d;
                            b.segment = i;
                        }
        if (b.segment != kNone) b.kerb = std::sqrt(best);
        const auto index = static_cast<std::uint32_t>(buildings_.size());
        b.placement = static_cast<std::uint32_t>(&p - city.placements.data());
        b.duties = p.def->places.duties;
        b.works = p.def->places.works;
        b.homes = p.def->places.homes;
        b.barred = p.def->places.barred;
        const GridMap::Item& item = city.map.items[p.item];
        b.timelineAdded = item.timelineAdded;
        b.cell = std::uint32_t(item.z) * city.map.width + item.x;
        b.open = p.def->places.open;
        b.period = p.def->places.period;
        b.phase = std::uint32_t(item.x) + item.z;
        byPlacement_[b.placement] = index;
        for (std::uint8_t k = 0; k < kCitizenKinds; ++k) {
            homes.insert(homes.end(), p.def->places.homes[k], {index, k});
            freeWork_[k].insert(freeWork_[k].end(), p.def->places.works[k], index);
        }
        for (std::size_t v = 0; v < kVisitKinds; ++v) visits_[v].add(index, p.def->places.visits[v]);
        buildings_.push_back(b);
    }
    if (homes.empty()) return;

    // One citizen per home place, unless the map says otherwise.
    const std::size_t places = homes.size();
    for (std::size_t i = 0; i < places; ++i) std::swap(homes[i], homes[i + random_.below(static_cast<std::uint32_t>(places - i))]);
    citizens_.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        citizens_[i].home = citizens_[i].place = homes[i % places].first;
        citizens_[i].kind = homes[i % places].second;
    }
    for (Citizen& c : citizens_) {
        if (random_.below(100) >= joblessRate_) findWork(c);
        c.car = c.vehicle = drawVehicle(c, Visit::None);
        c.eagerness = random_.unit();
        owners_ += c.car >= 0;

        // Anywhere in a plan just made, home included (assumed).
        makePlan(c);
        for (std::uint32_t k = random_.below(c.planned); k > 0 && c.planned > 1; --k) --c.planned;
        if (const std::uint32_t at = destination(c, c.plan[c.planned - 1u]); at != kNone) c.place = at;
        --c.planned;
        const float lo = rules_.minCycle * rules_.minCycle, hi = rules_.maxCycle * rules_.maxCycle;
        c.timer = random_.unit() * std::sqrt(lo + random_.unit() * (hi - lo));
    }
    drivers_ = owners_;
}

std::int16_t Citizens::drawVehicle(const Citizen& c, Visit duty) {
    // FUN_100ce250: by weight, among the models of the years in use.
    const auto fits = [&](const Choice& o) { return o.duty == duty && o.citizen == c.kind && (o.eras & modelMask_); };
    float weights = 0;
    for (const Choice& o : choices_) weights += fits(o) ? o.weight : 0;
    float pick = random_.unit() * weights;
    int model = -1;
    for (const Choice& o : choices_)
        if (fits(o)) {
            model = o.model;
            if ((pick -= o.weight) < 0) break;
        }
    return static_cast<std::int16_t>(model);
}

void Citizens::setDrivers(std::size_t count, bool assignParking) {
    drivers_ = std::min(count, owners_);
    share_ = owners_ ? static_cast<float>(drivers_) / static_cast<float>(owners_) : 0;
    if (!assignParking) return;
    for (Citizen& c : citizens_) {
        if (c.state != State::Idle || c.car < 0) continue;
        if (c.eagerness >= share_) unpark(c);
        else if (c.spot == kNone) park(c);
    }
}

bool Citizens::closeEnough(std::uint32_t home, std::uint32_t place) {
    // FUN_100ce420, FUN_100ce5d0: with the scenario's clusters, only places of the
    // home's cluster, by the value at the cell of each item.
    if (!clusters_.empty() && cluster(buildings_[home]) != cluster(buildings_[place])) return false;
    const float cells2 = flat2(buildings_[home].position, buildings_[place].position) / (cellSize_ * cellSize_);
    return random_.unit() <= kNear2 / (kNear2 + cells2);
}

std::uint32_t Citizens::nearHome(const Pool& pool, std::uint32_t home, std::uint8_t kind, Visit visit) {
    for (int i = 0; i < kDraws; ++i) {
        const std::uint32_t b = pool.pick(random_);
        // FUN_100ce5d0: a building may keep some kinds of visitors away, and
        // take shoppers, visitors and errands only on its opening days.
        if (b == kNone || (closeEnough(home, b) && !(buildings_[b].barred >> kind & 1) && opened(buildings_[b], visit))) return b;
    }
    return kNone;
}

bool Citizens::opened(const Building& b, Visit visit) const {
    if (b.period == 0 || (visit != Visit::Shopping && visit != Visit::Leisure && visit != Visit::Government)) return true;
    return (static_cast<std::uint32_t>(date_) + b.phase) % b.period < b.open;
}

void Citizens::countTrip(std::uint32_t building, bool byLine) {
    // FUN_100d18f0: the 16th trip by line from a building makes it as popular
    // as can be; the 16th other trip sets its popularity from the share of
    // trips by line. Both counts start again.
    if (building >= buildings_.size()) return;
    Building& b = buildings_[building];
    if (byLine) {
        if (b.lineTrips == 15) {
            b.popularity = 15;
            b.lineTrips = b.otherTrips = 0;
        } else {
            ++b.lineTrips;
        }
    } else if (b.otherTrips == 15) {
        b.popularity = static_cast<std::uint8_t>(std::min(0xF000u, (static_cast<unsigned>(b.lineTrips) << 16) / (b.lineTrips + 15u)) >> 12);
        b.lineTrips = b.otherTrips = 0;
    } else {
        ++b.otherTrips;
    }
}

unsigned Citizens::popularity(std::uint32_t placement) const {
    const auto it = byPlacement_.find(placement);
    return it == byPlacement_.end() ? 0 : buildings_[it->second].popularity;
}

std::uint32_t Citizens::roadAccess(std::uint32_t placement) const {
    const auto it = byPlacement_.find(placement);
    return it == byPlacement_.end() ? RoadNetwork::kNone : buildings_[it->second].segment;
}

void Citizens::refreshRoadAccess(const RoadNetwork& network) {
    carWays_.batch.finish();
    constexpr float tile = 40;
    const auto key = [](Vec3 p, int dx, int dz) {
        return (static_cast<std::int64_t>(std::floor(p.x/tile))+dx)*100003 + static_cast<std::int64_t>(std::floor(p.z/tile))+dz;
    };
    std::unordered_map<std::int64_t, std::vector<std::uint32_t>> roads;
    for (std::uint32_t i = 0; i < network.segments().size(); ++i) {
        const auto& segment = network.segments()[i];
        const auto& lane = network.lanes()[segment.lane];
        if (segment.way == RoadNetwork::Road && !lane.removed && !lane.intersection && !lane.laneChange && segment.nextCount && segment.previousCount && segment.speedLimit <= kSlowRoad)
            roads[key(segment.to, 0, 0)].push_back(i);
    }
    for (auto& building : buildings_) {
        if (building.segment == kNone || !network.lanes()[network.segments()[building.segment].lane].removed) continue;
        building.segment = kNone;
        float best = (building.kerb+24)*(building.kerb+24);
        for (int dz = -2; dz <= 2; ++dz) for (int dx = -2; dx <= 2; ++dx)
            if (const auto found = roads.find(key(building.position, dx, dz)); found != roads.end())
                for (auto i : found->second) {
                    const float distance = flat2(network.segments()[i].to, building.position);
                    if (distance < best) { best = distance; building.segment = i; }
                }
        if (building.segment != kNone) building.kerb = std::sqrt(best);
    }
}

void Citizens::findWork(Citizen& c) {
    auto& places = freeWork_[c.kind];
    for (int i = 0; i < kDraws && !places.empty(); ++i) {
        const std::size_t at = random_.below(static_cast<std::uint32_t>(places.size()));
        if (!closeEnough(c.home, places[at])) continue;
        c.work = places[at];
        places[at] = places.back();
        places.pop_back();
        const Building& b = buildings_[c.work];
        c.duty = random_.unit() * b.works[c.kind] < b.duties[c.kind].jobs ? b.duties[c.kind].visit : Visit::None;
        return;
    }
}

void Citizens::removeBuilding(std::uint32_t placement) {
    const auto b = std::find_if(buildings_.begin(), buildings_.end(), [&](const Building& x) { return x.placement == placement; });
    if (b == buildings_.end()) return;
    const auto gone = static_cast<std::uint32_t>(b - buildings_.begin());
    for (auto& places : freeWork_) std::erase(places, gone);
    for (Pool& pool : visits_) {
        Pool rest;
        for (std::size_t i = 0; i < pool.buildings.size(); ++i)
            if (pool.buildings[i] != gone) rest.add(pool.buildings[i], pool.cumulative[i] - (i ? pool.cumulative[i - 1] : 0.0f));
        pool = std::move(rest);
    }
    std::array<std::vector<std::uint32_t>, kCitizenKinds> homes;
    for (const Citizen& c : citizens_)
        if (c.home != gone) homes[c.kind].push_back(c.home);
    for (Citizen& c : citizens_) {
        if (c.work == gone) {
            c.work = kNone;
            c.duty = Visit::None;
        }
        if (c.home == gone && !homes[c.kind].empty()) c.home = homes[c.kind][random_.below(static_cast<std::uint32_t>(homes[c.kind].size()))];
    }
}

void Citizens::setClusters(std::vector<std::uint8_t> clusters) {
    clusters_ = std::move(clusters);
    if (clusters_.empty()) return;
    // The saved citizens of such a scenario work in their own cluster: those
    // made here who do not look again (*assumed*, the engine only checks new picks).
    for (Citizen& c : citizens_)
        if (c.work != kNone && cluster(buildings_[c.home]) != cluster(buildings_[c.work])) {
            dismiss(c);
            findWork(c);
        }
}

void Citizens::dismiss(Citizen& c) {
    freeWork_[c.kind].push_back(c.work);
    c.work = kNone;
    c.duty = Visit::None;
}

void Citizens::makePlan(Citizen& c) {
    // FUN_100cbd50: three draws among work, shopping and leisure by the
    // chances of setReasonProbability, those drawn twice kept once. The last
    // reason, the government, is only reached when the chances leave room.
    const CitizenRules::Reasons& chance = rules_.reasons[c.kind];
    std::array<Stop, kMaxPlan> stops{};
    std::uint32_t n = 0;
    std::array<bool, 5> seen{};
    for (int i = 0; i < 3; ++i) {
        float pick = c.work != kNone ? static_cast<float>(random_.below(100)) : chance.work + random_.unit() * (100 - chance.work);
        Stop stop = Stop::Government;
        if (pick < chance.work) stop = Stop::Work;
        else if ((pick -= chance.work) < chance.shopping) stop = Stop::Shopping;
        else if ((pick -= chance.shopping) < chance.leisure) stop = Stop::Leisure;
        bool& already = seen[static_cast<std::size_t>(stop) % seen.size()];
        if (already) continue;
        already = true;
        stops[n++] = stop;
        // A trip for work leads from the workplace and back to it.
        if (stop == Stop::Work && c.duty != Visit::None && random_.unit() < rules_.dutyProbability[static_cast<std::size_t>(c.duty)]) {
            stops[n++] = Stop::Duty;
            stops[n++] = Stop::Work;
        }
    }
    c.planned = 0;
    c.plan[c.planned++] = Stop::Home;
    while (n > 0) c.plan[c.planned++] = stops[--n];
}

std::uint32_t Citizens::destination(const Citizen& c, Stop stop) {
    const auto visit = [&](Visit v) { return nearHome(visits_[static_cast<std::size_t>(v)], c.home, c.kind, v); };
    switch (stop) {
    case Stop::Home: return c.home;
    case Stop::Work: return c.work;
    case Stop::Shopping: return visit(Visit::Shopping);
    case Stop::Leisure: return visit(Visit::Leisure);
    case Stop::Government: return visit(Visit::Government);
    case Stop::Duty: break;
    }
    const bool emergency = c.duty == Visit::Injury || c.duty == Visit::Fire || c.duty == Visit::Police;
    return visit(emergency ? Visit::Emergency : c.duty);
}

void Citizens::park(Citizen& c) {
    const Vec3 p = buildings_[c.place].position;
    float best = kParkReach * kParkReach;
    for (std::uint32_t i = 0; i < parking_.size(); ++i) {
        if (parking_[i].taken) continue;
        if (const float distance = flat2(parking_[i].position, p); distance < best) {
            best = distance;
            c.spot = i;
        }
    }
    if (c.spot == kNone) return;
    parking_[c.spot].taken = true;
    ++parked_;
}

void Citizens::unpark(Citizen& c) {
    if (c.spot == kNone) return;
    parking_[c.spot].taken = false;
    c.spot = kNone;
    --parked_;
}

void Citizens::arrive(Citizen& c) {
    c.place = c.target;
    c.state = State::Idle;
    // Realistic time: the stay counts from the arrival, however long the way was.
    if (realistic_) c.timer = stay(static_cast<std::uint32_t>(&c - citizens_.data()), c);
}

void Citizens::endRide(std::uint32_t id) {
    Citizen& c = citizens_[id];
    const auto used = used_.find(id);
    // Kept for the scripts; without anyone to take them, the last ones will do.
    if (rides_.size() > 4096) rides_.clear();
    rides_.push_back({id, buildings_[c.place].placement, buildings_[c.target].placement, used == used_.end() ? std::uint8_t{0} : used->second});
    if (used != used_.end()) used_.erase(used);
    ++ridden_;
    arrive(c);
}

Citizens::Info Citizens::info(std::uint32_t citizen) const {
    const Citizen& c = citizens_.at(citizen);
    const auto place = [&](std::uint32_t b) { return b == kNone ? kNowhere : buildings_[b].placement; };
    return {c.kind, c.state, c.car, place(c.home), place(c.work), place(c.place), place(c.state == State::Idle || c.angry ? c.place : c.target), c.angry};
}

std::optional<CitizenRide> Citizens::saveRide(std::uint32_t id,bool walking,bool driving) const {
    if(id>=citizens_.size()) return std::nullopt;
    const auto& c=citizens_[id];
    const bool onFoot = c.state == State::Walking || c.state == State::ToStop || c.state == State::FromStop || c.state == State::ToCar || c.state == State::FromCar;
    const bool matches=driving ? c.state==State::Driving : walking ? onFoot : c.state==State::Riding;
    if(!matches || c.place==kNone || c.target==kNone) return std::nullopt;
    CitizenRide r; r.citizen=id; r.start=buildings_[c.place].placement; r.target=buildings_[c.target].placement;
    r.timer=c.timer; r.planned=c.planned; r.going=static_cast<std::uint8_t>(c.going); r.tries=c.tries;
    for(std::size_t i=0;i<r.plan.size();++i) r.plan[i]=static_cast<std::uint8_t>(c.plan[i]);
    return r;
}

std::optional<CitizenRide> Citizens::saveDriving(std::uint32_t id) const {
    return saveRide(id,false,true);
}

bool Citizens::restoreDriving(const CitizenRide& trip,int model,int ownedModel,bool apply) {
    if(model<0 || !restoreRide(trip,false)) return false;
    if(!apply) return true;
    restoreRide(trip);
    auto& citizen=citizens_[trip.citizen];
    if(citizen.car>=0) --owners_;
    citizen.car=static_cast<std::int16_t>(ownedModel);
    if(citizen.car>=0) ++owners_;
    citizen.vehicle=static_cast<std::int16_t>(model);
    citizen.state=State::Driving;
    return true;
}

bool Citizens::restoreNativeParking(std::uint32_t id, int model, std::uint32_t reference) {
    auto& citizen = citizens_.at(id);
    if (citizen.state == State::Driving || model < 0 || !reference) return false;
    const auto spot = std::find_if(parking_.begin(), parking_.end(), [&](const ParkingSpot& place) {
        return place.nativeReference == reference && !place.taken;
    });
    if (spot == parking_.end()) return false;
    unpark(citizen);
    citizen.vehicle = static_cast<std::int16_t>(model);
    citizen.spot = static_cast<std::uint32_t>(spot - parking_.begin());
    spot->taken = true;
    ++parked_;
    return true;
}

std::optional<Vec3> Citizens::parkingPosition(std::uint32_t id) const {
    const auto spot = citizens_.at(id).spot;
    return spot == kNone ? std::nullopt : std::optional<Vec3>(parking_[spot].position);
}

bool Citizens::restoreRide(const CitizenRide& r,bool apply,bool preserveParking) {
    if(r.citizen>=citizens_.size() || r.planned>kMaxPlan || r.going>5 || !std::isfinite(r.timer)) return false;
    const auto start=byPlacement_.find(r.start), target=byPlacement_.find(r.target);
    if(start==byPlacement_.end() || target==byPlacement_.end()) return false;
    for(const auto stop:r.plan) if(stop>5) return false;
    auto& c=citizens_[r.citizen];
    if(c.state!=State::Idle) return false;
    if(!apply) return true;
    if (!preserveParking) unpark(c);
    c.place=start->second; c.target=target->second; c.state=State::Riding; c.angry=false;
    c.timer=r.timer; c.planned=r.planned; c.going=static_cast<Stop>(r.going); c.tries=r.tries;
    for(std::size_t i=0;i<r.plan.size();++i) c.plan[i]=static_cast<Stop>(r.plan[i]);
    return true;
}

std::optional<SavedWalker> Citizens::saveWalking(std::uint32_t id) const {
    const auto trip=saveRide(id,true);
    if(!trip) return std::nullopt;
    const auto& c=citizens_[id]; SavedWalker out; out.trip=*trip;
    out.state=static_cast<std::uint8_t>(c.state); out.kind=c.kind; out.angry=c.angry;
    if(const auto used=used_.find(id);used!=used_.end()) out.used=used->second;
    if(const auto point=stopPoints_.find(id);point!=stopPoints_.end()) out.stopPoint=point->second;
    if(const auto journey=journeys_.find(id);journey!=journeys_.end()) {
        out.journeyPaid=journey->second.paid;
        for(std::size_t i=0;i<journey->second.count;++i) {
            const auto& leg=journey->second.legs[i]; out.journey.push_back({leg.line,leg.from,leg.to});
        }
    }
    return out;
}

bool Citizens::restoreWalking(const SavedWalker& saved,bool apply) {
    if(saved.state!=1 && saved.state!=3 && saved.state!=5 && saved.state!=6 && saved.state!=7) return false;
    if(saved.journey.size()>Transit::kMaxLegs || (saved.state==3 && saved.journey.empty())) return false;
    if(!restoreRide(saved.trip,false)) return false;
    if(!apply) return true;
    restoreRide(saved.trip, true, saved.state == 6 || saved.state == 7); auto& c=citizens_[saved.trip.citizen];
    c.state=static_cast<State>(saved.state); c.angry=saved.angry;
    if(c.state==State::ToStop) {
        Transit::Journey journey; journey.paid=saved.journeyPaid;
        for(const auto& leg:saved.journey) journey.add({leg.line,leg.from,leg.to});
        journeys_[saved.trip.citizen]=journey;
        if(saved.stopPoint) stopPoints_[saved.trip.citizen]=*saved.stopPoint;
    }
    if(c.state==State::FromStop) used_[saved.trip.citizen]=saved.used;
    return true;
}

std::vector<CitizenSchedule> Citizens::saveSchedules(const std::function<std::string(int)>& modelName) const {
    std::vector<CitizenSchedule> out;
    out.reserve(citizens_.size());
    const auto placement=[&](std::uint32_t index) { return index==kNone ? kNowhere : buildings_[index].placement; };
    for(std::uint32_t id=0;id<citizens_.size();++id) {
        const auto& c=citizens_[id];
        CitizenSchedule saved;
        saved.trip.citizen=id; saved.trip.start=placement(c.place); saved.trip.target=placement(c.target);
        saved.trip.timer=c.timer; saved.trip.planned=c.planned; saved.trip.going=static_cast<std::uint8_t>(c.going); saved.trip.tries=c.tries;
        for(std::size_t i=0;i<c.plan.size();++i) saved.trip.plan[i]=static_cast<std::uint8_t>(c.plan[i]);
        saved.ownedModel=modelName(c.car); saved.vehicleModel=modelName(c.vehicle);
        saved.eagerness=c.eagerness; saved.state=static_cast<std::uint8_t>(c.state);
        if(c.spot!=kNone) {
            const auto& spot=parking_[c.spot];
            saved.parking=std::array<float,4>{spot.position.x,spot.position.y,spot.position.z,spot.yaw};
        }
        out.push_back(std::move(saved));
    }
    return out;
}

bool Citizens::restoreSchedules(const std::vector<CitizenSchedule>& schedules,std::size_t driverCount,
                               const std::function<int(const std::string&)>& modelIndex) {
    if(schedules.size()!=citizens_.size()) return false;
    std::map<std::array<float,4>,std::vector<std::uint32_t>> spots;
    for(std::uint32_t i=0;i<parking_.size();++i) {
        auto& spot=parking_[i]; spot.taken=false;
        spots[{spot.position.x,spot.position.y,spot.position.z,spot.yaw}].push_back(i);
    }
    parked_=owners_=0;
    bool complete=true;
    for(std::size_t i=0;i<schedules.size();++i) {
        const auto& saved=schedules[i]; auto& c=citizens_[i]; c.spot=kNone;
        const auto model=[&](const std::string& name) {
            const int index=name.empty() ? -1 : modelIndex(name);
            if(!name.empty() && index<0) complete=false;
            return static_cast<std::int16_t>(index);
        };
        c.car=model(saved.ownedModel);
        if (c.state != State::Driving) c.vehicle=model(saved.vehicleModel);
        owners_+=c.car>=0; c.eagerness=saved.eagerness;
        // Active journeys have already been restored by their own records.
        // If one failed to load, keep the citizen safely idle at home.
        if(c.state==State::Idle && saved.state==0) {
            const auto place=byPlacement_.find(saved.trip.start), target=byPlacement_.find(saved.trip.target);
            c.place=place==byPlacement_.end() ? c.home : place->second;
            c.target=target==byPlacement_.end() ? kNone : target->second;
            c.timer=saved.trip.timer; c.planned=saved.trip.planned;
            c.going=static_cast<Stop>(saved.trip.going); c.tries=c.target==kNone ? 0 : saved.trip.tries;
            for(std::size_t j=0;j<c.plan.size();++j) c.plan[j]=static_cast<Stop>(saved.trip.plan[j]);
        }
        if(saved.parking && c.vehicle>=0 && c.state!=State::Driving) {
            const auto found=spots.find(*saved.parking);
            if(found!=spots.end() && !found->second.empty()) {
                c.spot=found->second.back(); found->second.pop_back();
                parking_[c.spot].taken=true; ++parked_;
            } else complete=false;
        }
    }
    drivers_=std::min(driverCount,owners_);
    share_=owners_ ? static_cast<float>(drivers_)/static_cast<float>(owners_) : 0;
    return complete;
}

std::vector<CitizenIdentity> Citizens::saveIdentities() const {
    std::vector<CitizenIdentity> out;
    for(const auto& citizen:citizens_) {
        const auto placement=[&](std::uint32_t index) { return index==kNone ? kNowhere : buildings_[index].placement; };
        out.push_back({placement(citizen.home),placement(citizen.work),citizen.kind,static_cast<std::uint8_t>(citizen.duty),citizen.identifier,citizen.characterChoice});
    }
    return out;
}

bool Citizens::restoreIdentities(const std::vector<CitizenIdentity>& identities) {
    if(identities.size()!=citizens_.size()) return false;
    for(const auto& citizen:citizens_)
        if(citizen.state!=State::Idle || citizen.spot!=kNone) return false;
    const auto building=[&](std::uint32_t placement) {
        const auto found=byPlacement_.find(placement);
        return found==byPlacement_.end() ? kNone : found->second;
    };
    for(const auto& identity:identities)
        if(identity.kind>=kCitizenKinds || identity.duty>static_cast<unsigned>(Visit::Army) ||
           (identity.home!=kNowhere && building(identity.home)==kNone) ||
           (identity.work!=kNowhere && building(identity.work)==kNone)) return false;
    for(auto& pool:freeWork_) pool.clear();
    std::vector<std::array<std::uint16_t,kCitizenKinds>> remaining;
    for(const auto& b:buildings_) remaining.push_back(b.works);
    owners_=0;
    for(std::size_t i=0;i<identities.size();++i) {
        auto& c=citizens_[i]; const auto& identity=identities[i];
        if(identity.home!=kNowhere) c.home=building(identity.home);
        c.work=building(identity.work); c.kind=identity.kind; c.identifier=identity.identifier; c.characterChoice=identity.characterChoice;
        c.duty=c.work==kNone ? Visit::None : static_cast<Visit>(identity.duty); c.place=c.home; c.target=kNone;
        c.state=State::Idle; c.spot=kNone; c.angry=false; c.tries=0;
        if(c.work!=kNone && remaining[c.work][c.kind]>0) --remaining[c.work][c.kind];
        c.car=c.vehicle=drawVehicle(c,Visit::None); owners_+=c.car>=0;
        makePlan(c);
    }
    for(std::uint32_t i=0;i<remaining.size();++i)
        for(std::size_t kind=0;kind<kCitizenKinds;++kind)
            freeWork_[kind].insert(freeWork_[kind].end(),remaining[i][kind],i);
    drivers_=owners_;
    return true;
}

bool Citizens::restoreNativeCitizens(const std::vector<GridMap::NativeCitizen>& saved, bool restoreOwnership) {
    std::vector<CitizenIdentity> identities;
    identities.reserve(saved.size());
    const auto duty = [](std::uint32_t flags) {
        switch ((flags >> 12) & 15) {
        case 6: return Visit::HeavyIndustrial;
        case 7: return Visit::Delivery;
        case 9: return Visit::Injury;
        case 10: return Visit::Fire;
        case 11: return Visit::Police;
        case 12: return Visit::Army;
        default: return Visit::None;
        }
    };
    for (const auto& record : saved) {
        const auto building = [&](std::uint32_t placement) {
            return byPlacement_.contains(placement) ? placement : kNowhere;
        };
        identities.push_back({building(record.home), building(record.work),
            static_cast<std::uint8_t>(record.flags & 7), static_cast<std::uint8_t>(duty(record.flags)), record.id, record.characterChoice});
    }
    if (!restoreIdentities(identities)) return false;

    if (restoreOwnership) owners_ = 0;
    for (std::size_t i = 0; i < saved.size(); ++i) {
        const auto& record = saved[i];
        auto& citizen = citizens_[i];
        if (restoreOwnership) {
            citizen.car = citizen.vehicle = -1;
            if (record.ownedChoice != kNone)
                for (const auto& choice : choices_)
                    if (choice.duty == Visit::None && choice.citizen == citizen.kind && choice.nativeIndex == record.ownedChoice) {
                        citizen.car = citizen.vehicle = static_cast<std::int16_t>(choice.model);
                        break;
                    }
            owners_ += citizen.car >= 0;
        }
        const auto start = byPlacement_.find(record.start);
        if (start != byPlacement_.end()) citizen.place = start->second;
        if ((record.flags & 0xf0) != 0) continue;
        if (const auto trip = nativeTrip(static_cast<std::uint32_t>(i), record)) {
            citizen.timer = trip->timer;
            citizen.planned = trip->planned;
            for (std::size_t j = 0; j < trip->planned; ++j) citizen.plan[j] = static_cast<Stop>(trip->plan[j]);
        }
    }
    if (restoreOwnership) drivers_ = owners_;
    return true;
}

void Citizens::populateTimelineHomes() {
    if (std::none_of(buildings_.begin(), buildings_.end(), [](const Building& b) { return b.timelineAdded; })) return;
    std::vector<std::array<std::size_t, kCitizenKinds>> occupancy(buildings_.size());
    std::array<std::size_t, kCitizenKinds> population{}, capacity{};
    std::array<std::vector<std::uint32_t>, kCitizenKinds> residents;
    for (std::uint32_t id = 0; id < citizens_.size(); ++id) {
        const auto& citizen = citizens_[id];
        ++population[citizen.kind];
        ++occupancy[citizen.home][citizen.kind];
        if (!buildings_[citizen.home].timelineAdded) residents[citizen.kind].push_back(id);
    }
    for (const auto& building : buildings_)
        for (std::size_t kind = 0; kind < kCitizenKinds; ++kind) capacity[kind] += building.homes[kind];

    // At the beginning of a new scenario the timeline may have introduced
    // residences absent from the older native population. Give the new
    // buildings their proportional share of existing residents of each class.
    // Identities, jobs and population stay intact; loading a saved game does
    // not perform this redistribution.
    for (std::uint32_t home = 0; home < buildings_.size(); ++home) {
        if (!buildings_[home].timelineAdded) continue;
        for (std::size_t kind = 0; kind < kCitizenKinds; ++kind) {
            if (!capacity[kind]) continue;
            const auto target = static_cast<std::size_t>(std::lround(
                double(buildings_[home].homes[kind]) * population[kind] / capacity[kind]));
            auto& pool = residents[kind];
            while (occupancy[home][kind] < target && !pool.empty()) {
                const auto at = random_.below(static_cast<std::uint32_t>(pool.size()));
                auto& citizen = citizens_[pool[at]];
                pool[at] = pool.back();
                pool.pop_back();
                --occupancy[citizen.home][kind];
                citizen.home = home;
                ++occupancy[home][kind];
            }
        }
    }
}

void Citizens::resetNativeTraffic(bool redrawOwnership) {
    journeys_.clear(); used_.clear(); stopPoints_.clear();
    if (redrawOwnership) populateTimelineHomes();
    const float previousShare = share_;
    if (redrawOwnership) owners_ = 0;
    for (auto& citizen : citizens_) {
        unpark(citizen);
        if (redrawOwnership) {
            citizen.car = drawVehicle(citizen, Visit::None);
            owners_ += citizen.car >= 0;
        }
        citizen.state = State::Idle; citizen.place = citizen.home; citizen.target = kNone;
        citizen.tries = 0; citizen.vehicle = citizen.car; citizen.angry = false;
        makePlan(citizen);
        // Start at a place in a fresh plan, as for a new city.
        for (std::uint32_t k = random_.below(citizen.planned); k > 0 && citizen.planned > 1; --k) --citizen.planned;
        if (const auto at = destination(citizen, citizen.plan[citizen.planned - 1]); at != kNone) citizen.place = at;
        --citizen.planned;
        const float lo = rules_.minCycle * rules_.minCycle, hi = rules_.maxCycle * rules_.maxCycle;
        citizen.timer = random_.unit() * std::sqrt(lo + random_.unit() * (hi - lo));
    }
    setDrivers(redrawOwnership ? static_cast<std::size_t>(previousShare * static_cast<float>(owners_)) : drivers_);
}

std::optional<CitizenRide> Citizens::nativeTrip(std::uint32_t id, const GridMap::NativeCitizen& record) {
    CitizenRide trip;
    trip.citizen = id; trip.start = record.start; trip.target = record.target;
    trip.timer = static_cast<float>(record.timer);
    trip.going = static_cast<std::uint8_t>(record.target == record.work && record.work != kNowhere ? Stop::Work : Stop::Home);
    // The original plan stores the next visit in its lowest six bits.
    for (auto visits = record.plan; visits; visits >>= 6) {
        Stop stop;
        switch (visits & 63) {
        case 1: stop = Stop::Home; break;
        case 2: stop = Stop::Work; break;
        case 3: stop = Stop::Shopping; break;
        case 4: stop = Stop::Leisure; break;
        case 6: case 7: case 9: case 10: case 11: case 12: stop = Stop::Duty; break;
        default: return std::nullopt;
        }
        if (trip.planned == trip.plan.size()) return std::nullopt;
        trip.plan[trip.planned++] = static_cast<std::uint8_t>(stop);
    }
    std::reverse(trip.plan.begin(), trip.plan.begin() + trip.planned);
    return trip;
}

bool Citizens::ride(std::uint32_t id, const Transit::Journey& chosen, Pedestrians& pedestrians, Transit& transit) {
    Citizen& c = citizens_[id];
    const Vec3 from = buildings_[c.place].position;
    const std::optional<Transit::Journey> journey = chosen;
    const Vec3 stop = transit.walkPoint(journey->from(), from);
    if (pedestrians.depart(id, c.kind, from, stop)) {
        journeys_[id] = *journey;
        stopPoints_[id] = stop;
        c.state = State::ToStop;
        return true;
    }
    if (flat2(from, stop) > 20 * 20) return false; // no way there on foot
    transit.wait(id, c.kind, *journey);
    c.state = State::Riding;
    return true;
}

std::size_t Citizens::countOf(std::size_t kind) const {
    return static_cast<std::size_t>(std::count_if(citizens_.begin(), citizens_.end(), [&](const Citizen& c) { return c.kind == kind; }));
}

std::size_t Citizens::joblessOf(std::size_t kind) const {
    return static_cast<std::size_t>(std::count_if(citizens_.begin(), citizens_.end(), [&](const Citizen& c) { return c.kind == kind && c.work == kNone; }));
}

void Citizens::skipStop(Citizen& c) {
    // FUN_100d18f0 then FUN_100cc6c0: nowhere to go, or already there.
    // The stop is done and the cycle is not restarted: the next one is
    // tried on the next turn, a second later.
    c.tries = 0;
    c.timer = 0;
    --c.planned;
}

std::optional<Citizens::Trip> Citizens::leave(std::uint32_t id, Traffic& traffic, Pedestrians& pedestrians) {
    Citizen& c = citizens_[id];
    if (c.planned == 0) {
        // Realistic time: nobody sets out at night.
        if (realistic_ && hour_ < 5.5f) {
            c.timer = hoursFrom(5.5f - hour_ + random_.unit() * 2.5f);
            return std::nullopt;
        }
        // FUN_100d18f0: before each plan, a job may be lost or found.
        if (random_.below(100) < joblessRate_) {
            if (c.work != kNone) dismiss(c);
        } else if (c.work == kNone) {
            findWork(c);
        }
        if (realistic_) planDay(id, c);
        else makePlan(c);
        if (c.planned == 0) return std::nullopt;
    }
    if (realistic_ && c.tries == 0 && !onTime(id, c)) return std::nullopt;
    const Stop stop = c.plan[c.planned - 1u];
    c.going = stop;
    Trip trip;
    trip.id = id;
    trip.stop = stop;
    trip.cycle = random_.range(rules_.minCycle, rules_.maxCycle);
    if (c.tries == 0) c.target = destination(c, stop);
    if (c.target == kNone || c.target == c.place) {
        skipStop(c);
        return std::nullopt;
    }
    // FUN_100d18f0: a visit to a building with opening times lasts until
    // the end of its days (counted in days, 10 s at least).
    if (const Building& b = buildings_[c.target]; b.period > 0 && (stop == Stop::Shopping || stop == Stop::Leisure || stop == Stop::Government)) {
        const std::uint32_t days = b.period - (static_cast<std::uint32_t>(date_) + b.phase) % b.period;
        trip.cycle = std::max(10.0f, (static_cast<float>(days) - static_cast<float>(b.open)) * dayLength_);
    }

    const Building &from = buildings_[c.place], &to = buildings_[c.target];
    trip.close = flat2(from.position, to.position) <= walkShown_ * walkShown_;
    if (stop == Stop::Duty || (c.planned > 1 && c.plan[c.planned - 1u] == Stop::Work && c.vehicle != c.car)) {
        // Out with a vehicle of the employer, and back with the same.
        if (stop == Stop::Duty) {
            unpark(c);
            c.vehicle = drawVehicle(c, c.duty);
        }
        trip.able = c.vehicle >= 0;
        if (trip.able && from.segment != kNone && to.segment != kNone && from.segment != to.segment) {
            trip.byCar = true;
            trip.seed = traffic.wayVariety();
        }
        return trip;
    }
    trip.own = true;
    // FUN_100d18f0: once in 32 trips the car is drawn again, so the models
    // follow the years.
    if (random_.below(32) == 0) {
        unpark(c);
        owners_ -= c.car >= 0;
        c.car = c.vehicle = drawVehicle(c, Visit::None);
        owners_ += c.car >= 0;
    }
    if (c.vehicle != c.car) {
        unpark(c);
        c.vehicle = c.car;
    }
    // FUN_100d18f0: the cheapest of the line, the car and walking. The
    // walk is the straight distance at the pace of the citizen's model.
    trip.speed = pedestrians.speedOf(id, c.kind);
    trip.walk = std::sqrt(flat2(from.position, to.position)) / trip.speed;
    // No way is looked for when even the fastest roads in a straight line
    // could not beat walking: the choice would be the same.
    const auto carCannotWin = [&] {
        const float roads = std::max(0.0f, std::sqrt(flat2(from.position, to.position)) - from.kerb - to.kerb - 60.0f);
        return roads / std::max(0.1f, traffic.topSpeed(static_cast<std::uint16_t>(c.car))) + (from.kerb + to.kerb) / trip.speed >= trip.walk;
    };
    if (c.car >= 0 && c.eagerness < share_ && trip.walk >= kCarFrom && from.segment != kNone && to.segment != kNone && from.segment != to.segment &&
        !carCannotWin()) {
        trip.byCar = true;
        // A retry (the road was full) takes the way found the first time.
        if (const auto kept = waitingRoutes_.find(id); kept != waitingRoutes_.end()) {
            trip.route = std::move(kept->second);
            trip.routed = true;
            waitingRoutes_.erase(kept);
        } else {
            trip.seed = traffic.wayVariety();
        }
    }
    return trip;
}

void Citizens::setOut(Trip& trip, Traffic& traffic, Pedestrians& pedestrians, Transit& transit) {
    const std::uint32_t id = trip.id;
    Citizen& c = citizens_[id];
    const Building &from = buildings_[c.place], &to = buildings_[c.target];
    bool left = false;
    if (trip.own) {
        const float speed = trip.speed, walk = trip.walk;
        const Transit::Rider rider{speed, rules_.priceSignificance[c.kind] * priceMultiplier_, &random_};
        // The car only for a trip of 100 s or more on foot: the route's time,
        // a tenth of it again times the weight of prices, and the walks to
        // and from the road.
        std::optional<float> car;
        float carFare = 0;
        std::vector<std::uint32_t>& route = trip.route;
        if (trip.byCar && !route.empty()) {
            const float drive = traffic.seconds(static_cast<std::uint16_t>(c.vehicle), route);
            carFare = drive * 0.1f * rider.significance;
            car = drive + carFare + (from.kerb + to.kerb) / speed;
        }
        // The best journey whatever it costs: the engine counts those who could
        // have taken a line, and those only its price kept away.
        const auto line = transit.plan(from.position, to.position, rider, kAnyCost);
        const auto keptAway = [&](float other) {
            if (!line) return;
            ++trips_.canTravel[c.kind];
            if (line->cost - line->fare < other) ++trips_.priceTooHigh[c.kind];
        };
        const bool byLine = line && line->cost < (car ? std::min(walk, *car) : walk);
        if (c.tries == 0) countTrip(c.place, byLine);
        if (byLine) {
            ++trips_.travel[c.kind];
            ++trips_.canTravel[c.kind];
            left = ride(id, line->journey, pedestrians, transit);
        } else if (car && *car < walk) {
            const auto model = static_cast<std::uint16_t>(c.vehicle);
            left = traffic.depart(id, model, route, tint_(model, id));
            if (left || c.tries + 1 >= kMaxTries) { // once per trip, not per try
                ++trips_.drive[c.kind];
                keptAway(*car - carFare);
            }
            if (!left && ++c.tries < kMaxTries) {
                c.timer = kRetry;
                waitingRoutes_[id] = std::move(route);
                return;
            }
            if (left) {
                c.state = State::Driving;
                unpark(c);
            }
        } else {
            // On foot. Further than 250 m the engine does not show the walk:
            // the citizen is there at once.
            ++trips_.walk[c.kind];
            keptAway(walk);
            // Without a way the citizen is there at once all the same: the
            // way may be looked for beside the simulation.
            if (trip.close) left = pedestrians.departSoon(id, c.kind, from.position, to.position);
            if (left) {
                c.state = State::Walking;
            } else {
                arrive(c);
                ++walked_;
                left = true;
            }
        }
    }
    if (!left && trip.able && from.segment != kNone && to.segment != kNone && from.segment != to.segment) {
        const auto model = static_cast<std::uint16_t>(c.vehicle);
        left = trip.routed ? traffic.depart(id, model, std::move(trip.route), tint_(model, id))
                           : traffic.depart(id, model, from.segment, to.segment, tint_(model, id));
        if (!left && ++c.tries < kMaxTries) {
            c.timer = kRetry;
            return;
        }
        if (left) {
            c.state = State::Driving;
            unpark(c);
        }
    }
    if (!left) return skipStop(c);
    c.tries = 0;
    // Runs during the trip. Realistic time: set on arrival (already done
    // for those who are there at once).
    if (!realistic_) c.timer = trip.cycle;
    else if (c.state != State::Idle) c.timer = std::numeric_limits<float>::max();
    --c.planned;
}

void Citizens::step(float seconds, Traffic& traffic, Pedestrians& pedestrians, Transit& transit) {
    if (!leaving_.empty()) finishLeaving(traffic, pedestrians, transit); // a step not ended by the simulation
    for (const std::uint32_t i : traffic.takeArrivals()) {
        arrive(citizens_[i]);
        park(citizens_[i]);
        ++driven_;
    }
    for (const std::uint32_t i : pedestrians.takeArrivals()) {
        Citizen& c = citizens_[i];
        if (c.angry) { // back where they came from, the timer as it was set
            c.angry = false;
            c.state = State::Idle;
            continue;
        }
        if (c.state == State::ToStop) {
            const auto journey = journeys_.find(i);
            if (const auto point = stopPoints_.find(i); point != stopPoints_.end()) {
                if (transit.climbs(journey->second.from())) descents_.push_back({i, c.kind, point->second});
                stopPoints_.erase(point);
            }
            transit.wait(i, c.kind, journey->second);
            journeys_.erase(journey);
            c.state = State::Riding;
            continue;
        }
        if (c.state == State::FromStop) {
            endRide(i);
            continue;
        }
        if (c.state == State::ToCar) {
            if (c.vehicle < 0 && c.duty != Visit::None) c.vehicle = drawVehicle(c, c.duty);
            if (c.vehicle >= 0 && buildings_[c.place].segment != kNone && buildings_[c.target].segment != kNone &&
                traffic.depart(i, static_cast<std::uint16_t>(c.vehicle), buildings_[c.place].segment, buildings_[c.target].segment,
                               tint_(static_cast<std::uint16_t>(c.vehicle), i))) {
                unpark(c);
                c.state = State::Driving;
                continue;
            }
            const auto from = parkingPosition(i).value_or(buildings_[c.place].position);
            if (pedestrians.departSoon(i, c.kind, from, buildings_[c.target].position)) {
                c.state = State::Walking;
                continue;
            }
        }
        if (c.state == State::FromCar) {
            ++driven_;
            arrive(c);
            continue;
        }
        ++walked_;
        arrive(c);
    }
    for (const Transit::Arrival& a : transit.takeArrivals()) {
        Citizen& c = citizens_[a.citizen];
        if (!a.next.empty()) {
            // Changing lines: on foot to the other stop.
            // Without a way, the citizen waits at the other stop at once: as an arrival.
            const Vec3 next = transit.walkPoint(a.next.from(), transit.sites()[a.stop].position);
            const Vec3 out = a.from.value_or(transit.walkPoint(a.stop, next));
            if (pedestrians.departSoon(a.citizen, c.kind, out, next)) {
                c.state = State::ToStop;
                journeys_[a.citizen] = a.next;
                stopPoints_[a.citizen] = next;
            } else {
                transit.wait(a.citizen, c.kind, a.next);
            }
            continue;
        }
        used_[a.citizen] = a.used;
        const Vec3 out = a.from.value_or(transit.walkPoint(a.stop, buildings_[c.target].position));
        if (pedestrians.departSoon(a.citizen, c.kind, out, buildings_[c.target].position)) c.state = State::FromStop;
        else endRide(a.citizen);
    }
    std::unordered_map<std::uint32_t, std::uint32_t> angry; // citizen, stop
    for (const Transit::Angry& a : transit.takeAngry()) angry[a.citizen] = a.stop;
    for (const std::uint32_t i : transit.takeDeserters()) {
        // Back to where they came from, until the next cycle.
        Citizen& c = citizens_[i];
        c.state = State::Idle;
        c.timer = realistic_ ? hoursFrom(0.25f + random_.unit() * 0.5f) : std::max(c.timer, rules_.minCycle / 2);
        ++deserted_;
        // FUN_100cc990: out of patience, they walk away from the stop, angry.
        if (const auto at = angry.find(i); at != angry.end() && c.place != kNone &&
                                           pedestrians.departSoon(i, c.kind, transit.walkPoint(at->second, buildings_[c.place].position), buildings_[c.place].position)) {
            c.state = State::Walking;
            c.angry = true;
        }
    }
    // Those setting out decide where to go one after another; the ways of
    // their cars are then looked for together, and they set out in order.
    for (std::uint32_t i = 0; i < citizens_.size(); ++i) {
        Citizen& c = citizens_[i];
        c.timer -= seconds;
        if (c.timer <= 0 && c.state == State::Idle)
            if (auto trip = leave(i, traffic, pedestrians)) leaving_.push_back(std::move(*trip));
    }
    // Those whose car's way is not known yet set out at the end of the step
    // (finishLeaving), once it has been looked for beside the simulation.
    std::size_t waiting = 0;
    carWays_.asked.clear();
    for (Trip& t : leaving_) {
        if (!t.byCar || t.routed) {
            setOut(t, traffic, pedestrians, transit);
            continue;
        }
        const Citizen& c = citizens_[t.id];
        carWays_.asked.push_back({buildings_[c.place].segment, buildings_[c.target].segment, t.seed});
        if (&leaving_[waiting] != &t) leaving_[waiting] = std::move(t);
        ++waiting;
    }
    leaving_.resize(waiting);
    traffic.askWays(carWays_);
}

void Citizens::finishLeaving(Traffic& traffic, Pedestrians& pedestrians, Transit& transit) {
    carWays_.batch.finish();
    for (std::size_t k = 0; k < leaving_.size(); ++k) {
        Trip& t = leaving_[k];
        const Citizen& c = citizens_[t.id];
        // Their home or destination may have gone in the meantime.
        if (c.state != State::Idle || c.place == kNone || c.target == kNone) continue;
        t.route = std::move(carWays_.found[k]);
        t.routed = true;
        setOut(t, traffic, pedestrians, transit);
    }
    leaving_.clear();
    carWays_.asked.clear();
}

// Realistic time (OpenCiM's own, docs/formats/grid.md "Realistic time"). The
// hours are those people keep; the original's reasons and places stay.
namespace {

/// A share of the citizen's own, the same every day: who starts early.
float personal(std::uint32_t id, std::uint32_t salt) {
    std::uint32_t h = id * 2654435761u ^ salt * 2246822519u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    return static_cast<float>(h & 0xFFFFFF) / static_cast<float>(0x1000000);
}

// By kind: BLUE_COLLAR, WHITE_COLLAR, BUSINESS, STUDENT, TOURIST, PENSIONER, UNEMPLOYED.
constexpr float kStart[kCitizenKinds] = {6.0f, 7.5f, 8.0f, 7.5f, 9.0f, 9.0f, 9.0f}; ///< earliest start of work or school
constexpr float kSpread[kCitizenKinds] = {1.5f, 1.5f, 1.5f, 1.0f, 1.0f, 1.0f, 1.0f}; ///< hours over which the starts spread
constexpr float kShift[kCitizenKinds] = {8.5f, 8.5f, 9.5f, 6.5f, 8.0f, 8.0f, 8.0f};  ///< hours at work or school
constexpr float kLongestTrip = 1.5f; ///< hours of the day a trip is seen at most (Simulation::update)
constexpr float kWeekend[kCitizenKinds] = {0.25f, 0.08f, 0.12f, 0.0f, 0.0f, 0.0f, 0.0f}; ///< who works on days off

} // namespace

void Citizens::setClock(float hour, const DayInfo& day) {
    if (!realistic_) {
        // From the original's cycle: everyone looks at the clock soon.
        for (Citizen& c : citizens_)
            if (c.state == State::Idle) c.timer = random_.unit() * hoursFrom(1);
    }
    realistic_ = true;
    hour_ = hour;
    day_ = day;
}

void Citizens::clearClock() {
    if (!realistic_) return;
    realistic_ = false;
    for (Citizen& c : citizens_)
        if (c.timer > rules_.maxCycle) c.timer = random_.range(rules_.minCycle, rules_.maxCycle);
}

void Citizens::planDay(std::uint32_t id, Citizen& c) {
    makePlan(c); // the original's reasons, in its proportions
    std::array<Stop, kMaxPlan> drawn{};
    std::size_t n = 0;
    for (std::uint8_t i = c.planned; i > 1; --i) drawn[n++] = c.plan[i - 1u]; // in the order drawn, home left out
    const bool school = c.kind == 3;
    const bool working = school ? day_.school : !day_.dayOff() || personal(id, 7) < kWeekend[c.kind];
    std::array<Stop, kMaxPlan> day{};
    std::size_t m = 0;
    const auto has = [&](Stop s) { return std::find(drawn.begin(), drawn.begin() + static_cast<long>(n), s) != drawn.begin() + static_cast<long>(n); };
    // Work first (with its trips for work), then errands, the shops, going out.
    if (working)
        for (std::size_t i = 0; i < n; ++i)
            if (drawn[i] == Stop::Work || drawn[i] == Stop::Duty) day[m++] = drawn[i];
    // After a day's work fewer go on to the shops, and fewer still go out (assumed shares).
    const bool worked = m > 0;
    const float afterWork = worked ? 0.5f : 1.0f, evening = worked ? 0.35f : 1.0f;
    if (has(Stop::Government) && !day_.dayOff()) day[m++] = Stop::Government;
    if (day_.shopsOpen && ((has(Stop::Shopping) && random_.unit() < afterWork) || random_.unit() < day_.shopping - 1)) day[m++] = Stop::Shopping;
    if ((has(Stop::Leisure) && random_.unit() < day_.leisure * evening) || random_.unit() < day_.leisure - 1) day[m++] = Stop::Leisure;
    c.planned = 0;
    c.plan[c.planned++] = Stop::Home;
    while (m > 0 && c.planned < kMaxPlan) c.plan[c.planned++] = day[--m];
}

float Citizens::tripHours(const Citizen& c, std::uint32_t target) const {
    // A straight line made longer by the streets, at the pace of a walker, a
    // car in town or a line (assumed: 1.5, 9 and 7 m/s, 30 % of detour), never
    // more than a trip is seen.
    const std::uint32_t from = c.place != kNone ? c.place : c.home;
    if (from == kNone || target == kNone || from >= buildings_.size() || target >= buildings_.size()) return 0;
    const float metres = std::sqrt(flat2(buildings_[from].position, buildings_[target].position)) * 1.3f;
    const float speed = metres <= walkShown_ ? 1.5f : c.car >= 0 ? 9.0f : 7.0f;
    return std::min(metres / speed / hoursFrom(1), kLongestTrip);
}

bool Citizens::onTime(std::uint32_t id, Citizen& c) {
    const Stop stop = c.plan[c.planned - 1u];
    const auto wait = [&](float from, float spread) {
        c.timer = hoursFrom(from - hour_ + random_.unit() * spread);
        return false;
    };
    const auto giveUp = [&] {
        --c.planned;
        c.timer = 0;
        return false;
    };
    switch (stop) {
    case Stop::Home:
    case Stop::Duty: return true;
    case Stop::Work: {
        // Leaves a quarter of an hour plus the trip ahead of the start, to be there on time.
        const float start = kStart[c.kind] + kSpread[c.kind] * personal(id, 1);
        const float leave = start - 0.25f - tripHours(c, c.work);
        if (hour_ < leave) return wait(leave, 0.25f);
        if (hour_ > start + 3) return giveUp(); // too late today
        return true;
    }
    case Stop::Shopping: {
        const float close = day_.shopsClose - 0.5f;
        if (!day_.shopsOpen || hour_ > close) return giveUp();
        if (hour_ < 9) return wait(9, std::max(0.5f, close - 9) * 0.6f);
        return true;
    }
    case Stop::Government:
        if (day_.dayOff() || hour_ > 15.5f) return giveUp();
        if (hour_ < 8) return wait(8, 4);
        return true;
    case Stop::Leisure: {
        if (hour_ > 23) return giveUp();
        // On working days those with a job or lessons go out in the evening.
        const bool busy = !day_.dayOff() && (c.work != kNone || c.kind == 3);
        if (busy && hour_ < 17.5f) return wait(18, 4); // spread over the evening
        if (hour_ < 10) return wait(10, 6);
        return true;
    }
    }
    return true;
}

float Citizens::stay(std::uint32_t id, const Citizen& c) {
    switch (c.going) {
    case Stop::Work: return hoursFrom(kShift[c.kind] - 1 + 2 * random_.unit()); // some leave early, some stay late
    case Stop::Duty: return random_.range(rules_.minCycle, rules_.maxCycle) * 0.25f;
    case Stop::Shopping: return hoursFrom(0.4f + random_.unit());
    case Stop::Government: return hoursFrom(0.3f + random_.unit() * 0.7f);
    case Stop::Leisure: return hoursFrom((day_.holiday == "newYearsEve" ? 3.0f : 1.5f) + random_.unit() * 2);
    case Stop::Home: break;
    }
    // Home: for the night after the evening, until the next morning.
    if (c.planned == 0 && (hour_ >= 19 || hour_ < 5.5f)) {
        const float morning = 5.5f + personal(id, 3) * 3.5f;
        return hoursFrom(morning - hour_ + (hour_ >= 19 ? 24 : 0));
    }
    return hoursFrom(1 + random_.unit() * 2.5f);
}

void Citizens::appendParked(const Traffic& traffic, std::vector<Agent>& out) const {
    for (std::uint32_t i = 0; i < citizens_.size(); ++i) {
        const Citizen& c = citizens_[i];
        if (c.spot == kNone || c.vehicle < 0) continue;
        const auto model = static_cast<std::uint16_t>(c.vehicle);
        const auto& units = traffic.models()[model].units;
        if (units.size() > 1 || units[0].front + units[0].rear > 6.5f) continue; // too long for a spot
        out.push_back({traffic.models()[model].parkedKind.value_or(units[0].kind), 0, parking_[c.spot].position, parking_[c.spot].yaw, 0, tint_(model, i)});
    }
}

} // namespace ocim
