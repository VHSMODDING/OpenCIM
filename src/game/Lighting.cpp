// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/Lighting.h"
#include "core/Text.h"
#include "game/ObjectCatalog.h"

#include <algorithm>

namespace ocim {

LandmarkModel landmarkModel(const ObjectDef& def) {
    std::string identity = toLower(def.name + " " + def.meshPath);
    std::erase_if(identity, [](char c) { return c == '-' || c == '_' || c == ' '; });
    if (identity.find("eiffel") != std::string::npos) return LandmarkModel::Eiffel;
    // Big Ben is a separate mesh in the same Westminster asset folder.
    if (identity.find("westminster") != std::string::npos || identity.find("bigben") != std::string::npos)
        return LandmarkModel::Westminster;
    if (identity.find("buckingham") != std::string::npos) return LandmarkModel::Buckingham;
    if (identity.find("towerbridge") != std::string::npos && identity.find("rychu") == std::string::npos)
        return LandmarkModel::TowerBridge;
    return LandmarkModel::None;
}

bool stationModel(const ObjectDef& def) {
    const std::string path = toLower(def.meshPath);
    if (path.find("/vehicles/") != std::string::npos || (def.transport >= 0 && !def.stop)) return false;
    const std::string identity = toLower(def.name) + " " + path;
    const bool rail = identity.find("railway") != std::string::npos || identity.find("mainline") != std::string::npos ||
                      identity.find("central-station") != std::string::npos || identity.find("terminalcovers") != std::string::npos ||
                      path.find("/stations/") != std::string::npos || path.find("/metro/") != std::string::npos;
    return (identity.find("station") != std::string::npos || identity.find("terminal") != std::string::npos ||
            identity.find("platform") != std::string::npos || identity.find("metrou_stairs") != std::string::npos) &&
           (rail || def.stop || def.tunnel);
}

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

// Geographic latitudes for the Remastered sun. The fixed original location
// scripts deliberately use their own lighting angles (not geographic ones).
float geographicLatitude(const Location& location) {
    const std::string& r = location.region;
    if (r == "finland") return 60.2f;
    if (r == "russia") return 59.9f;
    if (r == "germany") return 52.5f;
    if (r == "germany2") return 48.1f;
    if (r == "ulm") return 48.4f;
    if (r == "netherlands") return 52.4f;
    if (r == "austria") return 48.2f;
    if (r == "london" || r == "england") return 51.5f;
    if (r == "france") return 48.9f;
    if (r == "japan") return 35.7f;
    if (r == "newyork") return 40.7f;
    if (r == "california") return 37.8f;
    return location.latitude;
}

Vec3 seasonalSun(const Location& location, float hour, int dayOfYear) {
    const float latitude = geographicLatitude(location) * kPi / 180;
    const float declination = 23.44f * kPi / 180 * std::cos((static_cast<float>(dayOfYear) - 171) * 2 * kPi / 365.25f);
    const float angle = (hour - 12) * kPi / 12;
    return {-std::cos(declination) * std::sin(angle),
            std::sin(latitude) * std::sin(declination) + std::cos(latitude) * std::cos(declination) * std::cos(angle),
            std::sin(latitude) * std::cos(declination) * std::cos(angle) - std::cos(latitude) * std::sin(declination)};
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

Lighting lightingAt(const Location& l, float hour, int dayOfYear) {
    Lighting out;
    const Vec3 sun = seasonalSun(l, hour, dayOfYear);
    const float day = ramp(-0.10f, 0.25f, sun.y); // dawn and dusk in between
    // A location set at night keeps daylight colours of its own for the day.
    const bool night = l.darkness() > 0.5f;
    const Location usual;
    const Vec3 white = night ? usual.sunColor : l.sunColor, haze = night ? usual.fogColor : l.fogColor;
    const Vec3 low{1.0f, 0.55f, 0.28f}, moon{0.28f, 0.34f, 0.52f};
    // Streetlights fade at twilight, including short northern winter days.
    out.darkness = 1 - ramp(-0.10f, 0.035f, sun.y);
    if (sun.y > 0) {
        out.toSun = normalize({sun.x, std::max(sun.y, 0.12f), sun.z});
        // The seasonal sun is physically lower in winter. Avoid boosting
        // low-angle light until the façades turn white; classic keeps its
        // original exposure rule above.
        out.sunColor = mix(low, white, ramp(0.05f, 0.5f, sun.y)) * (1.35f * ramp(0.0f, 0.25f, sun.y));
    } else {
        // The moon, opposite the sun (as when full), crosses the sky through
        // the night instead of standing still.
        out.toSun = normalize({-sun.x, std::max(-sun.y, 0.12f), -sun.z});
        out.sunColor = moon * ramp(0.0f, 0.15f, -sun.y);
    }
    const float summer = 0.5f + 0.5f * std::cos((static_cast<float>(dayOfYear) - 172.0f) * 2.0f * kPi / 365.0f);
    const Vec3 daylight = mix(Vec3{0.64f, 0.70f, 0.82f}, Vec3{0.75f, 0.75f, 0.78f}, summer);
    const float twilight = (1.0f - ramp(0.0f, 0.28f, std::abs(sun.y))) * day;
    out.ambient = mix(kNightAmbient, daylight * 0.9f, day);
    out.ambient = mix(out.ambient, Vec3{0.55f, 0.39f, 0.43f}, twilight * 0.24f);
    out.fogColor = mix(mix({0.045f, 0.055f, 0.09f}, {0.62f, 0.42f, 0.33f}, ramp(-0.12f, 0.05f, sun.y)), haze, ramp(0.02f, 0.4f, sun.y));
    return out;
}

LandmarkShow landmarkShowAt(float hour, int dayOfYear, float realSecondsPerDay) {
    if (!std::isfinite(hour) || !std::isfinite(realSecondsPerDay)) return {};
    hour -= 24.0f * std::floor(hour / 24.0f);
    const float realHour = std::max(0.1f, realSecondsPerDay / 24.0f);
    // Five game minutes are only five real seconds in a 24-minute day.
    // Keep at least ten seconds at normal speed, and a clear gap between
    // shows even at x4/x10. Animation itself always runs at real-time speed.
    const float showSeconds = std::min(realHour * 0.4f, std::max(realHour / 12.0f, 10.0f));
    const bool newYear = dayOfYear == 0 && hour < 1.0f;
    const bool hourly = (hour - std::floor(hour)) * realHour < showSeconds;
    return {newYear || hourly ? 1.0f : 0.0f, newYear};
}

} // namespace ocim
