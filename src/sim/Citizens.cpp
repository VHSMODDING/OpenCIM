// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Citizens.h"

#include <algorithm>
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
        b.barred = p.def->places.barred;
        const GridMap::Item& item = city.map.items[p.item];
        b.cell = std::uint32_t(item.z) * city.map.width + item.x;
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

void Citizens::setDrivers(std::size_t count) {
    drivers_ = std::min(count, owners_);
    share_ = owners_ ? static_cast<float>(drivers_) / static_cast<float>(owners_) : 0;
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

std::uint32_t Citizens::near(const Pool& pool, std::uint32_t home, std::uint8_t kind) {
    for (int i = 0; i < kDraws; ++i) {
        const std::uint32_t b = pool.pick(random_);
        // FUN_100d18f0: a building may keep some kinds of visitors away.
        if (b == kNone || (closeEnough(home, b) && !(buildings_[b].barred >> kind & 1))) return b;
    }
    return kNone;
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
    const auto visit = [&](Visit v) { return near(visits_[static_cast<std::size_t>(v)], c.home, c.kind); };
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
    return {c.kind, c.state, c.car, place(c.home), place(c.work), place(c.place), place(c.state == State::Idle ? c.place : c.target)};
}

bool Citizens::ride(std::uint32_t id, const Transit::Journey& chosen, Pedestrians& pedestrians, Transit& transit) {
    Citizen& c = citizens_[id];
    const Vec3 from = buildings_[c.place].position;
    const std::optional<Transit::Journey> journey = chosen;
    const Vec3 stop = transit.sites()[journey->from()].position;
    if (pedestrians.depart(id, c.kind, from, stop)) {
        journeys_[id] = *journey;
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

void Citizens::leave(std::uint32_t id, Traffic& traffic, Pedestrians& pedestrians, Transit& transit) {
    Citizen& c = citizens_[id];
    if (c.planned == 0) {
        // FUN_100d18f0: before each plan, a job may be lost or found.
        if (random_.below(100) < joblessRate_) {
            if (c.work != kNone) dismiss(c);
        } else if (c.work == kNone) {
            findWork(c);
        }
        makePlan(c);
    }
    const Stop stop = c.plan[c.planned - 1u];
    const float cycle = random_.range(rules_.minCycle, rules_.maxCycle);
    if (c.tries == 0) c.target = destination(c, stop);
    const auto skip = [&] {
        // FUN_100d18f0 then FUN_100cc6c0: nowhere to go, or already there.
        // The stop is done and the cycle is not restarted: the next one is
        // tried on the next turn, a second later.
        c.tries = 0;
        c.timer = 0;
        --c.planned;
    };
    if (c.target == kNone || c.target == c.place) return skip();

    const Building &from = buildings_[c.place], &to = buildings_[c.target];
    const bool close = flat2(from.position, to.position) <= kWalk * kWalk;
    bool left = false, able = false;
    if (stop == Stop::Duty || (c.planned > 1 && c.plan[c.planned - 1u] == Stop::Work && c.vehicle != c.car)) {
        // Out with a vehicle of the employer, and back with the same.
        if (stop == Stop::Duty) {
            unpark(c);
            c.vehicle = drawVehicle(c, c.duty);
        }
        able = c.vehicle >= 0;
    } else {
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
        const float speed = pedestrians.speedOf(id, c.kind);
        const float walk = std::sqrt(flat2(from.position, to.position)) / speed;
        const Transit::Rider rider{speed, rules_.priceSignificance[c.kind] * priceMultiplier_, &random_};
        // The car only for a trip of 100 s or more on foot: the route's time,
        // a tenth of it again times the weight of prices, and the walks to
        // and from the road.
        std::optional<float> car;
        float carFare = 0;
        std::vector<std::uint32_t> route;
        if (c.car >= 0 && c.eagerness < share_ && walk >= kCarFrom && from.segment != kNone && to.segment != kNone && from.segment != to.segment) {
            route = traffic.way(from.segment, to.segment);
            if (!route.empty()) {
                const float drive = traffic.seconds(static_cast<std::uint16_t>(c.vehicle), route);
                carFare = drive * 0.1f * rider.significance;
                car = drive + carFare + (from.kerb + to.kerb) / speed;
            }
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
            left = traffic.depart(id, model, std::move(route), tint_(model, id));
            if (left || c.tries + 1 >= kMaxTries) { // once per trip, not per try
                ++trips_.drive[c.kind];
                keptAway(*car - carFare);
            }
            if (!left && ++c.tries < kMaxTries) {
                c.timer = kRetry;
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
            if (close) left = pedestrians.depart(id, c.kind, from.position, to.position);
            if (left) {
                c.state = State::Walking;
            } else {
                arrive(c);
                ++walked_;
                left = true;
            }
        }
    }
    if (!left && able && from.segment != kNone && to.segment != kNone && from.segment != to.segment) {
        const auto model = static_cast<std::uint16_t>(c.vehicle);
        left = traffic.depart(id, model, from.segment, to.segment, tint_(model, id));
        if (!left && ++c.tries < kMaxTries) {
            c.timer = kRetry;
            return;
        }
        if (left) {
            c.state = State::Driving;
            unpark(c);
        }
    }
    if (!left) return skip();
    c.tries = 0;
    c.timer = cycle; // runs during the trip
    --c.planned;
}

void Citizens::step(float seconds, Traffic& traffic, Pedestrians& pedestrians, Transit& transit) {
    for (const std::uint32_t i : traffic.takeArrivals()) {
        arrive(citizens_[i]);
        park(citizens_[i]);
        ++driven_;
    }
    for (const std::uint32_t i : pedestrians.takeArrivals()) {
        Citizen& c = citizens_[i];
        if (c.state == State::ToStop) {
            const auto journey = journeys_.find(i);
            transit.wait(i, c.kind, journey->second);
            journeys_.erase(journey);
            c.state = State::Riding;
            continue;
        }
        if (c.state == State::FromStop) {
            endRide(i);
            continue;
        }
        ++walked_;
        arrive(c);
    }
    for (const Transit::Arrival& a : transit.takeArrivals()) {
        Citizen& c = citizens_[a.citizen];
        if (!a.next.empty()) {
            // Changing lines: on foot to the other stop.
            if (pedestrians.depart(a.citizen, c.kind, transit.sites()[a.stop].position, transit.sites()[a.next.from()].position)) {
                c.state = State::ToStop;
                journeys_[a.citizen] = a.next;
            } else {
                transit.wait(a.citizen, c.kind, a.next);
            }
            continue;
        }
        used_[a.citizen] = a.used;
        if (pedestrians.depart(a.citizen, c.kind, transit.sites()[a.stop].position, buildings_[c.target].position)) c.state = State::FromStop;
        else endRide(a.citizen);
    }
    for (const std::uint32_t i : transit.takeDeserters()) {
        // Back to where they came from, until the next cycle.
        Citizen& c = citizens_[i];
        c.state = State::Idle;
        c.timer = std::max(c.timer, rules_.minCycle / 2);
        ++deserted_;
    }
    for (std::uint32_t i = 0; i < citizens_.size(); ++i) {
        Citizen& c = citizens_[i];
        c.timer -= seconds;
        if (c.timer <= 0 && c.state == State::Idle) leave(i, traffic, pedestrians, transit);
    }
}

void Citizens::appendParked(const Traffic& traffic, std::vector<Agent>& out) const {
    for (std::uint32_t i = 0; i < citizens_.size(); ++i) {
        const Citizen& c = citizens_[i];
        if (c.spot == kNone || c.vehicle < 0) continue;
        const auto model = static_cast<std::uint16_t>(c.vehicle);
        const auto& units = traffic.models()[model].units;
        if (units.size() > 1 || units[0].front + units[0].rear > 6.5f) continue; // too long for a spot
        out.push_back({units[0].kind, 0, parking_[c.spot].position, parking_[c.spot].yaw, 0, tint_(model, i)});
    }
}

} // namespace ocim
