// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/VehicleCapacity.h"

#include "core/Log.h"
#include "formats/ObjectMesh.h"
#include "game/ObjectCatalog.h"
#include "vfs/Vfs.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

namespace ocim {

int RealisticCapacity::of(const ObjectDef& unit, int transport, Vec3 meshSize) {
    const float offsets = unit.frontOffset + unit.rearOffset;
    float length = offsets > 0 ? offsets : meshSize.z;
    float width = meshSize.x;
    float density = 0;
    switch (transport) {
    case 0: // bus
    case 7: // trolleybus
        width = std::min(width, 2.5f);
        // Trolley poles make the trolleybuses look taller than they are.
        density = transport == 0 && meshSize.y > 3.8f ? 3.5f : 2.8f;
        break;
    case 1: // tram
    case 6: // monorail
        width = std::min(width, 2.65f);
        density = 2.9f;
        break;
    case 2: // metro
        width = std::min(width, 3.3f);
        density = 3.2f;
        break;
    case 3: // boat: its offsets are where it stops, not its size
        length = meshSize.z;
        density = 1.6f;
        break;
    default: // helicopters: the original's seats are already real ones
        return unit.capacity;
    }
    if (length <= 0 || width <= 0) return unit.capacity;
    return std::max(1, static_cast<int>(std::lround(length * width * density)));
}

int RealisticCapacity::apply(ObjectCatalog& catalog, const Vfs& vfs) {
    std::set<std::string> done;
    int changed = 0;
    for (const PlayerVehicle& v : catalog.playerVehicles()) {
        const ObjectDef* head = catalog.find(v.name);
        if (!head) continue;
        const int transport = head->transport;
        std::vector<std::string> units{v.name};
        units.insert(units.end(), head->trailers.begin(), head->trailers.end());
        for (const std::string& name : units) {
            ObjectDef* unit = catalog.edit(name);
            if (!unit || !done.insert(name).second) continue;
            Vec3 size{};
            try {
                const ObjectMesh mesh = ObjectMesh::parse(vfs.read(unit->meshPath));
                size = mesh.boundsMax - mesh.boundsMin;
            } catch (const std::exception& e) {
                log::warning("realistic capacity of " + name + ": " + e.what());
            }
            const int places = of(*unit, transport, size);
            if (unit->originalCapacity < 0) unit->originalCapacity = unit->capacity;
            changed += places != unit->capacity;
            unit->capacity = places;
        }
    }
    return changed;
}

} // namespace ocim
