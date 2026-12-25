// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/ObjectMesh.h"
#include "vfs/Vfs.h"

#include <string>
#include <vector>

namespace ocim {

/// Walk of a character, computed once as a series of still meshes.
struct WalkCycle {
    static constexpr std::size_t kFrames = 30; // poses a step: about 27 a second, smooth to the eye (12 looked jerky)
    ObjectMesh mesh;
    std::vector<std::vector<Vertex>> frames; ///< sampled sets of vertices for mesh
    float seconds = 1;                       ///< length of one cycle
    std::string animation = "walk";           ///< distinguishes cycles sharing a mesh

    /// Reads the skeleton and named animation from the model's script.
    /// An optional sampling rate retains detail in long idle clips (30–600 frames).
    /// Throws FormatError when one is missing.
    static WalkCycle load(const Vfs& vfs, const std::string& meshPath, const std::string& animationName = "walk",
                          float framesPerSecond = 0);
};

/// Moves vertices from the skeleton's rest pose to another pose.
std::vector<Vertex> skinVertices(const Mesh& mesh, const std::vector<Mat4>& rest, const std::vector<Mat4>& posed);

} // namespace ocim
