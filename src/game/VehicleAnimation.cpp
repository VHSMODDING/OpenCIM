// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/VehicleAnimation.h"

#include "core/Log.h"
#include "core/Text.h"
#include "formats/Skeleton.h"
#include "game/ObjectCatalog.h"
#include "game/WalkCycle.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ocim {

std::optional<RotorRig> RotorRig::parse(std::string_view script) {
    std::string material;
    bool propeller = false;
    std::array<std::array<float, 4>, 4> params{};
    unsigned seen = 0;
    for (const auto& call : scanCalls(script)) {
        if (call.args.empty()) continue;
        const auto* name = std::get_if<std::string>(&call.args.front());
        if (call.function == "getMaterial") {
            material = name ? *name : "";
            propeller = false;
            seen = 0;
        } else if (call.function == "setShader") {
            propeller = name && toLower(*name).ends_with("/propeller.shader");
            seen = 0;
        } else if (propeller && !material.empty() && call.function == "setShaderParams" && call.raw.size() == 2) {
            const auto* slot = std::get_if<double>(&call.args.front());
            if (!slot || !(*slot >= 0 && *slot < 4) || std::floor(*slot) != *slot) continue;
            const auto i = static_cast<unsigned>(*slot);
            auto& p = params[i];
            int end = 0;
            std::sscanf(call.raw[1].c_str(), "quat ( %f , %f , %f , %f ) %n", &p[0], &p[1], &p[2], &p[3], &end);
            if (static_cast<std::size_t>(end) != call.raw[1].size() || !end ||
                !std::all_of(p.begin(), p.end(), [](float f) { return std::isfinite(f) && std::abs(f) < 10000; }))
                return std::nullopt;
            seen |= 1u << i;
            if (seen != 15) continue;
            RotorRig rig;
            rig.material = material;
            for (std::size_t j = 0; j < 2; ++j) {
                const auto& hub = params[2*j];
                const auto& direction = params[2*j+1];
                const Vec3 axis{-direction[0], direction[1], direction[2]};
                if (length(axis) < 0.001f || hub[3] <= 0) return std::nullopt;
                // Convert the script's lateral coordinate to model space.
                // Compress the speed range to reduce strobing on small blades.
                rig.shafts[j] = {{-hub[0], hub[1], hub[2]}, normalize(axis), 12.0f * std::sqrt(hub[3])};
            }
            return rig;
        }
    }
    return std::nullopt;
}

namespace {
// Native tram scripts animate one side only. Reuse each door aperture's
// geometry and poses on the opposite side, leaving the roof, cab, chassis
// and the rest of the body intact. Clip in the closed pose so the seams do
// not move as a door folds or slides.
void addTramDoors(VehicleAnimation& a) {
    if (a.sets != 1 || a.side[0] == 0) return;
    struct Box { float x, lowY, highY, lowZ, highZ; };
    const auto& mesh = a.mesh.mesh;
    const auto& rest = mesh.vertices;
    const auto& open = a.frames[VehicleAnimation::openFrame(0) - 1];
    const float side = static_cast<float>(a.side[0]);
    std::vector<Box> boxes;
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        bool moving = false;
        Box b{1e30f, 1e30f, -1e30f, 1e30f, -1e30f};
        for (int j = 0; j < 3; ++j) {
            const auto i = mesh.indices[t + j];
            const auto p = rest[i].position;
            moving |= p.x * side > 0.05f && length(open[i].position - p) > 0.01f;
            b.x = std::min(b.x, p.x * side);
            b.lowY = std::min(b.lowY, p.y); b.highY = std::max(b.highY, p.y);
            b.lowZ = std::min(b.lowZ, p.z); b.highZ = std::max(b.highZ, p.z);
        }
        if (moving && b.x > 0.05f) boxes.push_back(b);
    }
    std::sort(boxes.begin(), boxes.end(), [](const Box& x, const Box& y) { return x.lowZ < y.lowZ; });
    std::vector<Box> apertures;
    for (const Box& b : boxes) {
        if (apertures.empty() || b.lowZ > apertures.back().highZ + 0.04f) apertures.push_back(b);
        else {
            auto& p = apertures.back();
            p.x = std::min(p.x, b.x); p.lowY = std::min(p.lowY, b.lowY); p.highY = std::max(p.highY, b.highY);
            p.highZ = std::max(p.highZ, b.highZ);
        }
    }
    if (apertures.empty()) return;
    for (const auto& b : apertures)
        a.tramSills.push_back({b.x, b.lowY, (b.lowZ + b.highZ) * 0.5f});
    for (auto& b : apertures) { b.x = 0; b.lowY -= 0.015f; b.highY += 0.015f; b.lowZ -= 0.015f; b.highZ += 0.015f; }
    struct Point { Vec3 p; std::array<float, 3> w; };
    using Polygon = std::vector<Point>;
    const auto clip = [](const Polygon& in, int axis, float sign, float limit, bool inside) {
        Polygon out;
        const auto distance = [&](const Point& p) {
            const float value = axis == 0 ? p.p.x : axis == 1 ? p.p.y : p.p.z;
            return (value * sign - limit) * (inside ? 1.0f : -1.0f);
        };
        if (in.empty()) return out;
        Point prev = in.back(); float before = distance(prev);
        for (const Point& p : in) {
            const float after = distance(p);
            if ((before >= 0) != (after >= 0)) {
                const float t = before / (before - after);
                Point q; q.p = prev.p + (p.p - prev.p) * t;
                for (int k = 0; k < 3; ++k) q.w[k] = prev.w[k] + (p.w[k] - prev.w[k]) * t;
                out.push_back(q);
            }
            if (after >= 0) out.push_back(p);
            prev = p; before = after;
        }
        return out;
    };
    const auto split = [&](Polygon in, const Box& b, float direction, std::vector<Polygon>* outside) {
        const std::array<int, 5> axes{0, 1, 1, 2, 2};
        const std::array<float, 5> signs{direction, 1, -1, 1, -1};
        const std::array<float, 5> limits{b.x, b.lowY, -b.highY, b.lowZ, -b.highZ};
        for (int k = 0; k < 5 && !in.empty(); ++k) {
            if (outside) {
                auto p = clip(in, axes[k], signs[k], limits[k], false);
                if (p.size() >= 3) outside->push_back(std::move(p));
            }
            in = clip(in, axes[k], signs[k], limits[k], true);
        }
        return in;
    };
    // Keep provenance in the original triangle, shared by every pose. UVs
    // and normals are interpolated at seams just like positions.
    Mesh adapted;
    std::vector<std::vector<Vertex>> frames(4 * VehicleAnimation::kSteps);
    const auto interpolate = [](const std::vector<Vertex>& vertices, const std::array<std::uint32_t, 3>& ids, const Point& p, bool mirror) {
        Vertex v = vertices[ids[0]];
        v.position = {}; v.normal = {}; v.uv = {}; v.uv2 = {};
        for (int k = 0; k < 3; ++k) {
            const Vertex& s = vertices[ids[k]]; const float w = p.w[k];
            v.position = v.position + s.position * w; v.normal = v.normal + s.normal * w;
            v.uv.x += s.uv.x * w; v.uv.y += s.uv.y * w;
            v.uv2.x += s.uv2.x * w; v.uv2.y += s.uv2.y * w;
        }
        if (mirror) { v.position.x = -v.position.x; v.normal.x = -v.normal.x; }
        v.normal = normalize(v.normal);
        return v;
    };
    adapted.hasUv2 = mesh.hasUv2;
    for (const auto& part : mesh.subMeshes) {
        SubMesh out = part;
        out.firstIndex = static_cast<std::uint32_t>(adapted.indices.size());
        out.firstVertex = static_cast<std::uint32_t>(adapted.vertices.size());
        for (std::size_t t = part.firstIndex; t + 2 < part.firstIndex + part.indexCount; t += 3) {
            const std::array<std::uint32_t, 3> ids{mesh.indices[t], mesh.indices[t+1], mesh.indices[t+2]};
            Polygon triangle;
            for (int j = 0; j < 3; ++j) { Point p{rest[ids[j]].position, {0,0,0}}; p.w[j] = 1; triangle.push_back(p); }
            const auto emit = [&](const Polygon& p, bool mirror) {
                if (p.size() < 3) return;
                const auto base = static_cast<std::uint32_t>(adapted.vertices.size());
                for (const Point& q : p) {
                    adapted.vertices.push_back(interpolate(rest, ids, q, mirror));
                    for (int s = 0; s < 2; ++s)
                        for (int f = 0; f < 2 * VehicleAnimation::kSteps; ++f) {
                            // Source side opens in set 0, opposite side in set 1.
                            const bool moving = mirror == (s == 1);
                            frames[s * 2 * VehicleAnimation::kSteps + f].push_back(interpolate(moving ? a.frames[f] : rest, ids, q, mirror));
                        }
                }
                for (std::uint32_t j = 1; j + 1 < p.size(); ++j) {
                    adapted.indices.push_back(base);
                    adapted.indices.push_back(base + (mirror ? j+1 : j));
                    adapted.indices.push_back(base + (mirror ? j : j+1));
                }
            };
            std::vector<Polygon> kept{triangle};
            for (const Box& b : apertures) {
                std::vector<Polygon> outside;
                for (const auto& p : kept) split(p, b, -side, &outside);
                kept = std::move(outside);
                emit(split(triangle, b, side, nullptr), true);
            }
            for (const auto& p : kept) emit(p, false);
        }
        out.indexCount = static_cast<std::uint32_t>(adapted.indices.size()) - out.firstIndex;
        out.vertexCount = static_cast<std::uint32_t>(adapted.vertices.size()) - out.firstVertex;
        adapted.subMeshes.push_back(std::move(out));
    }
    a.mesh.mesh = std::move(adapted);
    a.frames = std::move(frames);
    a.sets = 2;
    a.side[1] = -a.side[0];
    a.adaptedTramDoors = true;
}
} // namespace


std::uint16_t VehicleAnimation::doorFrame(int set, bool closing, float fraction) {
    const int step = std::clamp(static_cast<int>(fraction * kSteps), 0, kSteps - 1);
    return static_cast<std::uint16_t>(1 + set * 2 * kSteps + (closing ? kSteps : 0) + step);
}

std::uint16_t VehicleAnimation::loopFrame(float seconds) const {
    if (loopFrames <= 0) return 0;
    const float turn = seconds / loopSeconds;
    const int f = static_cast<int>((turn - std::floor(turn)) * static_cast<float>(loopFrames));
    return static_cast<std::uint16_t>(1 + std::clamp(f, 0, loopFrames - 1));
}

std::optional<VehicleAnimation> VehicleAnimation::load(const Vfs& vfs, const ObjectDef& def) {
    if (def.skeleton.empty() || def.animation.empty() || def.meshPath.empty()) return std::nullopt;
    // `.playAnimation("default", 0.6, true)`: a loop at that speed.
    float loopSpeed = 0;
    if (const std::string script = stripExtension(def.meshPath) + ".script"; vfs.exists(script))
        for (const ScriptCall& call : scanCalls(stripComments(vfs.readText(script))))
            if (call.function == "playAnimation" && call.args.size() >= 3) {
                const double* speed = std::get_if<double>(&call.args[1]);
                const double* loop = std::get_if<double>(&call.args[2]);
                if (speed && loop && *loop != 0) loopSpeed = static_cast<float>(*speed);
            }
    const bool doors = def.doorTimes.openLen > 0 || def.doorTimes.closeLen > 0;
    if (!doors && loopSpeed <= 0) return std::nullopt;
    try {
        VehicleAnimation a;
        a.mesh = ObjectMesh::parse(vfs.read(def.meshPath));
        if (toLower(def.meshPath) == "addons/hovercabs version 2/smhoverbus4/smhoverbus4.object" && a.mesh.mesh.skin.empty()) {
            // The supplied mesh is rigid, although its script references a
            // tram skeleton. Give this hovercraft its own gentle flight cycle.
            a.loopSeconds = 2.4f;
            a.loopFrames = 16;
            for (int f = 0; f < a.loopFrames; ++f) {
                const float phase = 2.0f * kPi * static_cast<float>(f) / static_cast<float>(a.loopFrames);
                const float lift = 0.09f * std::sin(phase), angle = 0.012f * std::sin(phase + 0.65f);
                const float c = std::cos(angle), s = std::sin(angle);
                auto vertices = a.mesh.mesh.vertices;
                for (Vertex& v : vertices) {
                    const float x = v.position.x, y = v.position.y;
                    v.position.x = c * x - s * y;
                    v.position.y = s * x + c * y + lift;
                    const float nx = v.normal.x, ny = v.normal.y;
                    v.normal.x = c * nx - s * ny;
                    v.normal.y = s * nx + c * ny;
                }
                a.frames.push_back(std::move(vertices));
            }
            return a;
        }
        const Skeleton skeleton = Skeleton::parse(vfs.read(def.skeleton));
        const Animation animation = Animation::parse(vfs.read(def.animation));
        std::vector<Pose> restPoses;
        for (const auto& bone : skeleton.bones) restPoses.push_back(bone.rest);
        const std::vector<Mat4> rest = skeleton.worldMatrices(restPoses);
        const auto pose = [&](float seconds) { return skinVertices(a.mesh.mesh, rest, skeleton.worldMatrices(animation.sample(skeleton, seconds))); };
        if (loopSpeed > 0 && !doors) {
            a.loopSeconds = std::max(0.1f, animation.duration / loopSpeed);
            a.loopFrames = 16;
            for (int f = 0; f < a.loopFrames; ++f) a.frames.push_back(pose(animation.duration * static_cast<float>(f) / static_cast<float>(a.loopFrames)));
            return a;
        }
        ObjectDef::DoorTimes second = def.doorTimes2;
        // The DLC's animation contains both sides, but its script only
        // declares the first. The left cycle runs from frame 60 to 115 at 25 fps.
        if (def.meshPath == "addons/vehiclepack01/tram01/tram_dlc01.object" && second.openLen == 0)
            second = {60.0f / 25, 1, 90.0f / 25, 1};
        const ObjectDef::DoorTimes* sets[2] = {&def.doorTimes, &second};
        for (int s = 0; s < 2; ++s) {
            const ObjectDef::DoorTimes& t = *sets[s];
            // A negative length plays the animation backwards (metro-04's
            // second set: from 14 s down to 12 s), as the engine's
            // start + length * fraction does (FUN_101152a0).
            if (t.openLen == 0 && t.closeLen == 0) break;
            a.sets = s + 1;
            for (int k = 0; k < kSteps; ++k) a.frames.push_back(pose(t.openStart + t.openLen * static_cast<float>(k + 1) / kSteps));
            for (int k = 0; k < kSteps; ++k) a.frames.push_back(pose(t.closeStart + t.closeLen * static_cast<float>(k) / kSteps));
            // The side: where the vertices move most half way through the
            // opening (a door bone may carry the leaves of both sides, which
            // then all slide when fully open).
            const std::vector<Vertex>& half = a.frames[static_cast<std::size_t>(s * 2 * kSteps + kSteps / 2 - 1)];
            double sum = 0, total = 0;
            for (std::size_t v = 0; v < half.size(); ++v) {
                const float d = length(half[v].position - a.mesh.mesh.vertices[v].position);
                sum += static_cast<double>(d * a.mesh.mesh.vertices[v].position.x);
                total += static_cast<double>(d);
            }
            if (total > 1e-3) a.side[static_cast<std::size_t>(s)] = sum > 0 ? 1 : -1;
        }
        if (a.sets == 0) return std::nullopt;
        if (def.transport == 1 || def.transport == 7 || def.trailerTransport == 1 || def.trailerTransport == 7) {
            addTramDoors(a);
            a.tramDoors = a.sets == 2;
        }
        return a;
    } catch (const std::exception& e) {
        log::warning("animation of " + def.name + ": " + e.what());
        return std::nullopt;
    }
}

} // namespace ocim
