// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/ObjectMesh.h"

namespace ocim {
namespace {

constexpr std::size_t kVertexSize = 36;

Vec3 vec3(ByteReader& r) {
    const float x = r.f32(), y = r.f32(), z = r.f32();
    return {x, y, z};
}

Mesh parseMesh(ByteReader r) {
    Mesh mesh;
    while (!r.atEnd()) {
        const std::uint32_t type = r.u32();
        ByteReader c(r.view(r.u32()));
        const std::uint32_t count = c.u32();
        if (type == 0x02011000) {
            if (count > c.remaining() / kVertexSize) throw FormatError("object: vertex count exceeds the chunk");
            mesh.vertices.resize(count);
            for (Vertex& v : mesh.vertices) {
                v.position = vec3(c);
                v.normal = vec3(c);
                v.color = c.u32();
                v.uv.x = c.f32();
                v.uv.y = c.f32();
            }
            while (!c.atEnd()) {
                const std::uint32_t extra = c.u32();
                ByteReader e(c.view(c.u32()));
                if (extra == 0x02011200 && e.u32() == 2) {
                    mesh.hasUv2 = true;
                    for (Vertex& v : mesh.vertices) {
                        v.uv2.x = e.f32();
                        v.uv2.y = e.f32();
                    }
                } else if (extra == 0x02011100) {
                    if (e.u32() != 4) throw FormatError("object: unexpected number of bones per vertex");
                    mesh.skin.resize(count);
                    for (SkinWeights& s : mesh.skin)
                        for (std::size_t i = 0; i < 4; ++i) {
                            s.bone[i] = e.u32();
                            s.weight[i] = e.f32();
                        }
                }
            }
        } else if (type == 0x02012000) {
            if (count > c.remaining() / 4) throw FormatError("object: index count exceeds the chunk");
            mesh.indices.resize(count);
            for (auto& i : mesh.indices) i = c.u32();
        } else if (type == 0x02013000) {
            for (std::uint32_t i = 0; i < count; ++i) {
                if (c.u32() != 0x02013100) throw FormatError("object: material slot expected");
                ByteReader s(c.view(c.u32()));
                SubMesh sub;
                sub.material = s.fixedString(32);
                s.skip(24); // colours and flags, repeated in the .material file
                sub.firstVertex = s.u32();
                sub.vertexCount = s.u32();
                sub.firstIndex = s.u32();
                sub.indexCount = s.u32();
                mesh.subMeshes.push_back(std::move(sub));
            }
        }
    }
    for (const std::uint32_t i : mesh.indices)
        if (i >= mesh.vertices.size()) throw FormatError("object: index out of range");
    for (const SubMesh& s : mesh.subMeshes)
        if (std::uint64_t(s.firstIndex) + s.indexCount > mesh.indices.size())
            throw FormatError("object: material slot out of range");
    return mesh;
}

} // namespace

ObjectMesh ObjectMesh::parse(ByteView data) {
    ByteReader file(data);
    if (file.u32() != 0x02000000) throw FormatError("object: unexpected chunk");
    ByteReader r(file.view(file.u32()));

    ObjectMesh o;
    o.name = r.fixedString(32);
    r.skip(7 * 4); // position and rotation in the artist's scene, not used for placement
    while (!r.atEnd()) {
        const std::uint32_t type = r.u32();
        ByteReader c(r.view(r.u32()));
        if (type == 0x02010000) {
            o.mesh = parseMesh(c);
        } else if (type == 0x02040000) {
            o.secondary = parseMesh(c);
        } else if (type == 0x02600000) {
            c.skip(4); // always zero in the files seen so far
            PathNode node;
            node.name = c.fixedString(32);
            node.position = vec3(c);
            // Lanes run along the node's own -x axis; the file stores the
            // conjugate of the usual quaternion.
            const float x = -c.f32(), y = -c.f32(), z = -c.f32(), w = c.f32();
            node.forward = {2 * (y * y + z * z) - 1, -2 * (x * y + z * w), -2 * (x * z - y * w)};
            o.nodes.push_back(std::move(node));
        }
    }
    if (!o.mesh.vertices.empty()) {
        o.boundsMin = o.boundsMax = o.mesh.vertices.front().position;
        for (const Vertex& v : o.mesh.vertices) {
            o.boundsMin = {std::min(o.boundsMin.x, v.position.x), std::min(o.boundsMin.y, v.position.y), std::min(o.boundsMin.z, v.position.z)};
            o.boundsMax = {std::max(o.boundsMax.x, v.position.x), std::max(o.boundsMax.y, v.position.y), std::max(o.boundsMax.z, v.position.z)};
        }
    }
    return o;
}

} // namespace ocim
