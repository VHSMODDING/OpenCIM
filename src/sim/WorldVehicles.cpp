// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/WorldVehicles.h"
#include "sim/WaterReservations.h"
#include "sim/WaterGeometry.h"
#include <map>

#include "core/Log.h"
#include "core/Text.h"
#include "formats/ObjectMesh.h"
#include "game/ObjectCatalog.h"
#include "vfs/Vfs.h"

#include <algorithm>
#include <cmath>
#include <limits>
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
        const auto first = static_cast<std::uint32_t>(network_.lanes().size());
        if (!groups[0].empty()) network_.addTile(groups[0], p.position, p.yaw, 10.0f * cell_, RoadNetwork::Rail);
        if (!groups[1].empty()) network_.addTile(groups[1], p.position, p.yaw, 6.0f * cell_, RoadNetwork::Runway);
        if (!groups[2].empty()) network_.addTile(groups[2], p.position, p.yaw, 3.0f * cell_, RoadNetwork::Runway);
        if (!city.map.nativeVehicles.empty() && network_.lanes().size() > first) {
            Lanes source;
            for (const auto& group : groups) source.insert(source.end(), group.begin(), group.end());
            if (source.size() == network_.lanes().size() - first) network_.registerNativeTile(p.item, first, source);
        }
    }
    network_.addWater(city.map);
    network_.connect();
    findLists();
    // FUN_1010ce70: the nodes of other ways at the waterway's nodes, unless
    // they are tunnels, block a tall ship when they lie between -8.5 and
    // 10.5 m: the bridges it would not pass under.
    width_ = city.map.width;
    depth_ = city.map.depth;
    blockedWater_.resize(static_cast<std::size_t>(width_) * depth_);
    for (std::uint32_t z = 0; z < depth_; ++z)
        for (std::uint32_t x = 0; x < width_; ++x)
            blockedWater_[static_cast<std::size_t>(z) * width_ + x] = !city.map.cell(x, z).water();
    // Piers can cover water cells: water alone is not navigable clearance.
    for (const Placement& p : city.placements) {
        if (!p.def || !((p.def->type == "GRID_ITEM_BUILDING" && p.def->covers) || p.def->name.starts_with("boatpier"))) continue;
        const bool swap = static_cast<int>(std::lround(p.yaw / (kPi / 2))) & 1;
        const int w = swap ? p.def->length : p.def->width, l = swap ? p.def->width : p.def->length;
        const int x0 = static_cast<int>(std::lround(p.position.x / cell_ - static_cast<float>(w) / 2));
        const int z0 = static_cast<int>(std::lround(p.position.z / cell_ - static_cast<float>(l) / 2));
        for (int z = std::max(0, z0); z < std::min<int>(z0 + l, static_cast<int>(depth_)); ++z)
            for (int x = std::max(0, x0); x < std::min<int>(x0 + w, static_cast<int>(width_)); ++x)
                blockedWater_[static_cast<std::size_t>(z) * width_ + static_cast<std::size_t>(x)] = 1;
    }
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

void WorldVehicles::setFerryPaths(std::vector<Vec3> points, float clearance) {
    const bool sizeChanged = berthClearance_ != clearance;
    berthClearance_ = clearance;
    bool changed = sizeChanged || points.size() != ferryPaths_.size();
    if (!changed) for (std::size_t k = 0; k < points.size(); ++k)
        if (points[k].x != ferryPaths_[k].x || points[k].z != ferryPaths_[k].z) { changed = true; break; }
    if (!changed) return;
    ferryPaths_ = std::move(points);
    if (ferryPaths_.empty() || !width_ || !depth_) { ferryDistance_.clear(); ferrySources_.clear(); return; }
    std::vector<std::uint8_t> sources(static_cast<std::size_t>(width_) * depth_, 0);
    for (Vec3 p : ferryPaths_) {
        const int x = static_cast<int>(std::floor(p.x / cell_)), z = static_cast<int>(std::floor(p.z / cell_));
        if (x >= 0 && z >= 0 && x < static_cast<int>(width_) && z < static_cast<int>(depth_))
            sources[static_cast<std::size_t>(z) * width_ + static_cast<std::size_t>(x)] = 1;
    }
    if (sources == ferrySources_ && !sizeChanged) return;
    ferrySources_ = std::move(sources);
    ferryDistance_.resize(ferrySources_.size());
    for (std::size_t k = 0; k < ferrySources_.size(); ++k) ferryDistance_[k] = ferrySources_[k] ? 0 : 65535;
    // Conservative distance to the scheduled ferry corridors, cached until
    // a line changes. Eight neighbours leave room through diagonal bends.
    const auto relax = [&](int x, int z, int nx, int nz) {
        if (nx < 0 || nz < 0 || nx >= static_cast<int>(width_) || nz >= static_cast<int>(depth_)) return;
        auto& d = ferryDistance_[static_cast<std::size_t>(z) * width_ + static_cast<std::size_t>(x)];
        d = std::min(d, static_cast<std::uint16_t>(std::min(65535, 1 + static_cast<int>(ferryDistance_[static_cast<std::size_t>(nz) * width_ + static_cast<std::size_t>(nx)]))));
    };
    for (int z = 0; z < static_cast<int>(depth_); ++z) for (int x = 0; x < static_cast<int>(width_); ++x) {
        relax(x,z,x-1,z); relax(x,z,x-1,z-1); relax(x,z,x,z-1); relax(x,z,x+1,z-1);
    }
    for (int z = static_cast<int>(depth_)-1; z >= 0; --z) for (int x = static_cast<int>(width_)-1; x >= 0; --x) {
        relax(x,z,x+1,z); relax(x,z,x+1,z+1); relax(x,z,x,z+1); relax(x,z,x-1,z+1);
    }
    // Existing ships also leave a corridor when a ferry changes its route.
    for (Vehicle& v : vehicles_) {
        if (v.kind != Kind::Boat || v.s >= v.total || v.units.empty()) continue;
        const auto costs = boatRouteCosts(v.length() + kHoldGap);
        const auto at = v.s <= 0 ? std::size_t{0} : static_cast<std::size_t>(std::upper_bound(v.starts.begin(), v.starts.end(), v.s) - v.starts.begin()) - 1;
        if (std::none_of(v.route.begin() + static_cast<std::ptrdiff_t>(at), v.route.end(), [&](auto k) { return costs[network_.segments()[k].lane] != 0; })) continue;
        auto ends = lists_.boatEnds;
        const Vec3 from = pointAt(v, v.s), origin = network_.segments()[v.route.front()].from;
        std::sort(ends.begin(), ends.end(), [&](auto a, auto b) { return ocim::length(network_.segments()[a].to - from) < ocim::length(network_.segments()[b].to - from); });
        int tried = 0;
        for (auto end : ends) {
            if (costs[network_.segments()[end].lane] || ocim::length(network_.segments()[end].to - origin) < kBoatReach) continue;
            if (++tried > 8) break;
            auto route = network_.route(v.route[at], end, 0, &costs, false, false);
            if (route.empty()) continue;
            bool escaped = false, blocked = false;
            for (auto k : route) {
                if (!costs[network_.segments()[k].lane]) escaped = true;
                else if (escaped) { blocked = true; break; }
            }
            if (blocked) continue;
            Vehicle candidate = v;
            candidate.route.resize(at);
            candidate.route.insert(candidate.route.end(), route.begin(), route.end());
            prepare(candidate);
            candidate.end = boatEnd(candidate);
            if (waterClear(candidate)) { v = std::move(candidate); break; }
        }
    }
}

std::vector<std::uint16_t> WorldVehicles::boatRouteCosts(float berthRadius) const {
    std::vector<std::uint16_t> waterCosts(network_.lanes().size(), 0);
    const int reach = static_cast<int>(std::ceil((berthRadius + berthClearance_) / cell_));
    const auto protectedCell = [&](int x, int z) {
        return !ferryDistance_.empty() && x >= 0 && z >= 0 && x < static_cast<int>(width_) && z < static_cast<int>(depth_) &&
            ferryDistance_[static_cast<std::size_t>(z) * width_ + static_cast<std::size_t>(x)] <= reach;
    };
    std::unordered_set<std::uint64_t> busy;
    const auto key = [](int x, int z) { return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(z); };
    for (const Hull& hull : lineBoats_) for (const auto* points : {&hull.body, &hull.way}) for (Vec3 p : *points) {
        const int x = static_cast<int>(std::floor(p.x / cell_)), z = static_cast<int>(std::floor(p.z / cell_));
        if (protectedCell(x,z)) continue;
        for (int dz = -3; dz <= 3; ++dz) for (int dx = -3; dx <= 3; ++dx) busy.insert(key(x + dx, z + dz));
    }
    if (!busy.empty() || !ferryDistance_.empty()) for (std::uint32_t k = 0; k < network_.segments().size(); ++k) {
        const auto& s = network_.segments()[k];
        if (s.way != RoadNetwork::Water) continue;
        for (Vec3 p : {s.from, (s.from + s.to) * 0.5f, s.to}) {
            const int x = static_cast<int>(std::floor(p.x / cell_)), z = static_cast<int>(std::floor(p.z / cell_));
            if (protectedCell(x,z) || busy.contains(key(x,z))) { waterCosts[s.lane] = 1000; break; }
        }
    }
    return waterCosts;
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
    Vehicle v;
    v.kind = Kind::Boat;
    v.units = choices[random_.below(static_cast<std::uint32_t>(choices.size()))];
    if (v.units.empty()) return false;
    const auto waterCosts = boatRouteCosts(v.length() + kHoldGap);
    std::vector<std::uint32_t> route = network_.route(from, to, 0, &waterCosts, false, false);
    if (route.empty() || std::any_of(route.begin(), route.end(), [&](auto k) { return waterCosts[network_.segments()[k].lane] != 0; })) return false;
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
    v.s = 0;
    v.end = boatEnd(v);
    if (!waterClear(v)) return false;
    if (!clear(v)) return false;
    if (waterReservations_ && !waterReservations_->free(waterReservations_->path(network_, v.route.front()), (std::uint64_t{1} << 32) | nextId_)) return false;
    v.id = nextId_++;
    vehicles_.push_back(std::move(v));
    return true;
}

// Keep the reservation policy and the actual reverse manoeuvre in sync.
bool WorldVehicles::yieldingBoat(const Vehicle& boat) const {
    // A ship already leaving must finish swinging its stern clear. A
    // following vessel may need to back up more than one normal interval.
    if (boat.s >= boat.total || boat.wait < 10) return false;
    if (std::fmod(boat.wait, 20.0f) >= 10) return true;
    for (const auto& other : vehicles_) {
        if (other.kind != Kind::Boat || other.phase != Phase::Running || other.s < other.total || other.wait < 3) continue;
        if (ocim::length(middle(boat) - middle(other)) < other.length()) return true;
    }
    return false;
}

void WorldVehicles::waterVessels(std::vector<WaterVessel>& vessels) const {
    if (!waterReservations_) return;
    const auto& water = network_;
    for (const auto& c : vehicles_) {
        if (c.kind != WorldVehicles::Kind::Boat || c.phase == WorldVehicles::Phase::Gone || c.units.empty()) continue;
        const auto& model = c.units.front();
        WaterReservations::Vessel v{(std::uint64_t{1} << 32) | c.id, c.length(),
            1 + std::max(model.length, static_cast<int>(c.length() / 6.0f + 0.99f)) + static_cast<int>(c.speed / cell_ / (6 * std::max(0.01f, model.braking)) + 0.5f), c.phase != WorldVehicles::Phase::Running || yieldingBoat(c), {}};
        v.exitNodes = std::max(model.length, static_cast<int>(c.length() / 6.0f + 0.99f));
        int ahead = 0, room = 0;
        for (std::size_t k = 0; k < c.route.size(); ++k) {
            const auto& segment = water.segments()[c.route[k]];
            const auto& lane = water.lanes()[segment.lane];
            const bool junction = lane.intersection || lane.laneChange || dot(segment.fromTangent, segment.toTangent) < 0.99f;
            const float start = c.starts[k] - c.s, end = start + segment.length;
            if (ahead >= v.nodes && (room >= v.exitNodes || ahead >= v.nodes + v.exitNodes)) break;
            if (end >= -v.length) v.path.push_back({waterReservations_->path(water, c.route[k]), start, end, junction});
            if (end > 0) { ++ahead; room = junction ? 0 : room + 1; }
        }
        v.beam = clearance(Kind::Boat);
        v.waiting = c.wait;
        v.hull = body(c);
        if (!v.standing && c.wait > 3) {
            Vehicle probe = c;
            for (int step = 0; step < 5; ++step) {
                probe.s += 2;
                v.sweep.push_back(body(probe));
            }
        }
        vessels.push_back(std::move(v));
    }
}

void WorldVehicles::reserveWater() {
    if (!waterReservations_) return;
    std::vector<WaterVessel> vessels;
    waterVessels(vessels);
    waterReservations_->updateGroup(1, std::move(vessels));
}

void WorldVehicles::clear() {
    if (waterReservations_) for (const auto& v : vehicles_)
        if (v.kind == Kind::Boat) waterReservations_->release((std::uint64_t{1} << 32) | v.id);
    vehicles_.clear();
}

void WorldVehicles::step(float seconds, bool reservationsReady) {
    if (!reservationsReady) reserveWater();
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
    const auto rail = [](const Vehicle& v) { return v.kind == Kind::PassengerTrain || v.kind == Kind::CargoTrain; };
    // Where two ways ahead meet, the nearer goes first. A train yielding at
    // a junction keeps its body occupied but releases its forward reservation.
    std::vector<std::vector<Vec3>> bodies(vehicles_.size()), ways(vehicles_.size());
    for (std::size_t i = 0; i < vehicles_.size(); ++i) {
        const Vehicle& v = vehicles_[i];
        if (v.phase == Phase::Gone || v.route.empty()) continue;
        bodies[i] = body(v);
        if (v.phase == Phase::Running && !(rail(v) && v.wait > 0))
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
    const std::vector<float> gates = holdCrossings(first);
    // The boats of the lines, on a network of their own.
    std::vector<float> lineBoats(vehicles_.size(), 1e30f);
    if (!lineBoats_.empty())
        for (std::size_t i = 0; i < vehicles_.size(); ++i) {
            if (vehicles_[i].kind != Kind::Boat) continue;
            for (std::size_t n = 0; n < ways[i].size() && lineBoats[i] > 1e29f; ++n)
                for (const Hull& hull : lineBoats_) {
                    const float room = clearance(Kind::Boat) + hull.beam;
                    const auto near = [&](Vec3 q) { return std::hypot(q.x - ways[i][n].x, q.z - ways[i][n].z) < room; };
                    // Its body, and the way it reaches first.
                    if (std::any_of(hull.body.begin(), hull.body.end(), near) ||
                        (!waterReservations_ && std::any_of(hull.way.begin(), hull.way.begin() + static_cast<std::ptrdiff_t>(std::min(hull.way.size(), n + 1)), near))) {
                        lineBoats[i] = static_cast<float>(n) * kBodyStep;
                        break;
                    }
                }
        }
    // Several long trains can mutually block a junction. Let one clear an
    // existing overlap or back away slowly, only if its rigid body does not
    // increase the overlap with any other vehicle. The waiting timer is
    // already part of the saved world state, so yielding survives a reload.
    constexpr float yieldSpeed = 2.0f, yieldTime = 20.0f, yieldHold = 5.0f;
    std::vector<bool> resolving(vehicles_.size(), false), visited(vehicles_.size(), false);
    const auto penetration = [](const std::vector<Vec3>& points, const std::vector<Vec3>& other, float room) {
        float depth = 0;
        for (Vec3 p : points) for (Vec3 q : other) {
            if (std::abs(p.y - q.y) >= 4) continue;
            depth += std::max(0.0f, room - std::hypot(p.x - q.x, p.z - q.z));
        }
        return depth;
    };
    // The nose follows the rails, but rigid wagons swing out on bends.
    // Include a lateral obstruction in the same wait graph as a head-on
    // obstacle, so a train can still back away from a blocked junction.
    for (std::size_t i = 0; i < vehicles_.size(); ++i) {
        auto& v = vehicles_[i];
        if (!rail(v) || ways[i].empty() || (first[i].body && first[i].distance <= 1)) continue;
        const float advance = (v.speed + std::max(0.2f, v.units.front().acceleration * cell_) * seconds) * seconds;
        std::vector<Vec3> next;
        for (std::size_t j = 0; j < vehicles_.size(); ++j) {
            // Moving trains already negotiate priority through their paths.
            // Protect a stationary consist without preventing it from leaving.
            if (i == j || !rail(vehicles_[j]) || vehicles_[j].speed > 0 || bodies[j].empty()) continue;
            const float room = clearance(v.kind) + clearance(vehicles_[j].kind);
            const float reach = v.length() + vehicles_[j].length() + advance + room;
            const Vec3 delta = bodies[i].front() - bodies[j].front();
            if (std::abs(delta.x) > reach || std::abs(delta.z) > reach) continue;
            if (next.empty()) {
                const float old = v.s;
                v.s += advance;
                next = body(v);
                v.s = old;
            }
            // Existing overlaps from imported saves must be allowed to clear.
            if (penetration(next, bodies[j], room) > 0 && penetration(bodies[i], bodies[j], room) == 0) {
                first[i] = {0, j, true};
                break;
            }
        }
    }
    const auto safeMove = [&](std::size_t i, float distance) {
        auto& v = vehicles_[i];
        if (distance == 0) return false;
        const float old = v.s;
        if (v.kind == Kind::Boat) {
            Vehicle probe = v;
            probe.s += distance;
            probe.end = probe.s;
            if (!waterClear(probe)) return false;
        }
        v.s += distance;
        auto shifted = body(v);
        v.s = old;
        for (std::size_t j = 0; j < vehicles_.size(); ++j) {
            if (j == i || bodies[j].empty()) continue;
            const float gap = clearance(v.kind) + clearance(vehicles_[j].kind);
            if (penetration(shifted, bodies[j], gap) > penetration(bodies[i], bodies[j], gap) + 0.001f) return false;
        }
        if (v.kind == Kind::Boat) for (const Hull& hull : lineBoats_) {
            const float gap = clearance(Kind::Boat) + hull.beam + 0.5f;
            if (penetration(shifted, hull.body, gap) > penetration(bodies[i], hull.body, gap) + 0.001f) return false;
        }
        v.s += distance;
        bodies[i] = std::move(shifted);
        return true;
    };
    for (std::size_t i = 0; i < vehicles_.size(); ++i) {
        auto& v = vehicles_[i];
        if (v.phase != Phase::Running || !rail(v) || v.wait <= 0) continue;
        if (v.wait > yieldHold) safeMove(i, -std::min(yieldSpeed * seconds, std::max(0.0f, v.s - v.length())));
        v.wait -= seconds;
        v.speed = 0;
        resolving[i] = true;
    }
    for (std::size_t i = 0; i < vehicles_.size(); ++i) {
        auto& v = vehicles_[i];
        if (v.kind != Kind::Boat || v.phase != Phase::Running || !yieldingBoat(v)) continue;
        if (safeMove(i, -std::min(yieldSpeed * seconds, std::max(0.0f, v.s + v.length())))) {
            v.wait += seconds;
            v.speed = 0;
            resolving[i] = true;
        }
    }
    for (std::size_t start = 0; start < vehicles_.size(); ++start) {
        if (visited[start] || !rail(vehicles_[start])) continue;
        std::vector<std::size_t> chain;
        auto i = start;
        while (i != kNoOne && !visited[i] && !resolving[i] && rail(vehicles_[i]) && vehicles_[i].phase == Phase::Running &&
               vehicles_[i].speed < 0.1f && first[i].distance <= 1) {
            const auto repeated = std::find(chain.begin(), chain.end(), i);
            if (repeated != chain.end()) {
                std::vector<std::size_t> cycle(repeated, chain.end());
                std::sort(cycle.begin(), cycle.end(), [&](auto a, auto b) { return vehicles_[a].id < vehicles_[b].id; });
                bool moved = false;
                for (float direction : {1.0f, -1.0f}) {
                    if (moved) break;
                    for (auto chosen : cycle) {
                        auto& v = vehicles_[chosen];
                        const float halt = v.nextStop < v.stops.size() ? v.stops[v.nextStop] : v.end;
                        const float room = direction > 0 ? halt - v.s : v.s - v.length();
                        const float distance = std::min(yieldSpeed * seconds, std::max(0.0f, room));
                        if (!safeMove(chosen, direction * distance)) continue;
                        v.speed = 0;
                        v.wait = direction < 0 ? yieldTime : 0;
                        resolving[chosen] = true;
                        moved = true;
                        break;
                    }
                }
                break;
            }
            chain.push_back(i);
            i = first[i].other;
        }
        for (auto member : chain) visited[member] = true;
    }
    for (std::size_t i = 0; i < vehicles_.size(); ++i) {
        Vehicle& v = vehicles_[i];
        if (v.phase == Phase::Waiting) {
            v.wait -= seconds;
            if (v.wait > 0) continue;
            v.phase = v.standAtEnd && v.s >= v.end - 0.05f ? Phase::Gone : Phase::Running;
            continue;
        }
        if (v.phase != Phase::Running || resolving[i]) continue;
        if (v.kind == Kind::Boat && !lists_.boatEnds.empty() && v.wait >= 3 &&
            std::fmod(v.wait, 3.0f) < seconds && v.s >= 0 && v.s < v.total) {
            auto costs = boatRouteCosts(v.length() + kHoldGap);
            for (std::size_t j = 0; j < vehicles_.size(); ++j) {
                if (j == i || vehicles_[j].kind != Kind::Boat) continue;
                // Released water behind the stern is available again.
                const auto& other = vehicles_[j];
                for (std::size_t k = 0; k < other.route.size(); ++k) {
                    const auto& segment = segs[other.route[k]];
                    if (other.starts[k] + segment.length < other.s - other.length()) continue;
                    if (other.starts[k] > other.s + other.length() + kHoldGap) break;
                    costs[segment.lane] = 1000;
                }
            }
            const auto at = static_cast<std::size_t>(std::upper_bound(v.starts.begin(), v.starts.end(), v.s) - v.starts.begin()) - 1;
            // Keep a diversion local. A random exit can send a vessel that
            // was already leaving back across the whole harbour.
            const auto from = pointAt(v, v.s);
            auto ends = lists_.boatEnds;
            std::sort(ends.begin(), ends.end(), [&](auto a, auto b) {
                return ocim::length(segs[a].to - from) < ocim::length(segs[b].to - from);
            });
            float best = v.end - v.s + kBoatReach;
            std::optional<Vehicle> replacement;
            int attempts = 0;
            for (const auto end : ends) {
                if (ocim::length(segs[end].to - from) > best || attempts >= 8) break;
                // Only an entry segment establishes the original departure
                // point. Imported routes may start midway through a journey.
                const auto& origin = segs[v.route.front()];
                if ((origin.flags & RoadNetwork::kPathStart) && ocim::length(segs[end].to - origin.from) < kBoatReach) continue;
                if (costs[segs[end].lane]) continue;
                ++attempts;
                auto detour = network_.route(v.route[at], end, 0, &costs, false, false);
                if (detour.empty()) continue;
                Vehicle candidate = v;
                candidate.route.resize(at);
                candidate.route.insert(candidate.route.end(), detour.begin(), detour.end());
                if (candidate.route == v.route) continue;
                if (std::any_of(detour.begin() + 1, detour.end(), [&](auto k) { return costs[segs[k].lane] >= 1000; })) continue;
                prepare(candidate);
                candidate.end = boatEnd(candidate);
                if (candidate.end - candidate.s < best && waterClear(candidate)) {
                    best = candidate.end - candidate.s;
                    replacement = std::move(candidate);
                }
            }
            if (replacement) v = std::move(*replacement);
        }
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
        const float reserved = v.kind == Kind::Boat && waterReservations_ ? waterReservations_->limit((std::uint64_t{1} << 32) | v.id) : 1e30f;
        const bool sharedWater = v.kind == Kind::Boat && waterReservations_;
        const float ahead = std::min({sharedWater || first[i].other == kNoOne ? 1e30f : first[i].distance, gates[i], sharedWater ? 1e30f : lineBoats[i], reserved});
        const float blocked = ahead > 1e29f ? 1e30f : v.s + std::max(0.0f, ahead - 1);
        if (blocked < 1e29f) target = std::min(target, std::sqrt(2 * accel * std::max(0.0f, blocked - v.s)));
        v.speed = v.speed < target ? std::min(target, v.speed + accel * seconds) : target;
        const float before = v.s;
        v.s = std::min(v.s + v.speed * seconds, std::max(v.s, blocked));
        if (v.kind == Kind::Boat && v.s > before) {
            // A rigid ship's stern cuts across bends even when its bow is
            // clear. Sweep the displayed hull before committing its move.
            float targetS = v.s;
            const auto touches = [&](const std::vector<Vec3>& own) {
                const auto near = [&](const std::vector<Vec3>& other, float room) {
                    const float candidate = v.s;
                    v.s = before;
                    const float prior = waterHullDistance(body(v),other,0,room);
                    v.s = candidate;
                    const float hard = room-0.5f;
                    const float clearance = prior < hard ? prior : std::min(room,std::max(hard,prior-0.001f));
                    return waterHullDistance(own,other,clearance) < clearance;
                };
                for (std::size_t j = 0; j < vehicles_.size(); ++j) {
                    const Vehicle& other = vehicles_[j];
                    if (j == i || other.kind != Kind::Boat || other.phase == Phase::Gone) continue;
                    // Bows further apart than both hulls: no need to work out its body.
                    if (!own.empty() && !other.route.empty()) {
                        const Vec3 apart = pointAt(other, other.s) - own.front();
                        const float reach = 1.5f * (v.length() + other.length()) + 2 * clearance(Kind::Boat) + 20;
                        if (std::abs(apart.x) > reach || std::abs(apart.z) > reach) continue;
                    }
                    if (near(body(other), 2 * clearance(Kind::Boat) + 0.5f)) return true;
                }
                for (const Hull& hull : lineBoats_)
                    if (near(hull.body, clearance(Kind::Boat) + hull.beam + 0.5f)) return true;
                return false;
            };
            // Reserve enough physical room to finish a turn with the stern,
            // as passenger boats do. Entering only as far as the bow fits can
            // leave a rigid cargo hull across two waterways indefinitely.
            for (std::size_t k = 0; k < v.route.size(); ++k) {
                const auto& turn = segs[v.route[k]];
                const float entry = v.starts[k];
                if (entry < before || entry > targetS + kHoldGap || dot(turn.fromTangent, turn.toTangent) >= 0.99f) continue;
                bool blockedTurn = false;
                for (float at = entry; at <= entry + turn.length + v.length(); at += kBodyStep) {
                    v.s = at;
                    if (touches(body(v))) { blockedTurn = true; break; }
                }
                if (blockedTurn) targetS = std::min(targetS, std::max(before, entry - 1));
            }
            float safe = before;
            for (float at = before; at < targetS;) {
                at = std::min(at + 1, targetS);
                v.s = at;
                const auto hull = body(v);
                if (touches(hull) || !hullOnWater(hull)) break;
                safe = at;
            }
            v.s = safe;
            v.speed = seconds > 0 ? (safe - before) / seconds : 0;
        }
        if (v.kind == Kind::Boat) {
            v.wait = v.s > before + 0.001f ? 0 : v.wait + seconds;



        }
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
    reserveWater();
}

std::size_t WorldVehicles::addCrossing(Vec3 centre) {
    Crossing crossing;
    const float half = 2 * cell_;
    for (std::uint32_t i = 0; i < network_.segments().size(); ++i) {
        const auto& s = network_.segments()[i];
        const Vec3 d = (s.from + s.to) * 0.5f - centre;
        if (s.way == RoadNetwork::Rail && std::abs(d.x) < half && std::abs(d.z) < half && std::abs(d.y) < 2) crossing.segments.insert(i);
    }
    crossings_.push_back(std::move(crossing));
    return crossings_.size() - 1;
}

std::optional<std::pair<float, float>> WorldVehicles::crossingOn(const Vehicle& v, const Crossing& crossing) const {
    std::optional<std::pair<float, float>> on;
    for (std::size_t k = 0; k < v.route.size(); ++k) {
        if (!crossing.segments.contains(v.route[k])) continue;
        const float end = v.starts[k] + network_.segments()[v.route[k]].length;
        if (!on) on = {v.starts[k], end};
        on->second = end;
    }
    return on;
}

float WorldVehicles::hold(const Vehicle& v) const {
    // FUN_1010de50: speed / (6 * braking) + 0.5, 1 and its length, in nodes.
    const Unit& lead = v.units.front();
    int nodes = static_cast<int>(v.speed / cell_ / (6 * lead.braking) + 0.5f) + 1 + lead.length;
    if (v.s >= v.total) return 0;
    std::size_t k = v.s <= 0 ? 0 : static_cast<std::size_t>(std::upper_bound(v.starts.begin(), v.starts.end(), v.s) - v.starts.begin()) - 1;
    float at = v.starts[k] + network_.segments()[v.route[k]].length;
    while (nodes-- > 0 && ++k < v.route.size()) at += network_.segments()[v.route[k]].length;
    return at - v.s;
}

std::vector<float> WorldVehicles::holdCrossings(const std::vector<Obstacle>& first) {
    std::vector<float> used(vehicles_.size(), 1e30f);
    for (Crossing& crossing : crossings_) {
        std::vector<std::uint32_t> trains;
        for (std::size_t i = 0; i < vehicles_.size(); ++i) {
            const Vehicle& v = vehicles_[i];
            if ((v.kind != Kind::PassengerTrain && v.kind != Kind::CargoTrain) || v.phase == Phase::Gone) continue;
            const auto on = crossingOn(v, crossing);
            if (!on || v.s - v.length() > on->second) continue; // not its way, or behind it
            const float left = on->first - v.s;
            if (left <= 0) {
                trains.push_back(v.id);
                continue;
            }
            if (v.phase != Phase::Running || v.wait > 0) continue; // at a platform, or lets others pass
            // Its nodes end where it halts, and at the first that another holds.
            if (v.nextStop < v.stops.size() && v.stops[v.nextStop] < on->first) continue;
            const bool behind = first[i].other != kNoOne && first[i].distance < left;
            const bool had = std::find(crossing.trains.begin(), crossing.trains.end(), v.id) != crossing.trains.end();
            // What it holds it keeps, unless it stands behind another train.
            if (had ? behind && v.speed < 0.1f : behind || hold(v) < left) continue;
            trains.push_back(v.id);
            if (crossing.used) used[i] = std::min(used[i], left);
        }
        crossing.trains = std::move(trains);
    }
    return used;
}

bool WorldVehicles::waterClear(Vehicle v) const {
    // Sweep the rigid hull and its beam over the remaining route.
    if (!v.units.empty() && v.units.front().height > 1) for (auto k : v.route) {
        for (const Vec3& p : {network_.segments()[k].from, network_.segments()[k].to}) {
            const int x = static_cast<int>(p.x / cell_), z = static_cast<int>(p.z / cell_);
            if (x >= 0 && z >= 0 && lowCells_.contains(static_cast<std::uint32_t>(z) * width_ + static_cast<std::uint32_t>(x))) return false;
        }
    }
    if (!blockedWater_.empty()) {
        for (float at = v.s; at <= v.end; at += std::min(cell_, 2.0f)) {
            v.s = at;
            if (!hullOnWater(body(v))) return false;
        }
    }
    return true;
}

bool WorldVehicles::hullOnWater(const std::vector<Vec3>& hull) const {
    if (blockedWater_.empty()) return true;
    for (std::size_t i = 0; i < hull.size(); ++i) {
        const Vec3 direction = normalize(hull[std::min(i + 1, hull.size() - 1)] - hull[i ? i - 1 : 0]);
        const Vec3 side{direction.z, 0, -direction.x};
        for (float offset : {-clearance(Kind::Boat), 0.0f, clearance(Kind::Boat)}) {
            const Vec3 p = hull[i] + side * offset;
            const int x = static_cast<int>(std::floor(p.x / cell_)), z = static_cast<int>(std::floor(p.z / cell_));
            if (x >= 0 && z >= 0 && x < static_cast<int>(width_) && z < static_cast<int>(depth_) &&
                blockedWater_[static_cast<std::size_t>(z) * width_ + static_cast<std::size_t>(x)]) return false;
        }
    }
    return true;
}

float WorldVehicles::boatEnd(const Vehicle& v) const {
    // Keep the entire hull until its stern has crossed the map boundary.
    return v.total + v.length();
}

std::vector<WorldVehicles::Hull> WorldVehicles::boats() const {
    std::vector<Hull> hulls;
    for (const Vehicle& v : vehicles_) {
        if (v.kind != Kind::Boat || v.phase == Phase::Gone || v.route.empty()) continue;
        hulls.push_back({body(v), {}, normalize(pointAt(v, v.s) - pointAt(v, v.s - 1)) * v.speed, clearance(Kind::Boat)});
    }
    return hulls;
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
    // Use the same rigid cars and bogie poses as the renderer. Following
    // the rail curve alone misses a carriage cutting across a tight bend.
    std::vector<Agent> units;
    appendAgents(v, units);
    for (const Agent& unit : units) {
        const Vec3 forward{-std::sin(unit.yaw) * std::cos(unit.pitch), std::sin(unit.pitch),
                           -std::cos(unit.yaw) * std::cos(unit.pitch)};
        const float span = unit.front + unit.rear;
        for (float d = 0; d < span; d += kBodyStep)
            points.push_back(unit.position + forward * (unit.front - d));
        points.push_back(unit.position - forward * unit.rear);
    }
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
            for (std::size_t m = 0; !(waterReservations_ && v.kind == Kind::Boat && u.kind == Kind::Boat) && m < ways[j].size() && m <= n; ++m)
                if (near(p, ways[j][m], room) && (m < n || u.id < v.id)) return {static_cast<float>(n) * kBodyStep, j, false};
        }
    }
    return {};
}

bool WorldVehicles::clear(const Vehicle& v, float gap) const {
    if (v.kind == Kind::Boat)
        for (auto p : body(v)) for (const Hull& hull : lineBoats_) for (auto q : hull.body)
            if (std::hypot(p.x - q.x, p.z - q.z) < clearance(Kind::Boat) + hull.beam + 1) return false;
    // A newcomer only where no body lies under its own or just ahead of it.
    // Compute each train's bogie poses once per check, not once per
    // two-metre sample along the entire arriving train.
    std::vector<Vec3> path;
    for (float d = -v.length(); d <= gap; d += kBodyStep) path.push_back(pointAt(v, v.s + d));
    for (const Vehicle& other : vehicles_) {
        if (other.phase == Phase::Gone || other.route.empty()) continue;
        const float room = clearance(v.kind) + clearance(other.kind) + (v.kind == Kind::Boat ? 1.0f : 0.0f);
        for (const Vec3& q : body(other))
            for (const Vec3& p : path)
                if (std::abs(p.y - q.y) < 4 && (p.x - q.x) * (p.x - q.x) + (p.z - q.z) * (p.z - q.z) < room * room) return false;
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

namespace {
VehicleMotion::Segment worldSegmentKey(const RoadNetwork::Segment& s) {
    return {s.from.x,s.from.y,s.from.z,s.to.x,s.to.y,s.to.z,
            s.fromTangent.x,s.fromTangent.y,s.fromTangent.z,
            s.toTangent.x,s.toTangent.y,s.toTangent.z,static_cast<float>(s.way)};
}
}

SavedWorld WorldVehicles::save(const std::function<std::string(std::uint16_t)>& name) const {
    SavedWorld snapshot;
    snapshot.enabled=enabled_; snapshot.nextId=nextId_; snapshot.randomState=random_.state();
    const auto names=[&](const Composition& units) {
        std::vector<std::string> out;
        for(const auto& unit:units) out.push_back((unit.reversed?"!":"")+name(unit.kind));
        return out;
    };
    for(std::size_t i=0;i<compositions_.size();++i)
        for(const auto& composition:compositions_[i]) snapshot.compositions[i].push_back(names(composition));
    for(const auto& v:vehicles_) {
        SavedWorldVehicle saved;
        saved.id=v.id; saved.kind=static_cast<std::uint8_t>(v.kind); saved.phase=static_cast<std::uint8_t>(v.phase);
        saved.units=names(v.units);
        const bool dynamic = std::any_of(v.route.begin(), v.route.end(), [&](auto segment) { return dynamicFlightSegments_.contains(segment); });
        for(const auto segment:v.route) {
            const auto& leg = network_.segments()[segment];
            saved.route.push_back(worldSegmentKey(leg));
            if (dynamic) saved.dynamicRoute.push_back(dynamicFlightSegments_.contains(segment) ? std::array<float,2>{leg.length, leg.speedLimit} : std::array<float,2>{0, 0});
        }
        saved.stops=v.stops; saved.nextStop=static_cast<std::uint32_t>(v.nextStop);
        saved.s=v.s; saved.speed=v.speed; saved.wait=v.wait; saved.end=v.end;
        saved.standAtEnd=v.standAtEnd; saved.climbBefore=v.climbBefore; saved.climbAfter=v.climbAfter;
        snapshot.vehicles.push_back(std::move(saved));
    }
    return snapshot;
}

bool WorldVehicles::restore(const SavedWorld& snapshot,const std::function<Composition(const std::vector<std::string>&)>& units) {
    std::map<VehicleMotion::Segment,std::uint32_t> segments;
    for(std::uint32_t i=0;i<network_.segments().size();++i) segments.try_emplace(worldSegmentKey(network_.segments()[i]),i);
    clear();
    bool addedFlight = false;
    bool complete=true;
    for(std::size_t i=0;i<compositions_.size();++i) {
        compositions_[i].clear();
        for(const auto& names:snapshot.compositions[i]) {
            auto composition=units(names);
            if(composition.empty()) complete=false;
            else compositions_[i].push_back(std::move(composition));
        }
    }
    for(const auto& saved:snapshot.vehicles) {
        Vehicle v; v.id=saved.id; v.kind=static_cast<Kind>(saved.kind); v.phase=static_cast<Phase>(saved.phase);
        v.units=units(saved.units);
        bool valid=!v.units.empty() && !saved.route.empty() && saved.kind<kKinds && saved.phase<=1;
        for(std::size_t i = 0; i < saved.route.size(); ++i) {
            const auto& key = saved.route[i];
            auto found=segments.find(key);
            if (found == segments.end() && v.kind == Kind::Airplane && i < saved.dynamicRoute.size() && saved.dynamicRoute[i][0] > 0 && key[12] == static_cast<float>(RoadNetwork::Runway)) {
                GridMap::NativeVehicle::FlightSegment leg;
                leg.from={key[0],key[1],key[2]}; leg.to={key[3],key[4],key[5]};
                leg.fromTangent={key[6],key[7],key[8]}; leg.toTangent={key[9],key[10],key[11]};
                leg.length=saved.dynamicRoute[i][0]; leg.speedLimit=saved.dynamicRoute[i][1];
                const auto segment = network_.addNativeFlight(leg);
                if (segment != RoadNetwork::kNone) {
                    found = segments.emplace(key,segment).first;
                    dynamicFlightSegments_.insert(segment);
                    addedFlight = true;
                }
            }
            if(found==segments.end()) { valid=false; break; }
            v.route.push_back(found->second);
        }
        if(!valid) { complete=false; continue; }
        prepare(v);
        v.stops=saved.stops; v.nextStop=saved.nextStop;
        v.s=saved.s; v.speed=saved.speed; v.wait=saved.wait; v.end=saved.end;
        v.standAtEnd=saved.standAtEnd; v.climbBefore=saved.climbBefore; v.climbAfter=saved.climbAfter;
        vehicles_.push_back(std::move(v));
    }
    if (addedFlight) network_.connect();
    enabled_=snapshot.enabled; nextId_=snapshot.nextId; random_.restoreState(snapshot.randomState);
    return complete;
}

bool WorldVehicles::restoreNativeTrain(const GridMap& map, std::uint32_t head, Kind kind, Composition units) {
    if (!head || head > map.nativeVehicles.size() || units.empty()) return false;
    const auto& record = map.nativeVehicles[head - 1];
    const auto initialPath = network_.resolveNativePath(record, RoadNetwork::Rail);
    if (!initialPath) return false;
    const auto restore = [&](const RoadNetwork::NativePath* path, bool fullPath) {
        const auto current = path->segments[path->at];
        const auto& segments = network_.segments();
        std::uint32_t tail = head;
        for (std::size_t i = 1; i < units.size(); ++i) {
            tail = map.nativeVehicles[tail - 1].nextUnit;
            if (!tail || tail > map.nativeVehicles.size()) return false;
        }
        const auto& rearRecord = map.nativeVehicles[tail - 1];
        const auto rearPath = network_.resolveNativePath(rearRecord, RoadNetwork::Rail);
        Vehicle v;
        v.kind = kind; v.units = units;
        const float expected = v.length() - v.units.back().front - v.units.back().rear;
        std::vector<std::uint32_t> behind;
        std::uint32_t rear = RoadNetwork::kNone;
        float rearDistance = 0;
        float bestError = std::numeric_limits<float>::max();
        // The trailing unit can have no usable route of its own. Resolve its
        // track against the locomotive and the physical length of the consist.
        for (auto candidate : network_.nativeTileSegments(rearRecord.current)) {
            if (segments[candidate].way != RoadNetwork::Rail ||
                rearRecord.distance > segments[candidate].length + 0.1f) continue;
            // Consists entering from the start of a native route record the
            // units outside the track as negative offsets from its first lane.
            if (rearRecord.distance < 0 && (rearRecord.next || !(segments[candidate].flags & RoadNetwork::kPathStart))) continue;
            auto route = network_.route(candidate, current, 0, nullptr, false, false);
            if (path->at && candidate != current && (route.size() < 2 || route[route.size() - 2] != path->segments[path->at - 1])) {
                // The chosen shortest route can approach the locomotive from
                // another switch. Search to the recorded preceding lane.
                route = network_.route(candidate, path->segments[path->at - 1], 0, nullptr, false, false);
                if (!route.empty()) route.push_back(current);
            }
            if (route.empty()) continue;
            const float distance = std::min(rearRecord.distance, segments[candidate].length);
            float span = path->distance - distance;
            for (std::size_t i = 0; i + 1 < route.size(); ++i) span += segments[route[i]].length;
            if (span < -0.1f) continue;
            const float error = std::abs(span - expected);
            if (error >= bestError) continue;
            bestError = error;
            rear = candidate;
            rearDistance = distance;
            behind = std::move(route);
        }
        // A trailing car may retain a longer copy of the locomotive's route.
        // The matching suffix identifies which branch of a junction it took.
        if (behind.empty() && rearRecord.routeAhead.size() > record.routeAhead.size()) {
            const auto offset = rearRecord.routeAhead.size() - record.routeAhead.size() - 1;
            if (rearRecord.routeAhead[offset] == record.current &&
                std::equal(record.routeAhead.begin(), record.routeAhead.end(), rearRecord.routeAhead.begin() + static_cast<std::ptrdiff_t>(offset + 1))) {
                for (auto candidate : network_.nativeTileSegments(rearRecord.current)) {
                    const auto original = network_.resolveNativePath(rearRecord, RoadNetwork::Rail, candidate, true);
                    if (!original || original->segments.size() <= original->at + offset + 1) continue;
                    const auto front = original->at + offset + 1;
                    if (original->segments[front] != current) continue;
                    float span = path->distance - original->distance;
                    for (std::size_t i = original->at; i < front; ++i) span += segments[original->segments[i]].length;
                    const float error = std::abs(span - expected);
                    if (error >= bestError) continue;
                    bestError = error;
                    rear = candidate;
                    rearDistance = original->distance;
                    behind.assign(original->segments.begin() + static_cast<std::ptrdiff_t>(original->at), original->segments.begin() + static_cast<std::ptrdiff_t>(front + 1));
                }
            }
        }
        if (behind.empty()) return false;
        if (rearPath && rearPath->segments[rearPath->at] == rear && rearPath->at)
            behind.insert(behind.begin(), rearPath->segments[rearPath->at - 1]);
        float covered = path->distance;
        for (std::size_t i = 0; i + 1 < behind.size(); ++i) covered += segments[behind[i]].length;
        while (covered < v.length() && rearDistance >= 0) {
            const auto& first = segments[behind.front()];
            auto best = RoadNetwork::kNone;
            float alignment = 0;
            const auto recorded = network_.nativeTileSegments(rearRecord.next);
            for (std::uint32_t i = 0; i < first.previousCount; ++i) {
                const auto previous = network_.previous(first, i);
                if (segments[previous].way != RoadNetwork::Rail ||
                    std::find(behind.begin(), behind.end(), previous) != behind.end()) continue;
                float facing = dot(segments[previous].toTangent, first.fromTangent);
                if (std::find(recorded.begin(), recorded.end(), previous) != recorded.end()) facing += 2;
                if (facing > alignment) { best = previous; alignment = facing; }
            }
            if (best == RoadNetwork::kNone) break;
            behind.insert(behind.begin(), best);
            covered += segments[best].length;
        }
        const auto& ends = kind == Kind::PassengerTrain ? lists_.passengerEnds : lists_.cargoEnds;
        std::vector<std::uint32_t> remaining;
        const auto last = path->segments.back();
        const auto& finalLane = segments[last];
        const bool recordedEnd = fullPath &&
            (finalLane.endFlags & RoadNetwork::kPathEnd ||
             (finalLane.nextCount == 0 && (finalLane.flags & RoadNetwork::kPathEnd)));
        if (recordedEnd) remaining.push_back(last);
        float shortest = recordedEnd ? 0 : std::numeric_limits<float>::max();
        for (auto end : ends) {
            auto route = network_.route(path->segments.back(), end, 0, nullptr, false, false);
            if (route.empty()) continue;
            float distance = 0;
            for (auto segment : route) distance += segments[segment].length;
            if (distance < shortest) { shortest = distance; remaining = std::move(route); }
        }
        // The stored path can end on an ordinary section of track, with no
        // reachable original terminus in the rebuilt network. Keep all of
        // its recorded segments and let the train finish there.
        if (remaining.empty() && fullPath) remaining.push_back(last);
        if (remaining.empty()) return false;
        v.route = std::move(behind);
        const auto front = v.route.size() - 1;
        v.route.insert(v.route.end(), path->segments.begin() + static_cast<std::ptrdiff_t>(path->at + 1), path->segments.end());
        v.route.insert(v.route.end(), remaining.begin() + 1, remaining.end());
        prepare(v);
        v.s = v.starts[front] + path->distance;
        if (v.s + segments[rear].length < v.length() && rearDistance >= 0 &&
            (!(segments[v.route.front()].flags & RoadNetwork::kPathStart) || bestError >= 2)) return false;
        const Vec3 recordedRear = rearDistance < 0
            ? network_.position(rear, 0) + network_.direction(rear, 0) * rearDistance
            : network_.position(rear, rearDistance);
        const Vec3 restoredRear = pointAt(v, v.s - v.length() + v.units.back().front + v.units.back().rear);
        if (ocim::length(recordedRear - restoredRear) > std::max(15.0f, segments[rear].length)) return false;
        v.speed = record.speed * cell_;
        if (kind == Kind::PassengerTrain)
            for (std::size_t k = front + 1; k + 1 < v.route.size(); ++k)
                if (segments[v.route[k]].flags & (RoadNetwork::kPathStop | RoadNetwork::kPathAlternative)) {
                    const float halt = std::min(v.starts[k] + v.length() / 2, v.total);
                    if (halt > v.s + 1 && (v.stops.empty() || halt > v.stops.back() + v.length())) v.stops.push_back(halt);
                }
        const auto& finish = segments[v.route.back()];
        const bool markedStart = finish.nextCount == 0 && (finish.flags & RoadNetwork::kPathEnd) && !(finish.endFlags & RoadNetwork::kPathEnd);
        const bool out = (markedStart ? finish.flags : finish.endFlags) & RoadNetwork::kPathExternal;
        const float end = markedStart ? std::max(v.s, v.starts.back()) : v.total;
        v.end = out ? end + v.length() : end;
        v.standAtEnd = !out;
        // An exact recorded path and closely matching consist can describe
        // trains already close together. Preserve the saved positions and
        // let ordinary braking manage their separation, as with boats.
        if (!clear(v, 0) && (!fullPath || bestError >= 2)) return false;
        v.id = nextId_++;
        vehicles_.push_back(std::move(v));
        return true;
    };
    const auto attempt = [&](const RoadNetwork::NativePath& prefix) {
        // Once the locomotive direction is known, retain its entire original
        // route when possible. A missing track later on may require rebuilding
        // the remainder from the shorter verified prefix.
        const auto complete = network_.resolveNativePath(record, RoadNetwork::Rail, prefix.segments[prefix.at], true);
        if (complete) {
            const std::size_t matched = complete->segments.size() - complete->at - 1;
            if (matched < record.routeAhead.size()) {
                const auto previous = matched ? record.routeAhead[matched - 1] : record.current;
                const auto item = (previous >> 8) - 1;
                // The native long station tracks can omit one or two of the
                // mesh's six-metre segments at the exit. Use the actual
                // connected rails to reach the next recorded tile, and keep
                // its remaining route only when every reference matches.
                if (item < map.items.size() && map.names[map.items[item].name] == "station-track") {
                    GridMap::NativeVehicle rest = record;
                    rest.current = record.routeAhead[matched];
                    rest.next = 0;
                    rest.distance = 0;
                    rest.routeAhead.assign(record.routeAhead.begin() + static_cast<std::ptrdiff_t>(matched + 1), record.routeAhead.end());
                    std::optional<RoadNetwork::NativePath> extended;
                    float shortest = 12.5f;
                    for (auto candidate : network_.nativeTileSegments(rest.current)) {
                        const auto bridge = network_.route(complete->segments.back(), candidate, 0, nullptr, false, false);
                        if (bridge.size() < 3 || bridge.size() > 4) continue;
                        float gap = 0;
                        for (std::size_t i = 1; i + 1 < bridge.size(); ++i) gap += network_.segments()[bridge[i]].length;
                        if (gap >= shortest) continue;
                        const auto suffix = network_.resolveNativePath(rest, RoadNetwork::Rail, candidate, true);
                        if (!suffix || suffix->segments.size() - suffix->at - 1 != rest.routeAhead.size()) continue;
                        shortest = gap;
                        extended = *complete;
                        extended->segments.insert(extended->segments.end(), bridge.begin() + 1, bridge.end() - 1);
                        extended->segments.insert(extended->segments.end(), suffix->segments.begin() + static_cast<std::ptrdiff_t>(suffix->at), suffix->segments.end());
                    }
                    if (extended && restore(&*extended, true)) return true;
                }
            }
            if (restore(&*complete, matched == record.routeAhead.size())) return true;
        }
        if (complete && complete->segments == prefix.segments) return false;
        return restore(&prefix, prefix.segments.size() - prefix.at - 1 == record.routeAhead.size());
    };
    if (attempt(*initialPath)) return true;
    // A station tile contains many parallel and branching rails. The first
    // connected locomotive path may be incompatible with the recorded tail.
    // Try other directions only if they explain at least the same number of
    // forward references, and still pass the consist geometry and clearance checks.
    const auto matched = initialPath->segments.size() - initialPath->at;
    for (auto candidate : network_.nativeTileSegments(record.current)) {
        if (candidate == initialPath->segments[initialPath->at]) continue;
        const auto alternative = network_.resolveNativePath(record, RoadNetwork::Rail, candidate);
        if (!alternative || alternative->segments.size() - alternative->at < matched) continue;
        if (attempt(*alternative)) return true;
        }
    return false;
}

bool WorldVehicles::restoreNativeBoat(const GridMap& map, std::uint32_t head, Composition units) {
    if (!head || head > map.nativeVehicles.size() || units.empty()) return false;
    const auto& record = map.nativeVehicles[head - 1];
    const auto path = network_.resolveNativePath(record, RoadNetwork::Water);
    if (!path) return false;
    const auto& segments = network_.segments();
    const auto current = path->segments[path->at];
    std::uint32_t tail = head;
    for (std::size_t i = 1; i < units.size(); ++i) {
        tail = map.nativeVehicles[tail - 1].nextUnit;
        if (!tail || tail > map.nativeVehicles.size()) return false;
    }
    const auto rear = network_.nativeSegment(map.nativeVehicles[tail - 1].current);
    if (rear == RoadNetwork::kNone || segments[rear].way != RoadNetwork::Water) return false;
    auto behind = network_.route(rear, current, 0, nullptr, false, false);
    if (behind.empty()) return false;
    Vehicle v;
    v.kind = Kind::Boat; v.units = std::move(units);
    const float leadLength = v.units.front().front + v.units.front().rear;
    const float trailingLength = v.length() - leadLength;
    float covered = path->distance;
    for (std::size_t i = 0; i + 1 < behind.size(); ++i) covered += segments[behind[i]].length;
    while (covered < trailingLength) {
        const auto& first = segments[behind.front()];
        auto best = RoadNetwork::kNone;
        float alignment = 0;
        for (std::uint32_t i = 0; i < first.previousCount; ++i) {
            const auto previous = network_.previous(first, i);
            if (segments[previous].way != RoadNetwork::Water || std::find(behind.begin(), behind.end(), previous) != behind.end()) continue;
            const auto facing = dot(segments[previous].toTangent, first.fromTangent);
            if (facing > alignment) { best = previous; alignment = facing; }
        }
        if (best == RoadNetwork::kNone) break;
        behind.insert(behind.begin(), best);
        covered += segments[best].length;
    }
    if (covered < trailingLength && !(segments[behind.front()].flags & RoadNetwork::kPathStart)) return false;
    std::vector<std::uint32_t> remaining;
    auto ends = lists_.boatEnds;
    const Vec3 last = segments[path->segments.back()].to;
    std::sort(ends.begin(), ends.end(), [&](auto a, auto b) {
        return ocim::length(segments[a].to - last) < ocim::length(segments[b].to - last);
    });
    v.route = std::move(behind);
    const auto stern = v.route.size() - 1;
    v.route.insert(v.route.end(), path->segments.begin() + static_cast<std::ptrdiff_t>(path->at + 1), path->segments.end());
    const auto recordedSize = v.route.size();
    // Preserve the saved path. A nearby exit can be connected yet unusable
    // by this hull, so check the entire continuation before accepting it.
    std::optional<Vehicle> savedCourse;
    bool navigable = false;
    for (auto end : ends) {
        remaining = network_.route(path->segments.back(), end, 0, nullptr, false, false);
        if (remaining.empty()) continue;
        v.route.resize(recordedSize);
        v.route.insert(v.route.end(), remaining.begin() + 1, remaining.end());
        prepare(v);
        // The saved distance measures the stern, whereas progress uses the bow.
        v.s = v.starts[stern] + path->distance + leadLength;
        v.speed = record.speed * cell_;
        v.end = boatEnd(v);
        if (!savedCourse && path->segments.size() - path->at - 1 == record.routeAhead.size()) {
            // Validate the actual hull independently of the intended route.
            // A recorded journey may need a detour around a later obstacle.
            Vehicle pose = v;
            pose.end = pose.s;
            if (waterClear(pose)) savedCourse = v;
        }
        if (waterClear(v)) {
            navigable = true;
            break;
        }
    }
    if (!navigable) {
        if (!savedCourse) return false;
        v = std::move(*savedCourse);
    }
    // A complete native route describes a vessel already in the water.
    // Preserve its recorded position even if another hull is too close for
    // a new spawn. The existing obstacle and braking logic separates them.
    // An incomplete reconstruction must still pass the clearance check.
    const bool recorded = path->segments.size() - path->at - 1 == record.routeAhead.size();
    if (!recorded && !clear(v, 0)) return false;
    v.id = nextId_++;
    vehicles_.push_back(std::move(v));
    return true;
}

void WorldVehicles::prepareNativeFlights(const GridMap& map) {
    const Vec3 origin{map.width * map.cellSize * 0.5f, 0, map.depth * map.cellSize * 0.5f};
    for (std::uint32_t i = 0; i < map.nativeVehicles.size(); ++i) {
        const auto& vehicle = map.nativeVehicles[i];
        if (vehicle.flight.empty() || !vehicle.model.starts_with("aircraft")) continue;
        auto& route = nativeFlights_[i + 1];
        for (auto segment : vehicle.flight) {
            segment.from = segment.from + origin;
            segment.to = segment.to + origin;
            segment.speedLimit *= cell_;
            const auto index = network_.addNativeFlight(segment);
            route.push_back(index);
            if (index != RoadNetwork::kNone) dynamicFlightSegments_.insert(index);
        }
    }
    if (!dynamicFlightSegments_.empty()) network_.connect();
}

bool WorldVehicles::restoreNativePlane(const GridMap& map, std::uint32_t head, Composition units) {
    if (!head || head > map.nativeVehicles.size() || units.empty()) return false;
    const auto& record = map.nativeVehicles[head - 1];
    const auto& segments = network_.segments();
    const auto flight = nativeFlights_.find(head);
    const auto dynamic = [&](std::uint32_t ref) {
        const auto index = ref & 0x7fffffffu;
        return ref >= 0x80000000u && flight != nativeFlights_.end() && index < flight->second.size() ? flight->second[index] : RoadNetwork::kNone;
    };
    const auto connected = [&](std::uint32_t a, std::uint32_t b) {
        if (a == RoadNetwork::kNone || b == RoadNetwork::kNone) return false;
        if ((dynamicFlightSegments_.contains(a) || dynamicFlightSegments_.contains(b)) &&
            segments[a].way == RoadNetwork::Runway && segments[b].way == RoadNetwork::Runway &&
            ocim::length(segments[a].to - segments[b].from) < 0.1f) return true;
        for (std::uint32_t i = 0; i < segments[a].nextCount; ++i)
            if (network_.next(segments[a], i) == b) return true;
        return false;
    };
    struct FlightPath {
        std::vector<std::uint32_t> route;
        std::size_t front = 0;
        float error = 0;
    };
    const auto candidates = [&](std::uint32_t ref) {
        std::vector<std::uint32_t> result;
        if (ref >= 0x80000000u) {
            const auto segment = dynamic(ref);
            if (segment != RoadNetwork::kNone) result.push_back(segment);
        } else {
            for (auto segment : network_.nativeTileSegments(ref))
                if (segments[segment].way == RoadNetwork::Runway) result.push_back(segment);
        }
        return result;
    };
    const auto error = [&](std::uint32_t ref, std::uint32_t segment) {
        const auto original = network_.nativeSegment(ref);
        if (original == RoadNetwork::kNone) return 0.0f;
        const auto& a = segments[original];
        const auto& b = segments[segment];
        return ocim::length((a.from + a.to - b.from - b.to) * 0.5f);
    };
    const bool privateFlight = record.current >= 0x80000000u;
    if (record.distance < 0) return false;
    std::map<std::uint32_t, FlightPath> paths;
    const auto rear = candidates(record.next);
    for (auto current : candidates(record.current)) {
        if (!privateFlight && record.distance > segments[current].length + 0.1f) continue;
        FlightPath path;
        path.error = error(record.current, current);
        float best = std::numeric_limits<float>::max();
        for (auto behind : rear) {
            if (!connected(behind, current)) continue;
            const float difference = error(record.next, behind);
            if (difference >= best) continue;
            best = difference;
            path.route = {behind};
        }
        if (!rear.empty() && path.route.empty() && !privateFlight) continue;
        if (!path.route.empty()) path.error += best;
        path.front = path.route.size();
        path.route.push_back(current);
        paths.emplace(current, std::move(path));
    }
    // Airport tiles contain several taxiway and gate branches. Retain all
    // connected possibilities until the subsequent native references identify
    // the correct branch, including the transition from the private flight.
    for (auto ref : record.routeAhead) {
        std::map<std::uint32_t, FlightPath> extended;
        for (auto segment : candidates(ref)) {
            for (const auto& [last, path] : paths) {
                if (!connected(last, segment)) continue;
                const float score = path.error + error(ref, segment);
                const auto found = extended.find(segment);
                if (found != extended.end() && found->second.error <= score) continue;
                auto nextPath = path;
                nextPath.route.push_back(segment);
                nextPath.error = score;
                extended[segment] = std::move(nextPath);
            }
        }
        if (extended.empty()) return false;
        paths = std::move(extended);
    }
    const auto gateAtStart = [&](std::uint32_t segment) {
        const auto& lane = segments[segment];
        return lane.nextCount == 0 && (lane.flags & (RoadNetwork::kPathEnd | RoadNetwork::kPathStop)) ==
            (RoadNetwork::kPathEnd | RoadNetwork::kPathStop);
    };
    std::optional<FlightPath> best;
    for (auto& [last, path] : paths) {
        if (!dynamicFlightSegments_.contains(last) && !(segments[last].endFlags & RoadNetwork::kPathEnd) && !gateAtStart(last)) {
            std::vector<std::uint32_t> remaining;
            float shortest = std::numeric_limits<float>::max();
            auto ends = lists_.gateEnds;
            ends.insert(ends.end(), lists_.runwayEnds.begin(), lists_.runwayEnds.end());
            for (auto end : ends) {
                auto route = network_.route(last, end, 0, nullptr, false, false);
                if (route.empty()) continue;
                float length = 0;
                for (auto segment : route) length += segments[segment].length;
                if (length < shortest) { shortest = length; remaining = std::move(route); }
            }
            if (remaining.empty()) continue;
            path.route.insert(path.route.end(), remaining.begin() + 1, remaining.end());
        }
        if (!best || path.error < best->error) best = std::move(path);
    }
    if (!best) return false;
    Vehicle v;
    v.kind = Kind::Airplane; v.units = std::move(units);
    const auto front = best->front;
    v.route = std::move(best->route);
    const bool inFlight = dynamicFlightSegments_.contains(v.route.back());
    const float distance = record.distance;
    prepare(v);
    // Some in-flight records retain the first private segment reference even
    // once their stored progress has advanced into subsequent segments.
    v.s = v.starts[front] + (privateFlight ? distance : std::min(distance, segments[v.route[front]].length));
    if (v.s > v.total + 0.1f) return false;
    v.speed = record.speed * cell_;
    // A native landing route can include the short lane beyond the gate's
    // END/STOP node. The stop is at the beginning of that final dead end.
    const bool gateBeforeEnd = gateAtStart(v.route.back());
    v.end = gateBeforeEnd ? std::max(v.s, v.starts.back()) : v.total;
    v.standAtEnd = !inFlight && (gateBeforeEnd || (segments[v.route.back()].endFlags & RoadNetwork::kPathStop));
    if (!inFlight && !v.standAtEnd) { v.climbAfter = 175; v.end += kFlight; }
    if (!clear(v)) return false;
    v.id = nextId_++;
    vehicles_.push_back(std::move(v));
    return true;
}

void WorldVehicles::clearNativeVehicles() {
    clear();
    for (auto segment : dynamicFlightSegments_) network_.removeLanes(network_.segments()[segment].lane, 1);
    if (!dynamicFlightSegments_.empty()) network_.connect();
    nativeFlights_.clear();
    dynamicFlightSegments_.clear();
}

void WorldVehicles::appendAgents(std::vector<Agent>& out) const {
    for (const Vehicle& v : vehicles_) appendAgents(v, out);
}

void WorldVehicles::appendAgents(const Vehicle& v, std::vector<Agent>& out) const {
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

} // namespace ocim
