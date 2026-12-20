// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/Lighting.h"
#include "game/Calendar.h"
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

LouvreModel louvreModel(const ObjectDef& def) {
    const std::string path = toLower(def.meshPath);
    if (!path.starts_with("addons/paris/buildings/louvre/")) return LouvreModel::None;
    if (path.ends_with("/louvre_pyramid.object")) return LouvreModel::Pyramid;
    if (path.ends_with("/louvre_middle01.object") || path.ends_with("/louvre_side.object")) return LouvreModel::Palace;
    return LouvreModel::None;
}

SignProfile signProfile(std::string_view meshPath, bool authoredEmission) {
    const std::string path = toLower(std::string(meshPath));
    if (authoredEmission && path.find("/ad-props/") != std::string::npos) return SignProfile::Billboard;
    if (authoredEmission && (path.find("/commercial") != std::string::npos ||
        path.find("/theatre/") != std::string::npos || path.find("/cinema/") != std::string::npos)) return SignProfile::AuthoredShop;
    if (path == "addons/london/buildings/theatre/theatre.object" ||
        path == "addons/usa/buildings/theatre/theatre.object" || path == "addons/usa/buildings/sf-theatre/theatre.object") return SignProfile::Theatre;
    if (path.starts_with("addons/london/buildings/restaurant/") ||
        path.starts_with("addons/stpetersburg/buildings/restaurant/")) return SignProfile::Restaurant;
    if (path == "addons/paris/buildings/restaurant/restaurant.object") return SignProfile::ParisRestaurant;
    return SignProfile::None;
}

float signMask(SignProfile profile, Vec2 uv, Vec3 diffuse, Vec3 emission) {
    const auto within = [&](float x0, float y0, float x1, float y1) {
        return uv.x >= x0 && uv.x <= x1 && uv.y >= y0 && uv.y <= y1;
    };
    const float peak = std::max({emission.x, emission.y, emission.z});
    const float low = std::min({emission.x, emission.y, emission.z});
    if (profile == SignProfile::Billboard) return std::clamp((peak - 0.035f) / 0.20f, 0.0f, 1.0f);
    if (profile == SignProfile::AuthoredShop) {
        // Vivid authored tubes, not warm interior panes or neutral glazing.
        return peak > 0.45f && peak - low > peak * 0.62f ? 1.0f : 0.0f;
    }
    const float white = std::min({diffuse.x, diffuse.y, diffuse.z});
    const float bright = std::max({diffuse.x, diffuse.y, diffuse.z});
    const float letters = std::clamp((white - 0.46f) / 0.22f, 0.0f, 1.0f) * (bright - white < 0.30f ? 1.0f : 0.0f);
    if (profile == SignProfile::Restaurant) return within(0.006f, 0.50f, 0.055f, 0.735f) ? letters : 0.0f;
    if (profile == SignProfile::ParisRestaurant)
        return within(0.89f, 0.93f, 1.0f, 1.0f) || within(0.825f, 0.735f, 0.97f, 0.785f) ? letters : 0.0f;
    if (profile == SignProfile::Theatre) {
        if (within(0.565f, 0.402f, 0.645f, 0.425f)) return letters;
        if (within(0.0f, 0.505f, 0.51f, 0.59f) && diffuse.x > 0.30f && diffuse.y > 0.23f && diffuse.z < diffuse.y * 0.82f)
            return std::clamp((diffuse.y - 0.18f) / 0.30f, 0.0f, 1.0f);
    }
    return 0.0f;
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

Vec3 skySunAt(const Location& location, float hour, int dayOfYear) { return seasonalSun(location, hour, dayOfYear); }

Lighting lightingAt(const Location& l, float hour, int dayOfYear) {
    Lighting out;
    const Vec3 sun = seasonalSun(l, hour, dayOfYear);
    const float day = ramp(-0.10f, 0.25f, sun.y); // dawn and dusk in between
    // A location set at night keeps daylight colours of its own for the day.
    const bool night = l.darkness() > 0.5f;
    const Location usual;
    const Vec3 white = night ? usual.sunColor : l.sunColor, haze = night ? usual.fogColor : l.fogColor;
    const Vec3 low{1.0f, 0.58f, 0.32f}, moon{0.055f, 0.07f, 0.12f};
    // Streetlights fade at twilight, including short northern winter days.
    out.darkness = 1 - ramp(-0.10f, 0.035f, sun.y);
    if (sun.y > 0) {
        out.toSun = normalize({sun.x, std::max(sun.y, 0.12f), sun.z});
        // The seasonal sun is physically lower in winter. It turns orange
        // only near the horizon: a winter noon in London (15 degrees) is
        // already white. A low sun is a little stronger, as the original's
        // exposure rule does, without turning sunlit façades white.
        const float strength = 1.75f * (1 + 0.3f * (1 - ramp(0.2f, 0.7f, sun.y)));
        out.sunColor = mix(low, white, ramp(0.02f, 0.28f, sun.y)) * (strength * ramp(0.0f, 0.2f, sun.y));
    } else {
        // The moon, opposite the sun (as when full), crosses the sky through
        // the night instead of standing still.
        out.toSun = normalize({-sun.x, std::max(-sun.y, 0.12f), -sun.z});
        out.sunColor = moon * ramp(0.0f, 0.15f, -sun.y);
    }
    const float summer = 0.5f + 0.5f * std::cos((static_cast<float>(dayOfYear) - 172.0f) * 2.0f * kPi / 365.0f);
    // The light of a clear blue sky: weaker than the sun and bluer, so that
    // shadows stay cool and sunlit walls stand out (with a near-neutral sky
    // light as strong as the sun, the whole city looked grey). Clouds and
    // mist (Weather::apply) bring the grey back.
    const Vec3 daylight = mix(Vec3{0.50f, 0.58f, 0.74f}, Vec3{0.52f, 0.60f, 0.76f}, summer);
    const float twilight = (1.0f - ramp(0.0f, 0.28f, std::abs(sun.y))) * day;
    // Keep unlit facades readable under the cool night sky.
    out.ambient = mix(Vec3{0.165f, 0.19f, 0.24f}, daylight, day);
    out.ambient = mix(out.ambient, Vec3{0.55f, 0.39f, 0.43f}, twilight * 0.24f);
    // The horizon of a clear day is pale blue, with a little of the
    // location's own haze; Weather::apply greys it under clouds.
    const Vec3 horizon = mix(haze, Vec3{0.68f, 0.78f, 0.90f}, 0.65f);
    out.fogColor = mix(mix({0.009f, 0.012f, 0.025f}, {0.62f, 0.42f, 0.33f}, ramp(-0.12f, 0.05f, sun.y)), horizon, ramp(0.02f, 0.4f, sun.y));
    return out;
}

Lighting hdrLighting(const Lighting& shown, const Location& l, bool dayNight) {
    // A location set at night keeps the usual daylight for the day.
    const Location usual;
    const Location& day = dayNight && l.darkness() > 0.5f ? usual : l;
    const Vec3 sun = day.sunColor * (day.sunStrength * 0.5f);
    const Vec3 ambient = (day.ambient * day.sunStrength + Vec3{0.1f, 0.1f, 0.1f}) * 0.5f;
    const auto mean = [](Vec3 v) { return (v.x + v.y + v.z) / 3; };
    Lighting out = shown;
    if (dayNight) {
        // lightingAt's clear noon: a sun of 1.75 and a sky light of about 0.55.
        out.sunColor = shown.sunColor * (mean(sun) / 1.75f);
        out.ambient = shown.ambient * (mean(ambient) / 0.55f);
    } else {
        const Lighting base = classicLighting(l);
        const auto ratio = [](Vec3 a, Vec3 b) {
            return Vec3{b.x > 0.001f ? a.x / b.x : 0.0f, b.y > 0.001f ? a.y / b.y : 0.0f, b.z > 0.001f ? a.z / b.z : 0.0f};
        };
        const Vec3 ks = ratio(sun, base.sunColor), ka = ratio(ambient, base.ambient);
        out.sunColor = {shown.sunColor.x * ks.x, shown.sunColor.y * ks.y, shown.sunColor.z * ks.z};
        out.ambient = {shown.ambient.x * ka.x, shown.ambient.y * ka.y, shown.ambient.z * ka.z};
    }
    return out;
}

WindowActivity windowActivityAt(float hour, const DayInfo& day, long gameDay) {
    if (!std::isfinite(hour)) return {};
    hour -= 24.0f * std::floor(hour / 24.0f);
    const bool lateMorning = day.weekday == 5 || day.weekday == 6;
    const bool lateEvening = day.weekday == 4 || day.weekday == 5;
    constexpr float hours[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 16, 18, 20, 21, 22, 23, 24};
    constexpr float usual[] = {.24f, .14f, .08f, .05f, .04f, .06f, .24f, .55f, .42f, .25f, .22f, .30f, .66f, .84f, .80f, .62f, .40f, .24f};
    constexpr float weekend[] = {.58f, .44f, .28f, .14f, .06f, .04f, .06f, .12f, .26f, .42f, .38f, .30f, .66f, .84f, .84f, .79f, .69f, .58f};
    const auto value = [&](std::size_t i) {
        return (hours[i] <= 10 ? lateMorning : lateEvening) ? weekend[i] : usual[i];
    };
    std::size_t i = 1;
    while (i + 1 < std::size(hours) && hour > hours[i]) ++i;
    float share = value(i - 1) + (value(i) - value(i - 1)) * ramp(hours[i - 1], hours[i], hour);
    if (day.holiday == "newYearsEve" && hour >= 20) share = std::max(share, .85f);
    if (day.holiday == "newYear" && hour < 2) share = std::max(share, .85f);
    if (day.holiday == "christmasEve" && hour >= 17) share = std::min(.9f, share + .15f);
    // Evening and the following morning belong to the same party night.
    const float party = hour >= 12 ? (lateEvening ? ramp(20, 22, hour) : 0)
                                   : (lateMorning ? 1 - ramp(2, 4, hour) : 0);
    return {share, party, static_cast<float>((gameDay - (hour < 12 ? 1 : 0)) % 4096)};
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
