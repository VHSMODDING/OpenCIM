// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/RoadNetwork.h"

#include "core/Log.h"
#include "core/Text.h"
#include "game/TramRoads.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>

namespace ocim {
namespace {

Vec3 hermite(const RoadNetwork::Segment& s, float t) {
    const float t2 = t * t, t3 = t2 * t;
    const Vec3 chord = s.to - s.from;
    const float l = ocim::length(chord);
    return s.from * (2 * t3 - 3 * t2 + 1) + s.fromTangent * (l * (t3 - 2 * t2 + t)) + s.to * (3 * t2 - 2 * t3) + s.toTangent * (l * (t3 - t2));
}

Vec3 hermiteSlope(const RoadNetwork::Segment& s, float t) {
    const float t2 = t * t;
    const Vec3 chord = s.to - s.from;
    const float l = ocim::length(chord);
    return s.from * (6 * t2 - 6 * t) + s.fromTangent * (l * (3 * t2 - 4 * t + 1)) + s.to * (6 * t - 6 * t2) + s.toTangent * (l * (3 * t2 - 2 * t));
}

// All buses standing at a stop in the saved games, short or long, have their
// front bumper here.
constexpr float kHalt = 5; // metres past the middle of the tile
// Standing metro trains of the saved games (Munich 4, scenarios 5 and 7) have
// their leading unit about 40.5 m past the middle of the station, which also
// puts a train of about 80 m in the middle of the 96 m platform.
constexpr float kMetroHalt = 40.5f;
constexpr float kMonoHalt = 14.0f; ///< Tokyo's monorail, *assumed*: half a train of about 28 m past the middle

float flatDistance(Vec3 a, Vec3 b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z)); }

RoadNetwork::Segment makeSegment(const PathNode& a, const PathNode& b) {
    RoadNetwork::Segment s;
    s.from = a.position;
    s.to = b.position;
    const Vec3 chord = normalize(b.position - a.position);
    // Trust the node's own direction only when it agrees with the lane.
    s.fromTangent = dot(a.forward, chord) > 0.2f ? normalize(a.forward) : chord;
    s.toTangent = dot(b.forward, chord) > 0.2f ? normalize(b.forward) : chord;
    Vec3 p = s.from;
    for (int i = 1; i <= 8; ++i) {
        const Vec3 q = hermite(s, static_cast<float>(i) / 8);
        s.length += length(q - p);
        p = q;
    }
    return s;
}

/// Do two lanes of a tile cross? Lanes with a common end do not count, nor the
/// first metres after a common start: cars follow each other there.
bool lanesConflict(const std::vector<PathNode>& a, const std::vector<PathNode>& b) {
    if (flatDistance(a.back().position, b.back().position) < 0.6f) return false;
    const auto sample = [](const std::vector<PathNode>& lane) {
        std::vector<Vec3> out;
        for (std::size_t i = 0; i + 1 < lane.size(); ++i) {
            const auto s = makeSegment(lane[i], lane[i + 1]);
            const int steps = std::max(1, static_cast<int>(s.length));
            for (int k = 0; k < steps; ++k) out.push_back(hermite(s, static_cast<float>(k) / static_cast<float>(steps)));
        }
        out.push_back(lane.back().position);
        return out;
    };
    const std::vector<Vec3> pa = sample(a), pb = sample(b);
    std::vector<Vec3> splits;
    for (const Vec3& start : {a.front().position, b.front().position}) {
        const auto touches = [&](const std::vector<PathNode>& l) {
            return std::any_of(l.begin(), l.end() - 1, [&](const PathNode& n) { return flatDistance(n.position, start) < 0.3f; });
        };
        if (touches(a) && touches(b)) splits.push_back(start);
    }
    for (const Vec3& p : pa)
        for (const Vec3& q : pb)
            if (flatDistance(p, q) < 2.0f && std::abs(p.y - q.y) < 2.5f &&
                std::none_of(splits.begin(), splits.end(), [&](const Vec3& s) { return flatDistance(p, s) < 7 && flatDistance(q, s) < 7; }))
                return true;
    return false;
}

} // namespace

bool isCarRoad(const ObjectDef& def) {
    return def.type == "GRID_ITEM_SMALL_ROAD" || def.type == "GRID_ITEM_LARGE_ROAD" || def.type == "GRID_ITEM_AVENUE_ROAD" ||
           def.type == "GRID_ITEM_EXPRESS_ROAD" || def.type == "GRID_ITEM_GROUND_RAMP" || def.type == "GRID_ITEM_ELEVATED_RAMP";
}

bool isMonorail(const ObjectDef& def) {
    return def.variation == 1 && (def.type == "GRID_ITEM_ELEVATED_METRO" || def.type == "GRID_ITEM_SMALL_TRAM");
}

bool isTramTrack(const ObjectDef& def) {
    return (def.type == "GRID_ITEM_SMALL_TRAM" || def.type == "GRID_ITEM_LARGE_TRAM" || def.type == "GRID_ITEM_AVENUE_TRAM") && !isMonorail(def);
}

bool isMetroTrack(const ObjectDef& def) {
    return (def.type == "GRID_ITEM_SUBWAY_METRO" || def.type == "GRID_ITEM_GROUND_METRO" || def.type == "GRID_ITEM_ELEVATED_METRO" ||
            def.type == "GRID_ITEM_METRO_STATION") &&
           !isMonorail(def);
}

bool isDockPlatform(const ObjectDef& def) { return def.type == "GRID_ITEM_DOCK" && def.stop; }

bool isHeliport(const ObjectDef& def) { return def.type == "GRID_ITEM_HELIPORT"; }

std::uint16_t RoadNetwork::pathFlags(std::string_view f) {
    // Each name ends at a separator, so that GRID_PATH_STOP is not read in
    // GRID_PATH_ALTERNATIVE_STOP's tail and the reverse.
    const auto has = [f](std::string_view name) {
        for (std::size_t at = f.find(name); at != std::string_view::npos; at = f.find(name, at + 1)) {
            const bool before = at == 0 || !(std::isalnum(static_cast<unsigned char>(f[at - 1])) || f[at - 1] == '_');
            const std::size_t end = at + name.size();
            const bool after = end == f.size() || !(std::isalnum(static_cast<unsigned char>(f[end])) || f[end] == '_');
            if (before && after) return true;
        }
        return false;
    };
    std::uint16_t flags = 0;
    if (has("GRID_PATH_START")) flags |= kPathStart;
    if (has("GRID_PATH_END")) flags |= kPathEnd;
    if (has("GRID_PATH_STOP")) flags |= kPathStop;
    if (has("GRID_PATH_ALTERNATIVE_STOP")) flags |= kPathAlternative;
    if (has("GRID_PATH_PARK")) flags |= kPathPark;
    if (has("GRID_PATH_EXTERNAL")) flags |= kPathExternal;
    if (has("GRID_PATH_TRAIN_TRACK")) flags |= kPathTrain;
    if (has("GRID_PATH_RUNWAY")) flags |= kPathRunway;
    if (has("GRID_PATH_IGNORE_TRAFFIC")) flags |= kPathFast;
    return flags;
}

std::vector<RoadNetwork::TileLane> RoadNetwork::tileLanes(const std::vector<PathNode>& nodes, std::string_view script, std::string_view prefix) {
    std::map<std::string, std::map<int, PathNode>> groups; // "a" -> { 0: t-a0, 1: t-a1 ... }
    for (const PathNode& n : nodes) {
        if (!n.name.starts_with(prefix)) continue;
        std::size_t digits = 2;
        while (digits < n.name.size() && (n.name[digits] < '0' || n.name[digits] > '9')) ++digits;
        if (digits == 2 || digits == n.name.size()) continue;
        groups[n.name.substr(2, digits - 2)][std::atoi(n.name.c_str() + digits)] = n;
    }
    std::vector<TileLane> lanes;
    for (const auto& [name, points] : groups) {
        if (points.size() < 2) continue;
        // this.setPathFlags("t-e1", GRID_PATH_LANE_CHANGE | ...);
        const auto flags = [&script, prefix, &letter = name](int index) -> std::string_view {
            const std::size_t at = script.find("setPathFlags(\"" + std::string(prefix) + letter + std::to_string(index) + "\"");
            return at == std::string_view::npos ? std::string_view() : script.substr(at, script.find(';', at) - at);
        };
        TileLane lane;
        for (const auto& [number, p] : points) {
            lane.points.push_back(p);
            lane.flags.push_back(pathFlags(flags(number)));
            if (number == points.rbegin()->first) break;
            const std::string_view f = flags(number);
            const bool crossing = f.find("GRID_PATH_INTERSECTION") != std::string_view::npos;
            if (lane.points.size() > 1 && crossing != lane.intersection) {
                lanes.push_back(lane);
                lane = {};
                lane.points.push_back(p);
                lane.flags.push_back(pathFlags(f));
            }
            lane.intersection = crossing;
            lane.stops.push_back(f.find("GRID_PATH_STOP") != std::string_view::npos ? 1 : f.find("GRID_PATH_ALTERNATIVE_STOP") != std::string_view::npos ? 2 : 0);
            lane.laneChange = lane.laneChange || f.find("GRID_PATH_LANE_CHANGE") != std::string_view::npos;
            lane.turnIn = lane.turnIn || f.find("GRID_PATH_END") != std::string_view::npos;
            lane.turnOut = lane.turnOut || f.find("GRID_PATH_START") != std::string_view::npos;
        }
        lanes.push_back(std::move(lane));
    }
    for (std::uint32_t i = 0; i < lanes.size(); ++i)
        for (std::uint32_t j = i + 1; j < lanes.size(); ++j)
            if (lanes[i].intersection && lanes[j].intersection && lanesConflict(lanes[i].points, lanes[j].points)) {
                lanes[i].conflicts.push_back(j);
                lanes[j].conflicts.push_back(i);
            }
    return lanes;
}

void RoadNetwork::addTile(const std::vector<TileLane>& lanes, Vec3 position, float yaw, float speedLimit, Way way) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    const auto turn = [&](Vec3 v) { return Vec3{v.x * c + v.z * s, v.y, v.z * c - v.x * s}; };
    const auto base = static_cast<std::uint32_t>(lanes_.size());
    std::uint32_t turnIn = kNone, turnOut = kNone;
    for (const TileLane& source : lanes) {
        Lane lane;
        lane.laneChange = source.laneChange;
        lane.intersection = source.intersection;
        lane.way = way;
        lane.firstSegment = static_cast<std::uint32_t>(segments_.size());
        lane.firstConflict = static_cast<std::uint32_t>(conflicts_.size());
        lane.conflictCount = static_cast<std::uint32_t>(source.conflicts.size());
        for (const std::uint32_t other : source.conflicts) conflicts_.push_back(base + other);
        const auto place = [&](PathNode n) {
            n.position = turn(n.position) + position;
            n.forward = turn(n.forward);
            return n;
        };
        for (std::size_t i = 0; i + 1 < source.points.size(); ++i) {
            Segment seg = makeSegment(place(source.points[i]), place(source.points[i + 1]));
            if (seg.length < 0.05f) continue;
            seg.lane = static_cast<std::uint32_t>(lanes_.size());
            // Comfortable cornering: v^2 / r below about 2.5 m/s^2.
            seg.speedLimit = speedLimit;
            seg.stop = i < source.stops.size() ? source.stops[i] : 0;
            seg.way = way;
            if (i + 1 < source.flags.size()) {
                seg.flags = source.flags[i];
                seg.endFlags = source.flags[i + 1];
            }
            fastest_ = std::max(fastest_, speedLimit);
            segments_.push_back(seg);
            ++lane.segmentCount;
        }
        if (lane.segmentCount && source.turnIn) turnIn = lane.firstSegment + lane.segmentCount - 1;
        if (lane.segmentCount && source.turnOut) turnOut = lane.firstSegment;
        lanes_.push_back(lane);
    }
    if (turnIn != kNone && turnOut != kNone) turns_[turnIn] = turnOut;
}

void RoadNetwork::addStopSites(std::size_t firstSegment, Vec3 position, float yaw, StopSite::Road road, bool diagonal) {
    // Middle of the shelter from the middle of the tile, for a vehicle that
    // goes towards +x (or between +x and -z on a diagonal).
    // Trams run in the middle of an avenue: their stops stand 4.5 m from it.
    const bool tram = firstSegment < segments_.size() && segments_[firstSegment].way == Tram;
    const float across = road == StopSite::Road::Small ? 3.0f : road == StopSite::Road::Large ? 6.0f : tram ? 4.5f : 10.5f;
    const Vec3 side = diagonal ? Vec3{3, 0, 3} : Vec3{0, 0, across};
    for (std::size_t i = firstSegment; i + 1 < segments_.size(); ++i) {
        const Segment &before = segments_[i], &after = segments_[i + 1];
        if (before.stop != 1 || after.lane != before.lane) continue;
        StopSite site;
        site.segment = static_cast<std::uint32_t>(i + 1);
        site.halt = std::min(kHalt, after.length - 0.2f);
        site.road = road;
        site.diagonal = diagonal;
        site.way = after.way;
        // The other direction uses the same model turned round.
        const Vec3 d = after.to - before.from;
        const float along = d.x * std::cos(yaw) - d.z * std::sin(yaw);
        site.yaw = along > 0 ? yaw : yaw + kPi;
        const float c = std::cos(site.yaw), s = std::sin(site.yaw);
        site.position = position + Vec3{side.x * c + side.z * s, 0, side.z * c - side.x * s};
        // On a slope the tile's origin is not at the height of its middle. The
        // pavement is 0.2 m above the lanes of a road; those of rails are at
        // its height already (the saved maps' tram stops stand there).
        site.position.y = tram ? before.to.y : std::max(position.y, before.to.y + 0.2f);
        stopSites_.push_back(site);
    }
}

void RoadNetwork::addPlatforms(std::size_t firstSegment, Way way, float halt0) {
    // A station has two tracks. On each, a lane flagged GRID_PATH_STOP ends in
    // the middle of the station, and one flagged GRID_PATH_ALTERNATIVE_STOP
    // comes the other way to the same point.
    // Tokyo's monorail station flags the stretch each way along a track
    // instead (GRID_PATH_STOP | GRID_PATH_FIND_ALTERNATIVE one way,
    // GRID_PATH_ALTERNATIVE_STOP back over it): its trains turn round there,
    // its dead ends having no lanes (*assumed* from those flags).
    const std::size_t firstSite = stopSites_.size();
    std::vector<std::uint32_t> flagged; // the flagged segment of each site made here
    for (std::size_t i = firstSegment; i < segments_.size(); ++i) {
        const Segment& before = segments_[i];
        if (!before.stop) continue;
        // The front of the train goes on, along the same lane or the one of
        // the station that starts where the flagged segment ends.
        const auto follows = [&](std::size_t from, std::size_t candidate) {
            const Segment &a = segments_[from], &b = segments_[candidate];
            return b.lane == a.lane ? candidate == from + 1 : flatDistance(a.to, b.from) < 0.3f && dot(a.toTangent, b.fromTangent) > 0.5f;
        };
        const auto nextOf = [&](std::size_t from) {
            if (from + 1 < segments_.size() && segments_[from + 1].lane == segments_[from].lane) return from + 1;
            for (std::size_t k = firstSegment; k < segments_.size(); ++k)
                if (segments_[k].lane != segments_[from].lane && follows(from, k)) return k;
            return segments_.size();
        };
        std::size_t at = nextOf(i);
        float halt = way == Metro ? kMetroHalt : halt0;
        if (at == segments_.size()) {
            // A heliport has one lane, flagged GRID_PATH_STOP: the helicopter
            // comes down at its start and stands at its end.
            if (way != Air) continue;
            at = i;
            halt = before.length;
        }
        for (std::size_t n = nextOf(at); halt > segments_[at].length && n < segments_.size(); n = nextOf(at)) {
            halt -= segments_[at].length;
            at = n;
        }
        halt = std::min(halt, segments_[at].length - 0.2f);
        auto same = std::find_if(stopSites_.begin() + static_cast<std::ptrdiff_t>(firstSite), stopSites_.end(),
                                 [&](const StopSite& s) { return flatDistance(s.position, before.to) < 1; });
        bool reversed = false;
        if (same != stopSites_.end() && way == Metro) {
            const auto& other = segments_[flagged[static_cast<std::size_t>(same - stopSites_.begin()) - firstSite]];
            // Both stop flags can end at the same platform midpoint, one
            // from each direction. They need a cab change just as the
            // flags on coincident reversed segments do.
            reversed = other.stop != before.stop && dot(other.toTangent, before.toTangent) < -0.5f;
        }
        if (same == stopSites_.end())
            for (std::size_t k = 0; k < flagged.size(); ++k) {
                const Segment& other = segments_[flagged[k]];
                if (other.stop != before.stop && flatDistance(other.from, before.to) < 0.3f && flatDistance(other.to, before.from) < 0.3f) {
                    same = stopSites_.begin() + static_cast<std::ptrdiff_t>(firstSite + k);
                    reversed = true;
                    break;
                }
            }
        if (same == stopSites_.end()) {
            flagged.push_back(static_cast<std::uint32_t>(i));
            StopSite site;
            site.segment = static_cast<std::uint32_t>(at);
            site.halt = halt;
            site.position = before.to;
            const Vec3 d = before.to - before.from;
            site.yaw = std::atan2(-d.z, d.x);
            site.way = way;
            stopSites_.push_back(site);
        } else if (same->alternative == kNone) {
            same->alternative = static_cast<std::uint32_t>(at);
            same->alternativeHalt = halt;
            if (before.stop == 1) {
                std::swap(same->segment, same->alternative);
                std::swap(same->halt, same->alternativeHalt);
            }
            if (reversed) {
                turns_[same->segment] = same->alternative;
                turns_[same->alternative] = same->segment;
                if (way == Metro) {
                    stationTurns_.insert(same->segment);
                    stationTurns_.insert(same->alternative);
                }
            }
        }
    }
}

void RoadNetwork::connect() {
    landmarksReady_ = false;
    constexpr float kCell = 1.0f;
    const auto key = [](int x, int z) { return static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32 | static_cast<std::uint32_t>(z); };
    const auto cellOf = [](float v) { return static_cast<int>(std::floor(v / kCell)); };
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> starts;
    for (std::uint32_t i = 0; i < segments_.size(); ++i)
        if (!lanes_[segments_[i].lane].removed) starts[key(cellOf(segments_[i].from.x), cellOf(segments_[i].from.z))].push_back(i);
    // The dead ends of tram rails: the original's dead end pieces have no
    // lane, so a tram could only come back by a loop. OpenCiM turns it there
    // as a metro at a buffer stop: from the end of the lane coming in to the
    // start of the one going out on the other track, changing cab. Found
    // again each time, so a dead end that becomes a loop or a longer line
    // loses its turn.
    // A terminus's crossover runs flat in its model, over the pieces behind
    // the dead end, which may be slopes: each of its points takes the height
    // of the nearest rails, on either side of it.
    for (const std::uint32_t l : crossovers_) {
        const Lane& lane = lanes_[l];
        if (lane.removed) continue;
        // From the dead end on, rails at about the height of the point before
        // (not a bridge above, nor a tunnel below).
        const auto height = [&](Vec3 p, float before) {
            float best = 6.0f, y = before;
            for (int dx = -8; dx <= 8; ++dx)
                for (int dz = -8; dz <= 8; ++dz)
                    if (const auto it = starts.find(key(cellOf(p.x) + dx, cellOf(p.z) + dz)); it != starts.end())
                        for (const std::uint32_t j : it->second) {
                            const Segment& t = segments_[j];
                            if (t.way != Tram || t.lane == l) continue;
                            if (std::find(crossovers_.begin(), crossovers_.end(), t.lane) != crossovers_.end()) continue;
                            const float fx = t.to.x - t.from.x, fz = t.to.z - t.from.z, f2 = fx * fx + fz * fz;
                            const float k = f2 > 0 ? std::clamp(((p.x - t.from.x) * fx + (p.z - t.from.z) * fz) / f2, 0.0f, 1.0f) : 0.0f;
                            const Vec3 q = t.from + (t.to - t.from) * k;
                            if (const float d = flatDistance(p, q); d < best && std::abs(q.y - before) < 3.0f) best = d, y = q.y;
                        }
            return y;
        };
        for (std::uint32_t i = lane.firstSegment; i < lane.firstSegment + lane.segmentCount; ++i) {
            Segment& s = segments_[i];
            const float flat = std::sqrt(std::max(s.length * s.length - (s.to.y - s.from.y) * (s.to.y - s.from.y), 0.0f));
            if (i == lane.firstSegment) s.from.y = height(s.from, s.from.y);
            else s.from.y = segments_[i - 1].to.y;
            s.to.y = height(s.to, s.from.y);
            const float rise = s.to.y - s.from.y;
            s.length = std::sqrt(flat * flat + rise * rise);
            for (Vec3* t : {&s.fromTangent, &s.toTangent}) {
                const float across = std::hypot(t->x, t->z);
                if (across > 0 && flat > 0) *t = normalize(Vec3{t->x / across, rise / flat, t->z / across});
            }
        }
    }
    for (const std::uint32_t i : tramTurns_) turns_.erase(i);
    tramTurns_.clear();
    {
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> ends;
        for (std::uint32_t i = 0; i < segments_.size(); ++i)
            if (segments_[i].way == Tram && !lanes_[segments_[i].lane].removed) ends[key(cellOf(segments_[i].to.x), cellOf(segments_[i].to.z))].push_back(i);
        const auto around = [&](const std::unordered_map<std::uint64_t, std::vector<std::uint32_t>>& index, Vec3 p, int reach, const auto& test) {
            for (int dx = -reach; dx <= reach; ++dx)
                for (int dz = -reach; dz <= reach; ++dz)
                    if (const auto it = index.find(key(cellOf(p.x) + dx, cellOf(p.z) + dz)); it != index.end())
                        for (const std::uint32_t j : it->second)
                            if (test(j)) return j;
            return kNone;
        };
        const auto follows = [&](const Segment& a, const Segment& b) {
            return flatDistance(a.to, b.from) < 0.6f && std::abs(a.to.y - b.from.y) < 1.0f && dot(a.toTangent, b.fromTangent) > 0.5f;
        };
        for (std::uint32_t i = 0; i < segments_.size(); ++i) {
            const Segment& s = segments_[i];
            if (s.way != Tram || lanes_[s.lane].removed || turns_.contains(i)) continue;
            if (around(starts, s.to, 1, [&](std::uint32_t j) { return segments_[j].way == Tram && follows(s, segments_[j]); }) != kNone) continue;
            // The other track: the nearest lane that starts beside this end,
            // the other way, that nothing leads into and that leads on (the
            // terminus's crossover when it joins the track before, else the
            // other track itself).
            std::uint32_t out = kNone;
            float nearest = 10.0f;
            around(starts, s.to, 10, [&](std::uint32_t j) {
                const Segment& t = segments_[j];
                const float d = flatDistance(s.to, t.from);
                if (t.way != Tram || d >= nearest || std::abs(s.to.y - t.from.y) > 1.0f || dot(s.toTangent, t.fromTangent) > -0.7f) return false;
                if (around(ends, t.from, 1, [&](std::uint32_t k) { return follows(segments_[k], t); }) != kNone) return false;
                const Lane& lane = lanes_[t.lane];
                const Segment& last = segments_[lane.firstSegment + lane.segmentCount - 1];
                if (around(starts, last.to, 1, [&](std::uint32_t k) { return segments_[k].lane != t.lane && segments_[k].way == Tram && follows(last, segments_[k]); }) == kNone) return false;
                nearest = d;
                out = j;
                return false; // look at them all
            });
            if (out == kNone) continue;
            turns_[i] = out;
            tramTurns_.insert(i);
        }
    }
    next_.clear();
    opposite_.assign(segments_.size(), kNone);
    for (std::uint32_t i = 0; i < segments_.size(); ++i) {
        Segment& s = segments_[i];
        s.firstNext = static_cast<std::uint32_t>(next_.size());
        for (int dx = -1; dx <= 1; ++dx)
            for (int dz = -1; dz <= 1; ++dz) {
                const auto it = starts.find(key(cellOf(s.to.x) + dx, cellOf(s.to.z) + dz));
                if (it == starts.end()) continue;
                for (const std::uint32_t j : it->second) {
                    const Segment& t = segments_[j];
                    if (s.way == Metro && t.way == Metro && !lanes_[s.lane].removed &&
                        length(s.to - t.from) < 0.35f && length(s.from - t.to) < 0.35f &&
                        dot(s.toTangent, t.fromTangent) < -0.9f && dot(s.fromTangent, t.toTangent) < -0.9f)
                        opposite_[i] = j;
                    // Helicopters climb and come down steeply; the platform
                    // of a dock may stand a little above the waterway.
                    const float rise = s.way == Water ? 2.0f : 1.0f;
                    if (s.way == t.way && !accessEnds_.contains(i) && !accessStarts_.contains(j) && flatDistance(s.to, t.from) < 0.6f && std::abs(s.to.y - t.from.y) < rise &&
                        (s.way == Air || dot(s.toTangent, t.fromTangent) > 0.5f)) {
                        next_.push_back(j);
                    }
                }
            }
        if (const auto turn = turns_.find(i); turn != turns_.end() && !lanes_[segments_[turn->second].lane].removed) next_.push_back(turn->second);
        s.nextCount = static_cast<std::uint32_t>(next_.size()) - s.firstNext;
    }
    for (const std::uint32_t n : next_) ++segments_[n].previousCount;
    std::uint32_t first = 0;
    for (Segment& s : segments_) {
        s.firstPrevious = first;
        first += std::exchange(s.previousCount, 0u);
    }
    previous_.resize(first);
    for (std::uint32_t i = 0; i < segments_.size(); ++i)
        for (std::uint32_t k = 0; k < segments_[i].nextCount; ++k) {
            Segment& t = segments_[next(segments_[i], k)];
            previous_[t.firstPrevious + t.previousCount++] = i;
        }
    // Between a tram dead end and the point where its crossover joins the
    // other track, that track is never driven: a stop there is served from
    // the track beside it, the other way, as a metro platform is.
    for (const std::uint32_t i : tramAlternatives_) stopSites_[i].alternative = kNone;
    tramAlternatives_.clear();
    const auto unreached = [&](std::uint32_t i) {
        for (int n = 0; n < 64; ++n) {
            const Segment& s = segments_[i];
            if (s.previousCount != 1) return s.previousCount == 0;
            i = previous_[s.firstPrevious];
        }
        return false;
    };
    for (std::uint32_t k = 0; k < stopSites_.size(); ++k) {
        StopSite& site = stopSites_[k];
        if (site.way != Tram || site.removed || site.alternative != kNone || !unreached(site.segment)) continue;
        const Segment& at = segments_[site.segment];
        const Vec3 middle = (at.from + at.to) * 0.5f;
        float nearest = 12.0f;
        for (int dx = -12; dx <= 12; ++dx)
            for (int dz = -12; dz <= 12; ++dz)
                if (const auto it = starts.find(key(cellOf(middle.x) + dx, cellOf(middle.z) + dz)); it != starts.end())
                    for (const std::uint32_t j : it->second) {
                        const Segment& t = segments_[j];
                        const float d = flatDistance(middle, (t.from + t.to) * 0.5f);
                        if (t.way != Tram || d >= nearest || std::abs(t.from.y - at.from.y) > 1.0f || dot(t.fromTangent, at.fromTangent) > -0.7f || unreached(j)) continue;
                        nearest = d;
                        site.alternative = j;
                        site.alternativeHalt = std::min(site.halt, t.length - 0.2f);
                    }
        if (site.alternative != kNone) tramAlternatives_.insert(k);
    }
    findCrossings();
}

void RoadNetwork::findCrossings() {
    // Rails lie on a street as pieces of their own: neither script names the
    // other's lanes. Those that come within a car's width of each other
    // without going the same way cannot be used at once. Along the same way
    // the vehicles follow each other instead (Traffic::besideGap), except
    // at a terminus where the departure track must be clear for a cab change.
    constexpr float kWidth = 1.6f, kStep = 1.0f, kCell = 2.0f, kSameWay = 0.95f;
    struct Point { Vec3 at, way; std::uint32_t lane; bool crossover; };
    const auto cellOf = [](float v) { return static_cast<std::int32_t>(std::floor(v / kCell)); };
    const auto key = [](std::int32_t x, std::int32_t z) { return static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32 | static_cast<std::uint32_t>(z); };
    for (Lane& l : lanes_) {
        l.firstCrossing = l.crossingCount = 0;
        l.singleTrack = kNone;
    }
    crossings_.clear();
    std::unordered_map<std::uint64_t, std::vector<Point>> rails;
    const auto along = [&](std::uint32_t i, const auto& visit) {
        const Segment& s = segments_[i];
        const int n = std::max(1, static_cast<int>(std::ceil(s.length / kStep)));
        for (int k = 0; k <= n; ++k) {
            const float at = s.length * static_cast<float>(k) / static_cast<float>(n);
            visit(position(i, at), direction(i, at));
        }
    };
    std::unordered_set<std::uint32_t> turnaroundLanes(crossovers_.begin(), crossovers_.end());
    for (const auto& [from, to] : turns_)
        if (segments_[from].way == Tram) turnaroundLanes.insert(segments_[to].lane);
    for (std::uint32_t i = 0; i < segments_.size(); ++i) {
        const auto lane = segments_[i].lane;
        if (segments_[i].way != Tram || lanes_[lane].removed) continue;
        const bool crossover = turnaroundLanes.contains(lane);
        along(i, [&](Vec3 p, Vec3 way) { rails[key(cellOf(p.x), cellOf(p.z))].push_back({p, way, lane, crossover}); });
    }
    if (rails.empty()) return;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs;
    for (std::uint32_t i = 0; i < segments_.size(); ++i) {
        const Segment& s = segments_[i];
        if ((s.way != Road && !reservedTramLanes_.contains(s.lane)) || lanes_[s.lane].removed) continue;
        // Most streets have no rails: look at the segment's own cells first.
        const auto first = cellOf(std::min(s.from.x, s.to.x) - 2), last = cellOf(std::max(s.from.x, s.to.x) + 2);
        const auto top = cellOf(std::min(s.from.z, s.to.z) - 2), bottom = cellOf(std::max(s.from.z, s.to.z) + 2);
        bool any = false;
        for (auto x = first; x <= last && !any; ++x)
            for (auto z = top; z <= bottom && !any; ++z) any = rails.contains(key(x, z));
        if (!any) continue;
        along(i, [&](Vec3 p, Vec3 way) {
            for (int dx = -1; dx <= 1; ++dx)
                for (int dz = -1; dz <= 1; ++dz) {
                    const auto it = rails.find(key(cellOf(p.x) + dx, cellOf(p.z) + dz));
                    if (it == rails.end()) continue;
                    for (const Point& r : it->second)
                        if (r.lane != s.lane && flatDistance(p, r.at) < kWidth && std::abs(p.y - r.at.y) < 1.5f && (r.crossover || way.x * r.way.x + way.z * r.way.z < kSameWay)) {
                            pairs.emplace_back(s.lane, r.lane);
                            pairs.emplace_back(r.lane, s.lane);
                        }
                }
        });
    }
    // Reserve a whole single-track section, including when a tram stops
    // halfway along it. Otherwise two opposing services could each enter
    // an empty half and become stuck facing one another at the next stop.
    std::unordered_map<std::uint32_t, std::vector<std::pair<std::uint32_t, bool>>> shared;
    const auto link = [&](std::uint32_t a, std::uint32_t b, bool opposite) {
        if (lanes_[a].removed || lanes_[b].removed) return;
        shared[a].emplace_back(b, opposite);
        shared[b].emplace_back(a, opposite);
    };
    for (const auto& [a, b] : reservedTramPairs_) link(a, b, true);
    for (const auto a : reservedTramLanes_) {
        const Lane& lane = lanes_[a];
        if (lane.removed || !lane.segmentCount) continue;
        const Segment& last = segments_[lane.firstSegment + lane.segmentCount - 1];
        for (std::uint32_t n = 0; n < last.nextCount; ++n) {
            const Segment& after = segments_[next(last, n)];
            if (reservedTramLanes_.contains(after.lane) && dot(last.toTangent, after.fromTangent) > 0.5f) link(a, after.lane, false);
        }
    }
    std::unordered_map<std::uint32_t, bool> direction;
    for (const auto& [start, neighbours] : shared) {
        (void)neighbours;
        if (direction.contains(start)) continue;
        std::array<std::vector<std::uint32_t>, 2> sides;
        std::vector<std::uint32_t> open{start};
        direction[start] = false;
        for (std::size_t n = 0; n < open.size(); ++n) {
            const auto lane = open[n];
            sides[direction.at(lane)].push_back(lane);
            for (const auto& [other, opposite] : shared.at(lane))
                if (!direction.contains(other)) {
                    direction[other] = direction.at(lane) != opposite;
                    open.push_back(other);
                }
        }
        if (!sides[1].empty())
            for (const auto lane : open) lanes_[lane].singleTrack = start;
        // At a single-track terminus even a following tram would block
        // the first one's return. Reserve both directions up to the split,
        // including the very same lane when launching at the terminus.
        const bool terminal = std::any_of(open.begin(), open.end(), [&](auto i) {
            const Lane& lane = lanes_[i];
            return tramTurns_.contains(lane.firstSegment + lane.segmentCount - 1);
        });
        if (terminal && !sides[1].empty())
            for (const auto& side : sides)
                for (auto a : side) for (auto b : side) pairs.emplace_back(a, b);
        for (const auto a : sides[0]) for (const auto b : sides[1]) {
            pairs.emplace_back(a, b);
            pairs.emplace_back(b, a);
        }
    }
    std::sort(pairs.begin(), pairs.end());
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    for (const auto& [lane, other] : pairs) {
        Lane& l = lanes_[lane];
        if (!l.crossingCount++) l.firstCrossing = static_cast<std::uint32_t>(crossings_.size());
        crossings_.push_back(other);
    }
}

RoadNetwork RoadNetwork::build(const Vfs& vfs, const City& city) {
    RoadNetwork network;
    std::unordered_map<const ObjectDef*, std::vector<TileLane>> tiles, access;
    std::vector<std::uint32_t> roadSegments;
    std::vector<std::pair<std::uint32_t, bool>> garageConnections;
    const bool roadAccess = city.map.usesRoadAccess();
    for (const Placement& p : city.placements) {
        const bool garage = roadAccess && (p.def->name == "pgarage" || p.def->name == "pgarageb");
        const bool roadProp = roadAccess && (p.def->name == "station-road" || p.def->name == "army-gate" || p.def->name.starts_with("lombard-street-"));
        if ((!garage && !roadProp && !isCarRoad(*p.def) && !isTramTrack(*p.def) && !isMetroTrack(*p.def) && !isMonorail(*p.def) && !isDockPlatform(*p.def) && !isHeliport(*p.def)) ||
            p.def->generatedDiagonal)
            continue;
        const auto [it, added] = tiles.try_emplace(p.def);
        if (added) {
            try {
                const std::string script = stripExtension(p.def->meshPath) + ".script";
                const auto nodes = ObjectMesh::parse(vfs.read(p.def->meshPath)).nodes;
                const auto code = vfs.exists(script) ? stripComments(vfs.readText(script)) : "";
                if (garage) {
                    it->second = tileLanes(nodes, code, "e-");
                    auto exits = tileLanes(nodes, code, "s-");
                    const auto firstExit = static_cast<std::uint32_t>(it->second.size());
                    for (auto& exit : exits) for (auto& conflict : exit.conflicts) conflict += firstExit;
                    it->second.insert(it->second.end(), exits.begin(), exits.end());
                } else {
                    it->second = tileLanes(nodes, code);
                    if (roadAccess && (isCarRoad(*p.def) || roadProp)) {
                        auto starts = tileLanes(nodes, code, "s-");
                        auto ends = tileLanes(nodes, code, "e-");
                        auto& extra = access[p.def];
                        extra = std::move(starts);
                        extra.insert(extra.end(), ends.begin(), ends.end());
                        for (auto& lane : extra) {
                            lane.turnIn = lane.turnOut = false;
                            lane.conflicts.clear();
                        }
                    }
                }
            } catch (const std::exception& e) {
                log::warning("lanes of " + p.def->name + ": " + e.what());
            }
        }
        if (garage) {
            const auto firstLane = static_cast<std::uint32_t>(network.lanes_.size());
            network.addTile(it->second, p.position, p.yaw, 6.0f * city.map.cellSize, Road);
            // Garage paths are numbered backwards within each access route:
            // exits 0–32, parking bays 33–72, entrances 73–123.
            auto& ordered = network.nativeSegments_[p.item];
            ordered.assign(124, kNone);
            std::uint32_t entry = 124, exit = 33;
            for (std::size_t i = 0; i < it->second.size(); ++i) {
                const auto& lane = network.lanes_[firstLane + i];
                const bool entering = it->second[i].points.front().name.starts_with("e-");
                auto& offset = entering ? entry : exit;
                const std::uint32_t limit = entering ? 73 : 0;
                for (std::uint32_t j = 0; j < lane.segmentCount && offset > limit; ++j)
                    ordered[--offset] = lane.firstSegment + j;
            }
            network.itemLanes_[p.item] = {firstLane, static_cast<std::uint32_t>(network.lanes_.size()) - firstLane};
            network.nativeGarageTiles_.insert(p.item);
            if (ordered[123] != kNone) garageConnections.emplace_back(ordered[123], true);
            if (ordered[29] != kNone) garageConnections.emplace_back(ordered[29], false);
            continue;
        }
        const auto firstRoad = static_cast<std::uint32_t>(network.segments_.size());
        const auto lanes = network.addObject(*p.def, it->second, p.position, p.yaw, city.map.cellSize);
        for (std::uint32_t i = firstRoad; i < network.segments_.size(); ++i)
            if (network.segments_[i].way == Road) roadSegments.push_back(i);
        network.itemLanes_[p.item] = lanes;
        if (!city.map.nativeVehicles.empty() && lanes.second == it->second.size())
            network.registerNativeTile(p.item, lanes.first, it->second);
        const auto extra = access.find(p.def);
        if (extra != access.end() && !extra->second.empty()) {
            const auto first = static_cast<std::uint32_t>(network.lanes_.size());
            network.addTile(extra->second, p.position, p.yaw, 6.0f * city.map.cellSize, Road);
            network.itemLanes_[p.item].second += static_cast<std::uint32_t>(network.lanes_.size()) - first;
            auto& ordered = network.nativeAccessSegments_[p.item];
            for (std::size_t i = 0; i < extra->second.size(); ++i) {
                const auto& lane = network.lanes_[first + i];
                if (!lane.segmentCount) continue;
                if (extra->second[i].points.front().name.starts_with("s-")) network.accessStarts_.insert(lane.firstSegment);
                else network.accessEnds_.insert(lane.firstSegment + lane.segmentCount - 1);
                for (std::uint32_t j = 0; j < lane.segmentCount; ++j) ordered.push_back(lane.firstSegment + j);
            }
        }
    }
    // GRID_PATH_CONNECT_TO/FROM on a garage entrance and exit joins the
    // closest matching road lane. Align the end node to that lane so the
    // connection remains continuous, including in subsequently saved games.
    for (const auto& [id, entering] : garageConnections) {
        auto& garage = network.segments_[id];
        const Vec3 position = entering ? garage.from : garage.to;
        const Vec3 direction = entering ? garage.fromTangent : garage.toTangent;
        float best = city.map.cellSize * 1.5f;
        const Segment* connection = nullptr;
        for (auto road : roadSegments) {
            const auto& segment = network.segments_[road];
            const Vec3 at = entering ? segment.to : segment.from;
            const Vec3 tangent = entering ? segment.toTangent : segment.fromTangent;
            const float distance = length(at - position);
            if (std::abs(at.y - position.y) > 1 || dot(direction, tangent) < 0.5f || distance >= best) continue;
            best = distance; connection = &segment;
        }
        if (!connection) continue;
        if (entering) { garage.from = connection->to; garage.fromTangent = connection->toTangent; }
        else { garage.to = connection->from; garage.toTangent = connection->fromTangent; }
        garage.length = 0;
        Vec3 previous = garage.from;
        for (int i = 1; i <= 8; ++i) {
            const auto next = hermite(garage, static_cast<float>(i) / 8);
            garage.length += length(next - previous);
            previous = next;
        }
    }
    network.addWater(city.map);
    network.addFlights(city.map.cellSize);
    network.connect();
    return network;
}

void RoadNetwork::registerNativeTile(std::uint32_t item, std::uint32_t first, const std::vector<TileLane>& sourceLanes) {
    struct OriginalLane {
        std::string name;
        bool change = false;
        std::vector<std::uint32_t> segments;
    };
    std::vector<OriginalLane> groups;
    for (std::size_t j = 0; j < sourceLanes.size(); ++j) {
        const auto& source = sourceLanes[j];
        const auto& lane = lanes_[first + j];
        const auto& point = source.points.front().name;
        const auto digit = point.find_first_of("0123456789");
        const auto name = point.substr(0, digit);
        if (groups.empty() || groups.back().name != name) groups.push_back({name, false, {}});
        auto& group = groups.back();
        group.change |= lane.laneChange;
        for (std::uint32_t k = 0; k < lane.segmentCount; ++k) group.segments.push_back(lane.firstSegment + k);
    }
    std::sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) {
        if (a.change != b.change) return a.change > b.change;
        if (a.segments.size() != b.segments.size()) return a.segments.size() < b.segments.size();
        return a.name < b.name;
    });
    auto& ordered = nativeSegments_[item];
    for (const auto& group : groups) ordered.insert(ordered.end(), group.segments.begin(), group.segments.end());
}

std::uint32_t RoadNetwork::nativeSegment(std::uint32_t reference) const {
    const auto ordered = nativeTileSegments(reference);
    const auto item = (reference >> 8) - 1;
    const auto base = nativeSegments_.find(item);
    if (base != nativeSegments_.end() && !nativeGarageTiles_.contains(item) && (reference & 255) >= base->second.size()) {
        const auto extra = nativeAccessSegments_.find(item);
        const auto index = (reference & 255) - base->second.size();
        if (extra != nativeAccessSegments_.end() && index < extra->second.size()) return extra->second[index];
    }
    const auto offset = (reference >> 24) == 0x7f || nativeGarageTiles_.contains(item) ? 0 : reference & 255;
    return offset < ordered.size() ? ordered[offset] : kNone;
}

std::span<const std::uint32_t> RoadNetwork::nativeTileSegments(std::uint32_t reference) const {
    if ((reference >> 24) == 0x7f) {
        const auto index = reference & 0xffffffu;
        return index < nativeWaterSegments_.size() ? std::span<const std::uint32_t>(nativeWaterSegments_).subspan(index, 1) : std::span<const std::uint32_t>();
    }
    if (reference < 256 || reference >= 0x80000000u) return {};
    const auto found = nativeSegments_.find((reference >> 8) - 1);
    if (found == nativeSegments_.end()) return {};
    const auto ordered = std::span<const std::uint32_t>(found->second);
    if (nativeGarageTiles_.contains((reference >> 8) - 1)) {
        const auto offset = reference & 255;
        return offset < ordered.size() && ordered[offset] != kNone ? ordered.subspan(offset, 1) : std::span<const std::uint32_t>{};
    }
    const auto offset = reference & 255;
    if (offset >= ordered.size()) {
        const auto extra = nativeAccessSegments_.find((reference >> 8) - 1);
        const auto index = offset - ordered.size();
        if (extra != nativeAccessSegments_.end() && index < extra->second.size())
            return std::span<const std::uint32_t>(extra->second);
    }
    return ordered;
}

std::optional<RoadNetwork::NativePath> RoadNetwork::resolveNativePath(const GridMap::NativeVehicle& vehicle, Way way, std::uint32_t initial, bool fullLength) const {
    if (vehicle.distance < 0) return std::nullopt;
    struct Candidate {
        NativePath path;
        float error = 0;
    };
    // The original packed lanes are ordered from the destination back along
    // the vehicle. Match their tile references against forward movement on
    // our graph, including the recorded segment under the rear if available.
    const auto error = [&](std::uint32_t ref, std::uint32_t segment) {
        const auto original = nativeSegment(ref);
        if (original == kNone) return 0.0f;
        return ocim::length((segments_[segment].from + segments_[segment].to) * 0.5f -
                            (segments_[original].from + segments_[original].to) * 0.5f);
    };
    std::vector<Candidate> candidates;
    const auto rear = nativeTileSegments(vehicle.next);
    for (auto segment : nativeTileSegments(vehicle.current)) {
        if (initial != kNone && initial != segment) continue;
        const auto& lane = segments_[segment];
        if (lane.way != way || vehicle.distance > lane.length + 0.1f) continue;
        Candidate c;
        c.error = error(vehicle.current, segment);
        std::uint32_t behind = kNone;
        float least = std::numeric_limits<float>::max();
        for (std::uint32_t j = 0; j < lane.previousCount; ++j) {
            const auto step = previous(lane, j);
            if (std::find(rear.begin(), rear.end(), step) == rear.end()) continue;
            const auto e = error(vehicle.next, step);
            if (e < least) { least = e; behind = step; }
        }
        if (behind != kNone) { c.path.segments.push_back(behind); c.error += least; }
        else if (!rear.empty()) continue;
        c.path.at = c.path.segments.size();
        c.path.segments.push_back(segment);
        c.path.distance = std::min(vehicle.distance, lane.length);
        candidates.push_back(std::move(c));
    }
    if (candidates.empty()) return std::nullopt;
    std::size_t matched = 0;
    // Keep the longest connected prefix. A subsequent native segment may be
    // a path type the current network does not represent.
    for (auto reference : vehicle.routeAhead) {
        const auto choices = nativeTileSegments(reference);
        if (choices.empty()) break;
        std::map<std::uint32_t, Candidate> extended;
        for (const auto& candidate : candidates) {
            const auto& last = segments_[candidate.path.segments.back()];
            for (std::uint32_t j = 0; j < last.nextCount; ++j) {
                const auto step = next(last, j);
                if (segments_[step].way != way || std::find(choices.begin(), choices.end(), step) == choices.end()) continue;
                const float total = candidate.error + error(reference, step);
                const auto found = extended.find(step);
                if (found != extended.end() && found->second.error <= total) continue;
                auto longer = candidate;
                longer.path.segments.push_back(step);
                longer.error = total;
                extended[step] = std::move(longer);
            }
        }
        if (extended.empty()) break;
        candidates.clear();
        for (auto& [segment, candidate] : extended) { (void)segment; candidates.push_back(std::move(candidate)); }
        ++matched;
        if (way != Water && !fullLength && matched == 12) break; // enough adjacent tiles to identify the lane
    }
    if (!matched && !vehicle.routeAhead.empty()) return std::nullopt;
    return std::min_element(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) { return a.error < b.error; })->path;
}

std::optional<RoadNetwork::NativePath> RoadNetwork::resolveNativeHelicopter(
    const GridMap::NativeVehicle& vehicle, Vec3 origin, std::uint32_t destination) const {
    const auto index = vehicle.current & 0x7fffffffu;
    if (vehicle.current < 0x80000000u || index >= vehicle.flight.size()) return std::nullopt;
    const auto& flight = vehicle.flight[index];
    if (vehicle.distance < 0 || vehicle.distance > flight.length + 0.1f) return std::nullopt;
    Segment original;
    original.from = flight.from + origin;
    original.to = flight.to + origin;
    original.fromTangent = flight.fromTangent;
    original.toTangent = flight.toTangent;
    const float t = std::clamp(vehicle.distance / flight.length, 0.0f, 1.0f);
    const Vec3 position = hermite(original, t), direction = normalize(hermiteSlope(original, t));
    std::optional<NativePath> best;
    float error = 15.0f;
    // Private native flight segments subdivide the curve differently from
    // the generated heliport network. Locate the same point and direction
    // on the existing flight so its geometry also survives ordinary saves.
    for (std::uint32_t i = 0; i < segments_.size(); ++i) {
        const auto& segment = segments_[i];
        if (segment.way != Air || ocim::length(position - segment.from) > error + segment.length) continue;
        float left = 0, right = 1;
        for (int step = 0; step < 16; ++step) {
            const float a = (2 * left + right) / 3, b = (left + 2 * right) / 3;
            if (ocim::length(hermite(segment, a) - position) < ocim::length(hermite(segment, b) - position)) right = b;
            else left = a;
        }
        const float at = (left + right) * 0.5f;
        const float difference = ocim::length(hermite(segment, at) - position);
        if (difference >= error || dot(normalize(hermiteSlope(segment, at)), direction) < 0.5f ||
            route(i, destination).empty()) continue;
        NativePath path;
        for (std::uint32_t j = 0; j < segment.previousCount; ++j) {
            const auto behind = previous(segment, j);
            if (segments_[behind].way == Air && dot(segments_[behind].toTangent, segment.fromTangent) > 0.5f) {
                path.segments.push_back(behind);
                break;
            }
        }
        path.at = path.segments.size();
        path.segments.push_back(i);
        path.distance = at * segment.length;
        error = difference;
        best = std::move(path);
    }
    return best;
}

std::pair<std::uint32_t, std::uint32_t> RoadNetwork::addObject(const ObjectDef& def, const std::vector<TileLane>& lanes, Vec3 position, float yaw, float cellSize) {
    // Measured on the vehicles of the original scenario maps, which store
    // their speed in cells per second: never above these values times the
    // model's own speed, and just as fast in bends.
    // Trams: never above 6 cells/s times their speed, on any rails (measured likewise).
    // Metro trains: always 10 cells/s times their speed when they run (measured likewise).
    const auto firstLane = static_cast<std::uint32_t>(lanes_.size());
    const std::size_t first = segments_.size();
    if (isDockPlatform(def) || isHeliport(def)) {
        // Boats keep to the speed of the waterways. On the pad of a heliport,
        // 3 cells/s: the engine's limit on runway lanes (GRID_PATH_RUNWAY,
        // FUN_100ebb20); that the pad is one is *assumed*.
        const bool dock = isDockPlatform(def);
        addTile(lanes, position, yaw, (dock ? kWaterSpeed : 3.0f) * cellSize, dock ? Water : Air);
        // A boat stands with its front at the end of the platform (*assumed*).
        addPlatforms(first, dock ? Water : Air, 5.8f);
        return {firstLane, static_cast<std::uint32_t>(lanes_.size()) - firstLane};
    }
    if (isMonorail(def)) {
        // Tokyo's monorail: tram lanes (GRID_PATH_TRAM_TRACK) on metro pieces.
        // FUN_100ebb20 limits a lane by its kind of path, not by the item:
        // 6 cells/s on tram track, as on small roads (10 on metro track). Its station is
        // laid out as a metro station: GRID_PATH_STOP and _ALTERNATIVE_STOP
        // lanes meeting in the middle; a train of four cars, about 28 m,
        // stands across that middle (*assumed*).
        addTile(lanes, position, yaw, 6.0f * cellSize, Tram);
        addPlatforms(first, Tram, kMonoHalt);
        return {firstLane, static_cast<std::uint32_t>(lanes_.size()) - firstLane};
    }
    const bool tram = isTramTrack(def), metro = isMetroTrack(def);
    const bool small = def.type == "GRID_ITEM_SMALL_ROAD" || def.type == "GRID_ITEM_SMALL_TRAM";
    const bool large = def.type == "GRID_ITEM_LARGE_ROAD" || def.type == "GRID_ITEM_LARGE_TRAM";
    const bool avenue = def.type == "GRID_ITEM_AVENUE_ROAD" || def.type == "GRID_ITEM_AVENUE_TRAM";
    const float cells = metro ? 10.0f : tram || small ? 6.0f : large || avenue ? 8.0f : 10.0f;
    addTile(lanes, position, yaw, cells * cellSize, metro ? Metro : tram ? Tram : Road);
    if (tram && isOneWayTramRoad(def.variation) && lanes.size() == 2) {
        for (std::uint32_t lane = firstLane; lane < lanes_.size(); ++lane) reservedTramLanes_.insert(lane);
        reservedTramPairs_.emplace_back(firstLane, firstLane + 1);
    }
    // A terminus's crossover: its lane that ends on the other track.
    if (tram && def.meshPath.starts_with("addons/opencim/tracks/") && def.meshPath.ends_with("_terminus.object"))
        for (std::uint32_t l = firstLane; l < lanes_.size(); ++l) {
            const Lane& lane = lanes_[l];
            if (!lane.segmentCount) continue;
            const Segment &a = segments_[lane.firstSegment], &b = segments_[lane.firstSegment + lane.segmentCount - 1];
            const Vec3 d = b.to - a.from;
            if (std::abs(d.x * a.fromTangent.z - d.z * a.fromTangent.x) > 2.0f) crossovers_.push_back(l);
        }
    if (metro) {
        addPlatforms(first);
        return {firstLane, static_cast<std::uint32_t>(lanes_.size()) - firstLane};
    }
    const auto road = small ? StopSite::Road::Small : large ? StopSite::Road::Large : StopSite::Road::Avenue;
    const std::size_t firstSite = stopSites_.size();
    addStopSites(first, position, yaw, road, def.hasDiagonalShape);
    if (isOneWayTramRoad(def.variation)) {
        // A left-hand tram lane boards from the left pavement, even though
        // it runs in the same direction as traffic on the other lane.
        const Vec3 across{std::sin(yaw), 0, std::cos(yaw)};
        for (std::size_t i = firstSite; i < stopSites_.size(); ++i) {
            auto& site = stopSites_[i];
            const Vec3 halt = segments_[site.segment].from;
            const float side = dot(halt - position, across) < 0 ? -1.0f : 1.0f;
            site.position = position + across * (3.0f * side);
            site.position.y = tram ? halt.y : halt.y + 0.2f;
            const Vec3 modelSide{std::sin(site.yaw), 0, std::cos(site.yaw)};
            if (dot(site.position - halt, modelSide) < 0) site.yaw += kPi;
            if (tram && lanes.size() == 2) {
                // One physical boarding side also serves a tram approaching
                // on the reverse path of this same reserved track.
                const auto& main = segments_[site.segment];
                for (std::size_t j = first; j < segments_.size(); ++j) {
                    const auto& other = segments_[j];
                    if (other.lane == main.lane || length(other.from - main.from) > 0.1f || dot(other.fromTangent, main.fromTangent) > -0.5f) continue;
                    site.alternative = static_cast<std::uint32_t>(j);
                    site.alternativeHalt = std::min(site.halt, other.length - 0.2f);
                    break;
                }
            }
        }
    }
    return {firstLane, static_cast<std::uint32_t>(lanes_.size()) - firstLane};
}

void RoadNetwork::addLane(Vec3 from, Vec3 fromTangent, Vec3 to, Vec3 toTangent, float speedLimit, Way way, bool laneChange) {
    Segment seg;
    seg.from = from;
    seg.to = to;
    seg.fromTangent = normalize(fromTangent);
    seg.toTangent = normalize(toTangent);
    Vec3 p = from;
    for (int i = 1; i <= 8; ++i) {
        const Vec3 q = hermite(seg, static_cast<float>(i) / 8);
        seg.length += length(q - p);
        p = q;
    }
    if (seg.length < 0.05f) return;
    Lane lane;
    lane.laneChange = laneChange;
    lane.way = way;
    lane.firstSegment = static_cast<std::uint32_t>(segments_.size());
    lane.firstConflict = static_cast<std::uint32_t>(conflicts_.size());
    lane.segmentCount = 1;
    seg.lane = static_cast<std::uint32_t>(lanes_.size());
    seg.speedLimit = speedLimit;
    seg.way = way;
    fastest_ = std::max(fastest_, speedLimit);
    segments_.push_back(seg);
    lanes_.push_back(lane);
}

std::uint32_t RoadNetwork::addNativeFlight(const GridMap::NativeVehicle::FlightSegment& segment) {
    const auto index = static_cast<std::uint32_t>(segments_.size());
    addLane(segment.from, segment.fromTangent, segment.to, segment.toTangent, segment.speedLimit, Runway);
    if (segments_.size() == index) return kNone;
    auto& lane = segments_.back();
    lane.fromTangent = segment.fromTangent;
    lane.toTangent = segment.toTangent;
    lane.length = segment.length;
    return index;
}

void RoadNetwork::addWater(const GridMap& map) {
    const auto firstWater = static_cast<std::uint32_t>(segments_.size());
    // FUN_100c1840. Points are in cells; the lanes lie 1.25 cells below the
    // ground's zero, at the level of the dock platforms' lanes.
    const int bw = static_cast<int>(map.width) >> 2, bd = static_cast<int>(map.depth) >> 2;
    const float cs = map.cellSize, speed = kWaterSpeed * cs;
    const auto water = [&](int x, int z) { return map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)).water(); };
    const auto open = [&](int bx, int bz) {
        // The block, and the cells along its sides in the neighbouring blocks.
        for (int i = 0; i < 4; ++i) {
            if (bz > 0 && !water(bx * 4 + i, bz * 4 - 1)) return false;
            if (bx > 0 && !water(bx * 4 - 1, bz * 4 + i)) return false;
            if (bz < bd - 1 && !water(bx * 4 + i, bz * 4 + 4)) return false;
            if (bx < bw - 1 && !water(bx * 4 + 4, bz * 4 + i)) return false;
        }
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i)
                if (!water(bx * 4 + i, bz * 4 + j)) return false;
        return true;
    };
    struct Line { Vec3 from, to; };
    const auto point = [&](int x, int z) { return Vec3{static_cast<float>(x) * cs, -1.25f * cs, static_cast<float>(z) * cs}; };
    waterCell_ = cs;
    const auto mark = [&](Vec3 v) {
        waterPoints_.insert(static_cast<std::uint64_t>(static_cast<std::uint32_t>(std::lround(v.x / cs))) << 32 | static_cast<std::uint32_t>(std::lround(v.z / cs)));
    };
    const auto lay = [&](const Line& l, std::uint16_t flags = 0) {
        addLane(l.from, l.to - l.from, l.to, l.to - l.from, speed, Water);
        segments_.back().flags = flags & kPathStart;
        segments_.back().endFlags = flags & kPathEnd;
        mark(l.from);
        mark(l.to);
    };
    // The waterways that run along a block at the map's edge start there when
    // they lead away from it and end there when they lead to it (FUN_100c1840):
    // where the city's boats come and go.
    const auto edge = [](int block, int last, bool forward) -> std::uint16_t {
        if (block == 0) return forward ? kPathStart : kPathEnd;
        if (block == last) return forward ? kPathEnd : kPathStart;
        return 0;
    };
    // A turn from the start of one lane to the end of another.
    const auto join = [&](const Line& a, const Line& b, bool laneChange) { addLane(a.from, a.to - a.from, b.to, b.to - b.from, speed, Water, laneChange); };
    for (int bz = 0; bz < bd; ++bz)
        for (int bx = 0; bx < bw; ++bx) {
            if (!open(bx, bz)) continue;
            const int x = bx * 4, z = bz * 4;
            // Along z through the middle, the way of each pair of columns
            // alternating; along x likewise by pairs of rows.
            const int p = bx & 2, q = bz & 2;
            const Line a{point(x + 2, z + 2 * p), point(x + 2, z + 4 - 2 * p)};
            const Line b{point(x + 2 * q, z + 2), point(x + 4 - 2 * q, z + 2)};
            lay(a, edge(bz, bd - 1, p == 0));
            lay(b, edge(bx, bw - 1, q == 0));
            join(a, b, true);
            join(b, a, true);
            if (((bx ^ bz) & 1) != 0) continue;
            // Diagonals, on every other block.
            const int r = (bx + bz) & 2;
            const Line c{point(x + 4 - 2 * r, z + 2 * r), point(x + 2 * r, z + 4 - 2 * r)};
            lay(c);
            if (p == r) {
                join(a, c, false);
                join(c, a, false);
            }
            if (q != r) {
                join(b, c, false);
                join(c, b, false);
            }
            const int t = (bx - bz) & 2;
            const Line d{point(x + 4 - 2 * t, z + 4 - 2 * t), point(x + 2 * t, z + 2 * t)};
            lay(d);
            if (p != t) {
                join(a, d, false);
                join(d, a, false);
            }
            if (q != t) {
                join(b, d, false);
                join(d, b, false);
            }
        }
    // Native water references are numbered in reverse order of this exact
    // layout, verified by every adjacent pair of saved boat routes.
    nativeWaterSegments_.clear();
    if (!map.nativeVehicles.empty())
        for (auto i = static_cast<std::uint32_t>(segments_.size()); i > firstWater; --i) nativeWaterSegments_.push_back(i - 1);
}

bool RoadNetwork::onWaterway(Vec3 point) const {
    const float x = point.x / waterCell_, z = point.z / waterCell_;
    const long cx = std::lround(x), cz = std::lround(z);
    if (std::hypot(x - static_cast<float>(cx), z - static_cast<float>(cz)) * waterCell_ > 0.6f) return false;
    return waterPoints_.contains(static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) << 32 | static_cast<std::uint32_t>(cz));
}

void RoadNetwork::addFlights(float cellSize) {
    // FUN_10113280: from the end of the lane it stands on, a helicopter climbs
    // to 100 m with 50 m on along that lane, and comes down from 100 m, 50 m
    // before the start of the lane where it lands. The curve between is cut in
    // 5 pieces, and one more for every 20 m between the two ends. The speed
    // limit of a piece, in cells/s, is 6 - 5 (2t - 1)^4 at its end.
    std::vector<std::uint32_t> fresh;
    for (std::uint32_t i = 0; i < stopSites_.size(); ++i)
        if (stopSites_[i].way == Air && !stopSites_[i].removed && std::find(heliports_.begin(), heliports_.end(), i) == heliports_.end()) fresh.push_back(i);
    const auto fly = [&](std::uint32_t from, std::uint32_t to) {
        const Segment &up = segments_[stopSites_[from].segment], &down = segments_[stopSites_[to].segment];
        const Vec3 p0 = up.to, p3 = down.from;
        const Vec3 p1 = p0 + normalize(up.to - up.from) * 50 + Vec3{0, 100, 0};
        const Vec3 p2 = p3 + normalize(down.from - down.to) * 50 + Vec3{0, 100, 0};
        const auto at = [&](float t) {
            const float s = 1 - t;
            return p0 * (s * s * s) + p1 * (3 * s * s * t) + p2 * (3 * s * t * t) + p3 * (t * t * t);
        };
        const auto slope = [&](float t) {
            const float s = 1 - t;
            return (p1 - p0) * (3 * s * s) + (p2 - p1) * (6 * s * t) + (p3 - p2) * (3 * t * t);
        };
        const int pieces = 5 + static_cast<int>(length(p3 - p0) / 20);
        for (int k = 1; k <= pieces; ++k) {
            const float t0 = static_cast<float>(k - 1) / static_cast<float>(pieces), t1 = static_cast<float>(k) / static_cast<float>(pieces);
            const float e = (2 * t1 - 1) * (2 * t1 - 1);
            addLane(at(t0), slope(t0), at(t1), slope(t1), (6 - 5 * e * e) * cellSize, Air);
        }
    };
    for (const std::uint32_t n : fresh) {
        for (const std::uint32_t o : heliports_) {
            fly(n, o);
            fly(o, n);
        }
        heliports_.push_back(n);
    }
}

void RoadNetwork::removeLanes(std::uint32_t first, std::uint32_t count) {
    for (std::uint32_t l = first; l < first + count && l < lanes_.size(); ++l) lanes_[l].removed = true;
    for (StopSite& site : stopSites_) {
        const std::uint32_t lane = segments_[site.segment].lane;
        if (lane >= first && lane < first + count) site.removed = true;
    }
}

double RoadNetwork::connectedShare() const {
    std::size_t connected = 0, total = 0;
    for (const Lane& l : lanes_) {
        // Waterways at the edge of the map lead out of it, as in the engine.
        if (!l.segmentCount || l.way == Water || accessEnds_.contains(l.firstSegment + l.segmentCount - 1)) continue;
        ++total;
        connected += segments_[l.firstSegment + l.segmentCount - 1].nextCount > 0;
    }
    return total ? static_cast<double>(connected) / static_cast<double>(total) : 0;
}

void RoadNetwork::prepareLandmarks() const {
    if (landmarksReady_ && landmarkSize_ == segments_.size()) return;
    landmarkTimes_.clear();
    landmarkSize_ = segments_.size();
    landmarksReady_ = true;
    routeSteps_.resize(segments_.size());
    for (std::size_t i = 0; i < segments_.size(); ++i) {
        const Segment& s = segments_[i];
        routeSteps_[i] = {s.length / s.speedLimit, lanes_[s.lane].laneChange ? 1.5f : 0.0f, s.lane, s.firstNext, s.nextCount, s.to.x, s.to.z, s.way == Metro || s.way == Tram};
    }
    std::vector<std::uint32_t> roads;
    Vec3 low{}, high{};
    for (std::uint32_t i = 0; i < segments_.size(); ++i) {
        if (segments_[i].way != Road || lanes_[segments_[i].lane].removed) continue;
        roads.push_back(i);
        const Vec3 p = segments_[i].from;
        if (roads.size() == 1) low = high = p;
        low.x = std::min(low.x, p.x); low.z = std::min(low.z, p.z);
        high.x = std::max(high.x, p.x); high.z = std::max(high.z, p.z);
    }
    if (roads.empty()) return;
    std::vector<std::uint32_t> roots;
    for (const Vec2 fraction : {Vec2{0, 0}, Vec2{0.5f, 0}, Vec2{1, 0}, Vec2{1, 0.5f},
                               Vec2{1, 1}, Vec2{0.5f, 1}, Vec2{0, 1}, Vec2{0, 0.5f}}) {
        const Vec3 point{low.x + (high.x - low.x) * fraction.x, 0, low.z + (high.z - low.z) * fraction.y};
        const auto root = *std::min_element(roads.begin(), roads.end(), [&](auto a, auto b) {
            return flatDistance(segments_[a].from, point) < flatDistance(segments_[b].from, point);
        });
        if (std::find(roots.begin(), roots.end(), root) == roots.end()) roots.push_back(root);
    }
    struct Landmark { std::vector<float> from, to; };
    std::vector<Landmark> landmarks(roots.size());
    // Directed landmark distances give a lower bound even around rivers and
    // one-way streets. Ignore congestion and use the minimum possible taste;
    // neither cached distances nor queues replace the actual route costs.
    const auto distance = [&](std::uint32_t root, bool reverse, std::vector<float>& out) {
        out.assign(segments_.size(), std::numeric_limits<float>::infinity());
        using Entry = std::pair<float, std::uint32_t>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
        out[root] = 0;
        open.push({0, root});
        while (!open.empty()) {
            const auto [soFar, at] = open.top(); open.pop();
            if (soFar > out[at]) continue;
            const auto& s = segments_[at];
            const auto count = reverse ? s.previousCount : s.nextCount;
            for (std::uint32_t k = 0; k < count; ++k) {
                const auto n = reverse ? previous(s, k) : next(s, k);
                const auto& target = segments_[reverse ? at : n];
                const float cost = target.length / target.speedLimit * 0.8f + (lanes_[target.lane].laneChange ? 1.5f : 0);
                const float value = soFar + cost;
                if (value >= out[n]) continue;
                out[n] = value;
                open.push({value, n});
            }
        }
    };
    std::atomic<std::size_t> job{0};
    const auto work = [&] {
        for (auto i = job.fetch_add(1); i < roots.size(); i = job.fetch_add(1)) {
            distance(roots[i], false, landmarks[i].from);
            distance(roots[i], true, landmarks[i].to);
        }
    };
    const unsigned count = segments_.size() > 4096 ? std::min(4u, std::max(1u, std::thread::hardware_concurrency())) : 1;
    std::vector<std::thread> workers;
    for (unsigned i = 1; i < count; ++i) workers.emplace_back(work);
    work();
    for (auto& worker : workers) worker.join();
    // By segment, so that an estimate reads one place in memory, not sixteen.
    static_assert(kLandmarks == 8); // as many as the corners and sides above
    landmarkTimes_.resize(segments_.size());
    for (std::size_t k = 0; k < roots.size(); ++k)
        for (std::size_t i = 0; i < segments_.size(); ++i) {
            landmarkTimes_[i].from[k] = landmarks[k].from[i];
            landmarkTimes_[i].to[k] = landmarks[k].to[i];
        }
}

std::vector<std::uint32_t> RoadNetwork::route(std::uint32_t from, std::uint32_t to, std::uint32_t variety, const std::vector<std::uint16_t>* queues, bool allowStationTurns, bool allowBufferTurns) const {
    if (from >= segments_.size() || to >= segments_.size() || lanes_[segments_[from].lane].removed || lanes_[segments_[to].lane].removed) return {};
    prepareLandmarks();
    using Open = Search::Open;
    // One search state per thread: ways may be looked for on several cores
    // at once (prepareRoutes() first). Entries of another network or search
    // never carry this search's number, so the state can be shared.
    thread_local Search s0;
    // Cost so far and previous segment, kept between searches: an entry
    // counts only when it carries the number of this search.
    if (s0.reached.size() != segments_.size()) {
        s0.reached.assign(segments_.size(), {});
        s0.round = 0;
    }
    if (++s0.round == 0) {
        for (auto& r : s0.reached) r.seen = r.cached = 0;
        s0.round = 1;
    }
    const std::uint32_t round = s0.round;
    const bool guided = !landmarkTimes_.empty();
    const LandmarkTimes goal = guided ? landmarkTimes_[to] : LandmarkTimes{};
    const Vec3 end = segments_[to].from;
    // An infinite or undefined difference (no way there) says nothing.
    const auto finite = [](float v) { return std::abs(v) <= std::numeric_limits<float>::max() ? v : 0.0f; };
    const auto prepare = [&](std::uint32_t i) -> Search::Reached& {
        Search::Reached& r = s0.reached[i];
        if (r.cached == round) return r;
        r.cached = round;
        const RouteStep& s = routeSteps_[i];
        float estimate = i == to ? 0.0f : std::sqrt((s.x - end.x) * (s.x - end.x) + (s.z - end.z) * (s.z - end.z)) / fastest_ * 0.8f;
        if (guided) {
            const LandmarkTimes& here = landmarkTimes_[i];
            float best = 0;
            for (std::size_t k = 0; k < kLandmarks; ++k)
                best = std::max(best, std::max(finite(goal.from[k] - here.from[k]), finite(here.to[k] - goal.to[k])));
            // Subtract a small tolerance for floating-point accumulation.
            estimate = std::max(estimate, best - 0.01f);
        }
        r.heuristic = estimate;
        std::uint32_t h = (s.lane ^ variety) * 2654435761u;
        h ^= h >> 15;
        const float taste = 0.8f + 0.4f * static_cast<float>(h & 255) / 255.0f;
        r.traversal = s.seconds * taste + s.penalty + (queues ? 4.0f * static_cast<float>((*queues)[s.lane]) : 0);
        return r;
    };
    // Retain the heap's capacity and evaluate each segment's invariant costs
    // once per search, rather than once per incoming edge and heap removal.
    auto& open = s0.open;
    open.clear();
    const auto push = [&](Open o) { open.push_back(o); std::push_heap(open.begin(), open.end()); };
    {
        Search::Reached& first = prepare(from);
        first.seen = round;
        first.cost = 0;
        first.before = from;
        push({greed_ * first.heuristic, from});
    }
    while (!open.empty()) {
        const Open o = open.front();
        std::pop_heap(open.begin(), open.end());
        open.pop_back();
        const float so_far = s0.reached[o.segment].cost;
        if (o.estimate > so_far + greed_ * s0.reached[o.segment].heuristic + 1e-3f) continue; // outdated
        if (o.segment == to) {
            std::vector<std::uint32_t> way{to};
            while (way.back() != from) way.push_back(s0.reached[way.back()].before);
            std::reverse(way.begin(), way.end());
            return way;
        }
        const RouteStep& s = routeSteps_[o.segment];
        for (std::uint32_t k = 0; k < s.nextCount; ++k) {
            const std::uint32_t n = next_[s.firstNext + k];
            if (!allowStationTurns && stationTurn(o.segment, n)) continue;
            // A buffer-stop link is only a fallback for legacy track layouts.
            // Prefer changing cab at a platform and following the actual switches.
            float turnPenalty = 0;
            if (s.rails) {
                const auto turn = turns_.find(o.segment);
                if (turn != turns_.end() && turn->second == n && !stationTurns_.contains(o.segment)) {
                    if (!allowBufferTurns) continue;
                    turnPenalty = 60.0f;
                }
            }
            Search::Reached& r = prepare(n);
            const float c = so_far + r.traversal + turnPenalty;
            if (r.seen == round && r.cost <= c) continue;
            r.seen = round;
            r.cost = c;
            r.before = o.segment;
            push({c + greed_ * r.heuristic, n});
        }
    }
    return {};
}

bool RoadNetwork::stationTurn(std::uint32_t from, std::uint32_t to) const {
    if (from >= segments_.size() || segments_[from].way != Metro || !stationTurns_.contains(from)) return false;
    const auto it = turns_.find(from);
    return it != turns_.end() && it->second == to;
}

bool RoadNetwork::trackTurn(std::uint32_t from, std::uint32_t to) const {
    if (from >= segments_.size() || (segments_[from].way != Metro && !tramTurns_.contains(from))) return false;
    const auto it = turns_.find(from);
    return it != turns_.end() && it->second == to;
}

Vec3 RoadNetwork::position(std::uint32_t segment, float distance) const {
    const Segment& s = segments_[segment];
    return hermite(s, std::clamp(distance / s.length, 0.0f, 1.0f));
}

Vec3 RoadNetwork::direction(std::uint32_t segment, float distance) const {
    const Segment& s = segments_[segment];
    return normalize(hermiteSlope(s, std::clamp(distance / s.length, 0.0f, 1.0f)));
}

} // namespace ocim
