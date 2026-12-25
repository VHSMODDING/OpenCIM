// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/TramRoads.h"
#include "core/Log.h"
#include "core/Text.h"
#include "formats/ObjectMesh.h"
#include "game/ObjectCatalog.h"
#include "sim/RoadNetwork.h"
#include "vfs/Vfs.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <map>

namespace ocim {
namespace {
struct Writer {
    Bytes data;
    void u32(std::uint32_t n) { for (int i = 0; i < 4; ++i) data.push_back(static_cast<std::uint8_t>(n >> (8 * i))); }
    void f32(float n) { u32(std::bit_cast<std::uint32_t>(n)); }
    void text(std::string_view s, std::size_t n) {
        if (s.size() >= n) throw FormatError("generated road name too long: " + std::string(s));
        data.insert(data.end(), s.begin(), s.end());
        data.resize(data.size() + n - s.size(), 0);
    }
    void vec(Vec3 v) { f32(v.x); f32(v.y); f32(v.z); }
    void chunk(std::uint32_t type, const Writer& body) {
        u32(type); u32(static_cast<std::uint32_t>(body.data.size()));
        data.insert(data.end(), body.data.begin(), body.data.end());
    }
};

void mountBedMaterial(Vfs& vfs, const std::string& name, const std::string& texturePath) {
    Writer material, body, diffuse;
    body.text(name, 32);
    for (auto word : {0xFF000000u, 0u, 0xFF808080u, 0xFF808080u, 0u, 0u, 0u, 0u, 0u, 0u}) body.u32(word);
    diffuse.u32(0x0000FF00); diffuse.u32(0); diffuse.text(name + ".dds", 32);
    body.chunk(0x02013110, diffuse);
    material.chunk(0x02013100, body);
    const std::string path = "addons/opencim/streets/" + name;
    vfs.mountMemory(path + ".dds", vfs.read(texturePath));
    vfs.mountMemory(path + ".material", std::move(material.data));
}

Writer meshBytes(const Mesh& mesh) {
    Writer out, vertices, indices, slots;
    vertices.u32(static_cast<std::uint32_t>(mesh.vertices.size()));
    for (const Vertex& v : mesh.vertices) {
        vertices.vec(v.position); vertices.vec(v.normal); vertices.u32(v.color);
        vertices.f32(v.uv.x); vertices.f32(v.uv.y);
    }
    if (mesh.hasUv2) {
        Writer uv; uv.u32(2);
        for (const Vertex& v : mesh.vertices) { uv.f32(v.uv2.x); uv.f32(v.uv2.y); }
        vertices.chunk(0x02011200, uv);
    }
    out.chunk(0x02011000, vertices);
    indices.u32(static_cast<std::uint32_t>(mesh.indices.size()));
    for (auto index : mesh.indices) indices.u32(index);
    out.chunk(0x02012000, indices);
    slots.u32(static_cast<std::uint32_t>(mesh.subMeshes.size()));
    for (const SubMesh& sub : mesh.subMeshes) {
        Writer slot; slot.text(sub.material, 32);
        for (int k = 0; k < 6; ++k) slot.u32(k == 0 ? 0xFF000000 : 0xFF808080);
        slot.u32(sub.firstVertex); slot.u32(sub.vertexCount); slot.u32(sub.firstIndex); slot.u32(sub.indexCount);
        slots.chunk(0x02013100, slot);
    }
    out.chunk(0x02013000, slots);
    return out;
}

Bytes objectBytes(const ObjectMesh& object) {
    Writer out, body;
    body.text("OpenCiM tram road", 32);
    body.vec({}); body.f32(0); body.f32(0); body.f32(0); body.f32(1);
    body.chunk(0x02010000, meshBytes(object.mesh));
    if (!object.secondary.vertices.empty()) body.chunk(0x02040000, meshBytes(object.secondary));
    for (const PathNode& n : object.nodes) {
        Writer node; node.u32(0); node.text(n.name, 32); node.vec(n.position);
        // Quaternion rotating local -x onto the path tangent, including slopes.
        const Vec3 f = normalize(n.forward);
        const float cosine = std::clamp(-f.x, -1.0f, 1.0f);
        Vec3 axis = normalize(Vec3{0, f.z, -f.y});
        if (cosine < -0.99999f) axis = {0, 1, 0};
        const float half = std::acos(cosine) * 0.5f;
        node.vec(axis * -std::sin(half)); node.f32(std::cos(half));
        body.chunk(0x02600000, node);
    }
    out.chunk(0x02000000, body);
    return std::move(out.data);
}

void addStrip(Mesh& mesh, const std::vector<PathNode>& points, float halfWidth, float lift,
              const std::string& material, std::uint32_t color, float railOffset = 0, int taper = 0) {
    if (points.size() < 2) return;
    SubMesh sub;
    sub.material = material;
    sub.firstVertex = static_cast<std::uint32_t>(mesh.vertices.size());
    sub.firstIndex = static_cast<std::uint32_t>(mesh.indices.size());
    float distance = 0;
    const auto sample = [&](const PathNode& a, const PathNode& b, float t) {
        const float h = length(b.position - a.position), t2 = t*t, t3 = t2*t;
        return a.position*(2*t3-3*t2+1) + a.forward*(h*(t3-2*t2+t)) + b.position*(-2*t3+3*t2) + b.forward*(h*(t3-t2));
    };
    Vec3 previous = points.front().position;
    const bool rail = railOffset != 0;
    const std::size_t steps = rail && dot(points.front().forward, points.back().forward) < 0.999f ? 24 : 8;
    const std::size_t samples = (points.size() - 1) * steps;
    for (std::size_t k = 0; k <= samples; ++k) {
        const std::size_t j = std::min(k / steps, points.size() - 2);
        const float t = static_cast<float>(k - j * steps) / static_cast<float>(steps);
        const Vec3 p = sample(points[j], points[j+1], t);
        const Vec3 tangent = t == 0 ? points[j].forward : t == 1 ? points[j+1].forward : sample(points[j], points[j+1], std::min(1.0f, t+0.001f)) - sample(points[j], points[j+1], std::max(0.0f, t-0.001f));
        const float progress = static_cast<float>(k) / static_cast<float>(samples);
        const auto smooth = [](float t0) { const float t1 = std::clamp(t0, 0.0f, 1.0f); return t1*t1*(3-2*t1); };
        float width = halfWidth;
        if (taper & 1) width -= 3 * (1-smooth(progress*3));
        if (taper & 2) width -= 3 * (1-smooth((1-progress)*3));
        const Vec3 side = normalize(Vec3{-tangent.z, 0, tangent.x});
        distance += length(p - previous); previous = p;
        for (int sign : {1, -1}) {
            Vertex v;
            v.position = p + side * (railOffset + width * static_cast<float>(sign)) + Vec3{0, lift, 0};
            v.normal = {0, 1, 0}; v.color = color;
            v.uv = rail ? Vec2{distance / 6, sign == 1 ? -0.921875f : -0.9375f} : Vec2{v.position.x / (material == "tramreserve" ? 6.0f : 24.0f), v.position.z / (material == "tramreserve" ? 6.0f : 24.0f)};
            mesh.vertices.push_back(v);
        }
        if (k) {
            const auto i = sub.firstVertex + static_cast<std::uint32_t>(2*(k-1));
            mesh.indices.insert(mesh.indices.end(), {i, i+2, i+1, i+1, i+2, i+3});
        }
    }
    sub.vertexCount = static_cast<std::uint32_t>(mesh.vertices.size()) - sub.firstVertex;
    sub.indexCount = static_cast<std::uint32_t>(mesh.indices.size()) - sub.firstIndex;
    mesh.subMeshes.push_back(sub);
}

using Lane = RoadNetwork::TileLane;
Lane reversed(Lane lane) {
    std::reverse(lane.points.begin(), lane.points.end());
    for (PathNode& n : lane.points) n.forward = n.forward * -1;
    lane.flags.assign(lane.points.size(), 0);
    lane.stops.assign(lane.points.size() - 1, 0);
    return lane;
}

std::vector<PathNode> junctionPorts(const std::vector<Lane>& source, std::uint32_t directions) {
    constexpr int dx[] = {0, 1, 1, 1, 0, -1, -1, -1};
    constexpr int dz[] = {-1, -1, 0, 1, 1, 1, 0, -1};
    std::array<std::vector<Vec3>, 8> ends;
    std::array<float, 8> reach;
    reach.fill(-1e9f);
    const auto add = [&](const PathNode& point, Vec3 outward) {
        int side = -1; float best = 0.6f;
        for (int k = 0; k < 8; ++k) {
            if (!(directions & (1u << ((k+4)&7)))) continue;
            const float dot0 = dot(normalize(Vec3{static_cast<float>(dx[k]), 0, static_cast<float>(dz[k])}), outward);
            if (dot0 > best) { side = k; best = dot0; }
        }
        if (side < 0) return;
        const Vec3 direction = normalize(Vec3{static_cast<float>(dx[side]), 0, static_cast<float>(dz[side])});
        const float distance = dot(point.position, direction);
        if (distance > reach[side] + 0.01f) { reach[side] = distance; ends[side].clear(); }
        if (distance < reach[side] - 0.01f) return;
        if (std::none_of(ends[side].begin(), ends[side].end(), [&](Vec3 p) { return length(p-point.position) < 0.01f; })) ends[side].push_back(point.position);
    };
    for (const Lane& lane : source) {
        if (lane.points.size() < 2) continue;
        add(lane.points.front(), lane.points.front().forward * -1);
        add(lane.points.back(), lane.points.back().forward);
    }
    std::vector<PathNode> ports;
    for (int k = 0; k < 8; ++k) {
        if (ends[k].empty()) continue;
        Vec3 centre{};
        for (auto point : ends[k]) centre = centre + point;
        ports.push_back({"", centre * (1.0f / static_cast<float>(ends[k].size())), normalize(Vec3{static_cast<float>(dx[k]), 0, static_cast<float>(dz[k])})});
    }
    return ports;
}

// Each bit selects a double-track arm in junctionPorts order. Shared
// arms use coincident inbound and outbound paths at the centre.
std::vector<Lane> tramJunction(const std::vector<Lane>& source, std::uint32_t directions, unsigned doubleArms, float shift = 0, int singleSides = -1, unsigned wideArms = 0) {
    auto ports = junctionPorts(source, directions);
    // A three-way single-track turnout meets the reserved lane on
    // each arm. The two travel directions use the same physical rail.
    if (singleSides >= 0) {
        doubleArms = 0;
        for (std::size_t i = 0; i < ports.size(); ++i) {
            auto& p = ports[i];
            const Vec3 right{-p.forward.z, 0, p.forward.x};
            p.position = p.position + right * ((singleSides & (1 << i)) ? 1.5f : -1.5f);
        }
    }
    // A siding off a straight reserved lane can keep that lane on its
    // own side of the street all the way through the turnout.
    if (shift && ports.size() == 3) {
        for (unsigned i = 0; i < 3; ++i) {
            auto& a = ports[(i+1)%3];
            auto& b = ports[(i+2)%3];
            if (dot(a.forward, b.forward) > -0.99f) continue;
            const Vec3 delta = ports[i].forward * shift;
            a.position = a.position + delta;
            b.position = b.position + delta;
            doubleArms = 1u << i;
            break;
        }
    }
    // A standard large street carries its rails on the outer lanes.
    // Only the arms joining those tracks need the wider separation.
    const auto offset = [wideArms](std::size_t arm) { return wideArms & (1u << arm) ? 4.5f : 1.5f; };
    std::vector<Lane> lanes;
    for (std::size_t a = 0; a < ports.size(); ++a) for (std::size_t b = 0; b < ports.size(); ++b) {
        if (a == b) continue;
        Lane lane;
        auto from = ports[a], to = ports[b];
        if (doubleArms & (1u << a)) from.position = from.position - Vec3{-from.forward.z, 0, from.forward.x}*offset(a);
        if (doubleArms & (1u << b)) to.position = to.position + Vec3{-to.forward.z, 0, to.forward.x}*offset(b);
        from.forward = from.forward * -1;
        lane.points = {from, to};
        // A wide street meeting a narrow one has unequal approach
        // lengths. Keep straight until the corner instead of fitting a
        // single spline across the pavement. Both tracks share a centre.
        const Vec3 delta = ports[b].position - ports[a].position;
        const float run = dot(delta, from.forward), rise = dot(delta, to.forward);
        if (doubleArms == ~0u && std::abs(dot(from.forward, to.forward)) < 0.001f &&
            std::min(run, rise) >= 11.99f && std::abs(run-rise) > 5.99f &&
            std::abs(from.position.y-to.position.y) < 0.01f) {
            const float leadIn = run - 6.0f, leadOut = rise - 6.0f;
            const Vec3 start = from.position + from.forward * leadIn;
            const Vec3 finish = to.position - to.forward * leadOut;
            const Vec3 centre = start + to.forward * dot(finish-start, to.forward);
            const Vec3 mid = centre + (start + finish - centre*2.0f) * std::sqrt(0.5f);
            lane.points = {from, {"", start, from.forward}, {"", mid, normalize(from.forward + to.forward)},
                           {"", finish, to.forward}, to};
        }
        lane.intersection = true;
        lanes.push_back(std::move(lane));
    }
    return lanes;
}

void drawTracks(Mesh& mesh, const std::vector<Lane>& lanes) {
    // Opposite logical directions share one physical track. Draw its common
    // sections once; only the diverging legs of a double-to-single turnout
    // get an additional pair of rails.
    for (std::size_t l = 0; l < lanes.size(); ++l) {
        const auto& points = lanes[l].points;
        for (std::size_t n = 0; n+1 < points.size(); ++n) {
            bool duplicate = false;
            for (std::size_t previous = 0; previous < l && !duplicate; ++previous)
                for (std::size_t i = 0; i+1 < lanes[previous].points.size(); ++i)
                    if ((length(points[n].position-lanes[previous].points[i+1].position) < 0.001f &&
                         length(points[n+1].position-lanes[previous].points[i].position) < 0.001f) ||
                        (length(points[n].position-lanes[previous].points[i].position) < 0.001f &&
                         length(points[n+1].position-lanes[previous].points[i+1].position) < 0.001f)) duplicate = true;
            if (!duplicate) for (float offset : {-0.60f, 0.60f}) {
                // Offset the sampled centreline, keeping a constant gauge
                // through a bend even when its inner radius is tight.
                // Sample only the metal edge of the native atlas, leaving
                // the game's grass/concrete visible between the two rails.
                addStrip(mesh, {points[n], points[n+1]}, 0.10f, 0.035f, "/metro/objects/tracks/tram", 0x80808080, offset);
            }
        }
    }
}

int number(const std::string& script, const char* name) {
    return static_cast<int>(std::strtol(scanAssignment(script, name).c_str(), nullptr, 0));
}

void replacePaths(ObjectMesh& object, std::string& script, const std::vector<Lane>& lanes, bool stop, std::size_t stoppingLanes) {
    std::erase_if(object.nodes, [](const PathNode& n) { return n.name.starts_with("t-"); });
    for (std::size_t at = script.find("this.setPathFlags("); at != std::string::npos; at = script.find("this.setPathFlags(")) {
        const auto end = script.find(';', at);
        if (end == std::string::npos) break;
        script.erase(at, end - at + 1);
    }
    script += "\nevent this.onLoaded::() {\n";
    for (std::size_t l = 0; l < lanes.size(); ++l) {
        const Lane& lane = lanes[l];
        for (std::size_t i = 0; i < lane.points.size(); ++i) {
            PathNode n = lane.points[i];
            n.name = "t-" + std::string(1, static_cast<char>('a' + l / 26)) + std::string(1, static_cast<char>('a' + l % 26)) + std::to_string(i);
            object.nodes.push_back(n);
            std::string flags;
            if (lane.intersection) flags = "GRID_PATH_INTERSECTION";
            if (stop && l < stoppingLanes && i == (lane.points.size() - 2) / 2)
                flags += (flags.empty() ? "" : " | ") + std::string("GRID_PATH_STOP");
            if (!flags.empty()) script += "this.setPathFlags(\"" + n.name + "\", " + flags + ");\n";
        }
    }
    script += "}\n";
}

} // namespace

void mountTramRoads(Vfs& vfs) {
    if (!vfs.exists("addons/opencim/scripts/environment.script")) return;
    mountBedMaterial(vfs, "tramgrass", "metro/graphics/terrain.dds");
    mountBedMaterial(vfs, "tramreserve", "metro/graphics/ind_concrete.dds");
    std::vector<std::string> sources;
    for (const auto& [key, file] : vfs.files()) {
        (void)file;
        if ((key.starts_with("metro/objects/roads/") || key.starts_with("metro/objects/tracks/") || key.find("/bridges/") != std::string::npos) && key.ends_with(".object") && vfs.exists(stripExtension(key) + ".script")) sources.push_back(key);
    }
    std::string environment;
    std::map<std::string, std::string> materialFolders;
    for (const std::string& source : sources) {
        try {
            const std::string original = stripComments(vfs.readText(stripExtension(source) + ".script"));
            const std::string type = scanAssignment(original, "this.type");
            const bool road = type == "GRID_ITEM_SMALL_ROAD" || type == "GRID_ITEM_LARGE_ROAD" || type == "GRID_ITEM_AVENUE_ROAD";
            const bool track = type == "GRID_ITEM_SMALL_TRAM" || type == "GRID_ITEM_LARGE_TRAM" || type == "GRID_ITEM_AVENUE_TRAM";
            const bool bridge = original.find("GRID_ITEM_BRIDGE") != std::string::npos;
            if ((!road && !track) || (track && number(original, "this.variation") && !bridge) || original.find("GRID_ITEM_STOP") != std::string::npos || original.find("GRID_ITEM_TUNNEL") != std::string::npos) continue;
            std::string materialFolder = parentPath(source);
            if (bridge) {
                const auto [alias, added] = materialFolders.try_emplace(materialFolder, "addons/ocb" + std::to_string(materialFolders.size()));
                if (added) {
                    std::vector<std::pair<std::string, Bytes>> files;
                    for (auto it = vfs.files().lower_bound(materialFolder + "/"); it != vfs.files().end() && it->first.starts_with(materialFolder + "/"); ++it)
                        if (it->first.ends_with(".dds") || it->first.ends_with(".material")) files.emplace_back(it->first.substr(materialFolder.size()), vfs.read(it->second));
                    for (auto& [file, bytes] : files) vfs.mountMemory(alias->second + file, std::move(bytes));
                }
                materialFolder = alias->second;
            }
            const bool large = type.find("LARGE") != std::string::npos;
            const auto conn = static_cast<std::uint32_t>(number(original, "this.connections"));
            const auto directions = (conn | conn >> 8 | conn >> 16 | conn >> 24) & 255;
            const bool junction = std::popcount(directions) > 2;
            const bool straight = directions == 0x44 || directions == 0x11 || directions == 0x22 || directions == 0x88;
            const ObjectMesh native = ObjectMesh::parse(vfs.read(source));
            auto nativeLanes = RoadNetwork::tileLanes(native.nodes, original);
            for (int profile : {kGrassTramRoad, kLeftTramStreet, kRightTramStreet}) {
                // Mixed-size junctions keep their native footprints, including
                // a small street entering an avenue or a large road.
                for (bool backward : {false, true}) {
                if (backward && !isOneWayTramRoad(profile)) continue;
                const bool singleJunction = track && junction && isOneWayTramRoad(profile);
                const bool grassJunction = track && junction && profile == kGrassTramRoad && (conn & 0xff00);
                const bool portVariants = singleJunction || grassJunction;
                const bool isolated = track && isOneWayTramRoad(profile) && source.ends_with("/small_orphan.object");
                const bool singleEnd = track && nativeLanes.empty() && isOneWayTramRoad(profile) && source.ends_with("_deadend.object");
                const bool tee = singleJunction && std::popcount(directions) == 3 && !(directions & 0xaa);
                const int variants = tee ? 18 : portVariants ? 1 << std::popcount(directions) : singleEnd && source.ends_with("/small_deadend.object") ? 6 : singleEnd || isolated ? 2 : 9;
                for (int variant = 0; variant < variants; ++variant) {
                const int adapter = portVariants || singleEnd || isolated ? 0 : variant;
                const int entry = adapter % 3, exit = adapter / 3;
                const bool grass = profile == kGrassTramRoad && large && straight;
                if (!isOneWayTramRoad(profile) && (entry > 1 || exit > 1)) continue;
                if (adapter && ((!isOneWayTramRoad(profile) && !grass) || junction || nativeLanes.size() < 2)) continue;
                ObjectMesh object = native;
                std::string script = "this.variation = " + std::to_string(profile) + ";\n" + original;
                auto lanes = nativeLanes;
                // A large-to-small transition already has the desired spacing
                // on the small side. Shifting both sides swaps the two tracks.
                const bool mixed = track && profile == kGrassTramRoad && (conn & 0xff00) &&
                                   (conn & 0xff00ff) && std::popcount(directions) == 2;
                if (track && (junction || mixed))
                    lanes = tramJunction(nativeLanes, directions, singleJunction ? static_cast<unsigned>(variant) : ~0u,
                                         tee && (variant == 8 || variant == 9) ? (variant == 8 ? 1.5f : -1.5f) : 0.0f,
                                         tee && variant >= 10 ? variant - 10 : -1, grassJunction ? static_cast<unsigned>(variant) : 0u);
                if (mixed && straight) {
                    // A stop needs an approach and a departure segment.
                    for (auto& lane : lanes) {
                        auto middle = lane.points.front();
                        middle.position = (middle.position + lane.points.back().position) * 0.5f;
                        lane.points.insert(lane.points.begin() + 1, middle);
                        lane.intersection = false;
                    }
                }
                if (track && lanes.empty() && (source.ends_with("_deadend.object") || (isOneWayTramRoad(profile) && source.ends_with("_diagend.object")))) {
                    const float half = static_cast<float>(number(original, "this.width"))*1.5f;
                    const float across = isOneWayTramRoad(profile) ? (profile == kRightTramStreet ? 1.5f : -1.5f) * (backward ? -1.0f : 1.0f) : 1.5f;
                    Lane stub;
                    stub.points = {{"", {-half+0.5f, 0, across}, {1,0,0}}, {"", {half,0,across}, {1,0,0}}};
                    // Ease only the connected end towards the street centre.
                    // The buffer stays on the reserved pavement side.
                    if (singleEnd && (variant & 1)) stub.points.back().position.z = 0;
                    // A buffer on a bend follows the first 45 degrees of the
                    // reserved lane. Retain the single connected port.
                    if (singleEnd && variant >= 2) {
                        const float side = variant < 4 ? 1.0f : -1.0f;
                        const float radius = 6.0f - side*across;
                        const float diagonal = std::sqrt(0.5f);
                        stub.points.front().position = {half-radius*diagonal, 0, side*(6-radius*diagonal)};
                        stub.points.front().forward = {diagonal, 0, -side*diagonal};
                    }
                    if (source.ends_with("_diagend.object")) {
                        const Vec3 axis = normalize(Vec3{1,0,-1});
                        const Vec3 side = Vec3{-axis.z,0,axis.x} * across;
                        const Vec3 end{3,0,-3};
                        stub.points = {{"",side-end+axis*0.5f,axis},{"",side+end,axis}};
                    }
                    if (backward) stub = reversed(stub);
                    lanes = {stub};
                    if (profile == kGrassTramRoad) {
                        Lane other = reversed(stub);
                        for (auto& point : other.points) point.position.z = -across;
                        lanes.push_back(std::move(other));
                    }
                }
                if (isOneWayTramRoad(profile) && !junction && lanes.size() >= 2) {
                    const bool useForward = (profile == kRightTramStreet) == track;
                    lanes = {backward ? (useForward ? lanes.front() : reversed(lanes.back()))
                                      : (useForward ? lanes.back() : reversed(lanes.front()))};
                    if (road && !useForward) {
                        std::vector<PathNode> access;
                        for (const std::string prefix : {"s-", "e-"}) {
                            const auto paths = RoadNetwork::tileLanes(native.nodes, original, prefix);
                            for (std::size_t l = 0; l < paths.size(); ++l) {
                                const Lane path = reversed(paths[l]);
                                for (std::size_t n = 0; n < path.points.size(); ++n) {
                                    auto point = path.points[n];
                                    point.name = std::string(prefix == "s-" ? "e-" : "s-") + static_cast<char>('a' + l) + std::to_string(n);
                                    access.push_back(point);
                                }
                            }
                        }
                        std::erase_if(object.nodes, [](const PathNode& n) { return n.name.starts_with("s-") || n.name.starts_with("e-"); });
                        object.nodes.insert(object.nodes.end(), access.begin(), access.end());
                    }
                } else if (grass && road) {
                    std::erase_if(lanes, [](const Lane& lane) {
                        if (lane.laneChange) return true;
                        if (lane.points.empty()) return true;
                        const Vec3 d = normalize(lane.points.back().position - lane.points.front().position);
                        const Vec3 mid = (lane.points.front().position + lane.points.back().position) * 0.5f;
                        return std::abs(d.x * mid.z - d.z * mid.x) < 4.0f;
                    });
                }
                const auto standardLanes = lanes;
                if (profile == kGrassTramRoad && large && !junction && !mixed && nativeLanes.size() == 2 && track && lanes.size() == 2) {
                    // Replace only the two inner lanes. Car lanes, kerbs and
                    // pavements keep their exact original coordinates.
                    for (auto& lane : lanes)
                        for (auto& n : lane.points)
                            n.position = n.position - normalize(Vec3{-n.forward.z, 0, n.forward.x}) * 3.0f;
                    for (std::size_t l = 0; l < lanes.size(); ++l) {
                        if (l == 0 ? entry : exit) lanes[l].points.front() = standardLanes[l].points.front();
                        if (l == 0 ? exit : entry) lanes[l].points.back() = standardLanes[l].points.back();
                    }
                }
                if (adapter && lanes.size() == 1 && nativeLanes.size() >= 2) {
                    const auto& standard = backward ? nativeLanes.front().points : nativeLanes.back().points;
                    const auto& opposite = backward ? nativeLanes.back().points : nativeLanes.front().points;
                    if (entry) lanes[0].points.front() = standard.front();
                    if (exit) lanes[0].points.back() = standard.back();
                    if (entry == 2) lanes[0].points.front().position = (standard.front().position + opposite.back().position)*0.5f;
                    if (exit == 2) lanes[0].points.back().position = (standard.back().position + opposite.front().position)*0.5f;
                }
                if (track && isOneWayTramRoad(profile) && !junction && lanes.size() == 1) {
                    // A single reserved physical track accepts both directions
                    // of a double-track connection. Opposing trams reserve the
                    // shared lane as a conflict, rather than passing through.
                    Lane returning = reversed(lanes[0]);
                    if (nativeLanes.size() >= 2) {
                        const auto& opposite = backward ? nativeLanes.back().points : nativeLanes.front().points;
                        if (exit == 1) returning.points.front() = opposite.front();
                        if (entry == 1) returning.points.back() = opposite.back();
                    }
                    lanes[0].intersection = returning.intersection = true;
                    lanes.push_back(std::move(returning));
                }
                const bool canStop = straight && !bridge && !lanes.empty();
                replacePaths(object, script, lanes, canStop, track && isOneWayTramRoad(profile) ? 1u : lanes.size());
                for (Mesh* mesh : {&object.mesh, &object.secondary})
                    for (SubMesh& sub : mesh->subMeshes)
                        if (!sub.material.starts_with('/')) sub.material = "/" + materialFolder + "/" + sub.material;
                if (track && (isOneWayTramRoad(profile) || profile == kGrassTramRoad || junction || source.ends_with("_deadend.object"))) {
                    object.mesh = {}; object.secondary = {};
                    drawTracks(object.mesh, lanes);
                    // Show a single clicked tile on the reserved pavement.
                    // It has no routable lane until another tile joins it.
                    if (isolated) {
                        const std::string street = variant ? "metro/objects/roads/small_turn" : "metro/objects/roads/small_basic";
                        const auto mesh = ObjectMesh::parse(vfs.read(street + ".object"));
                        const auto paths = RoadNetwork::tileLanes(mesh.nodes, stripComments(vfs.readText(street + ".script")));
                        if (paths.size() >= 2) {
                            Lane reserved = (profile == kRightTramStreet) != backward ? paths.back() : paths.front();
                            for (auto& point : reserved.points) point.position.y += 0.18f;
                            drawTracks(object.mesh, {reserved});
                        }
                    }
                }
                // The native secondary mesh supplies asphalt for freestanding
                // tracks. On a converted road it covers markings and creates
                // rectangular patches through the junction.
                if (track) object.secondary = {};
                if (grass && road && lanes.size() == 2 && lanes[0].points.size() == lanes[1].points.size()) {
                    auto centre = lanes[0].points;
                    const auto& other = lanes[1].points;
                    for (std::size_t n = 0; n < centre.size(); ++n)
                        centre[n].position = (centre[n].position + other[other.size() - 1 - n].position) * 0.5f + Vec3{0, 0.21f, 0};
                    addStrip(object.mesh, centre, 3.0f, -0.02f, "tramgrass", 0x80808080, 0, (entry ? 1 : 0) | (exit ? 2 : 0));
                }
                const std::string stem = stripExtension(source.substr(source.find_last_of('/') + 1));
                const std::string kind = road ? "road" : "rail";
                const auto mount = [&](const std::string& name) {
                    const std::string path = "addons/opencim/streets/" + name;
                    vfs.mountMemory(path + ".object", objectBytes(object));
                    vfs.mountMemory(path + ".script", Bytes(script.begin(), script.end()));
                    if (vfs.exists(stripExtension(source) + ".bmp")) vfs.mountMemory(path + ".bmp", vfs.read(stripExtension(source) + ".bmp"));
                    environment += "MAIN.$grid.loadGridObject(\"" + name + "\", \"/" + path + ".object\");\n";
                };
                const std::string name = "ocim" + std::to_string(profile) + "_" + kind + "_" + stem + (backward ? "_reverse" : "") +
                    ((portVariants || singleEnd || isolated) && variant ? "_ports" + std::to_string(variant) : tramRoadAdapterSuffix(entry, exit));
                if (road && isOneWayTramRoad(profile) && !junction && nativeLanes.size() >= 2) {
                    // Same traffic paths, without concrete following an unused turn.
                    if (!adapter && stem == "small_turn") mount(name + "_ports1");
                    const bool forward = profile == kRightTramStreet;
                    const Lane reserved = backward ? (forward ? nativeLanes.front() : reversed(nativeLanes.back()))
                                                   : (forward ? nativeLanes.back() : reversed(nativeLanes.front()));
                    // A distinct raised track bed covers the former car lane;
                    // the other lane remains the only car path on this street.
                    addStrip(object.mesh, reserved.points, 1.5f, 0.18f, "tramreserve", 0x80808080);
                }
                mount(name);
                }
                }
            }
        } catch (const std::exception& e) {
            log::warning("tram road " + source + ": " + e.what());
        }
    }
    vfs.mountMemory("addons/opencimstreets/scripts/environment.script", Bytes(environment.begin(), environment.end()));
}
} // namespace ocim
