// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "game/Location.h"

namespace ocim {

/// Light of a scene, ready for the renderer.
struct Lighting {
    Vec3 toSun{0.49f, 0.78f, 0.38f}; ///< unit vector; the moon at night
    Vec3 sunColor{1.15f, 1.08f, 0.94f};
    Vec3 ambient{0.60f, 0.63f, 0.70f};
    Vec3 fogColor{0.800f, 0.784f, 0.733f};
    float darkness = 0; ///< how bright windows and lamps are, 0 to 1
};

/// The fixed light of the original game for a location.
Lighting classicLighting(const Location& location);
/// Light at an hour of the day, for the extended mode. Not in the original.
Lighting lightingAt(const Location& location, float hour, int dayOfYear = 79);

} // namespace ocim
