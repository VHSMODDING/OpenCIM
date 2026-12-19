// SPDX-License-Identifier: GPL-3.0-or-later
// Roads, alleys, railways, bridges and tunnels, as the map editor's traffic
// menu lays them (GSystem.dll, gsGridPlayer): the tool's pointer FUN_100fb460
// calls FUN_100f7a70 for roads, FUN_100f9d80 for alleys, FUN_100f93d0 for
// railway tracks and its own cases 0xb and 0xc for bridges and tunnels; each
// node gets its piece from FUN_100f2e60 (roads), FUN_100f3dc0 (alleys) or
// FUN_100f4790 (tracks), the model from FUN_100ba260, and slopes from
// FUN_100f2550. See docs/formats/grid.md, "Building roads".
#include "sim/Metro.h"

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>

namespace ocim {
namespace {

constexpr int kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
constexpr int kDz[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
constexpr int kGround = INT_MIN; ///< the engine's -0x8000: on the ground

int sign(int v) { return (v > 0) - (v < 0); }

/// FUN_100f1610: the connection bit of a direction.
std::uint32_t bitOf(int dx, int dz) {
    for (int k = 0; k < 8; ++k)
        if (kDx[k] == sign(dx) && kDz[k] == sign(dz) && (dx || dz)) return 1u << k;
    return 0;
}

/// FUN_100e7be0: each byte turned right by n bits.
std::uint32_t rot(std::uint32_t c, int n) {
    n &= 7;
    if (!n) return c;
    std::uint32_t out = 0;
    for (int b = 0; b < 4; ++b) {
        const std::uint32_t v = c >> (8 * b) & 0xFF;
        out |= (((v >> n) | (v << (8 - n))) & 0xFF) << (8 * b);
    }
    return out;
}

/// The same bits in every byte.
std::uint32_t everyByte(std::uint32_t v) {
    return v | v >> 8 | v >> 16 | v >> 24 | v << 8 | v << 16 | v << 24;
}

std::pair<int, int> extentOf(const ObjectDef& def, int rotation) {
    return rotation & 1 ? std::pair{def.length, def.width} : std::pair{def.width, def.length};
}

int stepOf(const ObjectDef& def) { return MetroLayout::wayType(def.type) == 1 ? 1 : MetroLayout::kStep; }

} // namespace

int MetroLayout::wayType(const std::string& type) {
    static const std::pair<const char*, int> kTypes[] = {
        {"GRID_ITEM_ALLEY", 1},       {"GRID_ITEM_SMALL_ROAD", 2},   {"GRID_ITEM_GROUND_RAMP", 3},
        {"GRID_ITEM_ELEVATED_RAMP", 4}, {"GRID_ITEM_LARGE_ROAD", 5}, {"GRID_ITEM_AVENUE_ROAD", 6},
        {"GRID_ITEM_EXPRESS_ROAD", 7}, {"GRID_ITEM_SINGLE_TRACK", 8}, {"GRID_ITEM_DOUBLE_TRACK", 9},
    };
    for (const auto& [name, n] : kTypes)
        if (type == name) return n;
    return 0;
}

std::uint32_t MetroLayout::turn32(std::uint32_t connections, int quarters) { return rot(connections, 2 * quarters); }

std::pair<int, int> MetroLayout::wayNodeOf(const ObjectDef& def, int rotation, int x, int z) {
    const int step = stepOf(def);
    const auto [w, l] = extentOf(def, rotation);
    const int ox = def.offsetX, oz = def.offsetZ;
    switch (rotation & 3) {
    case 1: return {x - oz, z + ox - step + l};
    case 2: return {x + ox - step + w, z + oz - step + l};
    case 3: return {x + oz - step + w, z - ox};
    default: return {x - ox, z - oz};
    }
}

std::pair<int, int> MetroLayout::wayCornerOf(const ObjectDef& def, int rotation, int nx, int nz) {
    // FUN_100f1270: the corner from the node; alleys have nodes of one cell.
    const int step = stepOf(def);
    const auto [w, l] = extentOf(def, rotation);
    const int ox = def.offsetX, oz = def.offsetZ;
    switch (rotation & 3) {
    case 1: return {nx + oz, nz + step - ox - l};
    case 2: return {nx + step - ox - w, nz + step - oz - l};
    case 3: return {nx + step - oz - w, nz + ox};
    default: return {nx + ox, nz + oz};
    }
}

void MetroLayout::initRoads() {
    // Models as FUN_100ba260 finds them. Where two turns give the same key,
    // the first of the turns 0, 3, 2, 1 stays, as for the metro.
    for (const auto& [name, def] : city_.catalog.all()) {
        const int type = wayType(def.type);
        if (!type || def.generatedDiagonal || def.meshPath.empty()) continue;
        for (const int r : {0, 3, 2, 1})
            roadModels_.try_emplace({type, def.variation, turn32(def.connections, r), turn32(def.connections2, r), def.keyFlags & 0xcf0f0}, &def, r);
    }
    const auto& items = city_.map.items;
    for (std::uint32_t i = 0; i < items.size(); ++i) {
        const ObjectDef* def = defOf(i);
        if (def) addRoadNode(i, *def, items[i].x, items[i].z, items[i].height, items[i].rotation, static_cast<int>(items[i].textureVariation()));
    }
}

std::optional<MetroLayout::Model> MetroLayout::roadModel(int type, int variation, std::uint32_t connections, std::uint32_t connections2, std::uint32_t flags) const {
    const auto it = roadModels_.find({type, variation, connections, connections2, flags & 0xcf0f0});
    if (it == roadModels_.end()) return std::nullopt;
    return Model{it->second.first, it->second.second};
}

void MetroLayout::addRoadNode(std::uint32_t id, const ObjectDef& def, int x, int z, int height, int rotation, int texture) {
    const int type = wayType(def.type);
    if (!type || def.stop || !def.connections) return;
    RoadNode n;
    n.id = id;
    n.type = type;
    n.variation = def.variation;
    n.texture = texture;
    n.connections = turn32(def.connections, rotation);
    n.connections2 = turn32(def.connections2, rotation);
    n.flags = def.keyFlags | (def.covers ? 4u : 0u);
    n.height = height;
    n.x = x;
    n.z = z;
    n.rotation = rotation & 3;
    const auto [nx, nz] = wayNodeOf(def, rotation, x, z);
    const std::uint32_t k = nodeKey(nx, nz);
    roadNodes_[k].push_back(n);
    roadNodeOfId_[id] = k;
}

void MetroLayout::removeRoadNode(std::uint32_t id) {
    const auto it = roadNodeOfId_.find(id);
    if (it == roadNodeOfId_.end()) return;
    if (const auto n = roadNodes_.find(it->second); n != roadNodes_.end()) {
        std::erase_if(n->second, [&](const RoadNode& r) { return r.id == id; });
        if (n->second.empty()) roadNodes_.erase(n);
    }
    roadNodeOfId_.erase(it);
}

std::uint32_t MetroLayout::roadAt(int nx, int nz) const {
    const auto it = roadNodes_.find(nodeKey(nx, nz));
    return it == roadNodes_.end() || it->second.empty() ? kNone : it->second.front().id;
}

std::size_t MetroLayout::roadNodeCount() const { return roadNodeOfId_.size(); }

std::vector<const MetroLayout::RoadNode*> MetroLayout::roadsNear(int nx, int nz, int reach) const {
    std::vector<const RoadNode*> out;
    for (int dz = -reach; dz <= reach; ++dz)
        for (int dx = -reach; dx <= reach; ++dx) {
            const auto it = roadNodes_.find(nodeKey(nx + dx, nz + dz));
            if (it == roadNodes_.end()) continue;
            for (const RoadNode& r : it->second) out.push_back(&r);
        }
    return out;
}

void MetroLayout::roadRemoval(std::uint32_t id, const std::unordered_set<std::uint32_t>& gone, std::map<std::uint32_t, std::uint32_t>& left,
                              std::vector<std::uint32_t>& open) const {
    const auto at = roadNodeOfId_.find(id);
    if (at == roadNodeOfId_.end()) return;
    const auto here = roadNodes_.find(at->second);
    if (here == roadNodes_.end()) return;
    const auto self = std::find_if(here->second.begin(), here->second.end(), [&](const RoadNode& r) { return r.id == id; });
    if (self == here->second.end()) return;
    const RoadNode node = *self;
    const int nx = static_cast<std::int16_t>(at->second & 0xFFFF), nz = static_cast<std::int16_t>(at->second >> 16);
    for (int byte = 0; byte < 4; ++byte)
        for (int k = 0; k < 8; ++k) {
            const std::uint32_t bit = 1u << (8 * byte + k);
            if (!(node.connections & bit)) continue;
            // How far the node of that way is: alleys 1 cell, railways and
            // small roads 4, wide roads 8 along an axis and 4 diagonally.
            const int d = node.type == 1 ? 1 : node.type >= 8 || byte == 0 || (k & 1) ? 4 : 8;
            const std::uint32_t back = 1u << (8 * byte + ((k + 4) & 7));
            const auto there = roadNodes_.find(nodeKey(nx + kDx[k] * d, nz + kDz[k] * d));
            if (there == roadNodes_.end()) continue;
            const RoadNode* other = nullptr;
            for (const RoadNode& r : there->second)
                if ((r.connections & back) && !gone.contains(r.id) && std::abs(r.height - node.height) <= 0x100 &&
                    (!other || std::abs(r.height - node.height) < std::abs(other->height - node.height)))
                    other = &r;
            if (!other) continue;
            const auto known = left.find(other->id);
            const std::uint32_t rest = (known == left.end() ? other->connections : known->second) & ~back;
            if (roadModel(other->type, other->variation, rest, other->connections2, other->flags & ~4u)) left[other->id] = rest;
            else open.push_back(other->id);
        }
}

void MetroLayout::roadLeftovers(Plan& plan, const std::map<std::uint32_t, std::uint32_t>& left) const {
    for (const auto& [id, rest] : left) {
        const auto at = roadNodeOfId_.find(id);
        if (at == roadNodeOfId_.end()) continue;
        const auto& list = roadNodes_.at(at->second);
        const auto r = std::find_if(list.begin(), list.end(), [&](const RoadNode& n) { return n.id == id; });
        if (r == list.end()) continue;
        const auto m = roadModel(r->type, r->variation, rest, r->connections2, r->flags & ~4u);
        if (!m) continue;
        const int nx = static_cast<std::int16_t>(at->second & 0xFFFF), nz = static_cast<std::int16_t>(at->second >> 16);
        const auto [x, z] = wayCornerOf(*m->def, m->rotation, nx, nz);
        plan.removed.push_back(id);
        if (const auto c = children_.find(id); c != children_.end()) plan.removed.insert(plan.removed.end(), c->second.begin(), c->second.end());
        Piece p{m->def, x, z, r->height, m->rotation, kNone};
        p.texture = r->texture;
        plan.pieces.push_back(p);
    }
}

MetroLayout::Plan MetroLayout::planRoad(Vec3 from, Vec3 to, const RoadTool& tool) const {
    Plan result;
    const float cs = city_.map.cellSize;
    const int W = static_cast<int>(city_.map.width), D = static_cast<int>(city_.map.depth);
    const int mode = static_cast<int>(tool.road); // 0 to 5 the roads, 6 the railway, 10 the alleys
    const bool alley = tool.road == Road::Alley, rail = tool.road == Road::Rail;
    const bool bridge = tool.way == Way::Bridge, tunnel = tool.way == Way::Tunnel;
    const int type = alley ? 1 : rail ? 9 : mode + 2; // FUN_100f2e60: toolMode to item type
    const int shift = mode == 3 ? 8 : mode == 4 ? 16 : (mode == 5 || rail) ? 24 : 0; // the byte of the connections
    const bool wide = mode >= 3 && mode <= 5;
    const int step = alley ? 1 : 4;

    // The cells under the pointer; wide roads keep to nodes whose x / 4 + z / 4
    // is even, moving to the neighbour on the side of the pointer (FUN_100f7a70).
    const auto cell = [&](Vec3 p) { return std::pair{static_cast<int>(std::floor(p.x / cs)), static_cast<int>(std::floor(p.z / cs))}; };
    const auto snap = [&](std::pair<int, int> c) {
        auto [x, z] = c;
        if (alley) return std::pair{x, z};
        if (wide && (((x & ~3) + z) & 4)) {
            const int ix = (x & 3) * 2 - 3, iz = (z & 3) * 2 - 3;
            if (std::abs(iz) < std::abs(ix)) x += sign(ix) * 4;
            else z += sign(iz) * 4;
        }
        return std::pair{x & ~3, z & ~3};
    };
    const auto side = [&](std::pair<int, int> c, std::pair<int, int> node) {
        return static_cast<std::uint32_t>((c.first < node.first + 2 ? 1 : 0) | (node.second + 2 <= c.second ? 0 : 2));
    };
    const auto c0 = cell(from), c1 = cell(to);
    const auto [sx, sz] = snap(c0);
    auto [ex, ez] = snap(c1);
    const std::uint32_t startSide = side(c0, {sx, sz}), endSide = side(c1, {ex, ez});

    // Bridges: each gap piece is as long as its model (case 0xb: the gap's
    // width over the straight piece's, less one: the nodes it stands for).
    int skip = 0;
    if (bridge) {
        const std::uint32_t straight = 0x44u << shift;
        const auto basic = roadModel(type, 0, straight, 0, 0);
        const auto gap = roadModel(type, tool.variation, straight, 0x44, 0x4000);
        if (!basic || !gap) {
            result.refusal = "There is no such bridge.";
            return result;
        }
        skip = std::max(0, gap->def->width / std::max(1, basic->def->width) - 1);
    }
    bool pending = false; // the last gap stands for more nodes

    // The nodes walked from the start to the end.
    struct Step {
        int x, z;
        std::uint32_t conn;
        bool first, last;
    };
    std::vector<Step> steps;
    {
        int x = sx, z = sz, dx = 0, dz = 0;
        for (int guard = 0;; ++guard) {
            if (guard > 4096) {
                result.refusal = "This road would be too long.";
                return result;
            }
            const std::uint32_t back = bitOf(-dx, -dz);
            if (bridge || tunnel) {
                // Cases 0xb and 0xc: straight on only, the longer way, 4 or 8
                // cells; past the end, the end moves there. A long gap goes on
                // its first node and the walk goes on from its last one.
                const int s = wide ? 8 : 4;
                if (pending) {
                    if (dx > 0) x += s * skip;
                    if (dz > 0) z += s * skip;
                }
                x += dx * s;
                z += dz * s;
                if (dx && sign(ex - x) != dx) {
                    dx = 0;
                    ex = x;
                    ez = z;
                }
                if (dz && sign(ez - z) != dz) {
                    dz = 0;
                    ex = x;
                    ez = z;
                }
                if (!dx && !dz && (x != ex || z != ez)) {
                    if (std::abs(z - ez) > std::abs(x - ex)) dz = sign(ez - z);
                    else dx = sign(ex - x);
                }
            } else if (rail) {
                // FUN_100f93d0, as the metro: diagonally while the distances left
                // are equal, never turning by more than 45 degrees at a node.
                x += dx * step;
                z += dz * step;
                if (dx && sign(ex - x) != dx) dx = 0;
                if (dz && sign(ez - z) != dz) dz = 0;
                const int ax = std::abs(x - ex), az = std::abs(z - ez);
                if (ax == az) {
                    dx = sign(ex - x);
                    dz = sign(ez - z);
                } else if (!dx || !dz) {
                    if (ax < az) dz = sign(ez - z);
                    else dx = sign(ex - x);
                }
                if (back && (dx || dz)) {
                    const int b = std::countr_zero(back), f = std::countr_zero(bitOf(dx, dz));
                    int forward = f;
                    const int d = (b - f) & 7;
                    if (d == 1 || d == 2) forward = (b - 3) & 7;
                    else if (d == 6 || d == 7) forward = (b - 5) & 7;
                    dx = kDx[forward];
                    dz = kDz[forward];
                }
            } else {
                // FUN_100f7a70 and FUN_100f9d80: wide roads go 8 cells along an
                // axis and 4 diagonally; once past the end on an axis, the end
                // moves there (and for avenues, which only go straight, on both).
                const int s = (!wide || (dx && dz)) ? step : 8;
                x += dx * s;
                z += dz * s;
                if (dx && sign(ex - x) != dx) {
                    dx = 0;
                    ex = x;
                    if (tool.road == Road::Avenue) ez = z;
                }
                if (dz && sign(ez - z) != dz) {
                    dz = 0;
                    ez = z;
                    if (tool.road == Road::Avenue) ex = x;
                }
                const int ix = x - ex, iz = z - ez;
                const int diff = std::abs(std::abs(ix) - std::abs(iz));
                if (diff > (wide ? 4 : 0) || tool.road == Road::Avenue) {
                    if (!dx && !dz) {
                        if (std::abs(ix) < std::abs(iz)) dz = sign(ez - z);
                        else dx = sign(ex - x);
                    }
                } else {
                    dx = sign(ex - x);
                    dz = sign(ez - z);
                }
            }
            bool last = x == ex && z == ez;
            if (bridge || tunnel) last = !dx && !dz;
            if (skip && !steps.empty()) {
                const int s = wide ? 8 : 4;
                if (dx < 0) x -= s * skip;
                if (dz < 0) z -= s * skip;
            }
            pending = skip && !steps.empty();
            steps.push_back({x, z, back | (last ? 0u : bitOf(dx, dz)), x == sx && z == sz, last});
            if (last) break;
        }
    }
    if (steps.size() == 1 && !alley && (bridge || tunnel)) {
        result.refusal = "Drag to build.";
        return result;
    }

    // The pieces, in the engine's list order (0x2e4).
    struct Work {
        const ObjectDef* def = nullptr;
        int rotation = 0, type = 0, variation = 0, texture = 0;
        std::uint32_t conn = 0, conn2 = 0, flags = 0;
        int nx = 0, nz = 0, height = kGround;
        bool merged = false; ///< an existing piece given another connection (flag 2): keeps its height
        bool error = false;  ///< no model for these connections (0x200)
        std::uint32_t replaces = kNone;
    };
    std::vector<Work> list;
    std::unordered_set<std::uint32_t> replaced;
    std::vector<std::uint32_t> removed;

    // FUN_100f1270: the model, or the type's first piece marked as an error.
    const auto make = [&](int t, int variation, std::uint32_t conn, std::uint32_t conn2, std::uint32_t flags, int nx, int nz, int height, int texture) {
        Work w;
        w.type = t;
        w.variation = variation;
        w.conn = conn;
        w.conn2 = conn2;
        w.flags = flags;
        w.nx = nx;
        w.nz = nz;
        w.height = height;
        w.texture = texture;
        auto m = roadModel(t, variation, conn, conn2, flags);
        if (!m) {
            w.error = true;
            m = roadModel(t, variation, 0, 0, flags & 0xc000);
            if (!m) m = roadModel(t, variation, 0, 0, 0);
            if (!m) m = roadModel(t, 0, 0, 0, 0);
            if (!m) // a type without a lone piece: any of its models
                for (const auto& [k, v] : roadModels_)
                    if (std::get<0>(k) == t) {
                        m = Model{v.first, v.second};
                        break;
                    }
        }
        if (m) {
            w.def = m->def;
            w.rotation = m->rotation;
        } else {
            w.error = true;
        }
        return w;
    };
    const auto groundOf = [&](const Work& w) {
        if (!w.def) return 0;
        const auto [cx, cz] = wayCornerOf(*w.def, w.rotation, w.nx, w.nz);
        const auto [ww, ll] = extentOf(*w.def, w.rotation);
        return static_cast<int>(std::lround(ground(cx, cz, ww, ll) / kRise)) * kRise;
    };
    const auto isReplaced = [&](const RoadNode* r) { return replaced.contains(r->id); };
    const auto familyOf = [](int t) { return t == 1 ? 1 : t == 9 || t == 8 ? 9 : 2; };

    // The elevated ramp's height (FUN_100f7a70): 0x80 over the ground under the pointer.
    const auto rampHeight = [&](Vec3 p) {
        const auto [x, z] = cell(p);
        const int g = city_.map.cell(static_cast<std::uint32_t>(std::clamp(x, 0, W - 1)), static_cast<std::uint32_t>(std::clamp(z, 0, D - 1))).height;
        return g + 0x80;
    };
    const int startHeight = rampHeight(from), endHeight = rampHeight(to);

    // FUN_100f2e60 (roads), FUN_100f3dc0 (alleys), FUN_100f4790 (tracks): the piece of a node.
    const auto place = [&](const Step& s, std::uint32_t endFlags, int height) {
        const std::size_t before = list.size();
        std::uint32_t conn = s.conn << shift;
        const std::uint32_t original = conn;
        std::uint32_t conn2 = 0, flags = tool.road == Road::ElevatedRamp ? 0x4000u : 0u;
        // On the map's edge: the port pieces (GRID_ITEM_SPECIAL0, and SPECIAL1 beyond it).
        if (!alley) {
            if (s.x == W - 4) flags |= 0x40000, conn2 |= 0x04;
            else if (s.x == W) flags |= 0x80000, conn2 |= 0x04;
            if (s.x == 0) flags |= 0x40000, conn2 |= 0x40;
            else if (s.x == -4) flags |= 0x80000, conn2 |= 0x40;
            if (s.z == D - 4) flags |= 0x40000, conn2 |= 0x10;
            else if (s.z == D) flags |= 0x80000, conn2 |= 0x10;
            if (s.z == 0) flags |= 0x40000, conn2 |= 0x01;
            else if (s.z == -4) flags |= 0x80000, conn2 |= 0x01;
        }
        bool joins = s.first || s.last;
        if ((bridge || tunnel) && !(s.first && s.last)) {
            conn2 = s.conn; // the second key: the ways in its own byte
            flags = bridge ? 0x4000u : 0x8000u;
            if (s.first || s.last) flags |= (mode < 3 || mode > 5) ? 0x80u : 0x40u; // the ends: slopes 1:2, 1:4 for wide roads
        }
        if (rail) joins = true; // tracks join what is on any node (FUN_100f4790)
        std::optional<Work> piece;          // local_4c: what goes on the node
        std::uint32_t own = kNone;          // local_40: the node's own piece taken in
        const auto forgetOwn = [&] {
            if (own == kNone) return;
            replaced.erase(own);
            own = kNone;
            conn = original;
        };
        if (joins) {
            // FUN_100b6ba0(x - 5, z - 5, 14, 14): what is up to 12 cells away.
            const auto near = roadsNear(s.x, s.z, alley ? 1 : 12);
            const auto eligible = [&](const RoadNode* r) {
                if (isReplaced(r) || familyOf(r->type) != familyOf(type)) return false;
                if (rail) return r->type == 9;
                if (alley) return r->type == 1;
                if (r->type <= 1 || r->type >= 8) return false;
                if (type == 4 && height != kGround && r->height != height) return false;
                return (r->flags & 0x4004) != 0x4000 || r->type == 4; // not the middle of a bridge
            };
            const auto widen = [&](const RoadNode* r, std::uint32_t rbit) {
                // The class of a join: the smaller of the two ways (FUN_100f2e60).
                if (alley || rail) return rbit << (rail ? 24 : 0);
                if (mode >= 5 && r->type >= 7) return rbit << 24;
                if (mode >= 4 && r->type >= 6) return rbit << 16;
                if (mode > 2 && r->type > 4) return rbit << 8;
                return rbit;
            };
            // A join with a neighbour r by rbit (its side towards this node).
            const auto join = [&](const RoadNode* r, std::uint32_t rbit, bool spread) {
                rbit = widen(r, rbit);
                const std::uint32_t ours = rot(rbit, 4);
                std::uint32_t adjR = rot(rbit, 7) | rot(rbit, 1);
                const std::uint32_t adjO = rot(ours, 7) | rot(ours, 1);
                if (spread) adjR = everyByte(adjR);
                if ((r->connections & rbit) == rbit || (ours & conn) == ours || (adjR & r->connections) || (conn & everyByte(adjO))) return;
                std::uint32_t rflags = r->flags & ~4u;
                if (!(rflags & 0xc000)) rflags &= ~0xf0u;
                Work nb = make(r->type, r->variation, r->connections | rbit, r->connections2, rflags, 0, 0, r->height, r->texture);
                {
                    const auto [nx, nz] = wayNodeOf(*defOf(r->id), r->rotation, r->x, r->z);
                    nb.nx = nx;
                    nb.nz = nz;
                    if (nb.def) {
                        // The node stays, the corner follows the model.
                    }
                }
                const int h = piece ? piece->height : height;
                Work our = make(type, tool.variation, ours | conn, conn2, flags, s.x, s.z, h, tool.texture);
                if (nb.error || our.error) {
                    forgetOwn();
                    piece.reset();
                    return;
                }
                nb.merged = true;
                nb.replaces = r->id;
                replaced.insert(r->id);
                list.push_back(nb);
                conn |= ours;
                piece = our;
            };
            for (const RoadNode* r : near) {
                if (!eligible(r)) continue;
                const auto [rx, rz] = wayNodeOf(*defOf(r->id), r->rotation, r->x, r->z);
                const int st = alley ? 1 : rail ? 4 : (mode > 2 || r->type > 4) ? 8 : 4;
                std::uint32_t rbit = 0;
                if (rx + st == s.x && rz == s.z) rbit = 0x04;
                else if (rx == s.x + st && rz == s.z) rbit = 0x40;
                else if (rx == s.x && rz + st == s.z) rbit = 0x10;
                else if (rx == s.x && rz == s.z + st) rbit = 0x01;
                if (rx == s.x && rz == s.z) {
                    // The same node: one piece with both ways.
                    const bool sameKind = r->type == type || (type < 5 && r->type < 5) || rail;
                    if (!(height == kGround || r->height == height) || !sameKind || (r->flags & 0xf0)) continue;
                    std::uint32_t rflags = r->flags & ~4u;
                    if (!(rflags & 0xc000)) rflags &= ~0xf0u;
                    Work m = make(r->type, tool.variation, r->connections | conn, r->connections2, rflags, s.x, s.z, r->height, r->texture);
                    if (m.error) continue;
                    if (own != kNone) replaced.erase(own);
                    m.merged = true;
                    m.replaces = r->id;
                    replaced.insert(r->id);
                    own = r->id;
                    piece = m;
                    conn = m.conn;
                    continue;
                }
                if (rbit) join(r, rbit, true);
            }
            if (!rail || s.first || s.last)
                for (const RoadNode* r : near) {
                    if (!eligible(r)) continue;
                    const auto [rx, rz] = wayNodeOf(*defOf(r->id), r->rotation, r->x, r->z);
                    const int st = alley ? 1 : 4;
                    std::uint32_t rbit = 0;
                    bool spread = true;
                    if (rx + st == s.x && rz + st == s.z) rbit = 0x08;
                    else if (rx + st == s.x && rz == s.z + st) rbit = 0x02;
                    else if (rx == s.x + st && rz + st == s.z) rbit = 0x20;
                    else if (rx == s.x + st && rz == s.z + st) rbit = 0x80;
                    else if (!alley && !rail && mode < 3) {
                        // A small road ending beside a straight wide road, between
                        // two of its nodes: the junctions off its middle.
                        const std::uint32_t c = conn & 0xFF;
                        const auto byteSign = [](std::uint32_t v) { return static_cast<std::int8_t>(v & 0xFF) >= 0; };
                        if (r->connections == 0x4400 || (r->connections & 0xffffff55u) == 0x44000000u) {
                            if (endFlags == 0xFFFFFFFFu || (endFlags & 1)) {
                                if (rx + 4 == s.x && rz + 8 == s.z && !(c & 2) && (!(c & 0x20) || !conn)) rbit = 0x08;
                                if (rx + 4 == s.x && rz == s.z + 8 && !(c & 8) && (byteSign(c) || !conn)) rbit = 0x02;
                            }
                            if ((endFlags == 0xFFFFFFFFu || !(endFlags & 1)) && rx == s.x + 4) {
                                if (rz + 8 == s.z && byteSign(c) && (!(c & 8) || !conn)) rbit = 0x20;
                                if (rz == s.z + 8 && !(c & 0x20) && (!(c & 2) || !conn)) rbit = 0x80;
                            }
                            spread = false;
                        }
                        if (!rbit && (r->connections == 0x1100 || (r->connections & 0xffffff55u) == 0x11000000u)) {
                            if (endFlags == 0xFFFFFFFFu || (endFlags & 2)) {
                                if (rx + 8 == s.x && rz + 4 == s.z && !(c & 2) && (!(c & 0x20) || !conn)) rbit = 0x08;
                                if (rx == s.x + 8 && rz + 4 == s.z && byteSign(c) && (!(c & 8) || !conn)) rbit = 0x20;
                            }
                            if (endFlags == 0xFFFFFFFFu || !(endFlags & 2)) {
                                if (rx + 8 == s.x && rz == s.z + 4 && !(c & 8) && (byteSign(c) || !conn)) rbit = 0x02;
                                if (rx == s.x + 8 && rz == s.z + 4 && !(c & 0x20) && (!(c & 2) || !conn)) rbit = 0x80;
                            }
                            spread = false;
                        }
                    }
                    if (rbit) join(r, rbit, spread);
                }
        }
        // Level crossings: a straight small road over a straight railway, or the other way round.
        if (!(flags & 0xc000) && !alley) {
            const auto here = roadNodes_.find(nodeKey(s.x, s.z));
            if (here != roadNodes_.end())
                for (const RoadNode& r : here->second) {
                    if (replaced.contains(r.id) || (r.flags & 0xc000)) continue;
                    std::optional<Model> m;
                    if (!rail && (conn == 0x44 || conn == 0x11) && r.type == 9 && turn32(r.connections, 1) == conn << 24)
                        m = roadModel(type, tool.variation, r.connections | conn, r.connections2, 0x1000);
                    else if (rail && (conn == 0x44000000u || conn == 0x11000000u) && r.type == 2 && turn32(r.connections, 1) == conn >> 24)
                        m = roadModel(2, defOf(r.id)->variation, r.connections | conn, r.connections2, (r.flags & ~4u) | 0x1000);
                    if (!m) continue;
                    Work w;
                    w.def = m->def;
                    w.rotation = m->rotation;
                    w.type = wayType(m->def->type);
                    w.variation = m->def->variation;
                    w.conn = r.connections | conn;
                    w.conn2 = r.connections2;
                    w.flags = m->def->keyFlags;
                    w.nx = s.x;
                    w.nz = s.z;
                    w.height = r.height;
                    w.texture = r.texture;
                    w.merged = true;
                    w.replaces = r.id;
                    replaced.insert(r.id);
                    piece = w;
                    break;
                }
        }
        if (!piece) piece = make(type, tool.variation, conn, conn2, flags, s.x, s.z, height, tool.texture);
        if (piece->replaces != kNone) replaced.insert(piece->replaces);
        // The end node goes before what it joined, the others after (FUN_100d1030).
        if (s.last && list.size() > before) {
            const std::size_t at = s.first ? (before + list.size()) / 2 : before;
            list.insert(list.begin() + static_cast<std::ptrdiff_t>(at), *piece);
        } else {
            list.push_back(*piece);
        }
    };

    for (std::size_t i = 0; i < steps.size(); ++i) {
        const Step& s = steps[i];
        const std::uint32_t endFlags = (bridge || tunnel) ? 0xFFFFFFFFu : s.first ? startSide : s.last ? endSide : 0;
        int height = kGround;
        if (tool.road == Road::ElevatedRamp) height = s.first ? startHeight : (startHeight < endHeight && !s.last ? startHeight : endHeight);
        place(s, endFlags, height);
    }
    for (Work& w : list)
        if (w.height == kGround) w.height = groundOf(w);

    if (bridge || tunnel) {
        // Cases 0xb and 0xc: one height for the whole bridge, the highest of
        // its pieces' ground and over what stands under its gaps (0x100 clear,
        // rounded to 0x80); for a tunnel the lowest, under what stands over it.
        int level = bridge ? 0 : 0x8000;
        for (bool again = true; again;) {
            again = false;
            for (Work& w : list) {
                if (!w.def) continue;
                const bool middle = bridge ? (w.flags & 0x4004) == 0x4000 && !(w.flags & 0xf0) : (w.flags & 0x8004) == 0x8000 && !(w.flags & 0xf0);
                if (middle) {
                    const auto [cx, cz] = wayCornerOf(*w.def, w.rotation, w.nx, w.nz);
                    const auto [ww, ll] = extentOf(*w.def, w.rotation);
                    for (int j = cz; j < cz + ll; ++j)
                        for (int i = cx; i < cx + ww; ++i) {
                            const auto it = blocks_.find(static_cast<std::uint32_t>(std::clamp(j, 0, D - 1)) * city_.map.width + static_cast<std::uint32_t>(std::clamp(i, 0, W - 1)));
                            if (it == blocks_.end()) continue;
                            for (const Block& b : it->second) {
                                if (replaced.contains(b.id)) continue;
                                if (bridge && b.low - 0x100 < w.height + w.def->height * 256 + level)
                                    w.height = (std::max(b.high + 0x100, w.height) + 0x40) & ~0x7F;
                                if (tunnel && level < b.high) w.height = (std::min(b.low - w.def->height * 256, w.height) + 0x40) & ~0x7F;
                            }
                        }
                }
                if (bridge ? level < w.height : w.height < level) {
                    level = w.height;
                    again = true;
                }
            }
        }
        for (Work& w : list) w.height = level;
    } else {
        if (tool.road == Road::ElevatedRamp) {
            // FUN_100f7a70: the new elevated pieces stand 0x240 over the ground
            // they cover (rounded down to 0x80) and over what is under them,
            // then no more than 0x80 from their neighbours.
            for (Work& w : list) {
                if (w.merged || !w.def || (w.flags & 0x4004) != 0x4000) continue;
                const auto [cx, cz] = wayCornerOf(*w.def, w.rotation, w.nx, w.nz);
                const auto [ww, ll] = extentOf(*w.def, w.rotation);
                w.height = std::max(w.height, above(*w.def, w.rotation, cx, cz, w.height));
                for (int j = cz; j <= cz + ll; ++j)
                    for (int i = cx; i <= cx + ww; ++i)
                        w.height = std::max(w.height, (city_.map.cell(static_cast<std::uint32_t>(std::clamp(i, 0, W - 1)), static_cast<std::uint32_t>(std::clamp(j, 0, D - 1))).height + 0x240) & ~0x7F);
            }
            for (std::size_t i = 1; i < list.size(); ++i)
                if (!list[i].merged && !list[i - 1].merged) {
                    list[i].height = std::max(list[i].height, list[i - 1].height - 0x80);
                    list[i - 1].height = std::max(list[i - 1].height, list[i].height);
                }
            for (std::size_t i = list.size(); i-- > 1;)
                if (!list[i].merged && !list[i - 1].merged) list[i - 1].height = std::max(list[i - 1].height, list[i].height - 0x80);
        }

        // FUN_100f2550: slopes, 0x100 a piece for roads, 0x80 for alleys and tracks.
        const int rise = alley || rail ? 0x80 : 0x100;
        const auto capable = [&](const Work& w) { return !w.merged && w.def && roadModel(w.type, w.variation, w.conn, w.conn2, w.flags | 0x20).has_value(); };
        if (!list.empty()) {
            int run = list.front().height;
            for (std::size_t i = 0; i < list.size(); ++i) {
                Work& w = list[i];
                if (w.merged) {
                    run = w.height;
                    continue;
                }
                if (capable(w)) {
                    const int a = list[i ? i - 1 : i].height, b = list[i + 1 < list.size() ? i + 1 : i].height;
                    if (a < w.height && b < w.height) w.height = std::max(a, b);
                    else if (w.height < a && w.height < b) w.height = std::min(a, b);
                    if (run + rise <= w.height) {
                        w.height = run + rise;
                    } else {
                        w.height = std::max(run - rise, w.height);
                    }
                    run = w.height;
                    continue;
                }
                w.height = run;
            }
            run = list.back().height;
            for (std::size_t i = list.size(); i-- > 0;) {
                Work& w = list[i];
                if (w.merged) {
                    if (run != w.height) w.error = true;
                    w.height = run;
                    continue;
                }
                if (!capable(w)) {
                    w.height = run;
                    continue;
                }
                const Work& prev = list[i ? i - 1 : i];
                int t = run + rise <= prev.height ? run + rise : std::max(run - rise, prev.height);
                if (i > 1) {
                    const int m2 = list[i - 2].height;
                    if (run < t && m2 < t) t = std::max(m2, run);
                    if (t < run && t < m2) t = std::min(m2, run);
                }
                if (t != run) {
                    const int d = std::abs(t - run);
                    std::uint32_t slope;
                    if (w.type == 1) slope = d == 0x80 ? 0x80 : 0x40;
                    else if (w.type < 5 || w.type > 7 || w.variation) slope = d == 0x100 ? 0x40 : 0x20;
                    else slope = d == 0x100 ? 0x20 : 0x10;
                    if (const auto m = roadModel(w.type, w.variation, w.conn, w.conn2, w.flags | slope)) {
                        const auto [px, pz] = wayCornerOf(*w.def, w.rotation, w.nx, w.nz);
                        const auto [qx, qz] = wayCornerOf(*prev.def, prev.rotation, prev.nx, prev.nz);
                        int r = m->rotation;
                        // The slope faces the way it climbs.
                        if (!(r & 1)) r = (px < qx) != (run < t) ? 2 : 0;
                        else r = (pz < qz) != (run < t) ? 1 : 3;
                        w.def = m->def;
                        w.rotation = r;
                        w.flags |= slope;
                    }
                    w.height = std::min(run, t);
                    run = t;
                    continue;
                }
                w.height = run;
            }
        }
    }

    // The plan: what is replaced goes, then the pieces with their parts (onPlace).
    for (const Work& w : list) {
        result.way.push_back({(static_cast<float>(w.nx) + step / 2.0f) * cs, static_cast<float>(w.height) * GridMap::kHeightUnit, (static_cast<float>(w.nz) + step / 2.0f) * cs});
        if (w.replaces != kNone) removed.push_back(w.replaces);
        if (!w.def) {
            result.refusal = "No road piece fits there.";
            continue;
        }
        if (w.error && result.refusal.empty()) result.refusal = "No road piece fits there.";
        const auto [cx, cz] = wayCornerOf(*w.def, w.rotation, w.nx, w.nz);
        Piece p{w.def, cx, cz, w.height, w.rotation, kNone};
        p.texture = w.texture;
        result.pieces.push_back(p);
    }
    for (const std::uint32_t id : removed) {
        result.removed.push_back(id);
        if (const auto c = children_.find(id); c != children_.end())
            for (const std::uint32_t child : c->second)
                if (part(child)) result.removed.push_back(child), replaced.insert(child);
    }
    const std::string refusal = result.refusal;
    finish(result, replaced);
    if (!refusal.empty()) result.refusal = refusal;
    return result;
}

} // namespace ocim
