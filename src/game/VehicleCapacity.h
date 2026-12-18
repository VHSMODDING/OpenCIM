// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"

namespace ocim {

class ObjectCatalog;
class Vfs;
struct ObjectDef;

/// OpenCiM's realistic capacities, an option of the Remastered menu. The
/// original's vehicles hold few people: 10 to 26 in a bus, 10 to 23 in a metro
/// car. Here a unit holds what its floor would hold in a real vehicle, seated
/// and standing, at the load operators plan for rather than a crush load:
///
/// | Kind | Places per m2 of floor |
/// |---|---|
/// | Bus, trolleybus | 2.8, or 3.5 for a double-decker (higher than 3.8 m) |
/// | Tram, monorail | 2.9 |
/// | Metro | 3.2 |
/// | Boat | 1.6 of deck |
///
/// The floor is the unit's length (front and rear offsets of its script, or the
/// mesh for boats, whose offsets are not their size) by the width of its mesh,
/// without the mirrors of road vehicles (at most 2.5 m) and trams (2.65 m).
/// A 12 m bus then holds 84, a Citadis tram 209, a car of the Berlin A-I metro
/// 93, a vaporetto 188. Helicopters keep the original's seats, already those of
/// real ones.
struct RealisticCapacity {
    /// Places of one unit of a vehicle of that $type (0 bus ... 7 trolleybus)
    /// with that mesh size (x width, y height, z length, metres); its
    /// original capacity when nothing better is known.
    static int of(const ObjectDef& unit, int transport, Vec3 meshSize);
    /// Sets the capacity of every unit of every vehicle on sale in the catalogue.
    /// Returns how many units changed.
    static int apply(ObjectCatalog& catalog, const Vfs& vfs);
};

} // namespace ocim
