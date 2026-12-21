// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/VehicleMotion.h"
#include "sim/RoadNetwork.h"
#include "sim/WaterGeometry.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace ocim {

// Shared path ownership for both water simulations. Geometry identifies a
// path across the independently numbered graphs. Ownership is retained until
// the stern leaves; prospective reservations are never physical occupancy.
struct WaterPathStep { std::uint32_t path; float start, end; bool intersection = false; };
struct WaterVessel {
    std::uint64_t owner;
    float length;
    int nodes;
    bool standing;
    std::vector<WaterPathStep> path;
    float beam = 0, waiting = 0;
    std::vector<Vec3> hull{};
    std::vector<std::vector<Vec3>> sweep{};
    int exitNodes = 0; ///< Room beyond a junction; excludes braking anticipation.
};

class WaterReservations {
public:
    using Owner = std::uint64_t;
    using Step = WaterPathStep;
    using Vessel = WaterVessel;

    std::uint32_t path(const RoadNetwork& network, std::uint32_t index) {
        const auto& s = network.segments()[index];
        VehicleMotion::Segment key{s.from.x,s.from.y,s.from.z,s.to.x,s.to.y,s.to.z,
            s.fromTangent.x,s.fromTangent.y,s.fromTangent.z,s.toTangent.x,s.toTangent.y,s.toTangent.z,static_cast<float>(s.way)};
        const auto [it, added] = keys_.try_emplace(key, static_cast<std::uint32_t>(paths_.size()));
        if (added) {
            Path p;
            p.from = s.from; p.to = s.to;
            p.enter = s.fromTangent; p.leave = s.toTangent;
            const int count = std::max(1, static_cast<int>(std::ceil(s.length / 1.5f)));
            for (int n = 0; n <= count; ++n) p.points.push_back(network.position(index, s.length * static_cast<float>(n) / static_cast<float>(count)));
            for (auto point : p.points) p.radius = std::max(p.radius, length(point-p.from));
            paths_.push_back(std::move(p));
        }
        return it->second;
    }

    bool free(std::uint32_t pathIndex, Owner owner) {
        if (const auto it = held_.find(pathIndex); it != held_.end() && it->second == owner) return true;
        for (const auto& [otherPath, holder] : held_)
            if (holder != owner) {
                float ownBeam = 0, otherBeam = 0;
                for (const auto& vessel : states_) {
                    if (vessel.owner == owner) ownBeam = vessel.beam;
                    if (vessel.owner == holder) otherBeam = vessel.beam;
                }
                // Claim space for the hull before entering a close parallel
                // branch; the centre lines alone miss a stern swinging out.
                const float room = (owner >> 32) == 1 || (holder >> 32) == 1 ? std::max(1.5f, ownBeam + otherBeam - 0.5f) : 1.5f;
                if (conflict(pathIndex, otherPath, room)) return false;
            }
        return true;
    }

    void update(std::vector<Vessel> vessels) {
        states_ = vessels;
        std::unordered_map<Owner,Owner> blockedBy;
        std::unordered_map<Owner,double> priority;
        for (const auto& v : vessels) {
            priority[v.owner] = static_cast<double>(waited_[v.owner]) + v.waiting*40;
            if (v.standing || v.waiting < 3 || v.hull.empty()) continue;
            for (const auto& pose : v.sweep) {
                for (const auto& other : vessels) {
                    if (other.owner == v.owner || other.hull.empty()) continue;
                    const float room = v.beam+other.beam+0.5f;
                    const float prior = waterHullDistance(v.hull,other.hull,0,room);
                    if (waterHullDistance(pose,other.hull,prior) < prior-0.01f) {
                        blockedBy[v.owner] = other.owner;
                        break;
                    }
                }
                if (blockedBy.contains(v.owner)) break;
            }
        }
        // Someone physically in the way must be able to leave before the
        // waiting vessel reacquires a prospective path across its exit.
        for (std::size_t n = 0; n < vessels.size(); ++n)
            for (const auto& [waiting,blocker] : blockedBy)
                priority[blocker] = std::max(priority[blocker],priority[waiting]+1);
        std::unordered_map<Owner, std::unordered_set<std::uint32_t>> wanted;
        for (const auto& v : vessels) {
            waited_.try_emplace(v.owner, 0);
            int ahead = 0, room = 0;
            for (const auto& s : v.path) {
                if (s.end < -v.length) continue;
                if ((blockedBy.contains(v.owner) || v.waiting >= 3) && s.start > 0) break;
                if (s.end > 0) {
                    if (v.standing && ahead) break;
                    if (ahead >= v.nodes && (room >= (v.exitNodes ? v.exitNodes : v.nodes) || ((v.owner >> 32) == 1 && ahead >= v.nodes + (v.exitNodes ? v.exitNodes : v.nodes)))) break;
                    ++ahead;
                    room = s.intersection ? 0 : room + 1;
                }
                wanted[v.owner].insert(s.path);
            }
        }
        std::erase_if(held_, [&](const auto& h) {
            const auto v = wanted.find(h.second);
            return v == wanted.end() || !v->second.contains(h.first);
        });
        // All existing hulls take precedence over a new forward request.
        for (const auto& v : vessels) for (const auto& s : v.path)
            if (s.start <= 0 && s.end >= -v.length) held_.try_emplace(s.path, v.owner);
        std::stable_sort(vessels.begin(), vessels.end(), [&](const auto& a, const auto& b) {
            return priority[a.owner] > priority[b.owner] || (priority[a.owner] == priority[b.owner] && a.owner < b.owner);
        });
        limits_.clear();
        for (const auto& v : vessels) {
            std::vector<const Step*> request;
            int ahead = 0, room = 0;
            for (const auto& s : v.path) {
                if (s.end <= 0) continue;
                if (v.standing && ahead) break;
                if (ahead >= v.nodes && (room >= (v.exitNodes ? v.exitNodes : v.nodes) || ((v.owner >> 32) == 1 && ahead >= v.nodes + (v.exitNodes ? v.exitNodes : v.nodes)))) break;
                ++ahead;
                room = s.intersection ? 0 : room + 1;
                request.push_back(&s);
            }
            std::vector<bool> available(request.size());
            for (std::size_t k = 0; k < request.size(); ++k)
                available[k] = free(request[k]->path,v.owner);
            float limit = 1e30f;
            for (std::size_t k = 0; k < request.size(); ++k) {
                const auto& s = *request[k];
                // Do not take a junction until there is room on its far side.
                // The engine's consecutive non-intersection counter and last
                // safe reservation index serve the same purpose.
                bool exitFree = true;
                if (s.intersection && !owns(s.path,v.owner)) {
                    int exitRoom = 0;
                    for (std::size_t j = k+1; j < request.size(); ++j) {
                        if (!available[j]) { exitFree = false; break; }
                        exitRoom = request[j]->intersection ? 0 : exitRoom+1;
                        if (exitRoom >= (v.exitNodes ? v.exitNodes : v.nodes)) break;
                    }
                }
                const bool canEnter = available[k] && exitFree;
                if (!canEnter) { limit = std::max(0.0f, s.start - 0.3f); break; }
                held_.try_emplace(s.path, v.owner);
            }
            limits_[v.owner] = limit;
            waited_[v.owner] = limit < 1e29f ? waited_[v.owner] + 1 : 0;
        }
        std::erase_if(waited_, [&](const auto& w) { return !wanted.contains(w.first); });
    }

    void updateGroup(std::uint32_t group, std::vector<Vessel> vessels) {
        auto states = states_;
        std::erase_if(states, [&](const auto& v) { return (v.owner >> 32) == group; });
        for (auto& v : vessels) states.push_back(std::move(v));
        update(std::move(states));
    }

    float limit(Owner owner) const {
        const auto it = limits_.find(owner);
        return it == limits_.end() ? 1e30f : it->second;
    }
    bool owns(std::uint32_t pathIndex, Owner owner) const {
        const auto it = held_.find(pathIndex);
        return it != held_.end() && it->second == owner;
    }
    void release(Owner owner) {
        std::erase_if(held_, [&](const auto& h) { return h.second == owner; });
        limits_.erase(owner);
        waited_.erase(owner);
        std::erase_if(states_, [&](const auto& v) { return v.owner == owner; });
    }
private:
    struct Path { Vec3 from, to, enter, leave; float radius = 0; std::vector<Vec3> points; };
    bool conflict(std::uint32_t a, std::uint32_t b, float room) {
        if (a == b) return true;
        const Vec3 apart = paths_[a].from-paths_[b].from;
        const float reach = paths_[a].radius+paths_[b].radius+room;
        if (dot(apart,apart) > reach*reach) return false;
        const auto key = static_cast<std::uint64_t>(std::min(a,b)) << 32 | std::max(a,b);
        if (const auto it = conflicts_.find(key); it != conflicts_.end()) return it->second < room;
        const auto& p = paths_[a]; const auto& q = paths_[b];
        const bool neighbours = (length(p.to-q.from) < 0.3f && dot(p.leave,q.enter) > 0.5f) ||
                                (length(q.to-p.from) < 0.3f && dot(q.leave,p.enter) > 0.5f);
        const float distance = neighbours ? 1e30f : waterHullDistance(p.points,q.points);
        conflicts_[key] = distance;
        return distance < room;
    }
    std::vector<Vessel> states_;
    std::map<VehicleMotion::Segment, std::uint32_t> keys_;
    std::vector<Path> paths_;
    std::unordered_map<std::uint64_t, float> conflicts_;
    std::unordered_map<std::uint32_t, Owner> held_;
    std::unordered_map<Owner, float> limits_;
    std::unordered_map<Owner, std::uint64_t> waited_;
};
} // namespace ocim
