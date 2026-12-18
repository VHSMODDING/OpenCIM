// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/RealisticCity.h"

#include "core/Log.h"
#include "formats/ObjectMesh.h"
#include "game/City.h"
#include "vfs/Vfs.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace ocim {
namespace {

// By kind of citizen: BLUE_COLLAR, WHITE_COLLAR, BUSINESS, STUDENT, TOURIST, PENSIONER, UNEMPLOYED.
constexpr float kHome[kCitizenKinds] = {45, 45, 45, 45, 35, 45, 45};
constexpr float kWork[kCitizenKinds] = {45, 18, 15, 10, 30, 30, 30};

std::uint16_t scaled(std::uint16_t n, float factor) {
    return static_cast<std::uint16_t>(std::clamp(std::lround(n * factor), static_cast<long>(n), 65535L));
}

} // namespace

bool RealisticCity::isHall(const ObjectDef& def) {
    if (def.places.homes != decltype(def.places.homes){}) return false; // hotels have rooms
    static constexpr std::string_view kHalls[] = {"industry", "harbour", "railway", "airport", "farm", "armybase", "leisure", "park", "market"};
    return std::find(std::begin(kHalls), std::end(kHalls), def.category) != std::end(kHalls);
}

float RealisticCity::floorArea(const Mesh& mesh, bool hall) {
    if (mesh.vertices.empty()) return 0;
    float minX = mesh.vertices.front().position.x, maxX = minX, minZ = mesh.vertices.front().position.z, maxZ = minZ;
    for (const Vertex& v : mesh.vertices) {
        minX = std::min(minX, v.position.x), maxX = std::max(maxX, v.position.x);
        minZ = std::min(minZ, v.position.z), maxZ = std::max(maxZ, v.position.z);
    }
    // The top of the geometry over each square metre (its centre).
    const int w = std::clamp(static_cast<int>(std::ceil(maxX - minX)), 1, 1024), h = std::clamp(static_cast<int>(std::ceil(maxZ - minZ)), 1, 1024);
    std::vector<float> top(static_cast<std::size_t>(w) * h, -1e9f);
    const auto triangle = [&](Vec3 a, Vec3 b, Vec3 c) {
        const float area = (b.x - a.x) * (c.z - a.z) - (c.x - a.x) * (b.z - a.z);
        if (std::abs(area) < 1e-6f) return; // a wall, seen from above
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}) - minX - 0.5f)));
        const int x1 = std::min(w - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}) - minX - 0.5f)));
        const int z0 = std::max(0, static_cast<int>(std::floor(std::min({a.z, b.z, c.z}) - minZ - 0.5f)));
        const int z1 = std::min(h - 1, static_cast<int>(std::ceil(std::max({a.z, b.z, c.z}) - minZ - 0.5f)));
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                const float px = minX + x + 0.5f, pz = minZ + z + 0.5f;
                const float u = ((b.x - px) * (c.z - pz) - (c.x - px) * (b.z - pz)) / area;
                const float v = ((c.x - px) * (a.z - pz) - (a.x - px) * (c.z - pz)) / area;
                const float t = 1 - u - v;
                if (u < -1e-4f || v < -1e-4f || t < -1e-4f) continue;
                float& y = top[static_cast<std::size_t>(z) * w + x];
                y = std::max(y, u * a.y + v * b.y + t * c.y);
            }
    };
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
        triangle(mesh.vertices[mesh.indices[i]].position, mesh.vertices[mesh.indices[i + 1]].position, mesh.vertices[mesh.indices[i + 2]].position);
    float floor = 0;
    for (const float y : top)
        if (y >= kLowest) floor += hall ? 1.0f : std::max(1.0f, std::floor(y / kStorey + 0.01f));
    return floor * kUsable;
}

Places RealisticCity::of(const Places& original, float area) {
    // The room the original's places would take, then as many as fit.
    float room = 0;
    for (std::size_t k = 0; k < kCitizenKinds; ++k) room += original.homes[k] * kHome[k] + original.works[k] * kWork[k];
    if (room <= 0 || area <= 0) return original;
    const float factor = std::max(1.0f, area / room);
    Places p = original;
    for (std::size_t k = 0; k < kCitizenKinds; ++k) {
        p.homes[k] = scaled(original.homes[k], factor);
        p.works[k] = scaled(original.works[k], factor);
        p.duties[k].jobs = scaled(original.duties[k].jobs, factor);
    }
    for (auto& v : p.visits) v = scaled(v, factor);
    return p;
}

RealisticCity::Result RealisticCity::apply(City& city, const Vfs& vfs) {
    Result r;
    std::unordered_map<const ObjectDef*, Places> done;
    for (const Placement& placement : city.placements) {
        const ObjectDef* def = placement.def;
        if (!def || !def->places.any()) continue;
        for (std::size_t k = 0; k < kCitizenKinds; ++k) {
            r.homesBefore += def->places.homes[k];
            r.jobsBefore += def->places.works[k];
        }
        auto it = done.find(def);
        if (it == done.end()) {
            Places places = def->places;
            try {
                if (!def->meshPath.empty() && vfs.exists(def->meshPath)) {
                    const ObjectMesh mesh = ObjectMesh::parse(vfs.read(def->meshPath));
                    places = of(def->places, floorArea(mesh.mesh, isHall(*def)));
                }
            } catch (const std::exception& e) {
                log::warning("realistic city: " + def->name + ": " + e.what());
            }
            it = done.emplace(def, places).first;
        }
        for (std::size_t k = 0; k < kCitizenKinds; ++k) {
            r.homesAfter += it->second.homes[k];
            r.jobsAfter += it->second.works[k];
        }
    }
    for (const auto& [def, places] : done)
        if (ObjectDef* d = city.catalog.edit(def->name)) d->places = places;
    return r;
}

} // namespace ocim
