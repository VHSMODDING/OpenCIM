// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/ObjectMesh.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>

namespace ocim {

/// Walls below a flat paved deck, down to the local terrain. Internal triangle
/// edges (including seams with duplicated vertices) must not become walls.
inline Mesh platformFoundation(const Mesh& deck, float step, const std::function<float(float, float)>& ground) {
    Mesh result;
    if (step <= 0 || deck.vertices.empty()) return result;
    for (const Vertex& v : deck.vertices)
        if (std::abs(v.position.y) > 0.01f) return result;

    using Point = std::array<long, 2>;
    struct Edge { Vec3 a, b; unsigned count = 0; };
    std::map<std::pair<Point, Point>, Edge> edges;
    const auto point = [](Vec3 p) { return Point{std::lround(p.x * 1000), std::lround(p.z * 1000)}; };
    for (std::size_t i = 0; i + 2 < deck.indices.size(); i += 3)
        for (unsigned j = 0; j < 3; ++j) {
            const Vec3 a = deck.vertices[deck.indices[i + j]].position;
            const Vec3 b = deck.vertices[deck.indices[i + (j + 1) % 3]].position;
            Point p = point(a), q = point(b);
            if (p == q) continue;
            if (q < p) std::swap(p, q);
            Edge& e = edges[{p, q}];
            e.a = a;
            e.b = b;
            ++e.count;
        }
    for (const auto& [key, edge] : edges) {
        if (edge.count != 1) continue;
        const float span = length(edge.b - edge.a);
        const unsigned pieces = std::max(1u, static_cast<unsigned>(std::ceil(span / step)));
        const Vec3 normal = normalize(cross(edge.b - edge.a, {0, 1, 0}));
        for (unsigned i = 0; i < pieces; ++i) {
            const Vec3 a = edge.a + (edge.b - edge.a) * (static_cast<float>(i) / pieces);
            const Vec3 b = edge.a + (edge.b - edge.a) * (static_cast<float>(i + 1) / pieces);
            const float ga = std::min(a.y, ground(a.x, a.z)), gb = std::min(b.y, ground(b.x, b.z));
            if (a.y - ga < 0.01f && b.y - gb < 0.01f) continue;
            const auto first = static_cast<std::uint32_t>(result.vertices.size());
            for (const Vec3 p : {a, Vec3{a.x, ga - 0.03f, a.z}, Vec3{b.x, gb - 0.03f, b.z}, b}) {
                Vertex v;
                v.position = p;
                v.normal = normal;
                v.uv = {dot(p, normalize(edge.b - edge.a)) / 6.0f, p.y / 6.0f};
                result.vertices.push_back(v);
            }
            for (const unsigned offset : {0u, 1u, 2u, 0u, 2u, 3u}) result.indices.push_back(first + offset);
        }
    }
    if (!result.indices.empty())
        result.subMeshes.push_back({"#foundation", 0, static_cast<std::uint32_t>(result.vertices.size()), 0, static_cast<std::uint32_t>(result.indices.size())});
    return result;
}

} // namespace ocim
