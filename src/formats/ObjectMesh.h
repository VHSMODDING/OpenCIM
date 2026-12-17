// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"
#include "core/Math.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ocim {

struct Vertex {
    Vec3 position;
    Vec3 normal;
    std::uint32_t color = 0xFFFFFFFF;
    Vec2 uv;
    Vec2 uv2;
};

/// Up to four bones that move a vertex; unused entries weigh 0.
struct SkinWeights {
    std::array<std::uint32_t, 4> bone{};
    std::array<float, 4> weight{};
};

struct SubMesh {
    std::string material; ///< base name of the .material file in the same folder
    std::uint32_t firstVertex = 0, vertexCount = 0;
    std::uint32_t firstIndex = 0, indexCount = 0;
};

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<SubMesh> subMeshes;
    bool hasUv2 = false;
    std::vector<SkinWeights> skin; ///< one per vertex, or empty
};

/// Named point of an object: lane waypoints, stops, attachment points.
struct PathNode {
    std::string name;
    Vec3 position;
    Vec3 forward; ///< direction of travel on lanes
};

/// Contents of a .object file. Layout: docs/formats/object.md.
struct ObjectMesh {
    std::string name;
    Mesh mesh;
    Mesh secondary; ///< second, lighter mesh of some objects; empty when absent
    std::vector<PathNode> nodes;
    Vec3 boundsMin, boundsMax; ///< of the main mesh

    static ObjectMesh parse(ByteView data);
};

} // namespace ocim
