// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/WalkCycle.h"

#include "core/Text.h"
#include "formats/Skeleton.h"
#include "game/ObjectCatalog.h"

namespace ocim {

std::vector<Vertex> skinVertices(const Mesh& mesh, const std::vector<Mat4>& rest, const std::vector<Mat4>& posed) {
    if (mesh.skin.size() != mesh.vertices.size()) throw FormatError("mesh has no skinning data");
    std::vector<Mat4> moves;
    for (std::size_t i = 0; i < rest.size(); ++i) moves.push_back(posed[i] * rest[i].affineInverse());
    std::vector<Vertex> out = mesh.vertices;
    for (std::size_t v = 0; v < out.size(); ++v) {
        Vec3 position, normal;
        float total = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const float w = mesh.skin[v].weight[i];
            if (w <= 0) continue;
            const std::uint32_t bone = mesh.skin[v].bone[i];
            if (bone >= moves.size()) throw FormatError("mesh refers to a missing bone");
            position = position + moves[bone].point(mesh.vertices[v].position) * w;
            normal = normal + moves[bone].direction(mesh.vertices[v].normal) * w;
            total += w;
        }
        if (total <= 0) continue;
        out[v].position = position * (1 / total);
        out[v].normal = normalize(normal);
    }
    return out;
}

WalkCycle WalkCycle::load(const Vfs& vfs, const std::string& meshPath, const std::string& animationName, float framesPerSecond) {
    WalkCycle cycle;
    cycle.animation = animationName;
    cycle.mesh = ObjectMesh::parse(vfs.read(meshPath));
    const std::string folder = parentPath(meshPath) + "/";
    std::string skeletonFile, animationFile;
    double begin = 0, end = 0;
    const auto text = [](const ScriptCall& c, std::size_t i) {
        const auto* s = i < c.args.size() ? std::get_if<std::string>(&c.args[i]) : nullptr;
        return s ? *s : std::string();
    };
    const auto number = [](const ScriptCall& c, std::size_t i) {
        const auto* d = i < c.args.size() ? std::get_if<double>(&c.args[i]) : nullptr;
        return d ? *d : 0.0;
    };
    for (const ScriptCall& call : scanCalls(vfs.readText(stripExtension(meshPath) + ".script"))) {
        if (call.function == "loadSkeleton") skeletonFile = text(call, 0);
        if (text(call, 0) != animationName) continue;
        if (call.function == "loadAnimation") animationFile = text(call, 1);
        if (call.function == "cropAnimation") {
            begin = number(call, 1);
            // cropAnimation takes an offset and a duration, not an end time.
            end = begin + number(call, 2);
        }
    }
    if (skeletonFile.empty() || animationFile.empty()) throw FormatError("no " + animationName + " animation for " + meshPath);
    const Skeleton skeleton = Skeleton::parse(vfs.read(folder + skeletonFile));
    const Animation animation = Animation::parse(vfs.read(folder + animationFile));
    if (end <= begin) end = static_cast<double>(animation.duration);
    cycle.seconds = std::max(0.1f, static_cast<float>(end - begin));
    const auto frames = framesPerSecond > 0 ? static_cast<std::size_t>(std::clamp(std::ceil(cycle.seconds * framesPerSecond), 30.0f, 600.0f)) : kFrames;

    std::vector<Pose> restPoses;
    for (const auto& bone : skeleton.bones) restPoses.push_back(bone.rest);
    const std::vector<Mat4> rest = skeleton.worldMatrices(restPoses);
    for (std::size_t f = 0; f < frames; ++f) {
        const float at = static_cast<float>(begin) + cycle.seconds * static_cast<float>(f) / static_cast<float>(frames);
        cycle.frames.push_back(skinVertices(cycle.mesh.mesh, rest, skeleton.worldMatrices(animation.sample(skeleton, at))));
    }
    // A single correction for the whole cycle keeps shoes above the surface
    // without introducing a frame-dependent vertical bounce.
    float lowest = 0.0f;
    for (const auto& frame : cycle.frames)
        for (const Vertex& vertex : frame) lowest = std::min(lowest, vertex.position.y);
    const float lift = -lowest;
    for (auto& frame : cycle.frames)
        for (Vertex& vertex : frame) {
            vertex.position.y += lift;
            const Vec3 p = vertex.position;
            cycle.mesh.boundsMin = {std::min(cycle.mesh.boundsMin.x, p.x), std::min(cycle.mesh.boundsMin.y, p.y), std::min(cycle.mesh.boundsMin.z, p.z)};
            cycle.mesh.boundsMax = {std::max(cycle.mesh.boundsMax.x, p.x), std::max(cycle.mesh.boundsMax.y, p.y), std::max(cycle.mesh.boundsMax.z, p.z)};
        }
    return cycle;
}

} // namespace ocim
