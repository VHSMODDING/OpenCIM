// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/WorldVehicles.h"

#include "core/Log.h"
#include "core/Text.h"
#include "formats/ObjectMesh.h"
#include "game/ObjectCatalog.h"
#include "vfs/Vfs.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace ocim {
namespace {

using Lanes = std::vector<RoadNetwork::TileLane>;

std::uint16_t laneFlags(const RoadNetwork::TileLane& lane) {
    std::uint16_t f = 0;
    for (const std::uint16_t x : lane.flags) f |= x;
    return f;
}

} // namespace

float WorldVehicles::Vehicle::length() const {
    float l = 0;
    for (const Unit& u : units) l += u.front + u.rear;
    return l;
}

WorldVehicles::WorldVehicles(const Vfs& vfs, const City& city, std::uint64_t seed) : cell_(city.map.cellSize), random_(seed) {
    // The paths of the pieces, as FUN_100ebb20 sorts them by their kind: main
    // line track (GRID_PATH_TRAIN_TRACK, every lane of a GRID_ITEM_DOUBLE_TRACK
    // piece) at 10 cells/s, runways at 6 cells/s where GRID_PATH_IGNORE_TRAFFIC
    // is set and 3 elsewhere (the taxiways).
    std::unordered_map<const ObjectDef*, std::array<Lanes, 3>> tiles;
    for (const Placement& p : city.placements) {
        if (!p.def || p.def->generatedDiagonal) continue;
        auto [it, added] = tiles.try_emplace(p.def);
        if (added) {
            Lanes lanes;
            try {
                const std::string script = stripExtension(p.def->meshPath) + ".script";
                const std::string text = vfs.exists(script) ? stripComments(vfs.readText(script)) : "";
                const bool rail = p.def->type == "GRID_ITEM_DOUBLE_TRACK";
                if (!rail && text.find("GRID_PATH_TRAIN_TRACK") == std::string::npos && text.find("GRID_PATH_RUNWAY") == std::string::npos) continue;
                lanes = RoadNetwork::tileLanes(ObjectMesh::parse(vfs.read(p.def->meshPath)).nodes, text);
                for (RoadNetwork::TileLane& lane : lanes) {
                    // The ends of a line are this network's own business.
                    lane.turnIn = lane.turnOut = false;
                    lane.conflicts.clear();
                    const std::uint16_t f = laneFlags(lane);
                    if (rail || (f & RoadNetwork::kPathTrain)) it->second[0].push_back(lane);
                    else if (f & RoadNetwork::kPathRunway) it->second[f & RoadNetwork::kPathFast ? 1 : 2].push_back(lane);
                }
            } catch (const std::exception& e) {
                log::warning("world vehicles, lanes of " + p.def->name + ": " + e.what());
            }
        }
        const auto& groups = it->second;
        if (!groups[0].empty()) network_.addTile(groups[0], p.position, p.yaw, 10.0f * cell_, RoadNetwork::Rail);
        if (!groups[1].empty()) network_.addTile(groups[1], p.position, p.yaw, 6.0f * cell_, RoadNetwork::Runway);
        if (!groups[2].empty()) network_.addTile(groups[2], p.position, p.yaw, 3.0f * cell_, RoadNetwork::Runway);
    }
    network_.addWater(city.map);
    network_.connect();
    findLists();
    // FUN_1010ce70: the nodes of other ways at the waterway's nodes, unless
    // they are tunnels, block a tall ship when they lie between -8.5 and
    // 10.5 m: the bridges it would not pass under.
    width_ = city.map.width;
    for (const Placement& p : city.placements) {
        if (!p.def || p.def->tunnel || p.position.y <= -8.5f || p.position.y >= 10.5f) continue;
        const std::string& t = p.def->type;
        const bool way = p.def->bridge || t.find("ROAD") != std::string::npos || t.find("TRACK") != std::string::npos ||
                         t.find("ALLEY") != std::string::npos || t.find("RAIL") != std::string::npos || t.find("METRO") != std::string::npos;
        if (!way) continue;
        const bool swap = static_cast<int>(std::lround(p.yaw / (kPi / 2))) & 1;
        const int w = swap ? p.def->length : p.def->width, l = swap ? p.def->width : p.def->length;
        const int x0 = static_cast<int>(std::lround(p.position.x / cell_ - static_cast<float>(w) / 2));
        const int z0 = static_cast<int>(std::lround(p.position.z / cell_ - static_cast<float>(l) / 2));
        for (int z = std::max(0, z0); z < std::min<int>(z0 + l, static_cast<int>(city.map.depth)); ++z)
            for (int x = std::max(0, x0); x < std::min<int>(x0 + w, static_cast<int>(city.map.width)); ++x)
                if (city.map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).water())
                    lowCells_.insert(static_cast<std::uint32_t>(z) * width_ + static_cast<std::uint32_t>(x));
    }
}

WorldVehicles::WorldVehicles(RoadNetwork network, float cellSize, std::uint64_t seed) : network_(std::move(network)), cell_(cellSize), random_(seed) {
    findLists();
}

void WorldVehicles::findLists() {
    // FUN_100e4dd0: a node goes into the lists by its flags. On the main line,
    // passenger trains start and end anywhere but in a siding (GRID_PATH_PARK),
    // cargo trains anywhere but at a platform (GRID_PATH_STOP). On the runways,
    // planes land from a runway's start to a gate and take off from a gate to a
    // runway's end.
    using RN = RoadNetwork;
    lists_ = {};
    const auto& segments = network_.segments();
    for (std::uint32_t i = 0; i < segments.size(); ++i) {
        const RN::Segment& s = segments[i];
        if (network_.lanes()[s.lane].removed) continue;
        const bool start = s.flags & RN::kPathStart, end = s.endFlags & RN::kPathEnd;
        if (s.way == RN::Rail) {
            if (start && !(s.flags & RN::kPathPark)) lists_.passengerStarts.push_back(i);
            if (start && !(s.flags & RN::kPathStop)) lists_.cargoStarts.push_back(i);
            if (end && !(s.endFlags & RN::kPathPark)) lists_.passengerEnds.push_back(i);
            if (end && !(s.endFlags & RN::kPathStop)) lists_.cargoEnds.push_back(i);
        } else if (s.way == RN::Water) {
            if (start) lists_.boatStarts.push_back(i);
            if (end) lists_.boatEnds.push_back(i);
        } else if (s.way == RN::Runway) {
            if (start) (s.flags & RN::kPathStop ? lists_.gateStarts : lists_.runwayStarts).push_back(i);
            if (end) (s.endFlags & RN::kPathStop ? lists_.gateEnds : lists_.runwayEnds).push_back(i);
        }
    }
}

std::size_t WorldVehicles::count(Kind kind) const {
    std::size_t n = 0;
    for (const Vehicle& v : vehicles_) n += v.kind == kind || (kind == Kind::PassengerTrain && v.kind == Kind::CargoTrain);
    return n;
}

void WorldVehicles::prepare(Vehicle& v) const {
    v.starts.clear();
    v.total = 0;
    for (const std::uint32_t seg : v.route) {
        v.starts.push_back(v.total);
        v.total += network_.segments()[seg].length;
    }
}

bool WorldVehicles::held(const std::vector<std::uint32_t>& route) const {
    // FUN_100e14b0: a vehicle holds the nodes of its way; a new one is not
    // brought while any of its own is held. Nodes, not lanes: the track a
    // train takes out of a terminus is the one another comes in by.
    const auto node = [](Vec3 p) {
        const auto q = [](float c) { return static_cast<std::uint64_t>(static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(c * 2)))) & 0x1fffff; };
        return q(p.x) << 42 | q(p.y) << 21 | q(p.z);
    };
    std::unordered_set<std::uint64_t> taken;
    for (const Vehicle& v : vehicles_) {
        const float rear = v.s - v.length();
        for (std::size_t k = 0; k < v.route.size(); ++k)
            if (v.starts[k] + network_.segments()[v.route[k]].length >= rear) {
                taken.insert(node(network_.segments()[v.route[k]].from));
                taken.insert(node(network_.segments()[v.route[k]].to));
            }
    }
    return std::any_of(route.begin(), route.end(), [&](std::uint32_t s) {
        return taken.contains(node(network_.segments()[s].from)) || taken.contains(node(network_.segments()[s].to));
    });
}

bool WorldVehicles::spawnTrain() {
    // FUN_1010ae20: a coin for the kind, a start and an end of its lists.
    const bool passenger = (random_.next() & 1) == 0;
    const Kind kind = passenger ? Kind::PassengerTrain : Kind::CargoTrain;
    const auto& starts = passenger ? lists_.passengerStarts : lists_.cargoStarts;
    const auto& ends = passenger ? lists_.passengerEnds : lists_.cargoEnds;
    const auto& choices = compositions(kind);
    if (starts.empty() || ends.empty() || choices.empty()) return false;
    const std::uint32_t from = starts[random_.below(static_cast<std::uint32_t>(starts.size()))];
    const std::uint32_t to = ends[random_.below(static_cast<std::uint32_t>(ends.size()))];
    std::vector<std::uint32_t> route = network_.route(from, to, 0, nullptr, false, false);
    if (route.empty() || held(route)) return false;
    Vehicle v;
    v.kind = kind;
    v.units = choices[random_.below(static_cast<std::uint32_t>(choices.size()))];
    if (v.units.empty()) return false;
    v.route = std::move(route);
    prepare(v);
    using RN = RoadNetwork;
    const auto& segs = network_.segments();
    const float length = v.length();
    // From beyond the map's edge it comes in; at a terminus it stands at the
    // buffers, all on the platform, before it leaves (*assumed*).
    const bool external = segs[v.route.front()].flags & RN::kPathExternal;
    v.s = external ? 0.0f : std::min(length, v.total);
    if (!external && passenger) {
        v.phase = Phase::Waiting;
        v.wait = kDwell;
    }
    // A passenger train halts at the stations on its way, its middle at the
    // flagged node (*assumed*).
    if (passenger)
        for (std::size_t k = 1; k + 1 < v.route.size(); ++k)
            if (segs[v.route[k]].flags & (RN::kPathStop | RN::kPathAlternative)) {
                const float halt = std::min(v.starts[k] + length / 2, v.total);
                if (halt > v.s + 1 && (v.stops.empty() || halt > v.stops.back() + length)) v.stops.push_back(halt);
            }
    // Over the map's edge it goes on until its last car is out of sight
    // (FUN_1010f1e0 hands it over at GRID_PATH_EXTERNAL); elsewhere it stops at
    // the end and goes after the dwell (*assumed*).
    const bool out = segs[v.route.back()].endFlags & RN::kPathExternal;
    v.end = out ? v.total + length : v.total;
    v.standAtEnd = !out;
    if (!clear(v)) return false;
    v.id = nextId_++;
    vehicles_.push_back(std::move(v));
    return true;
}

bool WorldVehicles::spawnPlane(bool landing) {
    const auto& choices = compositions(Kind::Airplane);
    const auto& starts = landing ? lists_.runwayStarts : lists_.gateStarts;
    const auto& ends = landing ? lists_.gateEnds : lists_.runwayEnds;
    if (starts.empty() || ends.empty() || choices.empty()) return false;
    const std::uint32_t from = starts[random_.below(static_cast<std::uint32_t>(starts.size()))];
    const std::uint32_t to = ends[random_.below(static_cast<std::uint32_t>(ends.size()))];
    std::vector<std::uint32_t> route = network_.route(from, to, 0, nullptr, false, false);
    if (route.empty() || held(route)) return false;
    Vehicle v;
    v.kind = Kind::Airplane;
    v.units = choices[random_.below(static_cast<std::uint32_t>(choices.size()))];
    if (v.units.empty()) return false;
    v.route = std::move(route);
    prepare(v);
    // FUN_1010b430 and FUN_1010c190: the flight begins or ends 150 to 200 m up.
    const float height = random_.range(150, 200);
    if (landing) {
        v.s = -kFlight;
        v.climbBefore = height;
        v.end = v.total;
        v.standAtEnd = true;
    } else {
        v.s = 0;
        v.phase = Phase::Waiting;
        v.wait = kDwell;
        v.climbAfter = height;
        v.end = v.total + kFlight;
    }
    if (!clear(v)) return false;
    v.id = nextId_++;
    vehicles_.push_back(std::move(v));
    return true;
}

bool WorldVehicles::spawnBoat() {
    // FUN_1010ce70: a start of the edges that no boat holds, an end far enough
    // away, a way between them over the water.
    const auto& choices = compositions(Kind::Boat);
    const auto& starts = lists_.boatStarts;
    const auto& ends = lists_.boatEnds;
    if (starts.empty() || ends.empty() || choices.empty()) return false;
    const std::uint32_t from = starts[random_.below(static_cast<std::uint32_t>(starts.size()))];
    if (held({from})) return false;
    const std::uint32_t to = ends[random_.below(static_cast<std::uint32_t>(ends.size()))];
    const Vec3 d = network_.segments()[to].to - network_.segments()[from].from;
    if (d.x * d.x + d.y * d.y + d.z * d.z < kBoatReach * kBoatReach) return false;
    std::vector<std::uint32_t> route = network_.route(from, to, 0, nullptr, false, false);
    if (route.empty()) return false;
    Vehicle v;
    v.kind = Kind::Boat;
    v.units = choices[random_.below(static_cast<std::uint32_t>(choices.size()))];
    if (v.units.empty()) return false;
    // FUN_1010ce70: a ship whose first unit is more than one cell tall (the
    // cargo ships) keeps off a way that goes under a low bridge.
    if (v.units.front().height > 1 && !lowCells_.empty())
        for (const std::uint32_t k : route) {
            const RoadNetwork::Segment& seg = network_.segments()[k];
            for (const Vec3& at : {seg.from, seg.to}) {
                const int x = static_cast<int>(at.x / cell_), z = static_cast<int>(at.z / cell_);
                if (x >= 0 && z >= 0 && lowCells_.contains(static_cast<std::uint32_t>(z) * width_ + static_cast<std::uint32_t>(x))) return false;
            }
        }
    v.route = std::move(route);
    prepare(v);
    // It comes in at the map's edge and sails out over the other until its
    // stern is gone (*assumed*: the engine's end of a route there is not read).
    v.s = 0;
    v.end = v.total + v.length();
    if (!clear(v)) return false;
    v.id = nextId_++;
    vehicles_.push_back(std::move(v));
    return true;
}

void WorldVehicles::step(float seconds) {
    const auto& segs = network_.segments();
    // FUN_1010de50 holds the nodes a vehicle stands on and those it needs to
    // stop, so that ships and trains queue behind each other instead of
    // running through. Here the same is measured on the bodies themselves:
    // a vehicle goes no further than the first place ahead, within its
    // braking distance, where another one lies. Waterways cross in the middle
    // of their blocks, away from any node, and a ship is longer than the
    // segments it covers: bodies see both.
    const auto braking = [&](const Vehicle& v) {
        const float accel = std::max(0.2f, v.units.front().acceleration * cell_);
        return v.speed * v.speed / (2 * accel) + kHoldGap;
    };
    // Where two ways ahead meet, the nearer goes first.
    std::vector<std::vector<Vec3>> bodies(vehicles_.size()), ways(vehicles_.size());
    for (std::size_t i = 0; i < vehicles_.size(); ++i) {
        const Vehicle& v = vehicles_[i];
        if (v.phase == Phase::Gone || v.route.empty()) continue;
        bodies[i] = body(v);
        if (v.phase == Phase::Running)
            for (float d = 0; d <= braking(v) + kHoldGap; d += kBodyStep) ways[i].push_back(pointAt(v, v.s + d));
    }
    std::vector<Obstacle> first(vehicles_.size());
    for (std::size_t i = 0; i < vehicles_.size(); ++i)
        if (!ways[i].empty()) first[i] = obstacle(i, bodies, ways, kNoOne);
    // Two that stand in each other's way: the one ahead, along the mean of
    // their two ways, goes on.
    for (std::size_t i = 0; i < vehicles_.size(); ++i) {
        const std::size_t j = first[i].other;
        if (j == kNoOne || first[j].other != i || !first[i].body || !first[j].body) continue;
        if (ahead(vehicles_[i], vehicles_[j])) first[i] = obstacle(i, bodies, ways, j);
    }
    for (std::size_t i = 0; i < vehicles_.size(); ++i) {
        Vehicle& v = vehicles_[i];
        if (v.phase == Phase::Waiting) {
            v.wait -= seconds;
            if (v.wait > 0) continue;
            v.phase = v.standAtEnd && v.s >= v.end - 0.05f ? Phase::Gone : Phase::Running;
            continue;
        }
        if (v.phase != Phase::Running) continue;
        const Unit& lead = v.units.front();
        // The limit of the segment under the front, times the model's speed; in
        // the air that of a runway (*assumed*).
        float limit = 6.0f * cell_;
        if (v.s >= 0 && v.s < v.total) {
            const std::size_t k = static_cast<std::size_t>(std::upper_bound(v.starts.begin(), v.starts.end(), v.s) - v.starts.begin()) - 1;
            limit = segs[v.route[k]].speedLimit;
        } else if (v.kind != Kind::Airplane && !v.route.empty()) {
            limit = segs[v.route[v.s < 0 ? 0 : v.route.size() - 1]].speedLimit;
        }
        limit *= lead.speed;
        const float accel = std::max(0.2f, lead.acceleration * cell_); // cells/s^2 in the scripts
        const bool station = v.nextStop < v.stops.size();
        const bool halting = station || v.standAtEnd;
        const float halt = station ? v.stops[v.nextStop] : v.end;
        float target = limit;
        if (halting) target = std::min(target, std::max(0.5f, std::sqrt(2 * accel * std::max(0.0f, halt - v.s))));
        // Short of the first body ahead.
        const float blocked = first[i].other == kNoOne ? 1e30f : v.s + std::max(0.0f, first[i].distance - 1);
        if (blocked < 1e29f) target = std::min(target, std::sqrt(2 * accel * std::max(0.0f, blocked - v.s)));
        v.speed = v.speed < target ? std::min(target, v.speed + accel * seconds) : target;
        v.s = std::min(v.s + v.speed * seconds, std::max(v.s, blocked));
        if (halting && v.s >= halt - 0.05f) {
            v.s = halt;
            v.speed = 0;
            v.phase = Phase::Waiting;
            v.wait = kDwell;
            if (station) ++v.nextStop;
        } else if (!halting && v.s >= v.end) {
            v.phase = Phase::Gone;
        }
    }
    std::erase_if(vehicles_, [](const Vehicle& v) { return v.phase == Phase::Gone; });

    if (!enabled_) return;
    // FUN_1010f1e0: trains while there are fewer than a quarter of the start
    // nodes, planes while there are fewer than the runways' starts, two at most.
    const std::size_t trains = (lists_.passengerStarts.size() + lists_.cargoStarts.size()) / 4;
    if (count(Kind::PassengerTrain) < trains) spawnTrain();
    const std::size_t planes = std::min<std::size_t>(lists_.runwayStarts.size(), 2);
    // The engine lands or takes off on a coin; two of its fields it also
    // reads there are not known (*assumed*: the coin alone).
    if (count(Kind::Airplane) < planes) spawnPlane((random_.next() & 1) == 0);
    // Boats while there are fewer than the square root of the waterways' starts.
    const auto boats = static_cast<std::size_t>(std::sqrt(static_cast<double>(lists_.boatStarts.size())));
    if (count(Kind::Boat) < boats) spawnBoat();
}

float WorldVehicles::clearance(Kind kind) {
    // Half the beam of a ship or a plane's wings, half a train's width:
    // enough that two of them on neighbouring ways pass (*assumed*).
    switch (kind) {
    case Kind::Boat: return 3.5f;
    case Kind::Airplane: return 8.0f;
    default: return 1.2f; // the main line's two tracks are 3 m apart
    }
}

std::vector<Vec3> WorldVehicles::body(const Vehicle& v) const {
    std::vector<Vec3> points;
    const float length = v.length();
    for (float d = 0; d < length; d += kBodyStep) points.push_back(pointAt(v, v.s - d));
    points.push_back(pointAt(v, v.s - length));
    return points;
}

bool WorldVehicles::ahead(const Vehicle& a, const Vehicle& b) const {
    const Vec3 fa = pointAt(a, a.s), fb = pointAt(b, b.s);
    const Vec3 wa = fa - pointAt(a, a.s - 1), wb = fb - pointAt(b, b.s - 1);
    const float lead = (fa.x - fb.x) * (wa.x + wb.x) + (fa.z - fb.z) * (wa.z + wb.z);
    return lead > 0 || (lead == 0 && a.id < b.id);
}

WorldVehicles::Obstacle WorldVehicles::obstacle(std::size_t i, const std::vector<std::vector<Vec3>>& bodies, const std::vector<std::vector<Vec3>>& ways,
                                                std::size_t ignore) const {
    const Vehicle& v = vehicles_[i];
    const auto near = [](Vec3 p, Vec3 q, float room) { return std::abs(p.y - q.y) < 4 && (p.x - q.x) * (p.x - q.x) + (p.z - q.z) * (p.z - q.z) < room * room; };
    for (std::size_t n = 0; n < ways[i].size(); ++n) {
        const Vec3& p = ways[i][n];
        for (std::size_t j = 0; j < vehicles_.size(); ++j) {
            if (j == i || j == ignore || bodies[j].empty()) continue;
            const Vehicle& u = vehicles_[j];
            const float room = clearance(v.kind) + clearance(u.kind);
            // Far from the whole of it and of its way ahead: next.
            const Vec3& head = bodies[j].front();
            const float span = u.length() + room + kBodyStep * static_cast<float>(ways[j].size() + 1);
            if (std::abs(p.x - head.x) > span || std::abs(p.z - head.z) > span) continue;
            for (const Vec3& q : bodies[j])
                if (near(p, q, room)) return {static_cast<float>(n) * kBodyStep, j, true};
            for (std::size_t m = 0; m < ways[j].size() && m <= n; ++m)
                if (near(p, ways[j][m], room) && (m < n || u.id < v.id)) return {static_cast<float>(n) * kBodyStep, j, false};
        }
    }
    return {};
}

bool WorldVehicles::clear(const Vehicle& v) const {
    // A newcomer only where no body lies under its own or just ahead of it.
    for (float d = -v.length(); d <= kHoldGap; d += kBodyStep) {
        const Vec3 p = pointAt(v, v.s + d);
        for (const Vehicle& other : vehicles_) {
            if (other.phase == Phase::Gone || other.route.empty()) continue;
            const float room = clearance(v.kind) + clearance(other.kind);
            for (const Vec3& q : body(other))
                if (std::abs(p.y - q.y) < 4 && (p.x - q.x) * (p.x - q.x) + (p.z - q.z) * (p.z - q.z) < room * room) return false;
        }
    }
    return true;
}

Vec3 WorldVehicles::pointAt(const Vehicle& v, float s) const {
    if (v.route.empty()) return {};
    if (s < 0) {
        const std::uint32_t first = v.route.front();
        Vec3 p = network_.position(first, 0) + network_.direction(first, 0) * s;
        if (v.climbBefore > 0) p.y += v.climbBefore * std::pow(-s / kFlight, 1.5f);
        return p;
    }
    if (s > v.total) {
        const std::uint32_t last = v.route.back();
        const float len = network_.segments()[last].length;
        Vec3 p = network_.position(last, len) + network_.direction(last, len) * (s - v.total);
        if (v.climbAfter > 0) p.y += v.climbAfter * std::pow((s - v.total) / kFlight, 1.5f);
        return p;
    }
    const std::size_t k = static_cast<std::size_t>(std::upper_bound(v.starts.begin(), v.starts.end(), s) - v.starts.begin()) - 1;
    return network_.position(v.route[k], s - v.starts[k]);
}

const WorldVehicles::Vehicle* WorldVehicles::find(std::uint32_t id) const {
    for (const Vehicle& v : vehicles_)
        if (v.id == id && v.phase != Phase::Gone) return &v;
    return nullptr;
}

void WorldVehicles::appendAgents(std::vector<Agent>& out) const {
    for (const Vehicle& v : vehicles_) {
        float bumper = 0;
        for (std::size_t i = 0; i < v.units.size(); ++i) {
            const Unit& u = v.units[i];
            const float leading = u.reversed ? u.rear : u.front;
            const float trailing = u.reversed ? u.front : u.rear;
            const bool anchored = u.frontAnchor >= 0.11f || u.rearAnchor >= 0.11f;
            const float leadAnchor = anchored ? (u.reversed ? u.rearAnchor : u.frontAnchor) : leading * 0.5f;
            const float trailAnchor = anchored ? (u.reversed ? u.frontAnchor : u.rearAnchor) : trailing * 0.5f;
            const Vec3 front = pointAt(v, v.s - (bumper + leading - leadAnchor));
            const Vec3 rear = pointAt(v, v.s - (bumper + leading + trailAnchor));
            const Vec3 d = normalize(front - rear);
            Agent a;
            a.kind = u.kind;
            a.position = rear + (front - rear) * (trailAnchor / std::max(0.1f, leadAnchor + trailAnchor));
            const Vec3 facing = u.reversed ? d * -1.0f : d;
            a.yaw = std::atan2(-facing.x, -facing.z);
            a.pitch = std::asin(std::clamp(facing.y, -1.0f, 1.0f));
            a.lights = static_cast<std::uint8_t>(4 | (i == 0 ? 1 : 0) | (i + 1 == v.units.size() ? 2 : 0));
            a.front = u.front;
            a.rear = u.rear;
            out.push_back(a);
            bumper += leading + trailing;
        }
    }
}

} // namespace ocim
