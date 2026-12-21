// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/FirefighterModel.h"

namespace ocim {
namespace {

constexpr std::uint32_t coat = 0xFF29343Du, boots = 0xFF14191Du, leather = 0xFF514333u;
constexpr std::uint32_t brass = 0xFFB99A56u, skin = 0xFFC99F7Du, band = 0xFFC7BA8Au;

struct Stance {
    Vec3 hips, chest, head;
    Vec3 knee[2], ankle[2], elbow[2], hand[2];
    Vec3 nozzle;
};

Stance stance(bool working, float phase) {
    const float step = working ? 0 : std::sin(phase), lift = working ? 0 : 0.025f * (1 - std::cos(2 * phase));
    const float breathe = working ? std::sin(phase) * 0.009f : 0;
    Stance p;
    p.hips = {0, 0.91f + lift, 0.025f};
    p.chest = {0, 1.27f + lift + breathe, working ? -0.07f : 0};
    p.head = {0, 1.63f + lift + breathe, working ? -0.10f : 0};
    for (unsigned side = 0; side < 2; ++side) {
        const float sign = side ? 1.0f : -1.0f;
        const float stride = step * sign;
        p.ankle[side] = {sign * (working ? 0.19f : 0.12f), 0.11f + std::max(0.0f, stride) * 0.10f,
                         working ? sign * 0.14f : stride * 0.27f};
        p.knee[side] = {sign * (working ? 0.17f : 0.13f), 0.52f + lift * 0.5f,
                        working ? -0.08f + sign * 0.04f : stride * 0.12f - 0.065f};
        p.elbow[side] = {sign * 0.29f, 1.08f + lift + breathe,
                         working ? -0.22f : -stride * 0.15f};
        p.hand[side] = working ? Vec3{side ? 0.045f : -0.055f, 1.17f + breathe, side ? -0.39f : -0.55f}
                               : Vec3{sign * 0.23f, 0.91f + lift, -stride * 0.24f - 0.07f};
    }
    p.nozzle = working ? Vec3{0, 1.26f + breathe, -0.76f} : p.hand[1] + Vec3{0, -0.02f, -0.24f};
    if (working) {
        const float sway = std::sin(phase) * 0.015f;
        p.chest.x += sway * 0.5f;
        p.head.x += sway * 0.5f;
        for (unsigned side = 0; side < 2; ++side) {
            p.elbow[side].x += sway;
            p.hand[side].x += sway;
        }
        p.nozzle.x += sway;
    }
    return p;
}

Stance pose(unsigned frame) {
    if (frame < FirefighterModel::kWalkFrames)
        return stance(false, 2 * kPi * static_cast<float>(frame) / FirefighterModel::kWalkFrames);
    frame -= FirefighterModel::kWalkFrames;
    if (frame >= FirefighterModel::kDeployFrames)
        return stance(true, 2 * kPi * static_cast<float>(frame - FirefighterModel::kDeployFrames) / FirefighterModel::kWorkFrames);
    float t = static_cast<float>(frame) / (FirefighterModel::kDeployFrames - 1);
    t = t * t * (3 - 2 * t);
    Stance p = stance(false, 0), ready = stance(true, 0);
    const auto mix = [t](Vec3 a, Vec3 b) { return a * (1 - t) + b * t; };
    p.hips = mix(p.hips, ready.hips);
    p.chest = mix(p.chest, ready.chest);
    p.head = mix(p.head, ready.head);
    p.nozzle = mix(p.nozzle, ready.nozzle);
    for (unsigned side = 0; side < 2; ++side) {
        p.knee[side] = mix(p.knee[side], ready.knee[side]);
        p.ankle[side] = mix(p.ankle[side], ready.ankle[side]);
        p.elbow[side] = mix(p.elbow[side], ready.elbow[side]);
        p.hand[side] = mix(p.hand[side], ready.hand[side]);
    }
    return p;
}

/// Smooth, low-poly solids with explicit normals; no civilian hats or clothes.
class Builder {
public:
    Mesh mesh;
    void ellipsoid(Vec3 centre, Vec3 radius, std::uint32_t colour, int rings = 6, int slices = 12) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (int j = 0; j <= rings; ++j) {
            const float latitude = kPi * static_cast<float>(j) / rings;
            for (int i = 0; i <= slices; ++i) {
                const float longitude = 2 * kPi * static_cast<float>(i) / slices;
                const Vec3 n{std::sin(latitude) * std::cos(longitude), std::cos(latitude), std::sin(latitude) * std::sin(longitude)};
                Vertex v;
                v.position = centre + Vec3{n.x * radius.x, n.y * radius.y, n.z * radius.z};
                v.normal = normalize({n.x / radius.x, n.y / radius.y, n.z / radius.z});
                v.color = colour;
                mesh.vertices.push_back(v);
            }
        }
        for (int j = 0; j < rings; ++j) for (int i = 0; i < slices; ++i) {
            const auto a = first + static_cast<unsigned>(j * (slices + 1) + i), b = a + slices + 1;
            mesh.indices.insert(mesh.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    }
    void tube(Vec3 a, Vec3 b, float r0, float r1, std::uint32_t colour) {
        const Vec3 axis = normalize(b - a);
        const Vec3 side = normalize(cross(axis, std::abs(axis.y) > 0.9f ? Vec3{1, 0, 0} : Vec3{0, 1, 0}));
        const Vec3 up = cross(axis, side);
        constexpr unsigned slices = 10;
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (int end = 0; end < 2; ++end) for (unsigned i = 0; i <= slices; ++i) {
            const float angle = 2 * kPi * static_cast<float>(i) / slices;
            const Vec3 n = side * std::cos(angle) + up * std::sin(angle);
            Vertex v;
            v.position = (end ? b : a) + n * (end ? r1 : r0);
            v.normal = normalize(n + axis * ((r0 - r1) / std::max(0.001f, length(b - a))));
            v.color = colour;
            mesh.vertices.push_back(v);
        }
        for (unsigned i = 0; i < slices; ++i) {
            const auto a0 = first + i, b0 = a0 + slices + 1;
            mesh.indices.insert(mesh.indices.end(), {a0, a0 + 1, b0, a0 + 1, b0 + 1, b0});
        }
        // The small end caps remain closed as the nozzle and limbs move.
        for (unsigned i = 1; i + 1 < slices; ++i) {
            mesh.indices.insert(mesh.indices.end(), {first, first + i + 1, first + i,
                first + slices + 1, first + slices + 1 + i, first + slices + 2 + i});
        }
    }
};

Mesh build(unsigned frame) {
    const Stance p = pose(frame);
    Builder b;
    b.ellipsoid(p.hips, {0.19f, 0.15f, 0.14f}, coat);
    b.ellipsoid(p.chest, {0.245f, 0.30f, 0.17f}, coat);
    // Belt, collar and coat fastening give the silhouette visible structure.
    b.ellipsoid(p.hips + Vec3{0, 0.09f, 0}, {0.207f, 0.032f, 0.158f}, leather, 4);
    b.ellipsoid(p.hips + Vec3{0, 0.09f, -0.16f}, {0.035f, 0.035f, 0.015f}, brass, 4, 8);
    b.ellipsoid(p.chest + Vec3{0, 0.23f, 0}, {0.115f, 0.065f, 0.11f}, leather, 4);
    for (int button = 0; button < 3; ++button)
        b.ellipsoid(p.chest + Vec3{0.035f, -0.11f + button * 0.09f, -0.172f}, {0.014f, 0.014f, 0.009f}, brass, 4, 6);
    // Narrow, subdued bands rather than whole slices of bright yellow skin.
    b.ellipsoid(p.hips + Vec3{0, -0.025f, 0}, {0.205f, 0.026f, 0.153f}, band, 4);
    b.ellipsoid(p.head, {0.115f, 0.145f, 0.105f}, skin);
    b.ellipsoid(p.head + Vec3{0, -0.005f, -0.104f}, {0.027f, 0.035f, 0.035f}, skin, 4, 8);
    for (float x : {-0.043f, 0.043f})
        b.ellipsoid(p.head + Vec3{x, 0.035f, -0.096f}, {0.013f, 0.009f, 0.012f}, boots, 4, 6);
    // Brass helmet, shallow brim, rear neck protection and front badge.
    b.ellipsoid(p.head + Vec3{0, 0.12f, 0.01f}, {0.15f, 0.105f, 0.145f}, brass);
    b.ellipsoid(p.head + Vec3{0, 0.075f, -0.015f}, {0.18f, 0.018f, 0.20f}, brass, 4, 16);
    b.ellipsoid(p.head + Vec3{0, 0.205f, 0.015f}, {0.028f, 0.035f, 0.11f}, brass, 4, 8);
    b.ellipsoid(p.head + Vec3{0, 0.115f, -0.143f}, {0.035f, 0.042f, 0.009f}, leather, 4, 8);
    b.ellipsoid(p.head + Vec3{0, -0.035f, 0.095f}, {0.13f, 0.09f, 0.035f}, leather, 4);
    for (unsigned side = 0; side < 2; ++side) {
        const float sign = side ? 1.0f : -1.0f;
        const Vec3 hip = p.hips + Vec3{sign * 0.115f, -0.03f, 0};
        const Vec3 shoulder = p.chest + Vec3{sign * 0.215f, 0.12f, 0};
        b.tube(hip, p.knee[side], 0.105f, 0.085f, coat);
        b.ellipsoid(p.knee[side], {0.087f, 0.09f, 0.09f}, coat, 4);
        b.tube(p.knee[side], p.ankle[side], 0.08f, 0.067f, coat);
        b.tube(p.knee[side] * 0.22f + p.ankle[side] * 0.78f,
               p.knee[side] * 0.32f + p.ankle[side] * 0.68f, 0.083f, 0.083f, band);
        b.ellipsoid(p.ankle[side] + Vec3{0, -0.025f, -0.055f}, {0.085f, 0.085f, 0.16f}, boots);
        b.ellipsoid(shoulder, {0.11f, 0.12f, 0.11f}, coat, 4);
        b.tube(shoulder, p.elbow[side], 0.095f, 0.075f, coat);
        b.ellipsoid(p.elbow[side], {0.077f, 0.075f, 0.075f}, coat, 4);
        b.tube(p.elbow[side], p.hand[side], 0.075f, 0.052f, coat);
        b.tube(p.elbow[side] * 0.18f + p.hand[side] * 0.82f,
               p.elbow[side] * 0.29f + p.hand[side] * 0.71f, 0.063f, 0.063f, band);
        b.ellipsoid(p.hand[side], {0.056f, 0.055f, 0.075f}, leather, 4);
    }
    const Vec3 grip = p.hand[1];
    b.tube(grip + Vec3{0, -0.025f, 0.07f}, p.nozzle, 0.041f, 0.022f, brass);
    b.tube(p.nozzle + normalize(grip - p.nozzle) * 0.045f, p.nozzle, 0.032f, 0.032f, boots);
    return std::move(b.mesh);
}

} // namespace

WalkCycle FirefighterModel::make() {
    WalkCycle result;
    result.seconds = kWalkSeconds;
    result.mesh.name = "firefighter";
    result.mesh.boundsMin = {1e9f, 1e9f, 1e9f};
    result.mesh.boundsMax = {-1e9f, -1e9f, -1e9f};
    for (unsigned frame = 0; frame < kWalkFrames + kDeployFrames + kWorkFrames; ++frame) {
        Mesh mesh = build(frame);
        for (const Vertex& v : mesh.vertices) {
            auto& lo = result.mesh.boundsMin;
            auto& hi = result.mesh.boundsMax;
            lo = {std::min(lo.x, v.position.x), std::min(lo.y, v.position.y), std::min(lo.z, v.position.z)};
            hi = {std::max(hi.x, v.position.x), std::max(hi.y, v.position.y), std::max(hi.z, v.position.z)};
        }
        if (!frame) result.mesh.mesh = mesh;
        result.frames.push_back(std::move(mesh.vertices));
    }
    SubMesh part;
    part.material = "#firefighter";
    part.vertexCount = static_cast<std::uint32_t>(result.mesh.mesh.vertices.size());
    part.indexCount = static_cast<std::uint32_t>(result.mesh.mesh.indices.size());
    result.mesh.mesh.subMeshes.push_back(part);
    return result;
}

unsigned FirefighterModel::frame(float seconds, bool working) {
    seconds = std::max(0.0f, seconds);
    if (working && seconds < kDeploySeconds)
        return kWalkFrames + std::min(kDeployFrames - 1, static_cast<unsigned>(seconds / kDeploySeconds * kDeployFrames));
    const unsigned count = working ? kWorkFrames : kWalkFrames;
    const float duration = working ? kWorkSeconds : kWalkSeconds;
    const float phase = std::fmod(working ? seconds - kDeploySeconds : seconds, duration) / duration;
    return (working ? kWalkFrames + kDeployFrames : 0) + std::min(count - 1, static_cast<unsigned>(phase * count));
}

Vec3 FirefighterModel::nozzle(unsigned frame) { return pose(frame % (kWalkFrames + kDeployFrames + kWorkFrames)).nozzle; }

} // namespace ocim
