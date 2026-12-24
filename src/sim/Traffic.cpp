// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Traffic.h"
#include "sim/WaterReservations.h"
#include "sim/WaterGeometry.h"

#include "core/Parallel.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ocim {
namespace {

VehicleMotion::Segment segmentKey(const RoadNetwork::Segment& s) {
    return {s.from.x,s.from.y,s.from.z,s.to.x,s.to.y,s.to.z,
            s.fromTangent.x,s.fromTangent.y,s.fromTangent.z,
            s.toTangent.x,s.toTangent.y,s.toTangent.z,static_cast<float>(s.way)};
}

constexpr float kLookAhead = 80;     // metres
constexpr float kStandingGap = 1.8f; // metres between bumpers
constexpr float kBraking = 8;        // m/s^2
constexpr float kPatience = 20;      // seconds at an intersection
constexpr float kHeadway = 0.6f;     // seconds behind the next car
constexpr float kFar = 1e6f;
constexpr float kSpatialCell = 20;
// Emergency vehicles (OpenCiM's).
constexpr float kSirenSpeed = 1.6f;   // of the limit, on a free lane
constexpr float kSirenPassing = 0.9f; // while it passes others
constexpr float kBetween = 1.5f;      // metres aside: the line between two lanes 3 m apart
constexpr float kOverThere = 3.0f;    // in the other lane, when it is clear
constexpr float kPullOver = 0.9f;     // the cars squeeze that far to their side
constexpr float kWidth = 1.9f;        // metres two middle lines keep apart
constexpr float kSirenHeard = 50;     // metres ahead
// Accidents (GSystem.dll, lengths there in cells of 3 m).
constexpr float kCell = 3;
constexpr float kHullStep = 2; // metres between the points that stand for a boat
constexpr float kRecklessChance = 1.0f / 131072; // a second of driving above 1 cell/s
constexpr float kWreckBraking = 4 * kCell;       // m/s^2
constexpr float kSlide = 0.4f;                   // sideways, for each metre along the lane
int spatialCell(float coordinate, float origin, int size) {
    return std::clamp(static_cast<int>(std::floor((coordinate - origin) / kSpatialCell)), 0, size - 1);
}

} // namespace

Traffic::Traffic(const RoadNetwork& network, std::vector<Model> models, std::uint64_t seed)
    : network_(network), models_(std::move(models)), head_(network.segments().size(), kNone), holders_(network.lanes().size()),
      queues_(network.lanes().size()), claims_(network.lanes().size()), accidentRandom_(seed + 29), random_(seed) {
    for (const Model& m : models_) {
        lengths_.push_back(m.length());
        longest_ = std::max(longest_, lengths_.back());
    }
    configureSpace();
}

void Traffic::grow() {
    restoreSegments_.clear();
    head_.resize(network_.segments().size(), kNone);
    holders_.resize(network_.lanes().size());
    queues_.resize(network_.lanes().size());
    claims_.resize(network_.lanes().size());
    configureSpace();
}

void Traffic::reconcileRemovedLanes() {
    const auto retired = [&](std::uint32_t s) { return network_.lanes()[network_.segments()[s].lane].removed; };
    const auto affected = [&](const Car& c) {
        return std::any_of(c.path.begin(), c.path.end(), retired) || std::any_of(c.route.begin(), c.route.end(), retired);
    };
    if (std::none_of(cars_.begin(), cars_.end(), affected)) return;
    detourWays_.batch.finish();
    detours_.clear(); detourWays_.asked.clear(); detourWays_.found.clear();
    constexpr float cellSize = 12;
    const auto key = [](int x, int z) { return static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32 | static_cast<std::uint32_t>(z); };
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells;
    for (std::uint32_t i = 0; i < network_.segments().size(); ++i) {
        const auto& s = network_.segments()[i];
        if (retired(i) || (s.way != RoadNetwork::Road && s.way != RoadNetwork::Tram)) continue;
        const int steps = std::max(1, static_cast<int>(std::ceil(s.length / 6)));
        for (int k = 0; k <= steps; ++k) {
            const Vec3 p = network_.position(i, s.length * static_cast<float>(k) / static_cast<float>(steps));
            cells[key(static_cast<int>(std::floor(p.x/cellSize)), static_cast<int>(std::floor(p.z/cellSize)))].push_back(i);
        }
    }
    const auto project = [&](Vec3 p, Vec3 heading, RoadNetwork::Way way) {
        std::pair<std::uint32_t, float> result{kNone, 0};
        float error = 2000;
        const int cx = static_cast<int>(std::floor(p.x/cellSize)), cz = static_cast<int>(std::floor(p.z/cellSize));
        for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
            const auto found = cells.find(key(cx+dx, cz+dz));
            if (found == cells.end()) continue;
            for (const auto i : found->second) {
                const auto& s = network_.segments()[i];
                if (s.way != way) continue;
                const Vec3 chord = s.to - s.from;
                const float t = std::clamp(dot(p-s.from, chord) / std::max(0.001f, dot(chord, chord)), 0.0f, 1.0f);
                const float distance = t*s.length;
                const Vec3 delta = network_.position(i, distance) - p;
                if (std::abs(delta.y) > 2.5f || delta.x*delta.x + delta.z*delta.z > 144) continue;
                const float facing = dot(network_.direction(i, distance), heading);
                const float score = dot(delta, delta) + (facing < 0.5f ? 1000.0f : 0.0f);
                if (score < error) { error = score; result = {i, distance}; }
            }
        }
        return result;
    };
    std::unordered_set<std::uint32_t> gone;
    for (Car& car : cars_) {
        if (!affected(car) || car.path.empty() || car.route.empty()) continue;
        const auto old = car.path[car.at];
        const auto way = network_.segments()[old].way;
        if (way != RoadNetwork::Road && way != RoadNetwork::Tram) continue;
        const auto start = retired(old) ? project(network_.position(old, car.s), network_.direction(old, car.s), way) : std::pair{old, car.s};
        const auto target = car.route.back();
        const auto end = retired(target) ? project(network_.position(target, car.halt), network_.direction(target, car.halt), way) : std::pair{target, car.halt};
        auto route = start.first != kNone && end.first != kNone ? network_.route(start.first, end.first) : std::vector<std::uint32_t>{};
        release(car, true);
        if (start.first == kNone || (route.empty() && !car.service)) {
            if (car.driver != kNone) arrivals_.push_back(car.driver);
            gone.insert(car.id);
            continue;
        }
        car.path = {start.first};
        float behind = start.second;
        while (behind < lengths_[car.model]) {
            const auto& first = network_.segments()[car.path.front()];
            std::uint32_t previous = kNone;
            float alignment = 0.5f;
            for (std::uint32_t n = 0; n < first.previousCount; ++n) {
                const auto candidate = network_.previous(first, n);
                const auto& s = network_.segments()[candidate];
                const float score = dot(s.toTangent, first.fromTangent);
                if (!retired(candidate) && score > alignment) { previous = candidate; alignment = score; }
            }
            if (previous == kNone || std::find(car.path.begin(), car.path.end(), previous) != car.path.end()) break;
            car.path.insert(car.path.begin(), previous);
            behind += network_.segments()[previous].length;
        }
        car.at = car.path.size()-1; car.s = start.second;
        car.route = route.empty() ? std::vector<std::uint32_t>{start.first} : std::move(route);
        car.planned = 1; car.halt = end.first == kNone ? car.s : end.second;
        car.aside = car.asideTo = car.asideRear = 0;
        car.slide = {}; car.waiting = 0;
        if (car.route.size() == 1) { car.halted = true; car.halt = car.s; car.speed = 0; halts_.push_back(car.id); }
        plan(car);
        holdOccupiedCrossings(car, false);
    }
    std::erase_if(cars_, [&](const Car& car) { return gone.contains(car.id); });
    index();
}

void Traffic::configureSpace() {
    float maxX = 0, maxZ = 0;
    spatialX_ = spatialZ_ = 0;
    for (const auto& segment : network_.segments()) for (const Vec3 p : {segment.from, segment.to}) {
        spatialX_ = std::min(spatialX_, p.x);
        spatialZ_ = std::min(spatialZ_, p.z);
        maxX = std::max(maxX, p.x);
        maxZ = std::max(maxZ, p.z);
    }
    spatialWidth_ = static_cast<int>((maxX - spatialX_) / kSpatialCell) + 1;
    spatialDepth_ = static_cast<int>((maxZ - spatialZ_) / kSpatialCell) + 1;
    // Unusually large custom maps still work, with a single catch-all bucket.
    if (static_cast<std::uint64_t>(spatialWidth_) * spatialDepth_ > 1000000) spatialWidth_ = spatialDepth_ = 1;
    spatial_.clear();
    spatial_.resize(static_cast<std::size_t>(spatialWidth_) * spatialDepth_);
    spatialUsed_.clear();
    changingSpatial_.clear();
    changingSpatial_.resize(spatial_.size());
    changingUsed_.clear();
    openSides_.clear();
    roadCells_.clear();
    index();
}

void Traffic::addSpatial(std::uint32_t car, Vec3 point) {
    const int x = spatialCell(point.x, spatialX_, spatialWidth_), z = spatialCell(point.z, spatialZ_, spatialDepth_);
    const auto cell = static_cast<std::uint32_t>(z * spatialWidth_ + x);
    if (spatial_[cell].empty()) spatialUsed_.push_back(cell);
    spatial_[cell].push_back(car);
}

Traffic::Cells Traffic::cellsAround(Vec3 point, float radius) const {
    return {spatialCell(point.x - radius, spatialX_, spatialWidth_), spatialCell(point.x + radius, spatialX_, spatialWidth_),
            spatialCell(point.z - radius, spatialZ_, spatialDepth_), spatialCell(point.z + radius, spatialZ_, spatialDepth_)};
}

bool Traffic::TramCrossing::contains(Vec3 point) const {
    const Vec3 d = point - front;
    const float x = dot(d, along), z = dot(d, across);
    return x >= -back && x <= 1 && z >= 1.3f && z <= width + 0.6f &&
           std::abs(d.y - along.y*x) < 2.5f;
}

bool Traffic::reserveTramCrossing(std::uint32_t tram, const RoadNetwork::StopSite& site, float seconds) {
    if (site.way != RoadNetwork::Tram || site.road != RoadNetwork::StopSite::Road::Large) return true;
    const Car* car = find(tram);
    if (!car) return true;
    const Vec3 front = network_.position(site.segment, site.halt);
    const Vec3 along = network_.direction(site.segment, site.halt);
    const Vec3 across = normalize(Vec3{-along.z, 0, along.x});
    const float width = dot(site.position - front, across);
    if (width < 2.6f) return true; // doors directly alongside the platform
    // Include the full queue and the last trailer's doors.
    const float back = std::max(12.f, lengths_[car->model] + 1);
    TramCrossing zone{tram, front, along, across, back, width, seconds};
    auto it = std::find_if(tramCrossings_.begin(), tramCrossings_.end(), [tram](const auto& c) { return c.tram == tram; });
    if (it == tramCrossings_.end()) tramCrossings_.push_back(zone);
    else {
        zone.remaining = std::max(zone.remaining, it->remaining);
        *it = zone;
    }
    return !nearby(front, back + longest_ + width, [&](std::uint32_t i) {
        const Car& other = cars_[i];
        if (network_.segments()[other.path[other.at]].way != RoadNetwork::Road) return false;
        for (float d = 0; d < lengths_[other.model]; d += 1)
            if (zone.contains(bodyPoint(other, d))) return true;
        return zone.contains(bodyPoint(other, lengths_[other.model]));
    });
}

void Traffic::holdTramCrossing(std::uint32_t tram, float seconds) {
    for (auto& zone : tramCrossings_)
        if (zone.tram == tram) zone.remaining = std::max(zone.remaining, seconds);
}

bool Traffic::overlapsTramCrossing(Vec3 front, Vec3 direction, float length) const {
    for (const auto& zone : tramCrossings_) {
        for (float d = 0; d < length; d += 1)
            if (zone.contains(front - direction*d)) return true;
        if (zone.contains(front - direction*length)) return true;
    }
    return false;
}

float Traffic::tramCrossingGap(const Car& car, float gap) const {
    const Vec3 front = bodyPoint(car, 0);
    for (const auto& zone : tramCrossings_) {
        const float reach = std::min(gap, kLookAhead) + zone.back + zone.width;
        const Vec3 delta = front - zone.front;
        if (dot(delta, delta) > reach*reach || zone.contains(front)) continue;
        // Follow the planned lane through turns. Leave a margin for the
        // sampling interval even when a driver has to brake abruptly.
        float start = -car.s;
        for (std::size_t k = car.at; k < car.path.size() && start < std::min(gap, kLookAhead); ++k) {
            const auto id = car.path[k];
            const float end = start + network_.segments()[id].length;
            for (float d = std::max(0.f, start); d <= std::min({end, gap, kLookAhead}); d += 0.5f) {
                const Vec3 dir = network_.direction(id, d-start);
                if (zone.contains(network_.position(id, d-start) + Vec3{-dir.z, 0, dir.x}*car.aside)) {
                    gap = std::max(0.f, d - 0.5f);
                    break;
                }
            }
            start = end;
        }
    }
    return gap;
}

bool Traffic::crossingDanger(Vec3 point) const {
    return nearby(point, 10, [&](std::uint32_t i) {
        const Car& c = cars_[i];
        if (c.speed < 1) return false;
        const Vec3 d = point - positions_[i];
        if (d.x * d.x + d.z * d.z > 100) return false;
        const Vec3 way = network_.direction(c.path[c.at], c.s);
        return d.x * way.x + d.z * way.z > -1;
    });
}

bool Traffic::depart(std::uint32_t driver, std::uint16_t model, std::uint32_t from, std::uint32_t to, Vec3 tint) {
    if (from == to) return false;
    return depart(driver, model, way(from, to), tint);
}

std::vector<std::uint32_t> Traffic::way(std::uint32_t from, std::uint32_t to) {
    return from == to ? std::vector<std::uint32_t>{} : network_.route(from, to, random_.next(), &queues_);
}

void Traffic::waterVessels(std::vector<WaterVessel>& vessels) const {
    if (!waterReservations_) return;
    for (const auto& c : cars_) {
        if (network_.segments()[c.path[c.at]].way != RoadNetwork::Water) continue;
        const auto& model = models_[c.model];
        WaterReservations::Vessel v{c.id, model.length(),
            1 + std::max(model.waterNodes, static_cast<int>(model.length() / 6.0f + 0.99f)) + static_cast<int>(c.speed / model.waterCell / (6 * std::max(0.01f, model.braking)) + 0.5f), c.halted, {}};
        float start = -c.s;
        for (std::size_t k = 0; k < c.at; ++k) start -= network_.segments()[c.path[k]].length;
        v.exitNodes = std::max(model.waterNodes, static_cast<int>(model.length() / 6.0f + 0.99f));
        int ahead = 0, room = 0;
        const auto append = [&](std::uint32_t id) {
            const auto& segment = network_.segments()[id];
            const auto& lane = network_.lanes()[segment.lane];
            const bool junction = lane.intersection || lane.laneChange || dot(segment.fromTangent, segment.toTangent) < 0.99f;
            const float end = start + segment.length;
            if (end >= -v.length) v.path.push_back({waterReservations_->path(network_, id), start, end, junction});
            if (end > 0) { ++ahead; room = junction ? 0 : room + 1; }
            start = end;
        };
        for (const auto id : c.path) append(id);
        for (std::size_t k = c.planned; !v.standing && k < c.route.size() && (ahead < v.nodes || room < v.exitNodes); ++k) append(c.route[k]);
        v.beam = Traffic::kBeam;
        v.waiting = c.waiting;
        v.hull = bodyPoints(c);
        if (!v.standing && c.waiting > 3) {
            Car probe = c;
            for (int step = 0; step < 5; ++step) {
                probe.s += 2;
                while (probe.s > network_.segments()[probe.path[probe.at]].length && probe.at+1 < probe.path.size())
                    probe.s -= network_.segments()[probe.path[probe.at++]].length;
                if (probe.s > network_.segments()[probe.path[probe.at]].length) break;
                v.sweep.push_back(bodyPoints(probe));
            }
        }
        vessels.push_back(std::move(v));
    }
}

void Traffic::reserveWater() {
    if (!waterReservations_) return;
    std::vector<WaterVessel> vessels;
    waterVessels(vessels);
    waterReservations_->updateGroup(0, std::move(vessels));
}

void Traffic::setWaterReservations(WaterReservations* book) {
    if (waterReservations_ != book) { waterLanes_.clear(); waterIndexed_ = 0; }
    waterReservations_ = book;
}

void Traffic::addWaterCosts(std::vector<std::uint16_t>& costs, std::uint64_t except) const {
    if (waterReservations_) {
        // A stopped ship must be able to choose a path around reservations
        // held ahead of other vessels, not only around their current bows.
        for (; waterIndexed_ < network_.segments().size(); ++waterIndexed_) {
            const auto& segment = network_.segments()[waterIndexed_];
            if (segment.way == RoadNetwork::Water)
                waterLanes_[waterReservations_->path(network_, static_cast<std::uint32_t>(waterIndexed_))] = segment.lane;
        }
        // A shared detour batch has no exempt owner. Zero is a valid
        // vessel id after loading. A blocked boat already waited at least
        // ten seconds, so price a reserved lane at three four-second units.
        const int penalty = except == UINT64_MAX ? 3 : 1;
        for (const auto& [pathIndex,lane] : waterLanes_)
            if (!waterReservations_->free(pathIndex,except))
                costs[lane] = static_cast<std::uint16_t>(std::min(65535, static_cast<int>(costs[lane]) + penalty));
    }
}

void Traffic::askWays(WayBatch& w) const {
    w.batch.finish();
    w.found.assign(w.asked.size(), {});
    if (w.asked.empty()) return;
    network_.prepareRoutes();
    w.queues = queues_;
    // Ordinary road searches cannot use water paths. Only build the shared
    // water congestion costs when this batch includes a boat's detour.
    if (std::any_of(w.asked.begin(),w.asked.end(),[&](const auto& request) {
        return network_.segments()[request.from].way == RoadNetwork::Water;
    })) addWaterCosts(w.queues);
    w.batch.start(w.asked.size(), [this, &w](std::size_t i) {
        if (w.asked[i].from != w.asked[i].to) w.found[i] = network_.route(w.asked[i].from, w.asked[i].to, w.asked[i].variety, &w.queues);
    });
}

void Traffic::takeDetours() {
    detourWays_.batch.finish();
    if (detours_.empty()) return;
    // The cars may have changed places in the list since: found by id.
    std::vector<std::pair<std::uint32_t, std::size_t>> wanted; // id, detour
    for (std::size_t k = 0; k < detours_.size(); ++k)
        if (!detourWays_.found[k].empty()) wanted.emplace_back(detours_[k].first, k);
    std::sort(wanted.begin(), wanted.end());
    std::vector<std::size_t> carOf(detours_.size(), kNone);
    for (std::size_t i = 0; i < cars_.size() && !wanted.empty(); ++i) {
        const auto it = std::lower_bound(wanted.begin(), wanted.end(), std::pair{cars_[i].id, std::size_t{0}});
        if (it != wanted.end() && it->first == cars_[i].id) carOf[it->second] = i;
    }
    for (std::size_t k = 0; k < detours_.size(); ++k) {
        if (carOf[k] == kNone) continue;
        Car& car = cars_[carOf[k]];
        if (detours_[k].second < car.at || detours_[k].second >= car.path.size()) continue;
        car.path.resize(detours_[k].second + 1);
        car.route = std::move(detourWays_.found[k]);
        car.planned = 1;
        plan(car);
        release(car, false);
    }
    detours_.clear();
    detourWays_.asked.clear();
}

std::vector<std::vector<std::uint32_t>> Traffic::ways(const std::vector<WayAsked>& asked) const {
    std::vector<std::vector<std::uint32_t>> found(asked.size());
    if (asked.empty()) return found;
    network_.prepareRoutes();
    parallelFor(asked.size(), 2, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i)
            if (asked[i].from != asked[i].to) found[i] = network_.route(asked[i].from, asked[i].to, asked[i].variety, &queues_);
    });
    return found;
}

float Traffic::seconds(std::uint16_t model, const std::vector<std::uint32_t>& route) const {
    const float speed = model < models_.size() ? models_[model].speed : 1;
    float sum = 0;
    for (const std::uint32_t i : route) {
        const auto& s = network_.segments()[i];
        sum += s.length / std::max(0.1f, s.speedLimit * speed);
    }
    return sum;
}

bool Traffic::depart(std::uint32_t driver, std::uint16_t model, std::vector<std::uint32_t> route, Vec3 tint) {
    if (route.empty()) return false;
    if (std::any_of(route.begin(), route.end(), [&](auto i) { return i >= network_.segments().size() || network_.lanes()[network_.segments()[i].lane].removed; })) return false;
    const std::uint32_t from = route.front();
    if (model >= models_.size() || network_.lanes()[network_.segments()[from].lane].intersection) return false;
    Car car;
    car.driver = driver;
    car.model = model;
    car.id = nextId_;
    car.tint = tint;
    car.s = network_.segments()[from].length;
    const Vec3 spot = network_.position(from, car.s);
    if (!tramCrossings_.empty() && network_.segments()[from].way == RoadNetwork::Road &&
        overlapsTramCrossing(spot, network_.direction(from, car.s), lengths_[model])) return false;
    if (nearby(spot, std::max(lengths_[model], longest_) + 4, [&](std::uint32_t i) {
        const Car& other = cars_[i];
        const Vec3 d = positions_[i] - spot;
        const float room = std::max(lengths_[model], lengths_[other.model]) + 4;
        return d.x * d.x + d.z * d.z < room * room && std::abs(d.y) < 3;
    })) return false;
    car.route = std::move(route);
    plan(car);
    if (!holdOccupiedCrossings(car, true)) return false;
    ++nextId_;
    // Last on its segment, as index() would put it.
    const auto added = static_cast<std::uint32_t>(cars_.size());
    link_.resize(cars_.size() + 1);
    link_[added] = kNone;
    if (head_[from] == kNone) {
        head_[from] = added;
    } else {
        std::uint32_t k = head_[from];
        while (link_[k] != kNone) k = link_[k];
        link_[k] = added;
    }
    used_.push_back(from);
    cars_.push_back(std::move(car));
    positions_.push_back(spot);
    addSpatial(static_cast<std::uint32_t>(cars_.size() - 1), spot);
    longestHere_ = std::max(longestHere_, lengths_[model]);
    return true;
}

std::uint16_t Traffic::addModel(Model model) {
    lengths_.push_back(model.length());
    longest_ = std::max(longest_, lengths_.back());
    models_.push_back(std::move(model));
    return static_cast<std::uint16_t>(models_.size() - 1);
}

std::optional<VehicleMotion> Traffic::saveMotion(std::uint32_t id) const {
    const Car* car = find(id);
    if (!car || (!car->service && car->driver == kNone)) return std::nullopt;
    VehicleMotion state;
    for (const auto segment : car->path) state.path.push_back(segmentKey(network_.segments()[segment]));
    for (const auto segment : car->route) state.route.push_back(segmentKey(network_.segments()[segment]));
    state.at = static_cast<std::uint32_t>(car->at); state.planned = static_cast<std::uint32_t>(car->planned);
    state.s=car->s; state.speed=car->speed; state.halt=car->halt; state.waiting=car->waiting;
    state.stalled=car->stalled; state.age=car->age; state.load=car->load;
    state.halted=car->halted; state.reversed=car->reversed; state.throughTurn=car->throughTurn;
    state.reckless=car->reckless; state.crashed=car->crashed;
    state.aside=car->aside; state.asideRear=car->asideRear;
    state.slide={car->slide.x,car->slide.y,car->slide.z}; state.slideWay={car->slideWay.x,car->slideWay.y,car->slideWay.z};
    return state;
}

VehicleMotion::Segment Traffic::savedSegment(std::uint32_t segment) const {
    return segmentKey(network_.segments().at(segment));
}

std::uint32_t Traffic::resolveSegment(const VehicleMotion::Segment& key) {
    if(restoreSegments_.empty())
        for(std::uint32_t i=0;i<network_.segments().size();++i)
            if (!network_.lanes()[network_.segments()[i].lane].removed) restoreSegments_.try_emplace(segmentKey(network_.segments()[i]),i);
    const auto found=restoreSegments_.find(key);
    return found==restoreSegments_.end() ? kNone : found->second;
}

std::uint32_t Traffic::restoreMotion(std::uint16_t model, const VehicleMotion& state, std::uint32_t driver, Vec3 tint, bool emergencyService, bool emergency) {
    if (model >= models_.size() || state.at >= state.path.size() || state.route.empty() || state.planned > state.route.size()) return kNone;
    if (restoreSegments_.empty())
        for (std::uint32_t i=0; i<network_.segments().size(); ++i)
            if (!network_.lanes()[network_.segments()[i].lane].removed) restoreSegments_.try_emplace(segmentKey(network_.segments()[i]),i);
    Car car;
    const auto remap = [&](const auto& keys, auto& ids) {
        for (const auto& key : keys) {
            const auto found=restoreSegments_.find(key);
            if (found==restoreSegments_.end()) return false;
            ids.push_back(found->second);
        }
        return true;
    };
    if (!remap(state.path,car.path) || !remap(state.route,car.route)) return kNone;
    if (!std::isfinite(state.s) || state.s < 0 || state.s > network_.segments()[car.path[state.at]].length + 0.1f ||
        !std::isfinite(state.speed) || state.speed < 0) return kNone;
    car.driver=driver; car.model=model; car.id=nextId_++; car.service=driver==kNone; car.tint=tint;
    car.emergencyService=emergencyService; car.emergency=emergency;
    car.at=state.at; car.planned=state.planned;
    car.s=state.s; car.speed=state.speed; car.halt=state.halt; car.waiting=state.waiting;
    car.stalled=state.stalled; car.age=state.age; car.load=state.load;
    car.halted=state.halted; car.reversed=state.reversed; car.throughTurn=state.throughTurn;
    car.reckless=state.reckless; car.crashed=state.crashed;
    if(car.crashed) {
        car.aside=car.asideTo=state.aside; car.asideRear=state.asideRear;
        car.slide={state.slide[0],state.slide[1],state.slide[2]}; car.slideWay={state.slideWay[0],state.slideWay[1],state.slideWay[2]};
    }
    cars_.push_back(std::move(car));
    index(); // Restore reservations for the lanes physically occupied by the vehicle.
    // If a saved vehicle was clearing a reserved crossing for a stopped
    // vehicle, rebuild that obligation from the occupied conflicting lanes.
    Car& loaded = cars_.back();
    if (!loaded.held.empty()) for (Car& other : cars_) {
        if (other.id == loaded.id || other.held.empty()) continue;
        for (const auto laneIndex : loaded.held) {
            const auto& lane = network_.lanes()[laneIndex];
            for (std::uint32_t j = lane.conflictCount; j < network_.conflictCount(lane); ++j) {
                const auto conflict = network_.conflict(lane, j);
                if (std::find(other.held.begin(), other.held.end(), conflict) == other.held.end()) continue;
                const bool loadedCanWait = !blocksCrossing(loaded, conflict);
                const bool otherCanWait = !blocksCrossing(other, laneIndex);
                if (!loadedCanWait && !otherCanWait) continue;
                const bool loadedWaits = loadedCanWait && (!otherCanWait || loaded.waiting + headStart(loaded) < other.waiting + headStart(other));
                Car& waiting = loadedWaits ? loaded : other;
                const auto clearing = loadedWaits ? conflict : laneIndex;
                if (approachesCrossing(waiting, clearing) && std::find(waiting.clearing.begin(), waiting.clearing.end(), clearing) == waiting.clearing.end()) waiting.clearing.push_back(clearing);
            }
        }
    }
    // Traffic steps after Transit: a save may fall between arrival and its
    // consumption by Transit on the next frame. Keep that notification.
    if(driver==kNone && !emergencyService && state.halted && !state.standing) halts_.push_back(cars_.back().id);
    return cars_.back().id;
}

std::uint32_t Traffic::launch(std::uint16_t model, std::uint32_t segment, float halt, Vec3 tint, bool emergency) {
    const Vec3 front = network_.position(segment, halt), way = network_.direction(segment, halt);
    if (network_.segments()[segment].way == RoadNetwork::Road &&
        overlapsTramCrossing(front, way, lengths_[model])) return kNone;
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        const Car& other = cars_[i];
        const float room = lengths_[model] + lengths_[other.model] + 16;
        if (std::abs(positions_[i].x - front.x) > room || std::abs(positions_[i].z - front.z) > room) continue;
        const Vec3 d = network_.position(other.path[other.at], other.s) - front;
        if (std::abs(d.y) > 3 || std::abs(d.x * way.z - d.z * way.x) > 2) continue; // another lane
        const float ahead = d.x * way.x + d.z * way.z;
        if (ahead > -lengths_[model] - 6 && ahead < lengths_[other.model] + 2) return kNone;
    }
    Car car;
    car.driver = kNone;
    car.model = model;
    car.id = nextId_++;
    car.tint = tint;
    car.service = car.halted = true;
    car.emergencyService = car.emergency = emergency;
    car.halt = car.s = halt;
    const auto& s = network_.segments()[segment];
    if (s.way == RoadNetwork::Metro || s.way == RoadNetwork::Tram) {
        // The whole train must have a path under it, including when it first
        // appears at a platform and immediately has to change cab.
        float behind = halt;
        std::uint32_t previous = segment;
        while (behind < lengths_[model] && network_.segments()[previous].previousCount) {
            const auto& current = network_.segments()[previous];
            std::uint32_t chosen = RoadNetwork::kNone;
            float alignment = 0.5f;
            for (std::uint32_t i = 0; i < current.previousCount; ++i) {
                const auto candidate = network_.previous(current, i);
                const auto& before = network_.segments()[candidate];
                if (network_.stationTurn(candidate, previous)) continue;
                const float facing = dot(before.toTangent, current.fromTangent);
                if (facing > alignment) {
                    chosen = candidate;
                    alignment = facing;
                }
            }
            if (chosen == RoadNetwork::kNone) break;
            car.path.push_back(chosen);
            behind += network_.segments()[chosen].length;
            previous = chosen;
        }
        std::reverse(car.path.begin(), car.path.end());
    } else if (s.previousCount) car.path.push_back(network_.previous(s, 0));
    car.at = car.path.size();
    car.path.push_back(segment);
    car.route = {segment};
    car.planned = 1;
    if (s.way == RoadNetwork::Water && !hullFree(car)) return kNone;
    if (!holdOccupiedCrossings(car, true)) return kNone;
    cars_.push_back(std::move(car));
    index();
    return cars_.back().id;
}

bool Traffic::proceed(std::uint32_t id, std::uint32_t segment, float halt, std::uint32_t alternative, float alternativeHalt) {
    const auto car = std::find_if(cars_.begin(), cars_.end(), [&](const Car& c) { return c.id == id; });
    if (car == cars_.end() || !car->halted || car->crashed) return false;
    const bool water = network_.segments()[car->path.back()].way == RoadNetwork::Water;
    std::vector<std::uint16_t> waterCosts;
    if (water) { waterCosts = queues_; addWaterCosts(waterCosts,car->id); }
    const auto* costs = water ? &waterCosts : nullptr;
    const auto findRoute = [&](bool allowStationTurns, bool allowBufferTurns, float& selectedHalt) {
        selectedHalt = halt;
        std::vector<std::uint32_t> route = car->emergency ? way(car->path.back(), segment)
            : network_.route(car->path.back(), segment, 0, costs, allowStationTurns, allowBufferTurns);
        if (alternative != kNone) {
            const auto length = [&](const std::vector<std::uint32_t>& r) {
                float sum = 0;
                for (const std::uint32_t s : r) {
                    const auto& edge = network_.segments()[s];
                    sum += water ? edge.length/edge.speedLimit + 4*waterCosts[edge.lane] : edge.length;
                }
                return r.size() < 2 ? 1e30f : sum;
            };
            auto other = network_.route(car->path.back(), alternative, 0, costs, allowStationTurns, allowBufferTurns);
            if (length(other) < length(route)) {
                route = std::move(other);
                selectedHalt = alternativeHalt;
            }
        }
        return route;
    };
    float selectedHalt;
    const bool metro = network_.segments()[car->path.back()].way == RoadNetwork::Metro;
    auto route = findRoute(true, !metro, selectedHalt);
    if (route.size() < 2 && metro) route = findRoute(true, true, selectedHalt);
    if (route.size() < 2) return false;
    if (network_.stationTurn(route[0], route[1])) {
        if (reverseTrain(*car, route.back(), selectedHalt)) {
            index();
            return true;
        }
        // A long train may still extend outside the reversible platform.
        // Look for the physical route instead of jumping to the other cab.
        route = findRoute(false, false, selectedHalt);
        if (route.size() < 2) route = findRoute(false, true, selectedHalt);
        if (route.size() < 2) return false;
    }
    if (water) {
        Car departing = *car;
        departing.route = route;
        departing.planned = 1;
        departing.halt = selectedHalt;
        departing.halted = false;
        plan(departing);
        float leader = 0;
        const float leave = models_[car->model].length() + network_.segments()[car->path[car->at]].length - car->s;
        if (hullGap(departing, 1e30f, leader) < leave) return false;
    }
    car->route = std::move(route);
    car->planned = 1;
    car->halt = selectedHalt;
    car->halted = false;
    plan(*car);
    // Publish the departure before another vessel can launch into its turn
    // during the same transit update.
    if (water) reserveWater();
    return true;
}

bool Traffic::turnAround(std::uint32_t id, std::uint32_t segment) {
    const auto car = std::find_if(cars_.begin(), cars_.end(), [&](const Car& c) { return c.id == id; });
    if (car == cars_.end() || !car->halted || segment >= network_.segments().size() || car->path.back() == segment) return false;
    Car turned = *car;
    turned.path = {segment};
    turned.at = 0;
    turned.route = {segment};
    turned.planned = 1;
    turned.s = turned.speed = turned.halt = 0;
    if (network_.segments()[segment].way == RoadNetwork::Water && !hullFree(turned)) return false;
    release(*car, true);
    *car = std::move(turned);
    car->held.clear();
    index();
    return true;
}

void Traffic::stall(std::uint32_t id, float seconds) {
    for (Car& c : cars_)
        if (c.id == id) c.stalled = std::max(c.stalled, seconds);
}

void Traffic::setReckless(std::uint32_t id) {
    for (Car& c : cars_)
        if (c.id == id && !c.crashed) c.reckless = true;
}

void Traffic::crash(Car& car) {
    if (car.crashed) return;
    car.crashed = true;
    car.reckless = car.yielding = false;
    car.stalled = 0;
    const Vec3 way{accidentRandom_.unit() * 2 - 1, 0, accidentRandom_.unit() * 2 - 1};
    if (length(way) > 0.01f) car.slideWay = normalize(way);
    if (car.speed <= kCell) wrecks_.push_back({car.id, pointBehind(car, models_[car.model].units.front().front)});
}

std::vector<std::uint32_t> Traffic::contacts(const Car& car) const {
    // Bodies, not reservations: the engine has a car crash into whoever holds
    // the next piece of its lane, which its short pieces bring close enough.
    constexpr float kTouch = 1.5f; // metres between a bumper's middle and the other's middle line
    std::vector<std::uint32_t> found;
    const auto on = [&](Vec3 p, const Car& body, float skipRear) {
        const float length = lengths_[body.model] - skipRear;
        const int pieces = std::clamp(static_cast<int>(length / 3) + 1, 1, 12);
        Vec3 a = pointBehind(body, 0);
        for (int j = 1; j <= pieces; ++j) {
            const Vec3 b = pointBehind(body, length * static_cast<float>(j) / static_cast<float>(pieces)), ab = b - a;
            const float l = std::sqrt(ab.x * ab.x + ab.z * ab.z);
            if (l > 0.01f && std::abs(p.y - a.y) < 2.5f) {
                const float along = ((p.x - a.x) * ab.x + (p.z - a.z) * ab.z) / l;
                const float aside = std::abs((p.x - a.x) * ab.z - (p.z - a.z) * ab.x) / l;
                if (along > -0.3f && along < l + 0.3f && aside < kTouch) return true;
            }
            a = b;
        }
        return false;
    };
    const Vec3 front = network_.position(car.path[car.at], car.s);
    nearbyIn(spatial_, front, longest_ + 6, [&](std::uint32_t k) {
        const Car& other = cars_[k];
        if (other.id == car.id) return false;
        const std::uint32_t under = other.path[other.at];
        const auto way = network_.segments()[under].way;
        if (way != RoadNetwork::Road && way != RoadNetwork::Tram) return false;
        // Its flank too, for those that cross its way; not for those behind it.
        const bool behind = std::find(car.path.begin(), car.path.end(), under) != car.path.end();
        if (on(front, other, 0) || (!behind && on(network_.position(under, other.s), car, 1.5f))) found.push_back(k);
        return false;
    });
    return found;
}

void Traffic::keepWreck(std::uint32_t id, bool on) {
    for (Car& c : cars_)
        if (c.id == id) c.kept = on;
}

std::pair<std::uint32_t, float> Traffic::behind(std::uint32_t id, float metres) const {
    const Car* car = find(id);
    if (!car) return {kNone, 0};
    std::size_t i = car->at;
    std::uint32_t segment = car->path[i];
    float s = car->s - metres;
    while (s < 0) {
        const auto& here = network_.segments()[segment];
        if (i > 0) segment = car->path[--i];
        else if (here.previousCount) segment = network_.previous(here, 0);
        else return {segment, 0};
        s += network_.segments()[segment].length;
    }
    return {segment, s};
}

void Traffic::haltHere(std::uint32_t id) {
    for (Car& c : cars_) {
        if (c.id != id || c.halted || c.crashed) continue;
        c.path.resize(c.at + 1);
        c.route = {c.path.back()};
        c.planned = 1;
        c.halt = c.s;
        c.halted = true;
        c.speed = 0;
        release(c, false);
    }
}

std::uint32_t Traffic::block(Vec3 centre) {
    const std::uint32_t number = nextBlock_++;
    for (std::uint32_t i = 0; i < network_.segments().size(); ++i) {
        const auto& s = network_.segments()[i];
        if ((s.way != RoadNetwork::Road && s.way != RoadNetwork::Tram) || network_.lanes()[s.lane].removed) continue;
        const float reach = s.length + 9;
        if (std::abs(s.from.x - centre.x) > reach || std::abs(s.from.z - centre.z) > reach) continue;
        std::optional<Closed> closed;
        for (float d = 0; d <= s.length; d += 0.5f) {
            const Vec3 v = network_.position(i, d) - centre;
            const float x = std::abs(v.x), z = std::abs(v.z);
            if (std::abs(v.y) > 3 || !((x < 6 && z < kCell / 2) || (z < 6 && x < kCell / 2))) continue;
            if (!closed) closed = Closed{number, d, d};
            closed->to = d;
        }
        if (closed) closed_[i].push_back(*closed);
    }
    return number;
}

void Traffic::unblock(std::uint32_t number) {
    std::erase_if(closed_, [&](auto& entry) {
        std::erase_if(entry.second, [&](const Closed& c) { return c.number == number; });
        return entry.second.empty();
    });
}

void Traffic::setEmergency(std::uint32_t id, bool on) {
    for (Car& car : cars_)
        if (car.id == id && car.emergencyService) car.emergency = on;
}

void Traffic::remove(std::uint32_t id) {
    const auto car = std::find_if(cars_.begin(), cars_.end(), [&](const Car& c) { return c.id == id; });
    if (car == cars_.end()) return;
    release(*car, true);
    cars_.erase(car);
    index();
}

const Traffic::Car* Traffic::find(std::uint32_t id) const {
    const auto car = std::find_if(cars_.begin(), cars_.end(), [&](const Car& c) { return c.id == id; });
    return car == cars_.end() ? nullptr : &*car;
}

bool Traffic::reverseTrain(Car& car, std::uint32_t destination, float halt) {
    // Read the occupied track from the old front to the old rear. The new
    // front is exactly at the old rear; every carriage remains in place.
    std::vector<std::uint32_t> path;
    float rear = car.s - lengths_[car.model];
    std::size_t i = car.at;
    for (;;) {
        const auto opposite = network_.opposite(car.path[i]);
        if (opposite == RoadNetwork::kNone) return false;
        if (!path.empty()) {
            const auto& before = network_.segments()[path.back()];
            bool joined = false;
            for (std::uint32_t n = 0; n < before.nextCount; ++n)
                joined |= network_.next(before, n) == opposite;
            if (!joined) return false;
        }
        path.push_back(opposite);
        if (rear >= 0) break;
        if (i == 0) return false;
        rear += network_.segments()[car.path[--i]].length;
    }
    const auto front = path.back();
    const float position = std::clamp(network_.segments()[front].length - rear, 0.0f, network_.segments()[front].length);
    // Use the geometrical crossover paths after the cab change.
    auto route = network_.route(front, destination, 0, nullptr, false, false);
    if (route.empty()) route = network_.route(front, destination, 0, nullptr, true, false);
    if (route.empty()) route = network_.route(front, destination);
    if (route.empty() || (route.size() == 1 && position >= halt) ||
        (route.size() > 1 && network_.trackTurn(route[0], route[1]))) return false;
    release(car, true);
    car.path = std::move(path);
    car.at = car.path.size() - 1;
    car.route = std::move(route);
    car.planned = 1;
    car.s = position;
    car.speed = 0;
    car.halt = halt;
    car.halted = false;
    car.reversed = !car.reversed;
    holdOccupiedCrossings(car);
    plan(car);
    return true;
}

bool Traffic::crossOver(Car& car) {
    // A buffer stop's turn has no track the other way under the train: it
    // comes out on the other track, the end that was at the buffer stop
    // still there, the cab at the other end leading.
    const float length = lengths_[car.model];
    std::vector<std::uint32_t> path;
    std::size_t k = car.planned;
    float laid = 0;
    while (k < car.route.size() && laid < length) {
        path.push_back(car.route[k++]);
        laid += network_.segments()[path.back()].length;
    }
    if (path.empty() || laid < length) return false;
    release(car, true);
    car.path = std::move(path);
    car.at = car.path.size() - 1;
    car.s = network_.segments()[car.path.back()].length - (laid - length);
    if (k == car.route.size()) car.s = std::min(car.s, car.halt);
    car.planned = k;
    car.speed = car.waiting = 0;
    car.reversed = !car.reversed;
    for (const std::uint32_t s : car.path) {
        const std::uint32_t lane = network_.segments()[s].lane;
        if (!network_.conflictCount(network_.lanes()[lane]) || std::find(car.held.begin(), car.held.end(), lane) != car.held.end()) continue;
        ++holders_[lane];
        car.held.push_back(lane);
    }
    plan(car);
    return true;
}

bool Traffic::crossOverBusy(const Car& car) {
    // Claim only the lanes under the tram after the cab change. Sample
    // its new footprint once, not once for every nearby road vehicle.
    std::vector<Vec3> footprint;
    std::vector<std::uint32_t> tracks;
    const float since = time_ - car.waiting - headStart(car);
    float left = lengths_[car.model];
    for (std::size_t k = car.planned; k < car.route.size() && left > 0; ++k) {
        const auto id = car.route[k];
        const auto& segment = network_.segments()[id];
        const float span = std::min(left, segment.length);
        for (float d = 0; d < span; d += 0.75f) footprint.push_back(network_.position(id, d));
        footprint.push_back(network_.position(id, span));
        left -= span;
        if (!tracks.empty() && tracks.back() == segment.lane) continue;
        tracks.push_back(segment.lane);
        // A claim on a long return lane can itself hold up the exit of
        // the queue blocking the turn. Let that queue drain after a stop.
        if (car.waiting < 3) {
            Claim& c = claims_[segment.lane];
            if (c.car == car.id || time_ - c.seen > 0.3f || since < c.since) c = {car.id, since, time_};
        }
    }
    const auto buffer = network_.segments()[car.path.back()].to;
    return nearbyIn(spatial_, buffer, lengths_[car.model] + longest_ + 12, [&](std::uint32_t k) {
        const Car& other = cars_[k];
        if (other.id == car.id) return false;
        const auto otherWay = network_.segments()[other.path[other.at]].way;
        if (otherWay != RoadNetwork::Road && otherWay != RoadNetwork::Tram) return false;
        // The new cab may be on a lane shared with cars without a reservation.
        for (float back = 0;; back += 0.75f) {
            const Vec3 point = bodyPoint(other, std::min(back, lengths_[other.model]));
            for (const Vec3 p : footprint) {
                const Vec3 v = p - point;
                if (std::abs(v.y) < 2.5f && v.x * v.x + v.z * v.z < 4) return true;
            }
            if (back >= lengths_[other.model]) break;
        }
        // A stopped car can be beyond the new cab but still obstruct the
        // departure lane. Parallel traffic is followed normally by besideGap.
        for (const auto track : tracks) {
            const auto& lane = network_.lanes()[track];
            for (std::uint32_t i = 0; i < network_.conflictCount(lane); ++i) {
                const auto conflict = network_.conflict(lane, i);
                if (std::find(other.held.begin(), other.held.end(), conflict) == other.held.end()) continue;
                if (other.speed > 0.3f) return true;
                const Vec3 direction = network_.direction(other.path[other.at], other.s);
                if (dot(direction, network_.segments()[lane.firstSegment].fromTangent) < 0.5f &&
                    blocksCrossing(other, track, false)) return true;
            }
        }
        return false;
    });
}

void Traffic::plan(Car& car) {
    float ahead = 0;
    for (std::size_t i = car.at; i < car.path.size(); ++i) ahead += network_.segments()[car.path[i]].length;
    while (ahead < kLookAhead + 30 && car.planned < car.route.size()) {
        if (!car.path.empty() && !car.throughTurn && network_.trackTurn(car.path.back(), car.route[car.planned])) break;
        car.throughTurn = false;
        car.path.push_back(car.route[car.planned++]);
        ahead += network_.segments()[car.path.back()].length;
    }
}

void Traffic::tryPass(Car& car, float gap) {
    // Keep the occupied segment and its reservations. Only take a lane change
    // explicitly provided by the road graph, with a clear route ahead.
    if (!car.held.empty() || car.at + 1 >= car.path.size() || gap < 0) return;
    const auto current = car.path[car.at];
    const auto& segment = network_.segments()[current];
    if (network_.lanes()[segment.lane].intersection || segment.nextCount < 2) return;
    for (std::uint32_t n = 0; n < segment.nextCount; ++n) {
        const auto next = network_.next(segment, n);
        const auto& lane = network_.lanes()[network_.segments()[next].lane];
        if (next == car.path[car.at + 1] || !lane.laneChange || lane.intersection || lane.removed) continue;
        const auto route = network_.route(next, car.route.back(), 0, &queues_);
        if (route.empty()) continue;
        Car candidate = car;
        candidate.path.resize(car.at + 1);
        candidate.route = {current};
        candidate.route.insert(candidate.route.end(), route.begin(), route.end());
        candidate.planned = 1;
        plan(candidate);
        float speed = 0;
        const float room = gapAhead(candidate, speed);
        if (room < gap + lengths_[car.model] + 3) continue;
        car = std::move(candidate);
        return;
    }
}

bool Traffic::holdOccupiedCrossings(Car& car, bool requireFree) {
    float behind = car.s;
    for (std::size_t i = car.at + 1; i-- > 0;) {
        const auto lane = network_.segments()[car.path[i]].lane;
        if ((network_.lanes()[lane].crossingCount || levelLane(lane)) &&
            std::find(car.held.begin(), car.held.end(), lane) == car.held.end()) {
            const auto& occupied = network_.lanes()[lane];
            if (requireFree) {
                if (levelLane(lane) && levelLanes_[lane] == 2) {
                    release(car, true);
                    return false;
                }
                for (std::uint32_t j = occupied.conflictCount; j < network_.conflictCount(occupied); ++j) {
                    const auto other = network_.conflict(occupied, j);
                    if (!holders_[other]) continue;
                    // A long tram can span several mutually conflicting
                    // lanes at a terminus. Count only other vehicles, just
                    // as reserve() does while the same tram is moving.
                    if (holders_[other] == 1 && std::find(car.held.begin(), car.held.end(), other) != car.held.end()) continue;
                    release(car, true);
                    return false;
                }
            }
            ++holders_[lane];
            car.held.push_back(lane);
        }
        if (behind >= lengths_[car.model] || i == 0) break;
        behind += network_.segments()[car.path[i - 1]].length;
    }
    return true;
}

void Traffic::index() {
    for (const auto cell : spatialUsed_) spatial_[cell].clear();
    spatialUsed_.clear();
    for (const auto cell : changingUsed_) changingSpatial_[cell].clear();
    changingUsed_.clear();
    positions_.resize(cars_.size());
    longestHere_ = longestChanging_ = 0;
    for (const std::uint32_t s : used_) {
        head_[s] = kNone;
        queues_[network_.segments()[s].lane] = 0;
    }
    used_.clear();
    // Each segment lists its cars by index, from the lowest.
    link_.resize(cars_.size());
    for (std::uint32_t i = static_cast<std::uint32_t>(cars_.size()); i-- > 0;) {
        const std::uint32_t s = cars_[i].path[cars_[i].at];
        link_[i] = head_[s];
        head_[s] = i;
    }
    parallelFor(cars_.size(), 512, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) positions_[i] = network_.position(cars_[i].path[cars_[i].at], cars_[i].s);
    });
    for (std::uint32_t i = 0; i < cars_.size(); ++i) {
        const std::uint32_t s = cars_[i].path[cars_[i].at];
        used_.push_back(s);
        queues_[network_.segments()[s].lane] += cars_[i].waiting > 2;
        holdOccupiedCrossings(cars_[i]);
        addSpatial(i, positions_[i]);
        longestHere_ = std::max(longestHere_, lengths_[cars_[i].model]);
        // Trams and cars share the street on lanes of their own: each is in
        // the other's way as a car on a lane change is (besideGap).
        if (changing(cars_[i]) || network_.segments()[s].way == RoadNetwork::Tram) {
            const int x = spatialCell(positions_[i].x, spatialX_, spatialWidth_), z = spatialCell(positions_[i].z, spatialZ_, spatialDepth_);
            const auto cell = static_cast<std::uint32_t>(z * spatialWidth_ + x);
            if (changingSpatial_[cell].empty()) changingUsed_.push_back(cell);
            changingSpatial_[cell].push_back(i);
            longestChanging_ = std::max(longestChanging_, lengths_[cars_[i].model]);
        }
    }
}

bool Traffic::changing(const Car& c) const {
    for (std::size_t i = 0; i < c.path.size() && i <= c.at + 1; ++i)
        if (network_.lanes()[network_.segments()[c.path[i]].lane].laneChange) return true;
    return false;
}

float Traffic::distanceTo(const Car& car, std::size_t pathIndex) const {
    float d = -car.s;
    for (std::size_t i = car.at; i < pathIndex; ++i) d += network_.segments()[car.path[i]].length;
    return d;
}

float Traffic::gapAhead(const Car& car, float& leaderSpeed) const {
    const bool water = network_.segments()[car.path[car.at]].way == RoadNetwork::Water;
    float best = kFar;
    float start = -car.s; // distance from the front bumper to the segment's start
    for (std::size_t i = car.at; i < car.path.size() && start < kLookAhead + longest_; ++i) {
        const auto& segment = network_.segments()[car.path[i]];
        const auto consider = [&](std::uint32_t where, bool sameWay) {
            onSegment(where, [&](std::uint32_t k) {
                const Car& other = cars_[k];
                if (other.id == car.id) return;
                const float ahead = start + other.s;
                if (ahead < 0 || (ahead == 0 && other.id > car.id)) return;
                const float rear = ahead - lengths_[other.model];
                // On another branch only a car that still blocks the fork matters.
                if (!sameWay && rear > start + 1.5f) return;
                if (rear < best) {
                    best = rear;
                    leaderSpeed = other.speed;
                }
            });
        };
        // Once a leader is found, whoever stands on a segment that starts a
        // vehicle's length further cannot be nearer. Merging lanes still count.
        const bool beyond = start - longestHere_ >= best;
        if (!beyond) consider(car.path[i], true);
        if (!closed_.empty())
            if (const auto closed = closed_.find(car.path[i]); closed != closed_.end())
                for (const Closed& c : closed->second)
                    if (const float ahead = std::max(0.0f, start + c.from); start + c.to > 0 && ahead < best) {
                        best = ahead; // 0 for a car already there: it stays
                        leaderSpeed = 0;
                    }
        if (const auto opposite = beyond ? RoadNetwork::kNone : network_.opposite(car.path[i]); !water && opposite != RoadNetwork::kNone) {
            // The two directed paths of a platform describe the same rails.
            // A train coming against us occupies them just as a leader does.
            onSegment(opposite, [&](std::uint32_t k) {
                const Car& other = cars_[k];
                if (other.id == car.id) return;
                const float ahead = start + segment.length - other.s;
                if (ahead + lengths_[other.model] < 0 || ahead >= best) return;
                best = std::max(0.0f, ahead);
                leaderSpeed = -other.speed;
            });
        }
        if (i > car.at && !water) {
            // Water branches are coordinated by shared path ownership; road
            // fork distances assume a short car and invent a blocking rear
            // on a neighbouring dock lane when applied to a long boat.
            const auto& before = network_.segments()[car.path[i - 1]];
            for (std::uint32_t n = 0; !beyond && before.nextCount > 1 && n < before.nextCount; ++n)
                if (network_.next(before, n) != car.path[i]) consider(network_.next(before, n), false);
            // Where lanes merge, whoever is closer goes first, even while it
            // waits there for a crossing: both would stand on the same spot.
            for (std::uint32_t n = 0; segment.previousCount > 1 && n < segment.previousCount; ++n) {
                const std::uint32_t from = network_.previous(segment, n);
                if (from == car.path[i - 1]) continue;
                onSegment(from, [&](std::uint32_t k) {
                    const Car& other = cars_[k];
                    if (other.id == car.id || other.at + 1 >= other.path.size() || other.path[other.at + 1] != car.path[i]) return;
                    const float left = network_.segments()[from].length - other.s;
                    if (left > start || (left == start && other.id > car.id)) return;
                    if (const float rear = start - left - lengths_[other.model]; rear < best) {
                        best = rear;
                        leaderSpeed = other.speed;
                    }
                });
            }
        }
        start += segment.length;
    }
    if (network_.segments()[car.path[car.at]].way == RoadNetwork::Water) return hullGap(car, best, leaderSpeed);
    return besideGap(car, best, leaderSpeed);
}

bool Traffic::hullFree(const Car& car) const {
    if (waterReservations_ && !waterReservations_->free(waterReservations_->path(network_, car.path[car.at]), car.id)) return false;
    const auto body = bodyPoints(car);
    const auto touches = [&](const std::vector<Vec3>& other, float room) {
        for (auto p : body) for (auto q : other)
            if (std::hypot(p.x - q.x, p.z - q.z) < room) return true;
        return false;
    };
    for (const Hull& hull : hulls_) if (touches(hull.body, kBeam + hull.beam + 1.0f)) return false;
    for (const Car& other : cars_) {
        if (other.id == car.id || network_.segments()[other.path[other.at]].way != RoadNetwork::Water) continue;
        if (touches(bodyPoints(other), 2 * kBeam + 1.0f)) return false;
        // A newly appearing or turning boat must not occupy the space a
        // departing boat's stern will sweep on its already reserved paths.
        if (!waterReservations_ || other.halted) continue;
        Car probe = other;
        const std::size_t end = probe.path.size();
        while (probe.at < end) {
            if (!waterReservations_->owns(waterReservations_->path(network_, probe.path[probe.at]), other.id)) {
                break;
            }
            if (touches(bodyPoints(probe), 2 * kBeam + 1.0f)) return false;
            probe.s += kHullStep;
            while (probe.s > network_.segments()[probe.path[probe.at]].length && probe.at + 1 < end)
                probe.s -= network_.segments()[probe.path[probe.at++]].length;
            if (probe.s > network_.segments()[probe.path[probe.at]].length) break;
        }
    }
    return true;
}

float Traffic::hullGap(const Car& car, float best, float& leaderSpeed) const {
    // Sweep the rigid hull as well as the bow: its stern swings out when
    // entering or leaving a dock. Stop before any part reaches another hull.
    std::vector<Hull> obstacles = hulls_;
    const Vec3 front = network_.position(car.path[car.at], car.s);
    for (const Car& other : cars_) {
        if (other.id == car.id || network_.segments()[other.path[other.at]].way != RoadNetwork::Water) continue;
        const Vec3 head = network_.position(other.path[other.at], other.s);
        if (std::abs(head.x - front.x) > longest_ + 120 || std::abs(head.z - front.z) > longest_ + 120) continue;
        auto occupied = bodyPoints(other);
        obstacles.push_back({std::move(occupied), {}, kBeam});
    }
    if (waterReservations_) {
        const float allowed = waterReservations_->limit(car.id);
        if (allowed < best) { best = allowed; leaderSpeed = 0; }
    }
    float reach = car.speed * car.speed / (2 * kBraking) + car.speed + 10;
    std::vector<std::pair<float,float>> turns;
    float start = -car.s;
    for (std::size_t k = car.at; k < car.path.size(); ++k) {
        const auto& segment = network_.segments()[car.path[k]];
        if (dot(segment.fromTangent,segment.toTangent) < 0.99f) {
            const float end = start+segment.length+models_[car.model].length();
            turns.emplace_back(start,end);
            if (start < reach) reach = std::max(reach,end);
        }
        start += segment.length;
    }
    reach = std::min(best,reach);
    const auto current = bodyPoints(car);
    std::vector<float> clearances;
    for (const auto& hull : obstacles) {
        const float room = kBeam+hull.beam+0.5f;
        // A comfort margin is not a wall: a vessel already inside it may
        // keep moving away, while never reducing the actual hull clearance.
        const float prior = waterHullDistance(current,hull.body,0,room), hard = kBeam+hull.beam;
        clearances.push_back(prior < hard ? prior : std::min(room, std::max(hard, prior-0.001f)));
    }
    Car probe = car;
    for (float distance = 0; distance <= reach; distance += kHullStep) {
        const auto body = bodyPoints(probe);
        for (std::size_t n = 0; n < obstacles.size(); ++n) {
            if (waterHullDistance(body,obstacles[n].body,clearances[n]) < clearances[n]) {
                leaderSpeed = 0;
                float safe = distance-kHullStep;
                // Before entering a bend, check that the stern can complete
                // it. Stopping halfway round can trap a boat on the adjacent
                // waterway even though neither hull currently touches.
                for (const auto& [entry,exit] : turns)
                    if (entry >= 0 && distance >= entry && distance <= exit)
                        safe = std::min(safe,entry-kHullStep);
                return std::min(best,std::max(0.0f,safe));
            }
        }
        probe.s += kHullStep;
        while (probe.s > network_.segments()[probe.path[probe.at]].length && probe.at + 1 < probe.path.size())
            probe.s -= network_.segments()[probe.path[probe.at++]].length;
        if (probe.s > network_.segments()[probe.path[probe.at]].length) break;
    }
    return best;
}

std::vector<Vec3> Traffic::bodyPoints(const Car& car) const {
    std::vector<Vec3> points;
    // Collision geometry follows the rendered rigid hull, including its
    // overhang across a bend, rather than the curved waterway beneath it.
    std::vector<Agent> units;
    appendAgents(car, units);
    for (const Agent& unit : units) {
        const Vec3 forward{-std::sin(unit.yaw) * std::cos(unit.pitch), std::sin(unit.pitch),
                           -std::cos(unit.yaw) * std::cos(unit.pitch)};
        for (float d = 0; d < unit.front + unit.rear; d += kHullStep)
            points.push_back(unit.position + forward * (unit.front - d));
        points.push_back(unit.position - forward * unit.rear);
    }
    return points;
}

std::vector<Vec3> Traffic::wayPoints(const Car& car) const {
    // The way it needs to stop, and WorldVehicles::kHoldGap beyond it.
    const float reach = car.speed * car.speed / (2 * kBraking) + car.speed + 10;
    std::vector<Vec3> points;
    float start = -car.s;
    for (std::size_t i = car.at; i < car.path.size() && start < reach; ++i) {
        const float length = network_.segments()[car.path[i]].length;
        while (static_cast<float>(points.size()) * kHullStep <= std::min(reach, start + length))
            points.push_back(network_.position(car.path[i], static_cast<float>(points.size()) * kHullStep - start));
        start += length;
    }
    if (points.empty()) points.push_back(network_.position(car.path[car.at], car.s));
    return points;
}

std::size_t Traffic::addLevelCrossing(std::vector<std::uint32_t> lanes) {
    levelLanes_.resize(network_.lanes().size());
    for (const std::uint32_t lane : lanes) levelLanes_[lane] = 1;
    levelCrossings_.push_back(std::move(lanes));
    return levelCrossings_.size() - 1;
}

void Traffic::closeLevelCrossing(std::size_t crossing, bool closed) {
    for (const std::uint32_t lane : levelCrossings_[crossing]) levelLanes_[lane] = closed ? 2 : 1;
}

bool Traffic::levelCrossingUsed(std::size_t crossing) const {
    const auto& lanes = levelCrossings_[crossing];
    return std::any_of(lanes.begin(), lanes.end(), [&](std::uint32_t lane) { return holders_[lane] > 0; });
}

float Traffic::besideGap(const Car& car, float best, float& leaderSpeed) const {
    // A lane change runs within a car's width of the lane it leaves and of
    // the one it joins: the cars there are not on its path, yet in its way,
    // and it is in theirs. Of two such cars going the same way, the one
    // behind keeps out of the other's body.
    constexpr float kBeside = 1.6f; // metres between the two middle lines
    constexpr int kSamples = 24;
    if (changingUsed_.empty()) return best;
    const float reach = std::min(best, 8 + car.speed * car.speed / (2 * kBraking) + car.speed * 0.6f);
    struct Sample { std::uint32_t segment; float along; };
    std::array<Sample, kSamples> samples;
    std::array<float, kSamples> at;
    int n = 0;
    float start = -car.s;
    // A tram looks at everyone near its rails, the cars there included.
    const bool rails = network_.segments()[car.path[car.at]].way == RoadNetwork::Tram;
    bool changes = changing(car) || rails;
    for (std::size_t i = car.at; i < car.path.size() && start < reach && n < kSamples; ++i) {
        const auto& segment = network_.segments()[car.path[i]];
        changes = changes || network_.lanes()[segment.lane].laneChange;
        for (float d = std::max(0.0f, start); d < std::min(reach, start + segment.length) && n < kSamples; d += 1.5f) {
            samples[n] = {car.path[i], d - start};
            at[n++] = d;
        }
        start += segment.length;
    }
    if (n == 0) return best;
    const auto point = [&](int i) { return network_.position(samples[i].segment, samples[i].along); };
    // Its way is only worked out once someone stands near enough to matter.
    std::array<Vec3, kSamples> points;
    Vec3 low, high, way;
    bool ready = false;
    // positions_ are those of the start of the step: a vehicle may have moved
    // since. A curve's points may stand a little further apart than along it.
    constexpr float kMoved = 8, kCurve = 1.5f;
    const auto apart = [&](Vec3 p, Vec3 from, Vec3 to, float room) {
        return p.x < from.x - room || p.x > to.x + room || p.z < from.z - room || p.z > to.z + room;
    };
    const Vec3 front = point(0);
    // A car on a lane change looks at everyone near; the others only at
    // those on a lane change.
    nearbyIn(changes ? spatial_ : changingSpatial_, point(n / 2), reach / 2 + (changes ? longestHere_ : longestChanging_) + 6, [&](std::uint32_t k) {
        const Car& other = cars_[k];
        const float body = lengths_[other.model] * kCurve + kBeside + kMoved;
        if (apart(positions_[k], front, front, reach * kCurve + body)) return false;
        if (other.id == car.id) return false;
        if (!ready) {
            ready = true;
            low = high = points[0] = front;
            for (int m = 1; m < n; ++m) {
                const Vec3 p = points[m] = point(m);
                low.x = std::min(low.x, p.x), low.z = std::min(low.z, p.z);
                high.x = std::max(high.x, p.x), high.z = std::max(high.z, p.z);
            }
            way = network_.direction(car.path[car.at], car.s);
        }
        if (apart(positions_[k], low, high, body)) return false;
        const Vec3 otherWay = network_.direction(other.path[other.at], other.s);
        // A tram goes across or against the cars where it turns back: they stop
        // for its body whichever way it goes; it does not look at theirs.
        const bool across = otherWay.x * way.x + otherWay.z * way.z < 0.5f;
        if (across && (rails || network_.segments()[other.path[other.at]].way != RoadNetwork::Tram)) return false;
        const Vec3 head = network_.position(other.path[other.at], other.s);
        // Along the mean of the two ways, so that of two cars exactly one is ahead.
        const float lead = (head.x - front.x) * (way.x + otherWay.x) + (head.z - front.z) * (way.z + otherWay.z);
        if (!across && (lead < 0 || (lead == 0 && other.id > car.id))) return false;
        // Its body, from the front bumper to the rear one, in a few pieces.
        const float length = lengths_[other.model];
        const int pieces = std::clamp(static_cast<int>(length / 3) + 1, 1, 8);
        Vec3 a = head;
        for (int j = 1; j <= pieces; ++j) {
            const Vec3 b = pointBehind(other, length * static_cast<float>(j) / static_cast<float>(pieces));
            const Vec3 ab = b - a;
            const float ab2 = ab.x * ab.x + ab.z * ab.z;
            for (int m = 0; m < n && at[m] < best; ++m) {
                const Vec3& p = points[m];
                if (std::abs(p.y - a.y) > 2.5f) continue;
                const float t = ab2 > 0 ? std::clamp(((p.x - a.x) * ab.x + (p.z - a.z) * ab.z) / ab2, 0.0f, 1.0f) : 0;
                const float dx = p.x - (a.x + ab.x * t), dz = p.z - (a.z + ab.z * t);
                if (dx * dx + dz * dz < kBeside * kBeside) {
                    best = at[m];
                    leaderSpeed = across ? 0 : other.speed;
                    break;
                }
            }
            a = b;
        }
        return false;
    });
    return best;
}

float Traffic::priority(const Car& car, const RoadNetwork::Lane& lane) const {
    if (!car.emergency || lane.intersection || lane.laneChange) return 1;
    return car.asideTo != 0 ? kSirenPassing : kSirenSpeed;
}

Vec3 Traffic::bodyPoint(const Car& car, float back) const {
    const Vec3 way = network_.direction(car.path[car.at], car.s);
    const float aside = back < lengths_[car.model] / 2 ? car.aside : car.asideRear;
    return pointBehind(car, back) + Vec3{-way.z, 0, way.x} * aside + car.slide;
}

int Traffic::openSide(std::uint32_t segment) {
    const auto known = openSides_.find(segment);
    if (known != openSides_.end()) return known->second;
    const auto cellAt = [&](Vec3 p) {
        return static_cast<std::size_t>(spatialCell(p.z, spatialZ_, spatialDepth_) * spatialWidth_ + spatialCell(p.x, spatialX_, spatialWidth_));
    };
    if (roadCells_.empty()) {
        roadCells_.resize(static_cast<std::size_t>(spatialWidth_) * static_cast<std::size_t>(spatialDepth_));
        for (std::uint32_t i = 0; i < network_.segments().size(); ++i) {
            const auto& s = network_.segments()[i];
            const auto& lane = network_.lanes()[s.lane];
            if (s.way != RoadNetwork::Road || lane.removed || lane.intersection || lane.laneChange) continue;
            std::size_t last = ~std::size_t{0};
            for (float d = 0;; d += 5) {
                const std::size_t cell = cellAt(network_.position(i, std::min(d, s.length)));
                if (cell != last) roadCells_[last = cell].push_back(i);
                if (d >= s.length) break;
            }
        }
    }
    const float middle = network_.segments()[segment].length / 2;
    const Vec3 p = network_.position(segment, middle), way = network_.direction(segment, middle), right{-way.z, 0, way.x};
    int side = 0;
    bool against = false;
    for (const std::uint32_t i : roadCells_[cellAt(p)]) {
        if (i == segment) continue;
        const auto& s = network_.segments()[i];
        const Vec3 along = s.to - s.from;
        const float l2 = along.x * along.x + along.z * along.z;
        if (l2 < 0.01f) continue;
        const float t = ((p.x - s.from.x) * along.x + (p.z - s.from.z) * along.z) / l2;
        if (t < 0 || t > 1) continue;
        const Vec3 d = s.from + along * t - p;
        const float facing = (along.x * way.x + along.z * way.z) / std::sqrt(l2), lateral = dot(d, right);
        if (std::abs(d.y) > 1 || std::abs(facing) < 0.95f || std::abs(lateral) < 2.2f || std::abs(lateral) > 4.2f) continue;
        // Rather towards the oncoming lane: the others can go to the kerb.
        if (side == 0 || (facing < 0 && !against)) side = lateral > 0 ? 1 : -1;
        against = against || facing < 0;
    }
    openSides_[segment] = side;
    return side;
}

float Traffic::corridorGap(const Car& car, float to, float& leaderSpeed) const {
    constexpr int kSamples = 40;
    std::array<Vec3, kSamples> points;
    std::array<float, kSamples> at{};
    int n = 0;
    float start = -car.s;
    for (std::size_t i = car.at; i < car.path.size() && start < kLookAhead && n < kSamples; ++i) {
        const auto& s = network_.segments()[car.path[i]];
        const auto& lane = network_.lanes()[s.lane];
        for (float d = std::max(0.0f, start); d < std::min(kLookAhead, start + s.length) && n < kSamples; d += 1.5f) {
            // It goes over by one metre in four, and through a junction on its own lane.
            const float goal = lane.intersection ? 0 : to;
            const float aside = car.aside + std::clamp(goal - car.aside, -d * 0.25f, d * 0.25f);
            const Vec3 way = network_.direction(car.path[i], d - start);
            points[n] = network_.position(car.path[i], d - start) + Vec3{-way.z, 0, way.x} * aside;
            at[n++] = d;
        }
        start += s.length;
    }
    float best = kFar;
    if (n == 0) return best;
    const Vec3 way = network_.direction(car.path[car.at], car.s);
    nearbyIn(spatial_, points[n / 2], at[n - 1] / 2 + longest_ + 6, [&](std::uint32_t k) {
        const Car& other = cars_[k];
        if (other.id == car.id) return false;
        const float length = lengths_[other.model];
        const int pieces = std::clamp(static_cast<int>(length / 3) + 1, 1, 12);
        const Vec3 otherWay = network_.direction(other.path[other.at], other.s);
        Vec3 a = bodyPoint(other, 0);
        for (int j = 1; j <= pieces; ++j) {
            const Vec3 b = bodyPoint(other, length * static_cast<float>(j) / static_cast<float>(pieces)), ab = b - a;
            const float ab2 = ab.x * ab.x + ab.z * ab.z;
            for (int m = 0; m < n && at[m] < best; ++m) {
                const Vec3& p = points[m];
                if (std::abs(p.y - a.y) > 2.5f) continue;
                const float t = ab2 > 0 ? std::clamp(((p.x - a.x) * ab.x + (p.z - a.z) * ab.z) / ab2, 0.0f, 1.0f) : 0;
                const float dx = p.x - (a.x + ab.x * t), dz = p.z - (a.z + ab.z * t);
                if (dx * dx + dz * dz >= kWidth * kWidth) continue;
                // Beside its front and not before it: it is passing that one.
                if (m == 0 && (a.x - p.x) * way.x + (a.z - p.z) * way.z < 0 && (b.x - p.x) * way.x + (b.z - p.z) * way.z < 0) break;
                best = at[m];
                leaderSpeed = std::max(0.0f, other.speed * (way.x * otherWay.x + way.z * otherWay.z));
                break;
            }
            a = b;
        }
        return false;
    });
    return best;
}

bool Traffic::mayGoTo(const Car& car, float to) const {
    const Vec3 way = network_.direction(car.path[car.at], car.s), over = Vec3{-way.z, 0, way.x} * to;
    const float own = lengths_[car.model];
    return !nearbyIn(spatial_, network_.position(car.path[car.at], car.s), own + longest_ + 4, [&](std::uint32_t k) {
        const Car& other = cars_[k];
        if (other.id == car.id) return false;
        for (float back = -4; back <= own + 1.5f; back += 1.5f) {
            const Vec3 p = pointBehind(car, back) + over;
            for (float b = 0; b <= lengths_[other.model]; b += 1.5f) {
                const Vec3 d = bodyPoint(other, b) - p;
                if (std::abs(d.y) < 2.5f && d.x * d.x + d.z * d.z < kWidth * kWidth) return true;
            }
        }
        return false;
    });
}

void Traffic::steer(Car& car, float laneGap, float laneSpeed, float wanted) {
    const std::uint32_t here = car.path[car.at];
    const auto& lane = network_.lanes()[network_.segments()[here].lane];
    const int side = lane.intersection || lane.laneChange ? 0 : openSide(here);
    const bool blocked = laneGap < 45 && laneSpeed < wanted * 0.9f;
    if (side == 0) {
        if (car.asideTo != 0 && mayGoTo(car, 0)) car.asideTo = 0;
        return;
    }
    if (!blocked) {
        if (car.asideTo != 0 && laneGap > 25 && mayGoTo(car, 0)) car.asideTo = 0;
        return;
    }
    // Between the two lines, those there squeezing aside; else, past someone
    // who does not (a bus at its stop), in the other lane while that is clear.
    float speed = 0;
    const float between = corridorGap(car, static_cast<float>(side) * kBetween, speed);
    float over = 0;
    if (between < 12) over = corridorGap(car, static_cast<float>(side) * kOverThere, speed);
    const float to = static_cast<float>(side) * (over > 40 && over > between ? kOverThere : kBetween);
    // Back from the other lane only once it is past the one it went round.
    if (std::abs(to) >= std::abs(car.asideTo) || mayGoTo(car, to)) car.asideTo = to;
}

void Traffic::makeWay() {
    for (std::size_t e = 0; e < cars_.size(); ++e) {
        const Car& siren = cars_[e];
        if (!siren.emergency || siren.halted || siren.crashed || network_.segments()[siren.path[siren.at]].way != RoadNetwork::Road) continue;
        // The line it takes, a little behind it to well ahead.
        struct Point { Vec3 at, right; };
        std::vector<Point> line;
        float start = -siren.s;
        const auto& here = network_.lanes()[network_.segments()[siren.path[siren.at]].lane];
        const float lateral = siren.asideTo != 0 ? siren.asideTo
            : here.intersection || here.laneChange ? 0 : static_cast<float>(openSide(siren.path[siren.at])) * kBetween;
        for (std::size_t i = siren.at; i < siren.path.size() && start < kSirenHeard; ++i) {
            const auto& s = network_.segments()[siren.path[i]];
            if (network_.lanes()[s.lane].intersection && !line.empty()) break; // as far as the next junction
            for (float d = std::max(-6.0f, start); d < std::min(kSirenHeard, start + s.length); d += 3) {
                const Vec3 way = network_.direction(siren.path[i], std::max(0.0f, d - start)), right{-way.z, 0, way.x};
                line.push_back({network_.position(siren.path[i], std::max(0.0f, d - start)) + right * lateral, right});
            }
            start += s.length;
        }
        if (line.empty()) continue;
        nearbyIn(spatial_, line[line.size() / 2].at, kSirenHeard / 2 + longest_ + 6, [&](std::uint32_t k) {
            Car& other = cars_[k];
            const std::uint32_t under = other.path[other.at];
            const auto& s = network_.segments()[under];
            if (other.emergency || other.halted || other.crashed || s.way != RoadNetwork::Road || network_.lanes()[s.lane].intersection) return false;
            const Vec3 p = positions_[k];
            const Point* nearest = nullptr;
            float best = 5 * 5;
            for (const Point& q : line) {
                const Vec3 d = p - q.at;
                if (std::abs(d.y) < 2.5f && d.x * d.x + d.z * d.z < best) {
                    best = d.x * d.x + d.z * d.z;
                    nearest = &q;
                }
            }
            if (!nearest) return false;
            // Away from that line, each to its own side.
            const float off = dot(p - nearest->at, nearest->right);
            const float squeeze = std::clamp(kBetween + kPullOver - std::abs(off), 0.0f, kPullOver);
            const Vec3 way = network_.direction(under, other.s);
            const float same = way.x * nearest->right.z - way.z * nearest->right.x; // the siren's way, or against it
            other.asideTo = (off > 0 ? 1.0f : -1.0f) * (same > 0 ? 1.0f : -1.0f) * squeeze;
            other.makesWay = time_;
            return false;
        });
    }
}

float Traffic::headStart(const Car& car) const {
    // Seconds a vehicle counts as having waited before it even stands: those
    // on a call go first, then the trams, which the cars let through.
    if (car.emergency) return 2 * kPatience;
    return network_.segments()[car.path[car.at]].way == RoadNetwork::Tram ? kPatience : 0;
}

bool Traffic::blocksCrossing(const Car& holder, std::uint32_t laneIndex, bool requireStopped) const {
    // A stationary vehicle can let traffic clear a crossing elsewhere on
    // its reserved lane while it waits for the way ahead to empty.
    if (requireStopped && (holder.speed > 0.01f || holder.waiting < 3)) return true;
    const auto& lane = network_.lanes()[laneIndex];
    const float length = lengths_[holder.model];
    thread_local std::vector<Vec3> body; // worked out for the first segment near enough
    body.clear();
    const Vec3 front = network_.position(holder.path[holder.at], holder.s);
    const float slide = std::abs(holder.slide.x) + std::abs(holder.slide.z);
    for (std::uint32_t i = lane.firstSegment; i < lane.firstSegment + lane.segmentCount; ++i) {
        const auto& segment = network_.segments()[i];
        const float span = segment.length;
        // Too far for any two points to meet, curves included.
        const float reach = (span + length) * 1.5f + 8 + slide;
        if (std::abs(segment.from.x - front.x) > reach || std::abs(segment.from.z - front.z) > reach) continue;
        if (body.empty())
            for (float back = 0;; back += 0.75f) {
                body.push_back(bodyPoint(holder, std::min(back, length)));
                if (back >= length) break;
            }
        for (float d = 0;; d += 0.75f) {
            const Vec3 point = network_.position(i, std::min(d, span));
            for (const Vec3& b : body) {
                const Vec3 delta = point - b;
                if (std::abs(delta.y) < 2.5f && delta.x * delta.x + delta.z * delta.z < 4) return true;
            }
            if (d >= span) break;
        }
    }
    return false;
}

bool Traffic::approachesCrossing(const Car& holder, std::uint32_t laneIndex) const {
    const auto& lane = network_.lanes()[laneIndex];
    // Only the path the vehicle already has permission to drive matters.
    // At its next unreserved crossing the normal reservation check applies.
    for (std::size_t k = holder.at; k < holder.path.size(); ++k) {
        const auto& segment = network_.segments()[holder.path[k]];
        if (k > holder.at && segment.lane != network_.segments()[holder.path[k - 1]].lane &&
            network_.conflictCount(network_.lanes()[segment.lane]) &&
            std::find(holder.held.begin(), holder.held.end(), segment.lane) == holder.held.end()) break;
        for (float d = k == holder.at ? holder.s : 0;; d += 1) {
            const Vec3 point = network_.position(holder.path[k], std::min(d, segment.length));
            for (std::uint32_t i = lane.firstSegment; i < lane.firstSegment + lane.segmentCount; ++i) {
                const auto& other = network_.segments()[i];
                for (float at = 0;; at += 1) {
                    const Vec3 v = point - network_.position(i, std::min(at, other.length));
                    if (std::abs(v.y) < 2.5f && v.x * v.x + v.z * v.z < 4) return true;
                    if (at >= other.length) break;
                }
            }
            if (d >= segment.length) break;
        }
    }
    return false;
}

Traffic::Reservation Traffic::reserve(Car& car, std::size_t entry) {
    const auto laneAt = [&](std::size_t i) { return network_.segments()[car.path[i]].lane; };
    const float needed = lengths_[car.model] + kStandingGap;
    std::vector<std::uint32_t> wanted;
    float room = 0, exit = distanceTo(car, entry);
    bool crossing = false;
    for (std::size_t i = entry; i < car.path.size(); ++i) {
        const std::uint32_t laneIndex = laneAt(i);
        const auto& lane = network_.lanes()[laneIndex];
        if (lane.intersection) {
            room = 0;
            crossing = true;
        } else {
            if (i > entry && laneAt(i - 1) != laneIndex && (!crossing || room >= needed)) break;
            room += network_.segments()[car.path[i]].length;
        }
        if (crossing && room == 0) exit += network_.segments()[car.path[i]].length;
        else if (!crossing) exit += network_.segments()[car.path[i]].length;
        if (reserved(laneIndex) && std::find(car.held.begin(), car.held.end(), laneIndex) == car.held.end() &&
            std::find(wanted.begin(), wanted.end(), laneIndex) == wanted.end())
            wanted.push_back(laneIndex);
    }
    const bool mixed = std::any_of(wanted.begin(), wanted.end(), [&](std::uint32_t lane) { return network_.lanes()[lane].crossingCount != 0; });
    if (crossing || mixed) {
        float leaderSpeed = 0;
        const float gap = clearAhead(car, leaderSpeed);
        // Do not claim a crossing from behind a vehicle that needs to clear
        // the way first, even on a straight piece of road shared with rails.
        const bool mustClear = crossing || network_.segments()[car.path[entry]].way == RoadNetwork::Road;
        if (gap < distanceTo(car, entry) || (mustClear && gap < exit + needed && leaderSpeed < 2)) return Reservation::NoRoom;
    }
    // The patience timeout applies only to the original scripted conflicts.
    const bool patient = car.emergency || car.waiting < kPatience;
    const float since = time_ - car.waiting - headStart(car);
    std::vector<std::pair<Car*, std::uint32_t>> clearing;
    for (const std::uint32_t laneIndex : wanted) {
        // Behind the gates everyone waits, a siren too.
        if (levelLane(laneIndex) && levelLanes_[laneIndex] == 2) return Reservation::Busy;
        const auto& lane = network_.lanes()[laneIndex];
        for (std::uint32_t i = 0; i < network_.conflictCount(lane); ++i) {
            // Mixed road/rail crossings remain exclusive even after the patience timeout.
            if (!patient && i < lane.conflictCount) continue;
            const std::uint32_t other = network_.conflict(lane, i);
            const bool own = std::find(car.held.begin(), car.held.end(), other) != car.held.end();
            if (holders_[other] > (own ? 1 : 0)) {
                // A tram on a single-track section cannot pull over like a
                // road vehicle: keep the whole opposing section exclusive.
                if (lane.way == RoadNetwork::Tram && network_.lanes()[other].way == RoadNetwork::Tram) return Reservation::Busy;
                // A stopped holder may give way if its body is clear of the
                // requested lane. It waits until the crossing is released.
                if (i < lane.conflictCount || car.waiting < 3) return Reservation::Busy;
                for (Car& holder : cars_) {
                    if (holder.id == car.id || std::find(holder.held.begin(), holder.held.end(), other) == holder.held.end()) continue;
                    if (blocksCrossing(holder, laneIndex) || std::find(holder.clearing.begin(), holder.clearing.end(), laneIndex) != holder.clearing.end()) return Reservation::Busy;
                    clearing.emplace_back(&holder, laneIndex);
                }
            }
            // A waiting follower cannot claim priority over the tram
            // that still has to leave this single-track section.
            if (lane.singleTrack != kNone && network_.lanes()[other].singleTrack == lane.singleTrack &&
                std::any_of(car.held.begin(), car.held.end(), [&](auto held) {
                    return network_.lanes()[held].singleTrack == lane.singleTrack;
                })) continue;
            const Claim& c = claims_[other];
            if (c.car != car.id && time_ - c.seen < 0.3f && c.since < since) {
                // A claimant cannot go until all conflicting reservations are
                // released. Let their holders finish clearing the crossing.
                bool exiting = std::any_of(clearing.begin(), clearing.end(), [&](const auto& grant) { return grant.first->id == c.car; });
                // Owning an approach lane is not the same as already being
                // in the crossing. Only a body in the claimed space must be
                // allowed to clear it ahead of an older claimant.
                exiting |= blocksCrossing(car, other, false);
                if (!exiting) return Reservation::Busy;
            }
        }
    }
    for (const auto& [holder, lane] : clearing)
        if (approachesCrossing(*holder, lane) && std::find(holder->clearing.begin(), holder->clearing.end(), lane) == holder->clearing.end()) holder->clearing.push_back(lane);
    for (const std::uint32_t laneIndex : wanted) {
        ++holders_[laneIndex];
        car.held.push_back(laneIndex);
    }
    return Reservation::Granted;
}

void Traffic::release(Car& car, bool all) {
    // A cab change or a new trip relinquishes the old crossing permissions.
    // Handoffs attached to those permissions must not stop the vehicle on
    // its new route (in particular on a lane that it now shares with cars).
    if (all) {
        car.clearing.clear();
        if (waterReservations_) waterReservations_->release(car.id);
    }
    // Lanes under the car or ahead of it are still needed.
    const auto needed = [&](std::uint32_t lane) {
        return std::any_of(car.path.begin(), car.path.end(), [&](std::uint32_t s) { return network_.segments()[s].lane == lane; });
    };
    std::erase_if(car.held, [&](std::uint32_t lane) {
        if (!all && needed(lane)) return false;
        --holders_[lane];
        return true;
    });
}

bool Traffic::lookAhead(const Car& car, std::size_t& i, float& start, bool& brake) const {
    for (; i < car.path.size() && start < kLookAhead; ++i) {
        const auto& s = network_.segments()[car.path[i]];
        if (i > car.at) {
            // Slow down in time for lower limits.
            const float d = std::max(0.0f, start);
            const auto& lane = network_.lanes()[s.lane];
            const float speedLimit = s.speedLimit * priority(car, lane);
            if (car.speed * car.speed > speedLimit * speedLimit + 2 * kBraking * 0.7f * d) brake = true;
            const bool enters = s.lane != network_.segments()[car.path[i - 1]].lane;
            if (enters && reserved(s.lane) && std::find(car.held.begin(), car.held.end(), s.lane) == car.held.end()) return true;
        }
        start += s.length;
    }
    return false;
}

void Traffic::step(float seconds, bool reservationsReady) {
    time_ += seconds;
    takeDetours();
    if (!reservationsReady) reserveWater();
    // A queue can form after a vehicle reserves a crossing in advance. Give
    // back unused road/rail reservations while stopped outside a junction,
    // so the crossing traffic can clear the queue that is blocking it.
    for (Car& car : cars_) {
        if (car.waiting < 3 || car.held.empty() || network_.lanes()[network_.segments()[car.path[car.at]].lane].intersection) continue;
        std::erase_if(car.held, [&](std::uint32_t lane) {
            if (!network_.lanes()[lane].crossingCount && !levelLane(lane)) return false;
            for (std::size_t i = 0; i <= car.at; ++i)
                if (network_.segments()[car.path[i]].lane == lane) return false;
            --holders_[lane];
            return true;
        });
    }
    // What each car sees ahead depends only on where everyone was when the
    // step began, so it is worked out on all the cores at once; the decisions
    // (crossings, lane changes) then follow one car after another.
    looks_.resize(cars_.size());
    parallelFor(cars_.size(), 256, [&](std::size_t begin, std::size_t end) {
        for (std::size_t k = begin; k < end; ++k) {
            const Car& car = cars_[k];
            if (car.crashed ? car.speed <= 0 : car.halted || car.stalled > 0) continue;
            Look& look = looks_[k];
            look.leaderSpeed = 0;
            look.gap = clearAhead(car, look.leaderSpeed);
            look.crossing = car.at;
            look.start = -car.s;
            look.brake = false;
            look.atCrossing = lookAhead(car, look.crossing, look.start, look.brake);
        }
    });
    makeWay();
    std::uint32_t drivers = 0; // that might turn reckless this step
    std::uint32_t chosen = kNone;
    std::vector<std::uint32_t> hits;
    for (std::size_t index = 0; index < cars_.size(); ++index) {
        Car& car = cars_[index];
        car.age += seconds;
        if (car.crashed) {
            // It slides on, slowing down, and stands as a wreck.
            const float before = car.speed;
            car.speed = std::max(0.0f, before - kWreckBraking * seconds);
            const float move = before > 0 ? std::clamp(car.speed * seconds, 0.0f, std::max(0.0f, looks_[index].gap)) : 0.0f;
            // Not past the end of the way it had planned.
            car.s += std::min(move, distanceTo(car, car.path.size() - 1) + network_.segments()[car.path.back()].length);
            car.slide = car.slide + car.slideWay * (move * kSlide);
            car.waiting = car.speed < 0.3f ? car.waiting + seconds : 0;
            while (car.s > network_.segments()[car.path[car.at]].length && car.at + 1 < car.path.size()) car.s -= network_.segments()[car.path[car.at++]].length;
            if (before > kCell && car.speed <= kCell) wrecks_.push_back({car.id, pointBehind(car, models_[car.model].units.front().front) + car.slide});
            continue;
        }
        if (accidents_ && !car.service && !car.reckless && car.speed > kCell && accidentRandom_.unit() * static_cast<float>(++drivers) < 1) chosen = car.id;
        std::erase_if(car.clearing, [&](std::uint32_t lane) { return holders_[lane] == 0; });
        if (!car.reckless && !car.clearing.empty()) {
            // Giving an existing holder time to leave must not surrender
            // priority to an endless stream of newcomers on that lane.
            const float since = time_ - car.waiting - headStart(car);
            for (const auto lane : car.held) {
                Claim& claim = claims_[lane];
                if (claim.car == car.id || time_ - claim.seen > 0.3f || since < claim.since)
                    claim = {car.id, since, time_};
            }
        }
        if (car.halted) {
            car.speed = car.waiting = 0;
            continue;
        }
        if (car.stalled > 0) {
            car.stalled -= seconds;
            car.speed = 0;
            continue;
        }
        const Model& model = models_[car.model];
        const auto& segment = network_.segments()[car.path[car.at]];
        const auto& currentLane = network_.lanes()[segment.lane];
        const float prioritySpeed = priority(car, currentLane);
        const bool letsPass = time_ - car.makesWay < 0.6f;
        const float wanted = std::min(segment.speedLimit * model.speed * prioritySpeed, letsPass && currentLane.way == RoadNetwork::Road && !currentLane.intersection ? 5.0f : 1e9f);

        // Intelligent driver model: accelerate freely, keep a time gap.
        const float maxAcceleration = std::clamp(model.acceleration, 1.0f, 9.0f);
        const auto follow = [&](float gap, float otherSpeed) {
            const float closing = car.speed * (car.speed - otherSpeed) / (2 * std::sqrt(maxAcceleration * kBraking));
            const float desired = kStandingGap + std::max(0.0f, car.speed * kHeadway + closing);
            const float ratio = desired / std::max(gap, 0.05f);
            return maxAcceleration * (1 - ratio * ratio);
        };
        const float ratio = car.speed / std::max(0.1f, wanted);
        float acceleration = maxAcceleration * (1 - ratio * ratio * ratio * ratio);
        Look look = looks_[index];
        if (car.reckless) look.gap = kFar; // brakes for nobody
        float leaderSpeed = look.leaderSpeed;
        float gap = look.gap;
        if (!car.clearing.empty()) {
            // Yield at the crossing itself, not at an arbitrary point farther
            // back: stopping there can obstruct the other vehicle's exit.
            float start = -car.s;
            for (std::size_t k = car.at; k < car.path.size() && start < std::min(gap, kLookAhead); ++k) {
                const auto& segmentAhead = network_.segments()[car.path[k]];
                for (float d = std::max(0.0f, start); d <= std::min(start + segmentAhead.length, std::min(gap, kLookAhead)); d += 0.75f) {
                    const Vec3 point = network_.position(car.path[k], d - start);
                    for (const auto laneIndex : car.clearing) {
                        const auto& lane = network_.lanes()[laneIndex];
                        for (std::uint32_t j = lane.firstSegment; j < lane.firstSegment + lane.segmentCount; ++j) {
                            for (float at = 0;; at += 0.75f) {
                                const auto& other = network_.segments()[j];
                                // Vehicles sharing the lane in the same
                                // direction follow each other's bodies. They
                                // must not wait for that entire lane to empty.
                                if (dot(network_.direction(car.path[k], d - start), network_.direction(j, std::min(at, other.length))) > 0.5f) {
                                    if (at >= other.length) break;
                                    continue;
                                }
                                const Vec3 delta = point - network_.position(j, std::min(at, other.length));
                                if (std::abs(delta.y) < 2.5f && delta.x * delta.x + delta.z * delta.z < 4) {
                                    gap = std::min(gap, d);
                                    leaderSpeed = 0;
                                    break;
                                }
                                if (at >= other.length) break;
                            }
                        }
                    }
                }
                start += segmentAhead.length;
            }
        }
        if (car.emergency) {
            car.passingCooldown -= seconds;
            float laneSpeed = 0;
            const float full = segment.speedLimit * model.speed, laneGap = gapAhead(car, laneSpeed);
            if (car.asideTo == 0 && car.passingCooldown <= 0 && laneGap < 35 && laneSpeed < full * 0.75f) {
                car.passingCooldown = 1.5f;
                tryPass(car, laneGap);
                gap = clearAhead(car, leaderSpeed);
                // Its way may have changed: look again.
                look.crossing = car.at;
                look.start = -car.s;
                look.brake = false;
                look.atCrossing = lookAhead(car, look.crossing, look.start, look.brake);
            }
        }
        if (car.emergency && segment.way == RoadNetwork::Road) {
            float laneSpeed = 0;
            const float before = car.asideTo, laneGap = gapAhead(car, laneSpeed);
            steer(car, laneGap, laneSpeed, segment.speedLimit * model.speed);
            if (car.asideTo != before) gap = clearAhead(car, leaderSpeed);
        }
        if (!tramCrossings_.empty() && segment.way == RoadNetwork::Road) {
            const float crossing = tramCrossingGap(car, gap);
            if (crossing < gap) {
                gap = crossing;
                leaderSpeed = 0;
            }
        }
        float limit = gap - 0.3f; // furthest allowed move this step
        if (gap < kFar) acceleration = std::min(acceleration, follow(gap, leaderSpeed));

        // A turn onto the other track, at a platform or at a buffer stop: the
        // train stops at its end and changes cab, the units staying where
        // they are, instead of folding round a half turn 3 m wide.
        if (car.planned < car.route.size() && network_.trackTurn(car.path.back(), car.route[car.planned])) {
            const float left = std::max(0.0f, distanceTo(car, car.path.size() - 1) + network_.segments()[car.path.back()].length);
            // Claim the return track while braking for the final segment.
            // Leave room for turning road traffic until the new cab fits.
            const float approach = 8 + car.speed * car.speed / (2 * kBraking);
            const bool busy = segment.way == RoadNetwork::Tram && left < approach &&
                              (gap > left || left < 0.25f) && crossOverBusy(car);
            if (busy) {
                acceleration = std::min(acceleration, follow(left, 0));
                limit = std::min(limit, left - 0.2f);
            } else if (left < 0.25f) {
                car.speed = 0;
                if (!reverseTrain(car, car.route.back(), car.halt) && !crossOver(car)) {
                    auto route = network_.route(car.path.back(), car.route.back(), 0, nullptr, false, false);
                    if (route.empty()) route = network_.route(car.path.back(), car.route.back(), 0, nullptr, false);
                    if (route.size() > 1 && !network_.trackTurn(route[0], route[1])) {
                        car.route = std::move(route);
                        car.planned = 1;
                    } else {
                        car.throughTurn = true; // no other way: round the turn, as before
                    }
                    plan(car);
                }
                positions_[index] = network_.position(car.path[car.at], car.s); // the front is at its other end now
                continue;
            }
            acceleration = std::min(acceleration, follow(left + kStandingGap, 0));
            limit = std::min(limit, left);
        }

        if (car.service && car.planned == car.route.size()) {
            const float left = std::max(0.0f, distanceTo(car, car.path.size() - 1) + car.halt);
            acceleration = std::min(acceleration, follow(left + kStandingGap, 0));
            limit = std::min(limit, left);
            if (left < 0.25f) {
                car.halted = true;
                car.yielding = false;
                car.speed = 0;
                halts_.push_back(car.id);
                continue;
            }
        }

        std::size_t i = look.crossing;
        float start = look.start;
        bool brake = look.brake, atCrossing = look.atCrossing;
        bool crossingBlocked = false;
        while (atCrossing) {
            const auto& s = network_.segments()[car.path[i]];
            const float braking = car.speed * car.speed / (2 * kBraking) + car.speed * 0.6f + 4;
            if (start > braking) break; // decide later
            if (segment.way == RoadNetwork::Tram && network_.lanes()[s.lane].crossingCount && start > 8) {
                // Approach the crossing under control before reserving it.
                // A tram braking far away must not stop vehicles that can
                // still clear the junction before it gets there.
                acceleration = std::min(acceleration, follow(start, 0));
                break;
            }
            const Reservation result = reserve(car, i);
            if (result != Reservation::Granted) {
                // The lane is taken: straight on all the same, but not into a train.
                if (car.reckless && !(levelLane(s.lane) && levelLanes_[s.lane] == 2)) break;
                acceleration = std::min(acceleration, follow(std::max(0.05f, start), 0));
                limit = std::min(limit, start - 0.2f);
                crossingBlocked = true;
                // Cars that came later must let this one through, unless
                // it could not use the crossing anyway.
                Claim& c = claims_[s.lane];
                const float since = time_ - car.waiting - headStart(car);
                if (result == Reservation::Busy && (headStart(car) > 0 || car.waiting > 3))
                    if (c.car == car.id || time_ - c.seen > 0.3f || since < c.since) c = {car.id, since, time_};
                break;
            }
            start += s.length;
            ++i;
            atCrossing = lookAhead(car, i, start, brake);
        }
        if (brake) acceleration = std::min(acceleration, -kBraking);

        car.yielding = crossingBlocked;
        const float before = car.speed;
        car.speed = std::max(0.0f, car.speed + std::max(acceleration, -20.0f) * seconds);
        const float move = std::clamp(car.speed * seconds, 0.0f, std::max(0.0f, limit));
        if (move < car.speed * seconds) car.speed = move / seconds;
        if (seconds > 0) car.load += std::clamp((car.speed - before) / seconds - car.load, -4 * seconds, 4 * seconds);
        car.s += move;
        car.waiting = car.speed < 0.3f ? car.waiting + seconds : 0;
        if (!car.emergency && !letsPass) car.asideTo = 0;
        if (car.aside != car.asideTo || car.asideRear != car.aside) {
            // A siren as it drives; the others also creep aside in a queue.
            const float most = car.emergency ? move * 0.25f : std::max(move * 0.25f, seconds * 0.7f);
            car.aside += std::clamp(car.asideTo - car.aside, -most, most);
            car.asideRear += std::clamp(car.aside - car.asideRear, -most, most) * 0.8f;
            if (std::abs(car.asideRear - car.aside) < 0.005f) car.asideRear = car.aside;
        }

        while (car.s > network_.segments()[car.path[car.at]].length && car.at + 1 < car.path.size()) car.s -= network_.segments()[car.path[car.at++]].length;

        // Forget what the rear has left.
        float behind = car.s;
        std::size_t keep = car.at;
        while (keep > 0 && behind < lengths_[car.model] + 1) behind += network_.segments()[car.path[--keep]].length;
        if (keep > 0) {
            car.path.erase(car.path.begin(), car.path.begin() + static_cast<std::ptrdiff_t>(keep));
            car.at -= keep;
            release(car, false);
        }
        plan(car);
        if (car.reckless) hits.push_back(static_cast<std::uint32_t>(index));

        // A stopped vehicle can also block a lane between intersections.
        // Let ordinary drivers look for a way around persistent queues.
        const bool blockedByTraffic = gap <= kStandingGap + 0.3f &&
            ((!car.service && segment.way == RoadNetwork::Road && car.waiting > kPatience) ||
             (segment.way == RoadNetwork::Water && car.waiting > 10));
        if ((crossingBlocked || blockedByTraffic) && car.waiting > 10 && random_.unit() < seconds * 0.2f) {
            // Look for another way from the first place not reserved yet.
            std::size_t last = car.at;
            while (last + 1 < car.path.size() && (network_.segments()[car.path[last + 1]].lane == network_.segments()[car.path[last]].lane ||
                                                  std::find(car.held.begin(), car.held.end(), network_.segments()[car.path[last + 1]].lane) != car.held.end())) {
                if (blockedByTraffic && car.held.empty() && network_.segments()[car.path[last]].nextCount > 1) break;
                ++last;
            }
            // Looked for beside the simulation, taken at the end of the step.
            detours_.push_back({car.id, last});
            detourWays_.asked.push_back({car.path[last], car.route.back(), random_.next()});
        }
    }
    // Where the reckless ones are now: into whom?
    for (const std::uint32_t k : hits) {
        if (cars_[k].crashed) continue;
        const auto others = contacts(cars_[k]);
        if (others.empty()) continue;
        Crash c{cars_[k].id, 0, {cars_[k].id}};
        const auto velocity = [&](const Car& v) { return network_.direction(v.path[v.at], v.s) * v.speed; };
        for (const std::uint32_t other : others) c.speed = std::max(c.speed, length(velocity(cars_[k]) - velocity(cars_[other])));
        crash(cars_[k]);
        for (const std::uint32_t other : others) {
            crash(cars_[other]);
            c.wrecks.push_back(cars_[other].id);
        }
        crashes_.push_back(std::move(c));
    }
    if (drivers && accidentRandom_.unit() < static_cast<float>(drivers) * seconds * kRecklessChance) setReckless(chosen);
    askWays(detourWays_);
    for (std::size_t i = 0; i < cars_.size();) {
        Car& car = cars_[i];
        const bool there = car.at + 1 == car.path.size() && car.planned == car.route.size() && car.s >= network_.segments()[car.path[car.at]].length - 1;
        if (car.crashed) {
            // Its line takes a line's vehicle away; the others are left here.
            const bool line = car.service && !car.emergencyService;
            if (line || car.kept || car.waiting < (car.service ? kLineWreckSeconds : kWreckSeconds)) {
                ++i;
                continue;
            }
        } else if (car.service || (!there && car.waiting < giveUp_ && car.age < longestTrip_)) {
            ++i;
            continue;
        }
        if (!car.service) arrivals_.push_back(car.driver);
        release(car, true);
        if (i + 1 < cars_.size()) car = std::move(cars_.back());
        cars_.pop_back();
    }
    std::erase_if(tramCrossings_, [seconds](auto& zone) { return (zone.remaining -= seconds) <= 0; });
    index();
    if (!reservationsReady) reserveWater();
}

Vec3 Traffic::pointBehind(const Car& car, float back) const {
    float s = car.s - back;
    std::size_t i = car.at;
    while (s < 0 && i > 0) s += network_.segments()[car.path[--i]].length;
    if (s >= 0) return network_.position(car.path[i], s);
    return network_.position(car.path[i], 0) + network_.direction(car.path[i], 0) * s;
}

void Traffic::appendAgents(const Car& car, std::vector<Agent>& out) const {
    float bumper = 0;
    const auto& units = models_[car.model].units;
    for (std::size_t i = 0; i < units.size(); ++i) {
        const Unit& u = units[car.reversed ? units.size() - 1 - i : i];
        const bool backwards = car.reversed != u.turned;
        const float leading = backwards ? u.rear : u.front;
        const float trailing = backwards ? u.front : u.rear;
        // The unit hangs between the two points of its script that follow the
        // lane (FUN_10106ea0), its bogies; without them, half way to the bumpers.
        const bool anchored = u.frontAnchor >= 0.11f || u.rearAnchor >= 0.11f;
        const float leadAnchor = anchored ? (backwards ? u.rearAnchor : u.frontAnchor) : leading * 0.5f;
        const float trailAnchor = anchored ? (backwards ? u.frontAnchor : u.rearAnchor) : trailing * 0.5f;
        Vec3 front = pointBehind(car, bumper + leading - leadAnchor), rear = pointBehind(car, bumper + leading + trailAnchor);
        if (car.aside != 0 || car.asideRear != 0) {
            const Vec3 along = normalize(front - rear), right{-along.z, 0, along.x};
            front = front + right * (i == 0 ? car.aside : car.asideRear);
            rear = rear + right * car.asideRear;
        }
        const Vec3 d = normalize(front - rear);
        Agent a;
        a.kind = u.kind;
        a.position = rear + (front - rear) * (trailAnchor / std::max(0.1f, leadAnchor + trailAnchor));
        const Vec3 facing = backwards ? d * -1.0f : d;
        a.yaw = std::atan2(-facing.x, -facing.z);
        a.pitch = std::asin(std::clamp(facing.y, -1.0f, 1.0f));
        a.tint = car.tint;
        // The active driving cab changes, while the physical wagon orientation does not.
        a.lights = static_cast<std::uint8_t>(4 | (i == 0 ? (car.reversed ? 2 : 1) : 0) |
                                            (i + 1 == units.size() ? (car.reversed ? 1 : 2) : 0));
        if (car.emergencyService) a.lights |= 16;
        if (car.emergency) a.lights |= 8;
        a.front = u.front;
        a.rear = u.rear;
        a.backwards = backwards;
        a.position = a.position + car.slide * (i == 0 ? 1.0f : 0.5f); // a wreck; its trailers by half
        out.push_back(a);
        bumper += leading + trailing;
    }
}

Traffic::Stats Traffic::stats() const {
    Stats s;
    s.cars = cars_.size();
    for (const Car& c : cars_) {
        s.standing += c.speed < 0.3f;
        s.stuck += c.waiting > 30;
        s.meanSpeed += c.speed;
    }
    if (s.cars) s.meanSpeed /= static_cast<float>(s.cars);
    return s;
}

} // namespace ocim
