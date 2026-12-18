// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "formats/ObjectMesh.h"
#include "game/ObjectCatalog.h"

namespace ocim {

class City;
class Vfs;

/// OpenCiM's realistic city, an option of the game's settings. The original's
/// buildings declare few homes and jobs: a five-storey block holds 20 to 40
/// people, about a tenth of a real one. Here a building holds what its floors
/// would. They are measured on its mesh, metre by metre: the top of the
/// geometry over each square metre of the ground, where it stands at least
/// 2.5 m high (gardens, yards, forecourts and fences stay out), gives storeys
/// of 3.3 m there (a pitched roof gives its attic where it is high enough).
/// Halls (industry, harbours, stations, farms, churches, markets...) have one
/// floor however high they are. 85 % of the floor is usable (walls, stairs).
/// That floor is divided by the room a person takes:
///
/// | Place | m2 of floor each |
/// |---|---|
/// | Home | 45 (a hotel bed: 35) |
/// | Factory, workshop, shop job (blue collar) | 45 |
/// | Office job (white collar) | 18 |
/// | Business job | 15 |
/// | School place (student) | 10 |
/// | Other | 30 |
///
/// The building keeps the original's mix: each of its counts is multiplied by
/// the same factor, never below the original. Visitor places follow.
struct RealisticCity {
    static constexpr float kStorey = 3.3f, kUsable = 0.85f, kLowest = 2.5f;
    /// A building whose floors are one hall: by its catalogue category.
    static bool isHall(const ObjectDef& def);
    /// The usable floor area of a building of this mesh, m2.
    static float floorArea(const Mesh& mesh, bool hall);
    /// The places of a building of that floor area, from the original's.
    static Places of(const Places& original, float floorArea);
    /// Changes every building of the city. Returns the homes there were and are
    /// now, over all the city's buildings (each counted as often as placed).
    struct Result {
        double homesBefore = 0, homesAfter = 0, jobsBefore = 0, jobsAfter = 0;
        float populationScale() const { return homesBefore > 0 ? static_cast<float>(homesAfter / homesBefore) : 1.0f; }
    };
    static Result apply(City& city, const Vfs& vfs);
};

} // namespace ocim
