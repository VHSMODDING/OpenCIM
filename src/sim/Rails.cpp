// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Rails.h"

#include "core/Log.h"
#include "core/Text.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <queue>

namespace ocim {
namespace {

float flat(Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.z - b.z); }

bool near(Vec3 a, Vec3 b, float reach = 0.4f) { return flat(a, b) < reach && std::abs(a.y - b.y) < 0.4f; }

} // namespace

std::vector<Port> tilePorts(const std::vector<RoadNetwork::TileLane>& lanes, Vec3 position, float yaw) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    const auto turn = [&](Vec3 v) { return Vec3{v.x * c + v.z * s, v.y, v.z * c - v.x * s}; };
    struct End { Vec3 point, out; };
    std::vector<End> ends;
    for (const auto& lane : lanes) {
        if (lane.points.size() < 2) continue;
        const PathNode &first = lane.points.front(), &last = lane.points.back();
        const auto joined = [&](Vec3 p, bool atStart) {
            return std::any_of(lanes.begin(), lanes.end(), [&](const RoadNetwork::TileLane& other) {
                return &other != &lane && other.points.size() > 1 && near(atStart ? other.points.back().position : other.points.front().position, p, 0.3f);
            });
        };
        // The node's own direction, when it agrees with the lane: chords are too
        // rough at the ends of a bend.
        const auto way = [](const PathNode& n, Vec3 chord) { return dot(n.forward, chord) > 0.2f ? normalize(n.forward) : chord; };
        const Vec3 startWay = way(first, normalize(lane.points[1].position - first.position));
        const Vec3 endWay = way(last, normalize(last.position - lane.points[lane.points.size() - 2].position));
        if (!joined(first.position, true)) ends.push_back({first.position, startWay * -1});
        if (!joined(last.position, false)) ends.push_back({last.position, endWay});
    }
    std::map<int, std::vector<End>> byDir;
    for (const End& e : ends) {
        const Vec3 out = turn(e.out);
        const int dir = static_cast<int>(std::lround(std::atan2(out.z, out.x) / (kPi / 4))) & 7;
        byDir[dir].push_back({turn(e.point) + position, out});
    }
    std::vector<Port> ports;
    for (const auto& [dir, list] : byDir) {
        const float angle = static_cast<float>(dir) * kPi / 4;
        const Vec3 along{std::cos(angle), 0, std::sin(angle)}, across{-along.z, 0, along.x};
        // Ends in one direction may lie on different sides of a tile (several
        // ports facing the same way): group them by how far out they are.
        std::vector<std::vector<const End*>> groups;
        for (const End& e : list) {
            auto g = std::find_if(groups.begin(), groups.end(), [&](const auto& group) {
                return std::abs(dot(group.front()->point - e.point, along)) < 1.5f && std::abs(dot(group.front()->point - e.point, across)) < 30;
            });
            if (g == groups.end()) groups.push_back({&e});
            else g->push_back(&e);
        }
        for (const auto& group : groups) {
            float low = 1e9f, high = -1e9f, out = 0, y = 0;
            for (const End* e : group) {
                const float a = dot(e->point - position, across);
                low = std::min(low, a);
                high = std::max(high, a);
                out += dot(e->point - position, along);
                y += e->point.y;
            }
            const float n = static_cast<float>(group.size());
            Port p;
            p.point = position + along * (out / n) + across * ((low + high) / 2);
            p.point.y = y / n;
            p.dir = dir;
            p.spread = high - low;
            ports.push_back(p);
        }
    }
    return ports;
}

int railKind(const ObjectDef& def) {
    const std::string& t = def.type;
    if (t == "GRID_ITEM_SMALL_ROAD" || t == "GRID_ITEM_SMALL_TRAM") return 0;
    if (t == "GRID_ITEM_LARGE_ROAD" || t == "GRID_ITEM_LARGE_TRAM") return 1;
    if (t == "GRID_ITEM_AVENUE_ROAD" || t == "GRID_ITEM_AVENUE_TRAM") return 2;
    return -1;
}

RailSet::RailSet(const Vfs& vfs, const ObjectCatalog& catalog) : vfs_(vfs) {
    for (const char* type : {"GRID_ITEM_SMALL_TRAM", "GRID_ITEM_LARGE_TRAM", "GRID_ITEM_AVENUE_TRAM"})
        for (const ObjectDef* def : catalog.ofType(type)) {
            if (def->generatedDiagonal || def->name.starts_with("stop_")) continue;
            // The engine turns tiles by quarter turns, as placeItem does.
            for (int r = 0; r < 4; ++r) {
                Shape shape{def, kPi + static_cast<float>(r) * kPi / 2, {}};
                shape.ports = tilePorts(lanes(*def), {}, shape.yaw);
                if (!shape.ports.empty()) shapes_.push_back(std::move(shape));
            }
        }
    for (int kind = 0; kind < 3; ++kind) {
        static constexpr const char* kStraight[] = {"tram_small_basic", "tram_large_basic", "tram_avenue_basic"};
        if (const ObjectDef* def = catalog.find(kStraight[kind])) {
            const auto ports = tilePorts(lanes(*def));
            if (!ports.empty()) railSpread_[static_cast<std::size_t>(kind)] = ports.front().spread;
        }
    }
}

std::vector<const ObjectDef*> RailSet::pieces() const {
    std::vector<const ObjectDef*> out;
    for (const Shape& s : shapes_)
        if (out.empty() || out.back() != s.def) out.push_back(s.def);
    return out;
}

const std::vector<RoadNetwork::TileLane>& RailSet::lanes(const ObjectDef& def) const {
    const auto [it, added] = lanes_.try_emplace(&def);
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

std::optional<RailPiece> RailSet::fit(const std::vector<Port>& wanted) const {
    if (wanted.empty()) return std::nullopt;
    std::optional<RailPiece> best;
    float bestError = 1e9f;
    for (const Shape& shape : shapes_) {
        if (shape.ports.size() != wanted.size()) continue;
        const Port& anchor = shape.ports.front();
        for (const Port& target : wanted) {
            if (target.dir != anchor.dir || std::abs(target.spread - anchor.spread) > 0.5f) continue;
            const Vec3 shift = target.point - anchor.point;
            float error = 0;
            bool all = true;
            for (const Port& p : shape.ports) {
                const auto match = std::find_if(wanted.begin(), wanted.end(), [&](const Port& w) {
                    return w.dir == p.dir && std::abs(w.spread - p.spread) < 0.5f && near(w.point, p.point + shift);
                });
                if (match == wanted.end()) {
                    all = false;
                    break;
                }
                error += flat(match->point, p.point + shift) + std::abs(match->point.y - p.point.y - shift.y);
            }
            if (all && error < bestError) {
                bestError = error;
                best = RailPiece{shape.def, shift, shape.yaw};
            }
        }
    }
    return best;
}

namespace {

constexpr float kLink = 0.5f; // metres between ports that meet

/// The rails' port on a road port: on an avenue the rails run in the middle,
/// with the spread of small rails (measured).
Port railPort(Port road, const RailSet& set) {
    if (road.spread > 12) road.spread = set.railSpread(0);
    return road;
}

} // namespace

RailLayout::RailLayout(const Vfs& vfs, const City& city) : set_(vfs, city.catalog) {
    std::unordered_map<std::uint64_t, std::vector<std::pair<std::uint32_t, std::uint8_t>>> grid; // 2 m cells
    const auto key = [](Vec3 p) {
        return static_cast<std::uint64_t>(static_cast<std::uint32_t>(std::floor(p.x / 2))) << 32 | static_cast<std::uint32_t>(std::floor(p.z / 2));
    };
    for (const Placement& p : city.placements) {
        if (!isCarRoad(*p.def) || p.def->generatedDiagonal || railKind(*p.def) < 0) continue;
        Tile t;
        t.road = &p;
        t.ports = tilePorts(set_.lanes(*p.def), p.position, p.yaw);
        if (t.ports.empty() || t.ports.size() > 32) continue;
        t.links.assign(t.ports.size(), {kNone, 0});
        for (std::size_t i = 0; i < t.ports.size(); ++i)
            grid[key(t.ports[i].point)].push_back({static_cast<std::uint32_t>(tiles_.size()), static_cast<std::uint8_t>(i)});
        tiles_.push_back(std::move(t));
    }
    // Which ports meet: same place, opposite ways.
    const auto around = [&](Vec3 point, auto&& visit) {
        for (int dx = -1; dx <= 1; ++dx)
            for (int dz = -1; dz <= 1; ++dz) {
                const auto it = grid.find(key(point + Vec3{2.0f * static_cast<float>(dx), 0, 2.0f * static_cast<float>(dz)}));
                if (it != grid.end())
                    for (const auto& [tile, port] : it->second) visit(tile, port);
            }
    };
    for (std::uint32_t i = 0; i < tiles_.size(); ++i)
        for (std::size_t k = 0; k < tiles_[i].ports.size(); ++k) {
            const Port& a = tiles_[i].ports[k];
            around(a.point, [&](std::uint32_t j, std::uint8_t q) {
                const Port& b = tiles_[j].ports[q];
                if (j != i && b.dir == ((a.dir + 4) & 7) && near(a.point, b.point, kLink)) tiles_[i].links[k] = {j, q};
            });
        }
    // The map's own rails: their ports lie on road ports.
    for (const Placement& p : city.placements) {
        if (!isTramTrack(*p.def) || p.def->generatedDiagonal) continue;
        for (const Port& r : tilePorts(set_.lanes(*p.def), p.position, p.yaw))
            around(r.point, [&](std::uint32_t j, std::uint8_t q) {
                const Port& b = tiles_[j].ports[q];
                if (b.dir == r.dir && near(b.point, r.point, kLink)) {
                    Tile& t = tiles_[j];
                    t.rails |= 1u << q;
                    t.fixed = t.fixed || (t.item != kNone && t.item != p.item);
                    t.item = p.item;
                }
            });
    }
}

std::uint32_t RailLayout::tileAt(Vec3 point, float reach) const {
    std::uint32_t best = kNone;
    for (std::uint32_t i = 0; i < tiles_.size(); ++i)
        if (const float d = flat(tiles_[i].road->position, point); d < reach) {
            reach = d;
            best = i;
        }
    return best;
}

std::optional<RailPiece> RailLayout::piece(std::uint32_t tile, std::uint32_t ports) const {
    const std::uint64_t k = static_cast<std::uint64_t>(tile) << 32 | ports;
    if (const auto it = fits_.find(k); it != fits_.end()) return it->second;
    std::vector<Port> wanted;
    for (std::size_t i = 0; i < tiles_[tile].ports.size(); ++i)
        if (ports >> i & 1) wanted.push_back(railPort(tiles_[tile].ports[i], set_));
    return fits_[k] = set_.fit(wanted);
}

bool RailLayout::carries(std::uint32_t tile, std::uint32_t ports) const {
    const Tile& t = tiles_[tile];
    if (t.fixed) return (ports & ~t.rails) == 0;
    return ports == t.rails || piece(tile, ports).has_value();
}

std::uint32_t RailLayout::endPorts(std::uint32_t tile, std::uint32_t port) const {
    // The rails' own dead end has no lanes: trams do not turn round there, and the
    // rails go on across the tile.
    const Tile& t = tiles_[tile];
    const std::uint32_t alone = t.rails | 1u << port;
    if (t.rails) return alone;
    // Straight on if it can, otherwise by another port.
    for (const bool straight : {true, false})
        for (std::uint32_t k = 0; k < t.ports.size(); ++k)
            if (k != port && (t.ports[k].dir == ((t.ports[port].dir + 4) & 7)) == straight && carries(tile, alone | 1u << k)) return alone | 1u << k;
    return alone;
}

RailLayout::Plan RailLayout::planAt(Vec3 at) const {
    Plan result;
    const std::uint32_t tile = tileAt(at);
    if (tile == kNone) {
        result.refusal = "Rails are laid on roads.";
        return result;
    }
    const Tile& t = tiles_[tile];
    if (t.fixed || t.rails) return result;
    for (std::uint32_t port = 0; port < t.ports.size(); ++port) {
        const std::uint32_t ports = endPorts(tile, port);
        if (!(ports & ~(1u << port))) continue; // no way across from this side
        if (const auto p = piece(tile, ports)) {
            result.changes.push_back({tile, ports, *p});
            return result;
        }
    }
    result.refusal = "No rails fit this road.";
    return result;
}

RailLayout::Plan RailLayout::plan(Vec3 from, Vec3 to) const {
    Plan result;
    const std::uint32_t start = tileAt(from), goal = tileAt(to);
    if (start == kNone || goal == kNone) {
        result.refusal = "Rails are laid on roads.";
        return result;
    }
    if (start == goal) {
        result.refusal = "Drag along the road to lay rails.";
        return result;
    }
    // States: a tile and the port the rails come in by (kIn for the first tile).
    constexpr std::uint32_t kIn = 63;
    const auto state = [](std::uint32_t tile, std::uint32_t port) { return static_cast<std::uint64_t>(tile) << 6 | port; };
    const auto entry = [&](std::uint32_t tile, std::uint32_t port) { return port == kIn ? tiles_[tile].road->position : tiles_[tile].ports[port].point; };
    struct Open {
        float cost;
        std::uint64_t s;
        bool operator<(const Open& o) const { return cost > o.cost; }
    };
    std::unordered_map<std::uint64_t, std::pair<float, std::uint64_t>> best; // cost, previous state
    std::priority_queue<Open> open;
    best[state(start, kIn)] = {0, state(start, kIn)};
    open.push({flat(tiles_[start].road->position, to), state(start, kIn)});
    std::uint64_t reached = 0;
    bool found = false;
    std::size_t visits = 0;
    while (!open.empty() && ++visits < 400000) {
        const Open o = open.top();
        open.pop();
        const auto tile = static_cast<std::uint32_t>(o.s >> 6), in = static_cast<std::uint32_t>(o.s & 63);
        const float sofar = best[o.s].first;
        const std::uint32_t inBit = in == kIn ? 0 : 1u << in;
        if (tile == goal && in != kIn) {
            if (carries(tile, endPorts(tile, in))) {
                reached = o.s;
                found = true;
                break;
            }
            continue;
        }
        const Tile& t = tiles_[tile];
        for (std::uint32_t out = 0; out < t.ports.size(); ++out) {
            if (out == in || t.links[out].first == kNone) continue;
            if (!carries(tile, in == kIn ? endPorts(tile, out) : t.rails | inBit | 1u << out)) continue;
            const auto [next, nextIn] = t.links[out];
            const float c = sofar + flat(entry(tile, in), t.ports[out].point);
            const std::uint64_t ns = state(next, nextIn);
            const auto it = best.find(ns);
            if (it != best.end() && it->second.first <= c) continue;
            best[ns] = {c, o.s};
            open.push({c + flat(tiles_[next].ports[nextIn].point, to), ns});
        }
    }
    if (!found) {
        result.refusal = "No way for rails between these roads.";
        return result;
    }
    // Ports used on each tile, from the goal back to the start.
    std::map<std::uint32_t, std::uint32_t> used;
    for (std::uint64_t s = reached;;) {
        const auto tile = static_cast<std::uint32_t>(s >> 6), in = static_cast<std::uint32_t>(s & 63);
        if (in != kIn) {
            used[tile] |= s == reached ? endPorts(tile, in) : 1u << in;
            result.way.push_back(tiles_[tile].ports[in].point);
        }
        const std::uint64_t previous = best[s].second;
        if (previous == s) break;
        const auto ptile = static_cast<std::uint32_t>(previous >> 6);
        // The port it left the previous tile by leads to this one.
        for (std::uint32_t k = 0; k < tiles_[ptile].links.size(); ++k)
            if (tiles_[ptile].links[k].first == tile && tiles_[ptile].links[k].second == in)
                used[ptile] |= (previous & 63) == kIn ? endPorts(ptile, k) : 1u << k;
        s = previous;
    }
    result.way.push_back(tiles_[start].road->position);
    std::reverse(result.way.begin(), result.way.end());
    result.way.push_back(tiles_[goal].road->position);
    for (const auto& [tile, ports] : used) {
        const Tile& t = tiles_[tile];
        const std::uint32_t all = t.rails | ports;
        if (all == t.rails) continue; // already there
        const auto p = t.fixed ? std::nullopt : piece(tile, all);
        if (!p) {
            result.refusal = "No rail piece fits there.";
            result.changes.clear();
            return result;
        }
        result.changes.push_back({tile, all, *p});
    }
    if (result.changes.empty()) result.refusal = "There are rails already.";
    return result;
}

RailLayout::Plan RailLayout::planRemoval(std::uint32_t tile) const {
    Plan result;
    if (tile >= tiles_.size() || !tiles_[tile].rails) {
        result.refusal = "There are no rails there.";
        return result;
    }
    std::map<std::uint32_t, std::uint32_t> left; // tiles that change, and the ports that keep rails
    std::vector<std::uint32_t> open{tile};
    while (!open.empty()) {
        const std::uint32_t i = open.back();
        open.pop_back();
        left[i] = 0;
        for (std::uint32_t k = 0; k < tiles_[i].ports.size(); ++k) {
            const auto [next, port] = tiles_[i].links[k];
            if (!(tiles_[i].rails >> k & 1) || next == kNone || !(tiles_[next].rails >> port & 1)) continue;
            const auto known = left.find(next);
            const std::uint32_t rest = (known == left.end() ? tiles_[next].rails : known->second) & ~(1u << port);
            if (known != left.end() && known->second == 0) continue; // goes already
            // Does it still lead to other rails? In the engine it ends there with
            // a buffer. Those pieces have no lanes: here the rails just end (see endPorts).
            bool leads = false;
            for (std::uint32_t q = 0; q < tiles_[next].ports.size(); ++q) {
                const auto [beyond, back] = tiles_[next].links[q];
                const auto state = beyond == kNone ? left.end() : left.find(beyond);
                leads |= (rest >> q & 1) && beyond != kNone && (tiles_[beyond].rails >> back & 1) && (state == left.end() || state->second != 0);
            }
            if (tiles_[next].fixed) continue;
            if (!leads) open.push_back(next);
            else if (piece(next, rest)) left[next] = rest;
        }
    }
    for (const auto& [i, ports] : left) {
        Change c;
        c.tile = i;
        c.ports = ports;
        if (ports) c.piece = *piece(i, ports);
        result.changes.push_back(c);
    }
    return result;
}

std::uint32_t RailLayout::tileOfLaid(std::uint32_t laid) const {
    const auto it = std::find_if(tiles_.begin(), tiles_.end(), [&](const Tile& t) { return t.laid == laid; });
    return it == tiles_.end() || laid == kNone ? kNone : static_cast<std::uint32_t>(it - tiles_.begin());
}

std::uint32_t RailLayout::tileOfItem(std::uint32_t item) const {
    const auto it = std::find_if(tiles_.begin(), tiles_.end(), [&](const Tile& t) { return t.item == item; });
    return it == tiles_.end() || item == kNone ? kNone : static_cast<std::uint32_t>(it - tiles_.begin());
}

void RailLayout::apply(const Change& change, std::uint32_t laid) {
    tiles_[change.tile].item = kNone;
    tiles_[change.tile].rails = change.ports;
    tiles_[change.tile].laid = laid;
}

} // namespace ocim
