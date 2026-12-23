// SPDX-License-Identifier: GPL-3.0-or-later
// Roads, alleys, railways, bridges and tunnels, as the map editor's traffic
// menu lays them (GSystem.dll, gsGridPlayer): the tool's pointer FUN_100fb460
// calls FUN_100f7a70 for roads, FUN_100f9d80 for alleys, FUN_100f93d0 for
// railway tracks and its own cases 0xb and 0xc for bridges and tunnels; each
// node gets its piece from FUN_100f2e60 (roads), FUN_100f3dc0 (alleys) or
// FUN_100f4790 (tracks), the model from FUN_100ba260, and slopes from
// FUN_100f2550. See docs/formats/grid.md, "Building roads".
#include "sim/Metro.h"
#include "core/Text.h"
#include "sim/RoadNetwork.h"
#include "game/TramRoads.h"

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
        {"GRID_ITEM_SMALL_TRAM", 10}, {"GRID_ITEM_LARGE_TRAM", 11}, {"GRID_ITEM_AVENUE_TRAM", 12},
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
        if (!type || def.generatedDiagonal || def.meshPath.empty() || isMonorail(def) || (isTramRoad(def.variation) && tramRoadAlternate(def.name))) continue;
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
    // A single click leaves a track without ports. Keep it addressable so
    // the next stroke can turn it into an end, including after a reload.
    const bool isolatedTrack = type >= 10 && type <= 12 && (isTramRoad(def.variation) || def.name == "tram_small_orphan");
    if (!type || def.stop || (!def.connections && !isolatedTrack) || isMonorail(def)) return;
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

std::uint32_t MetroLayout::stopWayAt(int x, int z, bool tram) const {
    if (x < 0 || z < 0 || x >= static_cast<int>(city_.map.width) || z >= static_cast<int>(city_.map.depth)) return kNone;
    const auto it = blocks_.find(static_cast<std::uint32_t>(z) * city_.map.width + static_cast<std::uint32_t>(x));
    if (it == blocks_.end()) return kNone;
    std::uint32_t found = kNone; // the engine keeps the last of the cell's list
    for (const Block& b : it->second) {
        if (b.way == kNone) continue;
        const auto n = roadNodes_.find(b.way);
        if (n == roadNodes_.end()) continue;
        for (const RoadNode& r : n->second) {
            if (r.id != b.id) continue;
            if (tram ? r.type < 10 || r.type > 12 : r.type < 2 || r.type > 6) continue;
            // The item, or for rails the road they hang on.
            std::uint32_t flags = r.flags;
            const auto isStraight = [](const RoadNode& way) {
                for (const std::uint32_t c : {0x44u, 0x11u, 0x22u, 0x88u})
                    if (way.connections == c || way.connections == c << 8 || way.connections == c << 16) return true;
                return false;
            };
            bool straight = isStraight(r);
            if (tram)
                for (const RoadNode& u : n->second)
                    if (u.type >= 2 && u.type <= 6) {
                        flags |= u.flags;
                        // Straight rails over a junction: the platform would stand where cars cross.
                        straight = straight && isStraight(u);
                    }
            if (flags & 0xe000) continue;
            found = straight ? r.id : kNone; // a junction or a turn is refused
        }
    }
    return found;
}

std::vector<std::uint32_t> MetroLayout::roadsAt(int nx, int nz) const {
    std::vector<std::uint32_t> out;
    if (const auto it = roadNodes_.find(nodeKey(nx, nz)); it != roadNodes_.end())
        for (const RoadNode& n : it->second) out.push_back(n.id);
    return out;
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
    cutWays(*self, static_cast<std::int16_t>(at->second & 0xFFFF), static_cast<std::int16_t>(at->second >> 16), gone, left, open);
}

void MetroLayout::cutWays(const RoadNode node, int nx, int nz, const std::unordered_set<std::uint32_t>& gone, std::map<std::uint32_t, std::uint32_t>& left,
                          std::vector<std::uint32_t>& open) const {
    for (int byte = 0; byte < 4; ++byte)
        for (int k = 0; k < 8; ++k) {
            const std::uint32_t bit = 1u << (8 * byte + k);
            if (!(node.connections & bit)) continue;
            // How far the node of that way is: alleys 1 cell, railways and
            // small roads 4, wide roads 8 along an axis and 4 diagonally.
            const int d = node.type == 1 ? 1 : (node.type >= 8 && node.type <= 10) || byte == 0 || (k & 1) ? 4 : 8;
            const std::uint32_t back = 1u << (8 * byte + ((k + 4) & 7));
            const auto there = roadNodes_.find(nodeKey(nx + kDx[k] * d, nz + kDz[k] * d));
            if (there == roadNodes_.end()) continue;
            const RoadNode* other = nullptr;
            for (const RoadNode& r : there->second)
                if ((node.type >= 10 && node.type <= 12) != (r.type >= 10 && r.type <= 12)) continue;
                else if ((r.connections & back) && !gone.contains(r.id) && std::abs(r.height - node.height) <= 0x100 &&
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

MetroLayout::Plan MetroLayout::planRoad(Vec3 from, Vec3 to, const RoadTool& input) const {
    RoadTool tool = input;
    const bool pickSide = tool.road == Road::Tram && tool.variation == kPickTramSide;
    if (pickSide) tool.variation = kRightTramStreet;
    if (tool.road == Road::Tram && isTramRoad(tool.variation)) {
        // A rail tool upgrades the road underneath; it never creates roads.
        RoadTool ordinary;
        ordinary.road = Road::Tram;
        ordinary.repaint = true;
        Plan result = planRoad(from, to, ordinary);
        if (!result.refusal.empty()) return result;
        result.prices.clear();
        std::unordered_set<std::uint32_t> replaced(result.removed.begin(), result.removed.end());
        std::unordered_map<std::uint32_t, std::uint32_t> converted;
        const auto variant = [&](const ObjectDef& old, bool road) -> const ObjectDef* {
            std::string stem = stripExtension(old.meshPath.substr(old.meshPath.find_last_of('/') + 1));
            if (old.name.starts_with("ocim")) {
                const std::string marker = road ? "_road_" : "_rail_";
                stem = tramRoadWithoutAdapter(old.name.substr(old.name.find(marker) + marker.size()));
                if (tramRoadReversed(stem)) stem.resize(stem.size()-8);
            } else if (stem.ends_with("_terminus") && old.name.starts_with("tram_")) stem = old.name.substr(5);
            return city_.catalog.find("ocim" + std::to_string(tool.variation) + (road ? "_road_" : "_rail_") + stem);
        };
        // Only the nodes visited by the mouse stroke have a direction.
        // Endpoint repairs may add neighbours in either order to the plan.
        std::unordered_map<std::uint32_t, Vec3> headings;
        headings.reserve(result.way.size());
        for (std::size_t i = 0; i < result.way.size(); ++i) {
            const Vec3 at = result.way[i];
            const Vec3 before = result.way[i ? i-1 : i];
            const Vec3 after = result.way[std::min(i+1, result.way.size()-1)];
            const float cs = city_.map.cellSize;
            headings[nodeKey(static_cast<int>(at.x/cs)-2, static_cast<int>(at.z/cs)-2)] = after-before;
        }
        // Choose the physical lane once, at mouse-down. The signed offset
        // changes with the stroke direction, so a reverse drag from the
        // same pavement keeps the tracks on that pavement.
        if (pickSide && !result.way.empty()) {
            const float cs = city_.map.cellSize;
            const Vec3 centre = result.way.front();
            const auto key = nodeKey(static_cast<int>(centre.x/cs)-2, static_cast<int>(centre.z/cs)-2);
            Vec3& heading = headings.at(key);
            Vec3 offset = from - centre;
            if (const auto it = roadNodes_.find(key); it != roadNodes_.end()) {
                for (const auto& road : it->second) {
                    if (road.type != 2 || !(road.flags & 4)) continue;
                    const auto ports = road.connections & 0x55u;
                    if (std::popcount(ports) != 2) break;
                    const int a = std::countr_zero(ports), b = std::countr_zero(ports & (ports-1));
                    const Vec3 u{float(kDx[a]),0,float(kDz[a])}, v{float(kDx[b]),0,float(kDz[b])};
                    Vec3 axis = v-u;
                    if (dot(axis, heading) < 0) axis = axis * -1;
                    if (dot(u,v) == 0) {
                        // On a bend the street centreline is a quarter circle.
                        const Vec3 corner = (u+v)*(2*cs);
                        const Vec3 radial{offset.x-corner.x,0,offset.z-corner.z};
                        offset = normalize(corner)*(2*cs-length(radial));
                    }
                    heading = axis;
                    break;
                }
            }
            if (heading.x*offset.z - heading.z*offset.x < 0) tool.variation = kLeftTramStreet;
        }
        const auto directed = [&](const ObjectDef* def, int rotation, Vec3 drag) {
            if (!vfs_ || !isOneWayTramRoad(def->variation)) return def;
            const auto paths = RoadNetwork::tileLanes(ObjectMesh::parse(vfs_->read(def->meshPath)).nodes, "");
            if (paths.size() != (isTramTrack(*def) ? 2u : 1u)) return def;
            const auto& points = paths.front().points;
            const Vec3 d = points.back().position - points.front().position;
            const float yaw = kPi + static_cast<float>(rotation) * kPi / 2;
            const Vec3 heading{d.x * std::cos(yaw) + d.z * std::sin(yaw), 0, d.z * std::cos(yaw) - d.x * std::sin(yaw)};
            if (dot(heading, drag) < -0.01f)
                if (const auto* reverse = city_.catalog.find(def->name + "_reverse")) return reverse;
            return def;
        };
        // A stroke extending an existing end inherits its physical lane
        // and car direction, including when dragged back towards that end.
        // Retracing an already equipped section explicitly changes sides.
        if (pickSide && result.way.size() > 1) {
            const RoadNode* anchor = nullptr;
            Vec3 along{};
            bool extends = false;
            for (const Vec3 at : result.way) {
                const float cs = city_.map.cellSize;
                const auto key = nodeKey(static_cast<int>(at.x/cs)-2, static_cast<int>(at.z/cs)-2);
                const auto it = roadNodes_.find(key);
                if (it == roadNodes_.end()) continue;
                for (const auto& road : it->second) {
                    if (road.type != 2) continue;
                    if (!isOneWayTramRoad(road.variation)) extends = true;
                    else if (!anchor && std::popcount(road.connections) == 2) {
                        anchor = &road;
                        along = headings.at(key);
                    }
                }
            }
            // An end on a T has no unique car direction. Follow the
            // existing rail back one tile to find its approach instead.
            if (!anchor && extends) {
                for (bool first : {true,false}) {
                    const auto at = first ? result.way.front() : result.way.back();
                    const int x = static_cast<int>(at.x/city_.map.cellSize)-2;
                    const int z = static_cast<int>(at.z/city_.map.cellSize)-2;
                    const auto here = roadNodes_.find(nodeKey(x,z));
                    if (here == roadNodes_.end()) continue;
                    for (const auto& rail : here->second) {
                        if (rail.type != 10 || !isOneWayTramRoad(rail.variation) || !std::has_single_bit(rail.connections & 255u)) continue;
                        const int d = std::countr_zero(rail.connections);
                        const auto near = roadNodes_.find(nodeKey(x+4*kDx[d],z+4*kDz[d]));
                        if (near == roadNodes_.end()) continue;
                        for (const auto& road : near->second) {
                            if (road.type != 2 || !isOneWayTramRoad(road.variation) || road.height != rail.height ||
                                std::popcount(road.connections) != 2) continue;
                            anchor = &road;
                            along = Vec3{float(kDx[d]),0,float(kDz[d])} * (first ? -1.f : 1.f);
                        }
                    }
                    if (anchor) break;
                }
            }
            if (anchor && extends) {
                tool.variation = anchor->variation;
                const auto* old = defOf(anchor->id);
                const auto* base = variant(*old, true);
                if (base && tramRoadReversed(directed(base, anchor->rotation, along)->name) != tramRoadReversed(old->name))
                    for (auto& entry : headings) entry.second = entry.second * -1;
            }
        }
        const std::size_t tracks = result.pieces.size();
        for (std::size_t i = 0; i < tracks; ++i) {
            const Piece raw = result.pieces[i];
            if (!isTramTrack(*raw.def)) continue;
            Held track;
            track.def = raw.def; track.x = raw.x; track.z = raw.z;
            track.rotation = raw.rotation; track.height = raw.height;
            const auto roadId = tramRoad(track);
            if (roadId == kNone) continue;
            const Held road = held(roadId);
            const int wanted = tool.variation == kGrassTramRoad ? 5 : 2;
            if (wayType(road.def->type) != wanted) continue;
            const auto [nx,nz] = wayNodeOf(*raw.def, raw.rotation, raw.x, raw.z);
            const auto stroke = headings.find(nodeKey(nx,nz));
            if (isOneWayTramRoad(tool.variation) && stroke == headings.end()) continue;
            const Vec3 drag = stroke == headings.end() ? to-from : stroke->second;
            auto parent = converted.find(roadId);
            if (parent == converted.end()) {
                const ObjectDef* def = variant(*road.def, true);
                if (!def) { result.refusal = "This road cannot carry this tram track type."; return result; }
                def = directed(def, road.rotation, drag);
                const auto index = static_cast<std::uint32_t>(result.pieces.size());
                parent = converted.emplace(roadId, index).first;
                const int texture = roadId & kLaid ? (textures_.contains(roadId) ? textures_.at(roadId) : 0) : static_cast<int>(city_.map.items[roadId].textureVariation());
                result.pieces.push_back({def, road.x, road.z, road.height, road.rotation, kNone, kNone, texture});
                if (replaced.insert(roadId).second) result.removed.push_back(roadId);
                if (const auto children = children_.find(roadId); children != children_.end())
                    for (auto child : children->second)
                        if (part(child) && replaced.insert(child).second) result.removed.push_back(child);
            }
            Piece& rails = result.pieces[i];
            if (const auto* def = variant(*raw.def, false)) rails.def = directed(def, raw.rotation, drag);
            else { result.refusal = "No compatible tram piece exists for this road."; return result; }
            rails.parent = parent->second; rails.parentId = kNone;
        }
        if (converted.empty()) {
            result.refusal = tool.variation == kGrassTramRoad ? "Apply these central tram tracks to a large road." : "Apply these one-way tram tracks to a small road.";
            return result;
        }
        const std::size_t roadCount = result.pieces.size() - tracks;
        std::rotate(result.pieces.begin(), result.pieces.begin() + static_cast<std::ptrdiff_t>(tracks), result.pieces.end());
        for (Piece& piece : result.pieces)
            if (piece.parent != kNone) piece.parent = static_cast<std::uint32_t>(piece.parent >= tracks ? piece.parent - tracks : piece.parent + roadCount);
        finish(result, replaced);
        return result;
    }
    Plan result;
    result.integratedRails = tool.road != Road::Tram && isTramRoad(tool.variation);
    const float cs = city_.map.cellSize;
    const int W = static_cast<int>(city_.map.width), D = static_cast<int>(city_.map.depth);
    const int mode = static_cast<int>(tool.road); // 0 to 5 the roads, 6 the railway, 10 the alleys, 17 the tram rails
    const bool alley = tool.road == Road::Alley, rail = tool.road == Road::Rail;
    // GRIDMODE_LAY_RAILS (FUN_100f83e0): the rails walk as the tracks do, and
    // each node gets a tram piece (FUN_100f5520): GRID_ITEM_SMALL_TRAM on the
    // ground and on small roads, _LARGE_TRAM on a large road, _AVENUE_TRAM on
    // an avenue, with the connections in the byte of that road.
    const bool tram = tool.road == Road::Tram;
    const bool bridge = tool.way == Way::Bridge, tunnel = tool.way == Way::Tunnel;
    if (isTramRoad(tool.variation) && (bridge || tunnel)) {
        result.refusal = "These tram streets must be built on the ground.";
        return result;
    }
    int type = alley ? 1 : rail ? 9 : tram ? 10 : mode + 2; // FUN_100f2e60: toolMode to item type
    int shift = mode == 3 ? 8 : mode == 4 ? 16 : (mode == 5 || rail) ? 24 : 0; // the byte of the connections
    const bool wide = mode >= 3 && mode <= 5;
    const int step = alley ? 1 : 4;

    // The cells under the pointer; wide roads keep to nodes whose x / 4 + z / 4
    // is even, moving to the neighbour on the side of the pointer (FUN_100f7a70).
    const auto cell = [&](Vec3 p) { return std::pair{static_cast<int>(std::floor(p.x / cs)), static_cast<int>(std::floor(p.z / cs))}; };
    const auto snap = [&](std::pair<int, int> c) {
        auto [x, z] = c;
        if (alley) return std::pair{x, z};
        if (wide && (((x & ~3) + z) & 4)) { // FUN_100f83e0 works it out too, then keeps the plain node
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
    auto [sx, sz] = snap(c0);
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
        const RoadNode* road = nullptr; ///< rails: the road on the ground under the node (FUN_100f5520's param_6)
    };
    std::vector<Step> steps;
    bool tramRefused = false; // FUN_100f83e0's uStack_bc: every piece in error
    if (tram) {
        // FUN_100f83e0's own walk. Nodes 4 cells apart; on a large road or an
        // avenue the rails go from one of its nodes to the next (8 cells along
        // an axis) and keep to its nodes; on a slope or a bridge they follow
        // the road's connections. A node on a road but not on its node, or on
        // a road that refuses trams (GRID_ITEM_DISABLE_TRAM), puts every piece
        // in error.
        const auto roadUnder = [&](int x, int z, const RoadNode* bridgeOf) -> const RoadNode* {
            // FUN_100b6ba0(x + 1, z + 1, 2, 2): the first way item of types 2 to 6
            // on the ground (GRID_ITEM_COVER), or on the same bridge. Where a
            // piece over several nodes (a 45 degree turn) overlaps the road of
            // this node, the latter: the engine's cells list each item where
            // its shape is, which the corners of a turn are not.
            if (const auto own = roadNodes_.find(nodeKey(x, z)); own != roadNodes_.end())
                for (const RoadNode& r : own->second)
                    if (r.type >= 2 && r.type <= 6 && (bridgeOf ? r.height == bridgeOf->height && r.connections2 : (r.flags & 4) != 0)) return &r;
            for (int j = z + 1; j < z + 3; ++j)
                for (int i = x + 1; i < x + 3; ++i) {
                    if (i < 0 || j < 0 || i >= W || j >= D) continue;
                    const auto it = blocks_.find(static_cast<std::uint32_t>(j) * city_.map.width + static_cast<std::uint32_t>(i));
                    if (it == blocks_.end()) continue;
                    for (const Block& b : it->second) {
                        if (b.way == kNone) continue;
                        const auto n = roadNodes_.find(b.way);
                        if (n == roadNodes_.end()) continue;
                        for (const RoadNode& r : n->second) {
                            if (r.id != b.id || r.type < 2 || r.type > 6) continue;
                            if (bridgeOf ? r.height == bridgeOf->height && r.connections2 : (r.flags & 4) != 0) return &r;
                        }
                    }
                }
            return nullptr;
        };
        // A wide road occupies several plain grid nodes. Anchor both ends to
        // its own node even when the pointer is over the other half of it.
        const auto onRoad = [&](int& x, int& z) {
            if (const RoadNode* r = roadUnder(x, z, nullptr); r && r->type >= 5 && !r->connections2) {
                const auto node = wayNodeOf(*defOf(r->id), r->rotation, r->x, r->z);
                x = node.first;
                z = node.second;
            }
        };
        onRoad(sx, sz);
        onRoad(ex, ez);
        // A reserved track dragged across a bend follows the street. Only
        // consider reciprocal ground connections that approach the pointer
        // on each axis. Never go around a block to reach a parallel street.
        if (tool.repaint && sx != ex && sz != ez) {
            const auto street = [&](int x, int z) -> const RoadNode* {
                const auto it = roadNodes_.find(nodeKey(x, z));
                if (it != roadNodes_.end())
                    for (const RoadNode& r : it->second)
                        if (r.type == 2 && (r.flags & 0xc0f4) == 4 && !r.connections2 && !defOf(r.id)->disableTram)
                            return &r;
                return nullptr;
            };
            struct Visit { int x, z; const RoadNode* road; std::size_t parent; };
            std::vector<Visit> queue;
            std::unordered_set<std::uint32_t> seen;
            if (const auto* start = street(sx, sz); start && street(ex, ez))
                queue.push_back({sx, sz, start, 0});
            for (std::size_t i = 0; i < queue.size() && i < 4096; ++i) {
                const auto [x, z, road, parent] = queue[i];
                if (x == ex && z == ez) {
                    for (std::size_t j = i;; j = queue[j].parent) {
                        const Visit& v = queue[j];
                        const Visit& prev = queue[v.parent];
                        const auto back = bitOf(prev.x-v.x, prev.z-v.z);
                        const auto next = steps.empty() ? 0u : bitOf(steps.back().x-v.x, steps.back().z-v.z);
                        steps.push_back({v.x, v.z, back | next, j == 0, j == i, v.road});
                        if (!j) break;
                    }
                    std::reverse(steps.begin(), steps.end());
                    break;
                }
                for (int k = 0; k < 8; ++k) {
                    if (!(road->connections & (1u << k))) continue;
                    if ((kDx[k] && kDx[k] != sign(ex-x)) || (kDz[k] && kDz[k] != sign(ez-z))) continue;
                    const int nx = x + 4*kDx[k], nz = z + 4*kDz[k];
                    const auto* next = street(nx, nz);
                    if (next && (next->connections & (1u << ((k+4)%8))) && seen.insert(nodeKey(nx,nz)).second)
                        queue.push_back({nx, nz, next, i});
                }
            }
        }
        // FUN_100f1cd0: rails hanging on a road already on that node.
        const auto railsOnRoadAt = [&](int nx, int nz) {
            const auto it = roadNodes_.find(nodeKey(nx, nz));
            if (it == roadNodes_.end()) return false;
            bool rails = false, road = false;
            for (const RoadNode& r : it->second) {
                rails = rails || (r.type >= 10 && r.type <= 12);
                road = road || (r.type >= 2 && r.type <= 6 && (r.flags & 4));
            }
            return rails && road;
        };
        int x = sx, z = sz, bx = sx, bz = sz, dx = 0, dz = 0;
        const RoadNode* prev = nullptr;
        bool jumped = false, onBridge = false;
        const bool followStreet = !steps.empty();
        for (int guard = 0; !followStreet; ++guard) {
            if (guard > 4096) {
                result.refusal = "These rails would be too long.";
                return result;
            }
            std::uint32_t back = 0;
            const bool wasJumped = jumped;
            if (!jumped) {
                back = bitOf(-dx, -dz);
                const std::uint32_t fwd = bitOf(dx, dz);
                int mul = 1;
                if (prev && prev->type == 6) {
                    if (prev->connections & fwd << 16) back <<= 16;
                    else if (prev->connections & fwd << 8) back <<= 8;
                    mul = 2;
                } else if (prev && prev->type == 5) {
                    if (prev->connections & fwd << 8) back <<= 8;
                    mul = 2;
                }
                // Twice as far along an axis on a wide road, to its next node;
                // a step of 8 already (from a slope or bridge of that road)
                // stays 8 (L:0x08193b00 in Pfahli's transcription, step2).
                x += dx * (mul == 2 && !dz && std::abs(dx) == 4 ? 2 : 1);
                z += dz * (mul == 2 && !dx && std::abs(dz) == 4 ? 2 : 1);
            }
            const RoadNode* const before = prev;
            const RoadNode* r = roadUnder(x, z, onBridge ? before : nullptr);
            prev = nullptr;
            jumped = false;
            bool error = false;
            if (r) {
                auto [rx, rz] = wayNodeOf(*defOf(r->id), r->rotation, r->x, r->z);
                if (r->connections2) {
                    // A bridge or tunnel piece over several nodes: the one the rails are on.
                    const int st = r->type < 5 ? 4 : 8;
                    const int kx = st - (rx - r->x), kz = st - (rz - r->z);
                    while (kx + rx <= x) rx += st;
                    while (kz + rz <= z) rz += st;
                }
                if (r->type > 4 && (!before || before->type == 2)) {
                    // Onto a wide road from the ground or a small road: on to its node.
                    if (std::abs(dx) == 4 && !dz && rx != x && rz == z) {
                        const int s = wasJumped ? -dx : dx;
                        if (x == bx) bx += s;
                        x += s;
                    }
                    if (std::abs(dz) == 4 && !dx && rz != z && rx == x) {
                        const int s = wasJumped ? -dz : dz;
                        if (z == bz) bz += s;
                        z += s;
                    }
                }
                if (r->type > 4) {
                    if (bx == x) {
                        if (ex == x) ex = rx;
                        x = bx = rx;
                    }
                    if (bz == z) {
                        if (ez == z) ez = rz;
                        z = bz = rz;
                    }
                }
                // Following a slope (its connections) or a bridge (its second
                // connections): pass 0 at the start, from the far side; pass 1 on the way.
                const bool bridged = (r->flags & 0xc000) != 0;
                const int st = r->type < 5 ? 4 : 8;
                onBridge = false;
                for (int pass = 0; pass < 2 && !jumped; ++pass) {
                    int ox = 0, oz = 0;
                    // A way out at offset (ox, oz), taken in pass 0 against the
                    // movement on the axis looked at, in pass 1 with it, in both when still.
                    const auto takes = [&](int moving, int towards) {
                        if (!moving) return true;
                        return pass == 0 ? sign(moving) != sign(towards) : sign(moving) == sign(towards);
                    };
                    if (bridged) {
                        const std::uint32_t c = r->connections2;
                        if ((c & 0x10) && takes(dz, 1)) oz = st;
                        else if ((c & 0x40) && takes(dx, -1)) ox = -st;
                        else if ((c & 0x01) && takes(dz, -1)) oz = -st;
                        else if ((c & 0x04) && takes(dx, 1)) ox = st;
                    } else if (r->flags & 0xf0) {
                        const std::uint32_t c = r->connections;
                        if ((c & 0x101010) && takes(dz, 1)) oz = st;
                        else if ((c & 0x404040) && takes(dx, -1)) ox = -st;
                        else if ((c & 0x010101) && takes(dz, -1)) oz = -st;
                        else if ((c & 0x040404) && takes(dx, 1)) ox = st;
                        else if ((c & 0x202020) && takes(dz, 1)) ox = -4, oz = 4;
                        else if ((c & 0x808080) && takes(dx, -1)) ox = -4, oz = -4;
                        else if ((c & 0x020202) && takes(dz, -1)) ox = 4, oz = -4;
                        else if ((c & 0x080808) && takes(dx, 1)) ox = 4, oz = 4;
                    }
                    if (pass == 0) {
                        if (x != bx || z != bz) continue;
                        const bool away = ox ? (sign(ex - x) != sign(ox) || (oz && sign(ez - z) != sign(oz))) : (oz && sign(ez - z) != sign(oz));
                        if (!away) continue;
                        dx = -ox;
                        dz = -oz;
                        if (!bridged && railsOnRoadAt(rx + ox, rz + oz)) continue;
                        x = bx = rx + ox;
                        z = bz = rz + oz;
                        jumped = true;
                        onBridge = bridged;
                    } else if ((ox || oz) && (bridged || !railsOnRoadAt(rx + ox, rz + oz))) {
                        ex = ox < 1 ? std::min(ex, rx + ox) : std::max(ex, rx + ox);
                        ez = oz < 1 ? std::min(ez, rz + oz) : std::max(ez, rz + oz);
                        dx = ox;
                        dz = oz;
                        onBridge = bridged;
                    }
                }
                if (!jumped) error = rx != x || rz != z || defOf(r->id)->disableTram;
                prev = r;
            } else {
                onBridge = false;
            }
            if (jumped) {
                if (x == ex && z == ez) break;
                continue;
            }
            // The way on: as the roads, straight on until the distances left
            // on both axes are equal (within 4 cells on a wide road), then diagonally.
            if (sign(x - ex) == sign(dx)) {
                dx = 0;
                ex = x;
            }
            if (sign(z - ez) == sign(dz)) {
                dz = 0;
                ez = z;
            }
            const int tol = prev && prev->type > 4 ? 4 : 0;
            const int ix = x - ex, iz = z - ez;
            if (tol < std::abs(std::abs(ix) - std::abs(iz))) {
                if (!dx && !dz) {
                    if (std::abs(ix) < std::abs(iz)) dz = sign(ez - z) * 4;
                    else dx = sign(ex - x) * 4;
                }
            } else {
                dx = sign(ex - x) * 4;
                dz = sign(ez - z) * 4;
            }
            if (std::abs(ix) + std::abs(iz) <= tol) {
                ex = x;
                ez = z;
                dx = dz = 0;
            }
            const std::uint32_t fwd = bitOf(dx, dz);
            std::uint32_t conn = back | fwd;
            if (prev && prev->type == 5 && (prev->connections & fwd << 8)) conn = back | fwd << 8;
            else if (prev && prev->type == 6 && ((fwd << 16 | fwd << 8) & prev->connections)) conn = back | ((fwd << 16 | fwd << 8) & prev->connections);
            tramRefused = tramRefused || error;
            const bool last = x == ex && z == ez;
            steps.push_back({x, z, conn, x == bx && z == bz, last, prev});
            if (last) break;
        }
        if (steps.empty()) {
            result.refusal = "Drag to lay rails.";
            return result;
        }
    } else {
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
            } else if (rail || tram) {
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
        bool onRoad = false; ///< rails on a road: at the road's height and slope (FUN_100f5520)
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
    const auto familyOf = [](int t) { return t == 1 ? 1 : t == 9 || t == 8 ? 9 : t >= 10 && t <= 12 ? 10 : 2; };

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
        // Rails have none and end there as anywhere (FUN_100f5520 asks FUN_100f1270 for no edge flags).
        if (!alley && !tram) {
            if (s.x == W - 4) flags |= 0x40000, conn2 |= 0x04;
            else if (s.x == W) flags |= 0x80000, conn2 |= 0x04;
            if (s.x == 0) flags |= 0x40000, conn2 |= 0x40;
            else if (s.x == -4) flags |= 0x80000, conn2 |= 0x40;
            if (s.z == D - 4) flags |= 0x40000, conn2 |= 0x10;
            else if (s.z == D) flags |= 0x80000, conn2 |= 0x10;
            if (s.z == 0) flags |= 0x40000, conn2 |= 0x01;
            else if (s.z == -4) flags |= 0x80000, conn2 |= 0x01;
        }
        bool joins = s.first || s.last || (!bridge && !tunnel && !rail && !tram);
        if ((bridge || tunnel) && !(s.first && s.last)) {
            conn2 = s.conn; // the second key: the ways in its own byte
            flags = bridge ? 0x4000u : 0x8000u;
            if (s.first || s.last) flags |= (mode < 3 || mode > 5) ? 0x80u : 0x40u; // the ends: slopes 1:2, 1:4 for wide roads
        }
        if (rail || tram) joins = true; // tracks join what is on any node (FUN_100f4790); rails only merge on their own node, and join their neighbours at the ends (FUN_100f5520)
        const bool ends = s.first || s.last;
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
                if (tram) return r->type >= 10 && r->type <= 12 && (r->flags & 0x4004) != 0x4000 && (r->flags & 0x8004) != 0x8000;
                if (alley) return r->type == 1;
                if (r->type <= 1 || r->type >= 8) return false;
                if (type == 4 && height != kGround && r->height != height) return false;
                return (r->flags & 0x4004) != 0x4000 || r->type == 4; // not the middle of a bridge
            };
            const auto widen = [&](const RoadNode* r, std::uint32_t rbit) {
                // The class of a join: the smaller of the two ways (FUN_100f2e60).
                if (alley || rail) return rbit << (rail ? 24 : 0);
                if (tram) return type >= 12 && r->type >= 12 ? rbit << 16 : type >= 11 && r->type >= 11 ? rbit << 8 : rbit;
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
                const int st = alley ? 1 : tram ? (type > 10 || r->type > 10 ? 8 : 4) : rail ? 4 : (mode > 2 || r->type > 4) ? 8 : 4;
                std::uint32_t rbit = 0;
                if (rx + st == s.x && rz == s.z) rbit = 0x04;
                else if (rx == s.x + st && rz == s.z) rbit = 0x40;
                else if (rx == s.x && rz + st == s.z) rbit = 0x10;
                else if (rx == s.x && rz == s.z + st) rbit = 0x01;
                if (rx == s.x && rz == s.z) {
                    // The same node: one piece with both ways.
                    const bool customJoin = isTramRoad(tool.variation) || isTramRoad(r->variation);
                    const bool sameKind = tram ? r->type == type : r->type == type || (type < 5 && r->type < 5) || (customJoin && type >= 2 && type <= 6 && r->type >= 2 && r->type <= 6) || rail;
                    if (!(height == kGround || r->height == height) || !sameKind || (r->flags & 0xf0)) continue;
                    std::uint32_t rflags = r->flags & ~4u;
                    if (!(rflags & 0xc000)) rflags &= ~0xf0u;
                    const bool crossesTramStreet = !tram && isTramRoad(r->variation) && (conn & ~r->connections);
                    const int jointType = !tram && customJoin && type >= 2 && type <= 6 && r->type >= 2 && r->type <= 6 ? std::max(type, r->type) : r->type;
                    Work m = make(jointType, tram || crossesTramStreet ? r->variation : tool.variation, r->connections | conn, r->connections2, rflags, s.x, s.z, r->height, r->texture);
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
                // Interior road nodes merge with the piece they cross, but must
                // not connect automatically to every neighbouring parallel road.
                if (!ends && !rail && !tram) continue;
                bool spread = true;
                if (rbit && tram) {
                    // Rails join their neighbours at their ends only, and on a
                    // slope or a bridge only along it: theirs, and the one under
                    // the neighbour (FUN_100f5520; L:0x081926b0 in Pfahli's
                    // transcription, createTramBlock).
                    const RoadNode* under = nullptr;
                    if (const auto it = roadNodes_.find(nodeKey(rx, rz)); it != roadNodes_.end())
                        for (const RoadNode& u : it->second)
                            if (u.type >= 2 && u.type <= 6 && u.height == r->height && !isReplaced(&u)) under = &u;
                    const bool alongX = rbit == 0x04 || rbit == 0x40;
                    const auto across = [&](const RoadNode* w) { return w && (w->flags & 0xc0f0) && ((~w->rotation & 1) != 0) != alongX; };
                    if (!ends || across(s.road) || across(under)) rbit = 0;
                    // The turns beside the join are looked for in every byte only
                    // when the neighbour's road does not go this way itself.
                    if (rbit && under && (under->connections & widen(r, rbit))) spread = false;
                }
                if (rbit) join(r, rbit, spread);
            }
            if (ends)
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
                    else if (tram && (type == 11 || r->type == 11)) {
                        // FUN_100f5520: off the middle of a large road, to rails
                        // on a road whose small way leaves that way.
                        const RoadNode* under = nullptr;
                        if (const auto it = roadNodes_.find(nodeKey(rx, rz)); it != roadNodes_.end())
                            for (const RoadNode& u : it->second)
                                if (u.type >= 2 && u.type <= 6 && (u.flags & 4)) under = &u;
                        if (under && (type == 11 || under->type == 5)) {
                            if (rx + 4 == s.x && rz + 8 == s.z) rbit = 0x08;
                            if (rx + 4 == s.x && rz == s.z + 8) rbit = 0x02;
                            if (rx == s.x + 4 && rz + 8 == s.z) rbit = 0x20;
                            if (rx == s.x + 4 && rz == s.z + 8) rbit = 0x80;
                            if (rx + 8 == s.x && rz + 4 == s.z) rbit = 0x08;
                            if (rx == s.x + 8 && rz + 4 == s.z) rbit = 0x20;
                            if (rx + 8 == s.x && rz == s.z + 4) rbit = 0x02;
                            if (rx == s.x + 8 && rz == s.z + 4) rbit = 0x80;
                            if (!(under->connections & rbit)) rbit = 0;
                            spread = false;
                        }
                    } else if (!alley && !rail && !tram && mode < 3) {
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
                    // Two adjacent arms of a street corner are diagonal
                    // neighbours on the grid, but have no direct rail link.
                    if (tool.repaint && s.road && s.road->type == 2 && r->type == 10 &&
                        !(s.road->connections & rot(rbit, 4))) continue;
                    if (rbit) join(r, rbit, spread);
                }
        }
        // Level crossings: a straight small road over a straight railway, or the other way round.
        if (!(flags & 0xc000) && !alley && !tram) {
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
        if (tram) {
            // FUN_100f5520: the road under the node (local_3c, local_34); the
            // walk gives the connections in that road's bytes already.
            type = s.road && s.road->type == 5 ? 11 : s.road && s.road->type == 6 ? 12 : 10;
            shift = 0;
        }
        const std::uint32_t endFlags = (bridge || tunnel) ? 0xFFFFFFFFu : s.first ? startSide : s.last ? endSide : 0;
        int height = kGround;
        if (tool.road == Road::ElevatedRamp) height = s.first ? startHeight : (startHeight < endHeight && !s.last ? startHeight : endHeight);
        if (tram && s.road) height = s.road->height;
        place(s, endFlags, height);
        if (tram && s.road)
            for (Work& w : list) {
                if (w.nx != s.x || w.nz != s.z || w.merged || w.type != type || w.onRoad) continue;
                // On the road: its height, and on a slope (not a bridge's or
                // tunnel's) the rails' slope of that road's, turned as the road.
                w.onRoad = true;
                w.height = s.road->height;
                const std::uint32_t slope = s.road->flags & 0xf0;
                if (slope && !(s.road->flags & 0xc000)) {
                    if (const auto m = roadModel(w.type, w.variation, w.conn, w.conn2, (w.flags & ~0xc0000u) | slope)) {
                        w.def = m->def;
                        w.rotation = s.road->rotation;
                        w.flags |= slope;
                    } else {
                        w.error = true;
                    }
                }
            }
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
        const int rise = alley || rail ? 0x80 : 0x100; // the rails tool passes 0x100, as the roads
        const auto capable = [&](const Work& w) { return !w.merged && !w.onRoad && w.def && roadModel(w.type, w.variation, w.conn, w.conn2, w.flags | 0x20).has_value(); };
        if (!list.empty()) {
            int run = list.front().height;
            for (std::size_t i = 0; i < list.size(); ++i) {
                Work& w = list[i];
                if (w.merged || w.onRoad) {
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
                if (w.onRoad) {
                    run = w.height;
                    continue;
                }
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

    // A piece that would replace one just like it changes nothing: neither goes
    // in the plan, so the tools drawn again over what is there lay nothing.
    const auto unchanged = [&](const Work& w) {
        if (tool.repaint) return false;
        if (w.replaces == kNone || !w.def || w.error) return false;
        const auto k = roadNodeOfId_.find(w.replaces);
        if (k == roadNodeOfId_.end()) return false;
        // Demolishing one rail cuts both neighbours back to buffers.
        // Repainting the same integrated street must still rebuild those
        // rails when the drag continues through the old end.
        if (result.integratedRails && isOneWayTramRoad(w.def->variation) && std::popcount(w.conn) == 2) {
            for (const RoadNode& rail : roadNodes_.at(k->second))
                if (rail.type == 10 && rail.height == w.height && isOneWayTramRoad(rail.variation) &&
                    std::has_single_bit(rail.connections) && (rail.connections & w.conn)) {
                    const auto missing = w.conn & ~rail.connections;
                    for (const Step& step : steps)
                        if (step.x == w.nx && step.z == w.nz && (step.conn & missing)) return false;
                }
        }
        for (const RoadNode& r : roadNodes_.at(k->second))
            if (r.id == w.replaces) {
                const auto [cx, cz] = wayCornerOf(*w.def, w.rotation, w.nx, w.nz);
                return defOf(r.id) == w.def && r.x == cx && r.z == cz && r.rotation == (w.rotation & 3) && r.height == w.height && r.texture == w.texture;
            }
        return false;
    };
    std::erase_if(list, [&](const Work& w) {
        if (!unchanged(w)) return false;
        replaced.erase(w.replaces);
        return true;
    });
    // The plan: what is replaced goes, then the pieces with their parts (onPlace).
    if (tool.repaint)
        for (const Step& s : steps)
            result.way.push_back({(static_cast<float>(s.x)+2)*cs, 0, (static_cast<float>(s.z)+2)*cs});
    for (Work& w : list) {
        if (!tool.repaint) result.way.push_back({(static_cast<float>(w.nx) + step / 2.0f) * cs, static_cast<float>(w.height) * GridMap::kHeightUnit, (static_cast<float>(w.nz) + step / 2.0f) * cs});
        if (w.replaces != kNone) removed.push_back(w.replaces);
        const char* const noPiece = tram ? "No rails piece fits there." : "No road piece fits there.";
        if (!w.def) {
            result.refusal = noPiece;
            continue;
        }
        if (w.error && result.refusal.empty()) result.refusal = noPiece;
        if (isOneWayTramRoad(w.def->variation) && !tram) {
            // A symmetric connection key has no direction. Keep the existing
            // street's direction on edits; new tiles follow the drag.
            bool backward = false;
            if (w.replaces != kNone && defOf(w.replaces) && isOneWayTramRoad(defOf(w.replaces)->variation)) {
                const auto old = roadNodeOfId_.find(w.replaces);
                if (old != roadNodeOfId_.end())
                    for (const RoadNode& r : roadNodes_.at(old->second))
                        if (r.id == w.replaces && turn32(w.def->connections, r.rotation) == w.conn) w.rotation = r.rotation;
                backward = tramRoadReversed(defOf(w.replaces)->name);
            } else if (vfs_ && length(to - from) > 0.1f) {
                const auto paths = RoadNetwork::tileLanes(ObjectMesh::parse(vfs_->read(w.def->meshPath)).nodes, "");
                if (paths.size() == 1) {
                    const Vec3 d = paths.front().points.back().position - paths.front().points.front().position;
                    const float yaw = kPi + static_cast<float>(w.rotation) * kPi / 2;
                    const Vec3 world{d.x * std::cos(yaw) + d.z * std::sin(yaw), 0, d.z * std::cos(yaw) - d.x * std::sin(yaw)};
                    backward = dot(world, to - from) < 0;
                }
            }
            if (backward)
                if (const auto* reverse = city_.catalog.find(w.def->name + "_reverse")) w.def = reverse;
        }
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
    if (tramRefused) result.refusal = "Trams cannot go there.";
    // The profile conversion above still needs the raw rail tiles. It
    // calls finish once the replacement roads have been added to the plan.
    if (tool.repaint) return result;
    // A mixed junction includes the short approach tiles inside its own
    // footprint. A small-road drag visits those nodes too; the junction
    // replaces them rather than leaving overlapping roads underneath it.
    std::vector<bool> absorbed(result.pieces.size(), false);
    for (std::size_t i = 0; i < result.pieces.size(); ++i) {
        const Piece& junction = result.pieces[i];
        if (!isCarRoad(*junction.def) || !isTramRoad(junction.def->variation) || !junction.def->concave) continue;
        const auto [jw, jl] = extentOf(*junction.def, junction.rotation);
        const auto inside = [&](const ObjectDef& def, int x, int z, int rotation, int height) {
            if (!isCarRoad(def) || wayType(def.type) >= wayType(junction.def->type) || height != junction.height) return false;
            const auto [w, l] = extentOf(def, rotation);
            return x >= junction.x && z >= junction.z && x + w <= junction.x + jw && z + l <= junction.z + jl;
        };
        for (std::size_t j = 0; j < result.pieces.size(); ++j) {
            const Piece& p = result.pieces[j];
            if (inside(*p.def, p.x, p.z, p.rotation, p.height)) absorbed[j] = true;
        }
        for (int z = junction.z; z < junction.z + jl; ++z)
            for (int x = junction.x; x < junction.x + jw; ++x) {
                const auto block = blocks_.find(static_cast<std::uint32_t>(z) * city_.map.width + static_cast<std::uint32_t>(x));
                if (block == blocks_.end()) continue;
                for (const Block& b : block->second) {
                    if (replaced.contains(b.id) || !defOf(b.id) || !cellsOfId_.contains(b.id)) continue;
                    const Held h = held(b.id);
                    if (!inside(*h.def, h.x, h.z, h.rotation, h.height)) continue;
                    for (auto id : this->familyOf(b.id, true))
                        if (replaced.insert(id).second) result.removed.push_back(id);
                }
            }
    }
    std::size_t pieceIndex = 0;
    std::erase_if(result.pieces, [&](const Piece&) { return absorbed[pieceIndex++]; });
    for (const Piece& road : result.pieces) {
        if (!isCarRoad(*road.def) || !isTramRoad(road.def->variation)) continue;
        const auto [nx, nz] = wayNodeOf(*road.def, road.rotation, road.x, road.z);
        if (const auto found = roadNodes_.find(nodeKey(nx, nz)); found != roadNodes_.end())
            for (const RoadNode& r : found->second)
                if (r.type >= 10 && r.type <= 12 && r.height == road.height && replaced.insert(r.id).second)
                    result.removed.push_back(r.id);
    }
    const std::string refusal = result.refusal;
    finish(result, replaced);
    if (!refusal.empty()) result.refusal = refusal;
    return result;
}

} // namespace ocim
