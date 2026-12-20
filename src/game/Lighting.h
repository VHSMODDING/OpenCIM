// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "game/Location.h"

#include <string_view>

namespace ocim {

struct ObjectDef;
struct DayInfo;

struct WindowActivity {
    float share = 0.62f;
    float party = 0;
    float night = 0; ///< stable across midnight, for choosing party apartments
};
/// Occupancy before the daylight fade; Friday/Saturday nights end later.
WindowActivity windowActivityAt(float hour, const DayInfo& day, long gameDay = 0);
/// Models that receive platform lighting at night.
bool stationModel(const ObjectDef& def);

/// Architectural lighting profiles; values are shared with the object shader.
enum class LandmarkModel { None, Eiffel, Westminster, Buckingham, TowerBridge };
LandmarkModel landmarkModel(const ObjectDef& def);

/// Louvre glazing is lit separately from generic monument floodlighting.
enum class LouvreModel { None, Palace, Pyramid };
LouvreModel louvreModel(const ObjectDef& def);

/// Per-material sign masks, separate from ordinary window illumination.
enum class SignProfile { None, Billboard, AuthoredShop, Theatre, Restaurant, ParisRestaurant };
SignProfile signProfile(std::string_view meshPath, bool authoredEmission);
float signMask(SignProfile profile, Vec2 uv, Vec3 diffuse, Vec3 emission);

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
/// Actual solar direction, including below the horizon (never replaced by the moon).
Vec3 skySunAt(const Location& location, float hour, int dayOfYear);
Lighting lightingAt(const Location& location, float hour, int dayOfYear = 79);

/// The same light for the HDR lighting option: in the values of the game's
/// shaders, (ambient + 0.1) * magnitude and diffuse * magnitude, times the
/// usual material's 0.5 (its 0x80 colour), lit linearly. `shown` is the
/// light of the screen (weather included); `dayNight` when it came from
/// lightingAt, whose daylight is brought to the location's strength.
Lighting hdrLighting(const Lighting& shown, const Location& location, bool dayNight);

struct LandmarkShow {
    float sparkle = 0;
    bool newYear = false;
};
/// Hourly five-minute show, with a readable duration under time compression.
/// Never occupies more than 40% of an hour. The New Year event follows the
/// calendar exactly: 1 January, 00:00 inclusive to 01:00 exclusive.
LandmarkShow landmarkShowAt(float hour, int dayOfYear, float realSecondsPerDay = 1440);

} // namespace ocim
