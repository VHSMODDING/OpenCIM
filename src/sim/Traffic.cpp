// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Traffic.h"

#include <algorithm>

namespace ocim {
namespace {

constexpr float kLookAhead = 80;     // metres
constexpr float kStandingGap = 1.8f; // metres between bumpers
constexpr float kBraking = 8;        // m/s^2
constexpr float kPatience = 20;      // seconds at an intersection
constexpr float kHeadway = 0.6f;     // seconds behind the next car
constexpr float kFar = 1e6f;
constexpr float kSpatialCell = 20;
int spatialCell(float coordinate, float origin, int size) {
    return std::clamp(static_cast<int>(std::floor((coordinate - origin) / kSpatialCell)), 0, size - 1);
}

} // namespace

Traffic::Traffic(const RoadNetwork& network, std::vector<Model> models, std::uint64_t seed)
    : network_(network), models_(std::move(models)), onSegment_(network.segments().size()), holders_(network.lanes().size()),
      queues_(network.lanes().size()), claims_(network.lanes().size()), random_(seed) {
    for (const Model& m : models_) {
        lengths_.push_back(m.length());
        longest_ = std::max(longest_, lengths_.back());
    }
    configureSpace();
}

void Traffic::grow() {
    onSegment_.resize(network_.segments().size());
    holders_.resize(network_.lanes().size());
    queues_.resize(network_.lanes().size());
    claims_.resize(network_.lanes().size());
    configureSpace();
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
    index();
}

void Traffic::addSpatial(std::uint32_t car, Vec3 point) {
    const int x = spatialCell(point.x, spatialX_, spatialWidth_), z = spatialCell(point.z, spatialZ_, spatialDepth_);
    const auto cell = static_cast<std::uint32_t>(z * spatialWidth_ + x);
    if (spatial_[cell].empty()) spatialUsed_.push_back(cell);
    spatial_[cell].push_back(car);
}

bool Traffic::nearby(Vec3 point, float radius, const std::function<bool(std::uint32_t)>& test) const {
    const int x0 = spatialCell(point.x - radius, spatialX_, spatialWidth_), x1 = spatialCell(point.x + radius, spatialX_, spatialWidth_);
    const int z0 = spatialCell(point.z - radius, spatialZ_, spatialDepth_), z1 = spatialCell(point.z + radius, spatialZ_, spatialDepth_);
    for (int z = z0; z <= z1; ++z) for (int x = x0; x <= x1; ++x)
        for (const auto car : spatial_[static_cast<std::size_t>(z) * spatialWidth_ + x])
            if (test(car)) return true;
    return false;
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
    const std::uint32_t from = route.front();
    if (model >= models_.size() || network_.lanes()[network_.segments()[from].lane].intersection) return false;
    Car car;
    car.driver = driver;
    car.model = model;
    car.id = nextId_;
    car.tint = tint;
    car.s = network_.segments()[from].length;
    const Vec3 spot = network_.position(from, car.s);
    if (nearby(spot, std::max(lengths_[model], longest_) + 4, [&](std::uint32_t i) {
        const Car& other = cars_[i];
        const Vec3 d = positions_[i] - spot;
        const float room = std::max(lengths_[model], lengths_[other.model]) + 4;
        return d.x * d.x + d.z * d.z < room * room && std::abs(d.y) < 3;
    })) return false;
    car.route = std::move(route);
    ++nextId_;
    plan(car);
    onSegment_[from].push_back(static_cast<std::uint32_t>(cars_.size()));
    used_.push_back(from);
    cars_.push_back(std::move(car));
    positions_.push_back(spot);
    addSpatial(static_cast<std::uint32_t>(cars_.size() - 1), spot);
    return true;
}

std::uint16_t Traffic::addModel(Model model) {
    lengths_.push_back(model.length());
    longest_ = std::max(longest_, lengths_.back());
    models_.push_back(std::move(model));
    return static_cast<std::uint16_t>(models_.size() - 1);
}

std::uint32_t Traffic::launch(std::uint16_t model, std::uint32_t segment, float halt, Vec3 tint, bool emergency) {
    const Vec3 front = network_.position(segment, halt), way = network_.direction(segment, halt);
    for (const Car& other : cars_) {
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
    if (s.way == RoadNetwork::Metro) {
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
    cars_.push_back(std::move(car));
    index();
    return cars_.back().id;
}

bool Traffic::proceed(std::uint32_t id, std::uint32_t segment, float halt, std::uint32_t alternative, float alternativeHalt) {
    const auto car = std::find_if(cars_.begin(), cars_.end(), [&](const Car& c) { return c.id == id; });
    if (car == cars_.end() || !car->halted) return false;
    const auto findRoute = [&](bool allowStationTurns, bool allowBufferTurns, float& selectedHalt) {
        selectedHalt = halt;
        std::vector<std::uint32_t> route = car->emergency ? way(car->path.back(), segment)
            : network_.route(car->path.back(), segment, 0, nullptr, allowStationTurns, allowBufferTurns);
        if (alternative != kNone) {
            const auto length = [&](const std::vector<std::uint32_t>& r) {
                float sum = 0;
                for (const std::uint32_t s : r) sum += network_.segments()[s].length;
                return r.size() < 2 ? 1e30f : sum;
            };
            auto other = network_.route(car->path.back(), alternative, 0, nullptr, allowStationTurns, allowBufferTurns);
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
    car->route = std::move(route);
    car->planned = 1;
    car->halt = selectedHalt;
    car->halted = false;
    plan(*car);
    return true;
}

void Traffic::stall(std::uint32_t id, float seconds) {
    for (Car& c : cars_)
        if (c.id == id) c.stalled = std::max(c.stalled, seconds);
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
        (route.size() > 1 && network_.stationTurn(route[0], route[1]))) return false;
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
    plan(car);
    return true;
}

void Traffic::plan(Car& car) {
    float ahead = 0;
    for (std::size_t i = car.at; i < car.path.size(); ++i) ahead += network_.segments()[car.path[i]].length;
    while (ahead < kLookAhead + 30 && car.planned < car.route.size()) {
        if (!car.path.empty() && network_.stationTurn(car.path.back(), car.route[car.planned])) break;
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

void Traffic::index() {
    for (const auto cell : spatialUsed_) spatial_[cell].clear();
    spatialUsed_.clear();
    positions_.resize(cars_.size());
    for (const std::uint32_t s : used_) {
        onSegment_[s].clear();
        queues_[network_.segments()[s].lane] = 0;
    }
    used_.clear();
    for (std::uint32_t i = 0; i < cars_.size(); ++i) {
        const std::uint32_t s = cars_[i].path[cars_[i].at];
        onSegment_[s].push_back(i);
        used_.push_back(s);
        queues_[network_.segments()[s].lane] += cars_[i].waiting > 2;
        positions_[i] = network_.position(s, cars_[i].s);
        addSpatial(i, positions_[i]);
    }
}

float Traffic::distanceTo(const Car& car, std::size_t pathIndex) const {
    float d = -car.s;
    for (std::size_t i = car.at; i < pathIndex; ++i) d += network_.segments()[car.path[i]].length;
    return d;
}

float Traffic::gapAhead(const Car& car, float& leaderSpeed) const {
    float best = kFar;
    float start = -car.s; // distance from the front bumper to the segment's start
    for (std::size_t i = car.at; i < car.path.size() && start < kLookAhead + longest_; ++i) {
        const auto& segment = network_.segments()[car.path[i]];
        const auto consider = [&](std::uint32_t where, bool sameWay) {
            for (const std::uint32_t k : onSegment_[where]) {
                const Car& other = cars_[k];
                if (other.id == car.id) continue;
                const float ahead = start + other.s;
                if (ahead < 0 || (ahead == 0 && other.id > car.id)) continue;
                const float rear = ahead - lengths_[other.model];
                // On another branch only a car that still blocks the fork matters.
                if (!sameWay && rear > start + 1.5f) continue;
                if (rear < best) {
                    best = rear;
                    leaderSpeed = other.speed;
                }
            }
        };
        consider(car.path[i], true);
        if (const auto opposite = network_.opposite(car.path[i]); opposite != RoadNetwork::kNone) {
            // The two directed paths of a platform describe the same rails.
            // A train coming against us occupies them just as a leader does.
            for (const std::uint32_t k : onSegment_[opposite]) {
                const Car& other = cars_[k];
                if (other.id == car.id) continue;
                const float ahead = start + segment.length - other.s;
                if (ahead + lengths_[other.model] < 0 || ahead >= best) continue;
                best = std::max(0.0f, ahead);
                leaderSpeed = -other.speed;
            }
        }
        if (i > car.at) {
            const auto& before = network_.segments()[car.path[i - 1]];
            for (std::uint32_t n = 0; before.nextCount > 1 && n < before.nextCount; ++n)
                if (network_.next(before, n) != car.path[i]) consider(network_.next(before, n), false);
            // Where lanes merge, whoever is closer goes first.
            for (std::uint32_t n = 0; segment.previousCount > 1 && n < segment.previousCount; ++n) {
                const std::uint32_t from = network_.previous(segment, n);
                if (from == car.path[i - 1]) continue;
                for (const std::uint32_t k : onSegment_[from]) {
                    const Car& other = cars_[k];
                    if (other.id == car.id || other.yielding || other.at + 1 >= other.path.size() || other.path[other.at + 1] != car.path[i]) continue;
                    const float left = network_.segments()[from].length - other.s;
                    if (left > start || (left == start && other.id > car.id)) continue;
                    if (const float rear = start - left - lengths_[other.model]; rear < best) {
                        best = rear;
                        leaderSpeed = other.speed;
                    }
                }
            }
        }
        start += segment.length;
    }
    return best;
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
        if (lane.conflictCount && std::find(car.held.begin(), car.held.end(), laneIndex) == car.held.end() &&
            std::find(wanted.begin(), wanted.end(), laneIndex) == wanted.end())
            wanted.push_back(laneIndex);
    }
    // Nobody waits for ever: the original has cars slip through each other
    // rather than queues that never move.
    const bool patient = car.emergency || car.waiting < kPatience;
    const float since = time_ - car.waiting - (car.emergency ? 2 * kPatience : 0);
    for (const std::uint32_t laneIndex : wanted) {
        if (!patient) break;
        const auto& lane = network_.lanes()[laneIndex];
        for (std::uint32_t i = 0; i < lane.conflictCount; ++i) {
            const std::uint32_t other = network_.conflict(lane, i);
            const bool own = std::find(car.held.begin(), car.held.end(), other) != car.held.end();
            if (holders_[other] > (own ? 1 : 0)) return Reservation::Busy;
            const Claim& c = claims_[other];
            if (c.car != car.id && time_ - c.seen < 0.3f && c.since < since) return Reservation::Busy;
        }
    }
    if (crossing) {
        float leaderSpeed = 0;
        const float gap = gapAhead(car, leaderSpeed);
        // Neither from behind another car, nor into a queue.
        if (gap < distanceTo(car, entry) || (gap < exit + needed && leaderSpeed < 2)) return Reservation::NoRoom;
    }
    for (const std::uint32_t laneIndex : wanted) {
        ++holders_[laneIndex];
        car.held.push_back(laneIndex);
    }
    return Reservation::Granted;
}

void Traffic::release(Car& car, bool all) {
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

void Traffic::step(float seconds) {
    time_ += seconds;
    for (Car& car : cars_) {
        car.age += seconds;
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
        const float prioritySpeed = car.emergency && !currentLane.intersection && !currentLane.laneChange ? 1.35f : 1.0f;
        const float wanted = segment.speedLimit * model.speed * prioritySpeed;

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
        float leaderSpeed = 0;
        float gap = gapAhead(car, leaderSpeed);
        if (car.emergency) {
            car.passingCooldown -= seconds;
            if (car.passingCooldown <= 0 && gap < 35 && leaderSpeed < wanted * 0.75f) {
                car.passingCooldown = 1.5f;
                tryPass(car, gap);
                gap = gapAhead(car, leaderSpeed);
            }
        }
        float limit = gap - 0.3f; // furthest allowed move this step
        if (gap < kFar) acceleration = std::min(acceleration, follow(gap, leaderSpeed));

        if (car.planned < car.route.size() && network_.stationTurn(car.path.back(), car.route[car.planned])) {
            const float left = std::max(0.0f, distanceTo(car, car.path.size() - 1) + network_.segments()[car.path.back()].length);
            if (left < 0.25f) {
                car.speed = 0;
                if (!reverseTrain(car, car.route.back(), car.halt)) {
                    auto route = network_.route(car.path.back(), car.route.back(), 0, nullptr, false, false);
                    if (route.empty()) route = network_.route(car.path.back(), car.route.back(), 0, nullptr, false);
                    if (!route.empty()) {
                        car.route = std::move(route);
                        car.planned = 1;
                        plan(car);
                    }
                }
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

        float start = -car.s;
        bool crossingBlocked = false;
        for (std::size_t i = car.at; i < car.path.size() && start < kLookAhead; ++i) {
            const auto& s = network_.segments()[car.path[i]];
            if (i > car.at) {
                // Slow down in time for lower limits.
                const float d = std::max(0.0f, start);
                const auto& lane = network_.lanes()[s.lane];
                const float speedLimit = s.speedLimit * (car.emergency && !lane.intersection && !lane.laneChange ? 1.35f : 1.0f);
                if (car.speed * car.speed > speedLimit * speedLimit + 2 * kBraking * 0.7f * d) acceleration = std::min(acceleration, -kBraking);
                const bool enters = s.lane != network_.segments()[car.path[i - 1]].lane;
                if (enters && network_.lanes()[s.lane].conflictCount && std::find(car.held.begin(), car.held.end(), s.lane) == car.held.end()) {
                    const float braking = car.speed * car.speed / (2 * kBraking) + car.speed * 0.6f + 4;
                    if (start > braking) break; // decide later
                    const Reservation result = reserve(car, i);
                    if (result != Reservation::Granted) {
                        acceleration = std::min(acceleration, follow(std::max(0.05f, start), 0));
                        limit = std::min(limit, start - 0.2f);
                        crossingBlocked = true;
                        // Cars that came later must let this one through, unless
                        // it could not use the crossing anyway.
                        Claim& c = claims_[s.lane];
                        const float since = time_ - car.waiting - (car.emergency ? 2 * kPatience : 0);
                        if (result == Reservation::Busy && (car.emergency || car.waiting > 3))
                            if (c.car == car.id || time_ - c.seen > 0.3f || since < c.since) c = {car.id, since, time_};
                        break;
                    }
                }
            }
            start += s.length;
        }

        car.yielding = crossingBlocked;
        car.speed = std::max(0.0f, car.speed + std::max(acceleration, -20.0f) * seconds);
        const float move = std::clamp(car.speed * seconds, 0.0f, std::max(0.0f, limit));
        if (move < car.speed * seconds) car.speed = move / seconds;
        car.s += move;
        car.waiting = car.speed < 0.3f ? car.waiting + seconds : 0;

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

        if (crossingBlocked && car.waiting > 10 && random_.unit() < seconds * 0.2f) {
            // Look for another way from the first place not reserved yet.
            std::size_t last = car.at;
            while (last + 1 < car.path.size() && (network_.segments()[car.path[last + 1]].lane == network_.segments()[car.path[last]].lane ||
                                                  std::find(car.held.begin(), car.held.end(), network_.segments()[car.path[last + 1]].lane) != car.held.end()))
                ++last;
            std::vector<std::uint32_t> other = network_.route(car.path[last], car.route.back(), random_.next(), &queues_);
            if (!other.empty()) {
                car.path.resize(last + 1);
                car.route = std::move(other);
                car.planned = 1;
                plan(car);
            }
        }
    }
    for (std::size_t i = 0; i < cars_.size();) {
        Car& car = cars_[i];
        const bool there = car.at + 1 == car.path.size() && car.planned == car.route.size() && car.s >= network_.segments()[car.path[car.at]].length - 1;
        if (car.service || (!there && car.waiting < giveUp_ && car.age < longestTrip_)) {
            ++i;
            continue;
        }
        arrivals_.push_back(car.driver);
        release(car, true);
        if (i + 1 < cars_.size()) car = std::move(cars_.back());
        cars_.pop_back();
    }
    index();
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
        const float leading = car.reversed ? u.rear : u.front;
        const float trailing = car.reversed ? u.front : u.rear;
        // The axles sit about half way between the origin and the bumpers.
        const Vec3 front = pointBehind(car, bumper + leading * 0.5f), rear = pointBehind(car, bumper + leading + trailing * 0.5f);
        const Vec3 d = normalize(front - rear);
        Agent a;
        a.kind = u.kind;
        a.position = rear + (front - rear) * (trailing / std::max(0.1f, leading + trailing));
        const Vec3 facing = car.reversed ? d * -1.0f : d;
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
