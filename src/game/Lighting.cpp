// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/Lighting.h"

#include <algorithm>

namespace ocim {
namespace {

// Levels chosen by eye: the original has its own exposure and saturation.
constexpr Vec3 kDayAmbient{0.70f, 0.73f, 0.80f};
constexpr Vec3 kNightAmbient{0.24f, 0.28f, 0.42f};
constexpr float kSunLevel = 1.30f;     // on level ground
constexpr float kMaxSunLevel = 2.6f;   // on a wall that faces a low sun
constexpr float kUsualStrength = 2.5f; // of the game's locations in daylight

/// A low sun is made stronger, so that the ground is lit the same all day.
float exposure(Vec3 toSun) { return std::min(kSunLevel / toSun.y, kMaxSunLevel); }

Vec3 mix(Vec3 a, Vec3 b, float t) { return a * (1 - t) + b * t; }
float ramp(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

} // namespace

Lighting classicLighting(const Location& l) {
    Lighting out;
    out.toSun = normalize(sunDirection(l.sunHour, l.latitude));
    out.toSun.y = std::max(out.toSun.y, 0.25f);
    out.toSun = normalize(out.toSun);
    out.darkness = l.darkness();
    out.sunColor = l.sunColor * (exposure(out.toSun) * l.sunStrength / kUsualStrength);
    out.ambient = mix(kDayAmbient, kNightAmbient, out.darkness);
    out.fogColor = l.fogColor;
    return out;
}

Lighting lightingAt(const Location& l, float hour) {
    Lighting out;
    const Vec3 sun = sunDirection(hour, l.latitude);
    const float day = ramp(-0.10f, 0.25f, sun.y); // dawn and dusk in between
    // A location set at night keeps daylight colours of its own for the day.
    const bool night = l.darkness() > 0.5f;
    const Location usual;
    const Vec3 white = night ? usual.sunColor : l.sunColor, haze = night ? usual.fogColor : l.fogColor;
    const Vec3 low{1.0f, 0.55f, 0.28f}, moon{0.28f, 0.34f, 0.52f};
    out.darkness = 1 - ramp(-0.05f, 0.18f, sun.y);
    if (sun.y > 0) {
        out.toSun = normalize({sun.x, std::max(sun.y, 0.12f), sun.z});
        out.sunColor = mix(low, white, ramp(0.05f, 0.5f, sun.y)) * (exposure(out.toSun) * ramp(0.0f, 0.3f, sun.y));
    } else {
        out.toSun = normalize({0.4f, 0.8f, 0.45f});
        out.sunColor = moon * ramp(0.0f, 0.15f, -sun.y);
    }
    out.ambient = mix(kNightAmbient, kDayAmbient, day);
    out.fogColor = mix(mix({0.045f, 0.055f, 0.09f}, {0.62f, 0.42f, 0.33f}, ramp(-0.12f, 0.05f, sun.y)), haze, ramp(0.02f, 0.4f, sun.y));
    return out;
}

} // namespace ocim
