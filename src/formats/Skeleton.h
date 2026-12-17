// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"
#include "core/Math.h"

#include <array>
#include <string>
#include <vector>

namespace ocim {

/// Rigid transform with scale. Rotations are stored here the usual way: the
/// files hold the conjugate, see docs/formats/animation.md.
struct Pose {
    Vec3 position;
    Vec3 scale{1, 1, 1};
    std::array<float, 4> rotation{0, 0, 0, 1}; ///< x, y, z, w

    static Pose read(ByteReader& r);
    static Pose mix(const Pose& a, const Pose& b, float t);
    Mat4 matrix() const;
};

/// Contents of a .skeleton file.
struct Skeleton {
    struct Bone {
        std::string name;
        int parent = -1; ///< always an earlier bone
        Pose rest;
    };
    std::vector<Bone> bones;

    static Skeleton parse(ByteView data);
    /// Bone to object space matrices, for a pose per bone.
    std::vector<Mat4> worldMatrices(const std::vector<Pose>& poses) const;
};

/// Contents of a .animation file. Keys are evenly spaced.
struct Animation {
    struct Track {
        std::string bone;
        std::vector<Pose> keys;
    };
    float duration = 0; ///< seconds
    std::vector<Track> tracks;

    static Animation parse(ByteView data);
    /// Poses for every bone; bones without a track keep their rest pose.
    std::vector<Pose> sample(const Skeleton& skeleton, float seconds) const;
};

} // namespace ocim
