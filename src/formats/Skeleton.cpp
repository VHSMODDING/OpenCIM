// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/Skeleton.h"

#include <algorithm>

namespace ocim {

Pose Pose::read(ByteReader& r) {
    const auto vec = [&] {
        const float x = r.f32(), y = r.f32(), z = r.f32();
        return Vec3{x, y, z};
    };
    Pose p;
    p.position = vec();
    p.scale = vec();
    const float x = r.f32(), y = r.f32(), z = r.f32(), w = r.f32();
    p.rotation = {-x, -y, -z, w};
    return p;
}

Pose Pose::mix(const Pose& a, const Pose& b, float t) {
    Pose p;
    p.position = a.position + (b.position - a.position) * t;
    p.scale = a.scale + (b.scale - a.scale) * t;
    float d = 0;
    for (std::size_t i = 0; i < 4; ++i) d += a.rotation[i] * b.rotation[i];
    float norm = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        p.rotation[i] = a.rotation[i] * (1 - t) + b.rotation[i] * (d < 0 ? -t : t);
        norm += p.rotation[i] * p.rotation[i];
    }
    norm = std::sqrt(norm);
    if (norm > 0)
        for (float& v : p.rotation) v /= norm;
    return p;
}

Mat4 Pose::matrix() const {
    const auto [x, y, z, w] = rotation;
    Mat4 m;
    m.m = {(1 - 2 * (y * y + z * z)) * scale.x, 2 * (x * y + z * w) * scale.x, 2 * (x * z - y * w) * scale.x, 0,
           2 * (x * y - z * w) * scale.y, (1 - 2 * (x * x + z * z)) * scale.y, 2 * (y * z + x * w) * scale.y, 0,
           2 * (x * z + y * w) * scale.z, 2 * (y * z - x * w) * scale.z, (1 - 2 * (x * x + y * y)) * scale.z, 0,
           position.x, position.y, position.z, 1};
    return m;
}

Skeleton Skeleton::parse(ByteView data) {
    ByteReader file(data);
    if (file.u32() != 0x02200000) throw FormatError("skeleton: unexpected chunk");
    ByteReader r(file.view(file.u32()));
    r.skip(32); // name
    const std::uint32_t count = r.u32();
    Skeleton s;
    while (!r.atEnd()) {
        const std::uint32_t type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type != 0x02201000) continue;
        Bone bone;
        bone.name = c.fixedString(32);
        bone.parent = static_cast<std::int32_t>(c.u32());
        if (bone.parent < -1 || bone.parent >= static_cast<int>(s.bones.size())) throw FormatError("skeleton: invalid parent");
        bone.rest = Pose::read(c);
        s.bones.push_back(std::move(bone)); // the optional sub-chunk names an attached mesh
    }
    if (s.bones.size() != count) throw FormatError("skeleton: bone count mismatch");
    return s;
}

std::vector<Mat4> Skeleton::worldMatrices(const std::vector<Pose>& poses) const {
    std::vector<Mat4> world;
    world.reserve(bones.size());
    for (std::size_t i = 0; i < bones.size(); ++i) {
        const Mat4 local = poses[i].matrix();
        world.push_back(bones[i].parent < 0 ? local : world[static_cast<std::size_t>(bones[i].parent)] * local);
    }
    return world;
}

Animation Animation::parse(ByteView data) {
    ByteReader file(data);
    if (file.u32() != 0x02300000) throw FormatError("animation: unexpected chunk");
    ByteReader r(file.view(file.u32()));
    r.skip(32 + 4); // name, number of tracks: off by one or two in a few original files
    Animation a;
    a.duration = r.f32();
    while (!r.atEnd()) {
        const std::uint32_t type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type != 0x02301000) continue;
        Track track;
        track.bone = c.fixedString(32);
        const std::uint32_t keys = c.u32();
        if (keys > c.remaining() / 48) throw FormatError("animation: key count exceeds the chunk");
        for (std::uint32_t i = 0; i < keys; ++i) {
            if (c.u32() != 0x02301010) throw FormatError("animation: key expected");
            ByteReader k(c.view(c.u32()));
            track.keys.push_back(Pose::read(k));
        }
        a.tracks.push_back(std::move(track));
    }
    return a;
}

std::vector<Pose> Animation::sample(const Skeleton& skeleton, float seconds) const {
    std::vector<Pose> poses;
    for (const Skeleton::Bone& bone : skeleton.bones) {
        const auto t = std::find_if(tracks.begin(), tracks.end(), [&](const Track& x) { return x.bone == bone.name; });
        if (t == tracks.end() || t->keys.empty()) {
            poses.push_back(bone.rest);
            continue;
        }
        const float last = static_cast<float>(t->keys.size() - 1);
        const float at = duration > 0 ? std::clamp(seconds / duration, 0.0f, 1.0f) * last : 0;
        const auto i = static_cast<std::size_t>(at);
        poses.push_back(Pose::mix(t->keys[i], t->keys[std::min(i + 1, t->keys.size() - 1)], at - static_cast<float>(i)));
    }
    return poses;
}

} // namespace ocim
