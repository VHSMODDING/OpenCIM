// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/VehicleAnimation.h"

#include "core/Log.h"
#include "core/Text.h"
#include "formats/Skeleton.h"
#include "game/ObjectCatalog.h"
#include "game/WalkCycle.h"

#include <algorithm>
#include <cmath>

namespace ocim {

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
        const ObjectDef::DoorTimes* sets[2] = {&def.doorTimes, &def.doorTimes2};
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
        return a;
    } catch (const std::exception& e) {
        log::warning("animation of " + def.name + ": " + e.what());
        return std::nullopt;
    }
}

} // namespace ocim
