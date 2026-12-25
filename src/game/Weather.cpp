// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/Weather.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <utility>

namespace ocim {
namespace {

/// The value of a line `$name = value;`, blanks removed.
std::optional<std::string> valueOf(std::string_view text, std::string_view name) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        std::size_t p = at;
        while (p < end && blank(text[p])) ++p;
        if (p < end && text[p] == '$' && text.substr(p + 1, name.size()) == name) {
            p += 1 + name.size();
            while (p < end && blank(text[p])) ++p;
            if (p < end && text[p] == '=') {
                const std::size_t semicolon = std::min(text.find(';', p), end);
                std::string v(text.substr(p + 1, semicolon - p - 1));
                std::erase_if(v, blank);
                return v;
            }
        }
        at = end + 1;
    }
    return std::nullopt;
}

float ramp(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

/// Moves `value` towards `target`, `rate` being the share of the way per second.
float approach(float value, float target, float rate, float seconds) { return target + (value - target) * std::exp(-rate * seconds); }

struct Look {
    float clouds, precipitation, mist, wind;
};
constexpr Look kLooks[Weather::KindCount] = {
    {0.0f, 0.0f, 0.0f, 1.0f},   // clear
    {0.70f, 0.0f, 0.06f, 1.4f},  // cloudy
    {0.92f, 0.55f, 0.18f, 1.8f}, // rain
    {1.00f, 1.00f, 0.12f, 3.5f}, // storm
    {0.88f, 0.65f, 0.30f, 1.2f}, // snow
    {0.55f, 0.0f, 0.85f, 0.4f},  // fog
    {0.34f, 0.0f, 0.015f, 1.1f}, // partly cloudy
    {0.97f, 0.0f, 0.10f, 1.3f}, // overcast, without precipitation
};

} // namespace

void RemasteredSettings::read(std::string_view script) {
    const auto flag = [&](const char* name, bool& out) {
        if (const auto v = valueOf(script, name); v && !v->empty()) out = *v != "false" && *v != "0";
    };
    const auto number = [&](const char* name, int& out, int low, int high) {
        if (const auto v = valueOf(script, name); v && !v->empty()) out = std::clamp(static_cast<int>(std::strtod(v->c_str(), nullptr)), low, high);
    };
    flag("freeCamera", freeCamera);
    flag("dayNight", dayNight);
    number("dayMinutes", dayMinutes, 6, 60);
    flag("seasons", seasons);
    number("weather", weather, 0, WeatherCount - 1);
    flag("realisticCapacity", realisticCapacity);
    flag("allDoors", allDoors);
    flag("servicesTraffic", servicesTraffic);
    flag("realisticCity", realisticCity);
    flag("realisticWear", realisticWear);
    flag("realisticEconomy", realisticEconomy);
    flag("realisticTime", realisticTime);
    flag("lockYear", lockYear);
    flag("buildMod", buildMod);
    flag("lineStatisticsPlus", lineStatisticsPlus);
}

Climate Climate::of(std::string_view region) {
    // Rounded normals of the city each region of the game stands for.
    if (region == "finland") return {-3.9f, 17.8f, 0.46f, false};     // Helsinki
    if (region == "germany") return {0.6f, 19.0f, 0.45f, false};      // Berlin
    if (region == "germany2") return {0.3f, 19.0f, 0.50f, false};     // Munich
    if (region == "netherlands") return {3.4f, 17.6f, 0.50f, false};  // Amsterdam
    if (region == "austria") return {0.3f, 20.8f, 0.42f, false};      // Vienna
    if (region == "england" || region == "london") return {5.2f, 18.7f, 0.45f, false};
    if (region == "france") return {5.4f, 20.9f, 0.35f, false};       // Paris
    if (region == "russia") return {-4.8f, 19.1f, 0.50f, false};      // St Petersburg
    if (region == "japan") return {5.4f, 25.7f, 0.35f, false, true}; // Tokyo
    if (region == "ulm") return {0.0f, 18.5f, 0.45f, false};
    if (region == "newyork") return {0.5f, 25.3f, 0.33f, false};      // New York
    if (region == "california") return {10.5f, 15.1f, 0.18f, true};   // San Francisco
    return {};
}

float Climate::temperature(int dayOfYear, float hour) const {
    // Coldest around 15 January, warmest six months later; a few degrees
    // between the night and the afternoon.
    const float year = std::cos((static_cast<float>(dayOfYear) - 15) / 365.25f * 2 * kPi);
    const float day = std::cos((hour - 15) / 24 * 2 * kPi);
    return (january + july) / 2 + (january - july) / 2 * year + 3.5f * day;
}

float Climate::wetness(int dayOfYear) const {
    if (wetSummer) {
        const float summer = 0.5f - 0.5f * std::cos((static_cast<float>(dayOfYear) - 15) / 365.25f * 2 * kPi);
        return std::clamp(wetDays * (0.55f + 0.9f * summer), 0.0f, 1.0f);
    }
    if (!drySummer) return wetDays;
    const float winter = 0.5f + 0.5f * std::cos((static_cast<float>(dayOfYear) - 15) / 365.25f * 2 * kPi);
    return wetDays * (0.15f + 1.7f * winter);
}

Season Season::of(int dayOfYear, const Climate& climate) {
    const float d = static_cast<float>(dayOfYear);
    Season s;
    if (climate.bareWinter()) {
        // Leaves come out in late April, turn from mid September, fall in November.
        s.bare = std::max(1 - ramp(100, 125, d), ramp(300, 325, d));
        s.spring = ramp(100, 125, d) * (1 - ramp(150, 175, d));
        s.autumn = ramp(255, 290, d) * (1 - ramp(310, 325, d));
        s.dry = s.bare * 0.8f;
    } else {
        s.spring = ramp(45, 70, d) * (1 - ramp(120, 150, d));
        s.autumn = 0.35f * ramp(290, 320, d) * (1 - ramp(340, 360, d));
    }
    if (climate.drySummer) s.dry = std::max(s.dry, ramp(150, 190, d) * (1 - ramp(290, 330, d)));
    return s;
}

Weather::Weather(std::uint64_t seed) : state_(seed * 0x9E3779B97F4A7C15ull + 7) {}

float Weather::unit() {
    state_ ^= state_ >> 12;
    state_ ^= state_ << 25;
    state_ ^= state_ >> 27;
    return static_cast<float>((state_ * 0x2545F4914F6CDD1Dull) >> 40) / 16777216.0f;
}

Weather::Kind Weather::pick(const Climate& climate, int dayOfYear, float hour) {
    const float wet = climate.wetness(dayOfYear);
    const float warm = ramp(12, 24, climate.temperature(dayOfYear, 15));
    const float cold = 1 - ramp(-2, 3, climate.temperature(dayOfYear, hour));
    const bool morning = hour > 4 && hour < 10;
    float w[KindCount];
    w[Clear] = (1 - wet) * 1.2f;
    w[Cloudy] = 0.25f;
    w[PartlyCloudy] = 0.35f * (1 - wet * 0.4f);
    w[Overcast] = 0.15f + wet * (0.25f + cold * 0.2f);
    w[Rain] = wet * (1 - cold);
    w[Storm] = wet * warm * 0.35f;
    w[Snow] = wet * cold * 1.1f;
    w[Fog] = (morning ? 0.25f : 0.06f) * (1 - warm);
    // A change, not the same weather again.
    w[kind_] *= 0.25f;
    float total = 0;
    for (const float v : w) total += v;
    float r = unit() * total;
    for (int k = 0; k < KindCount; ++k) {
        if (r < w[k]) return static_cast<Kind>(k);
        r -= w[k];
    }
    return Clear;
}

void Weather::reset(const RemasteredSettings& settings, const Climate& climate, int dayOfYear, float hour) {
    started_ = true;
    sky_ = {};
    water_ = 0;
    snowTime_ = unit() * 150;
    kind_ = Clear;
    if (settings.weather == RemasteredSettings::WeatherDynamic) kind_ = pick(climate, dayOfYear, hour);
    left_ = 0;
    update(0, settings, climate, dayOfYear, hour);
    // As it would be after a while of that weather.
    const Look& look = kLooks[kind_];
    sky_.clouds = look.clouds;
    sky_.mist = look.mist;
    sky_.wind = look.wind;
    const bool cold = sky_.temperature < 1;
    if (settings.weather == RemasteredSettings::WeatherDynamic && cold && sky_.season.bare > 0.5f)
        sky_.snowCover = unit() * 0.65f;
    if (settings.weather == RemasteredSettings::WeatherSnow)
        sky_.snowCover = 0.45f;
    // A map opens in the middle of its current weather, including precipitation
    // and the water it has left on the ground.
    if (kind_ == Rain || kind_ == Storm) water_ = 3;
    update(25, settings, climate, dayOfYear, hour);
    sky_.puddles = std::clamp((water_ - 1) / 2, 0.0f, 1.0f);
}

void Weather::update(float seconds, const RemasteredSettings& settings, const Climate& climate, int dayOfYear, float hour) {
    if (!started_) {
        reset(settings, climate, dayOfYear, hour);
        return;
    }
    sky_.temperature = climate.temperature(dayOfYear, hour);
    sky_.season = settings.seasons ? Season::of(dayOfYear, climate) : Season{};
    switch (settings.weather) {
    case RemasteredSettings::WeatherOff: kind_ = Clear; break;
    case RemasteredSettings::WeatherClear: kind_ = Clear; break;
    case RemasteredSettings::WeatherCloudy: kind_ = Cloudy; break;
    case RemasteredSettings::WeatherRain: kind_ = Rain; break;
    case RemasteredSettings::WeatherStorm: kind_ = Storm; break;
    case RemasteredSettings::WeatherSnow: kind_ = Snow; break;
    case RemasteredSettings::WeatherFog: kind_ = Fog; break;
    case RemasteredSettings::WeatherPartlyCloudy: kind_ = PartlyCloudy; break;
    case RemasteredSettings::WeatherOvercast: kind_ = Overcast; break;
    default:
        left_ -= seconds;
        if (left_ <= 0) {
            kind_ = pick(climate, dayOfYear, hour);
            // A few real minutes each, storms shorter.
            left_ = (kind_ == Storm ? 100 : 160) + unit() * 260;
        }
        break;
    }
    if (settings.weather == RemasteredSettings::WeatherOff) {
        sky_ = Sky{};
        sky_.season = settings.seasons ? Season::of(dayOfYear, climate) : Season{};
        sky_.temperature = climate.temperature(dayOfYear, hour);
        return;
    }
    Look look = kLooks[kind_];
    // What falls: snow in the cold, unless chosen.
    const bool snowing = kind_ == Snow || (settings.weather == RemasteredSettings::WeatherDynamic && kind_ != Clear && sky_.temperature < 1);
    float rain = snowing ? 0 : look.precipitation, snow = snowing ? look.precipitation : 0;
    snowTime_ += seconds;
    if (snowing && snow > 0) {
        // Snow showers range from sparse flurries to sustained heavy snowfall.
        const float pulse = 0.5f + 0.5f * std::sin(snowTime_ * 0.035f);
        // Chosen in the menu, it always properly snows.
        const float lull = kind_ == Snow ? 0.55f : 0.24f;
        snow = std::clamp(snow * (lull + 1.25f * pulse), 0.0f, 1.0f);
        look.mist *= 0.35f + 0.65f * snow;
    }
    if (snowing && kind_ == Storm) look.wind = 2.5f; // a blizzard, no lightning
    // Clouds come before the rain and leave after it.
    const float rate = 1.0f / 25;
    sky_.clouds = approach(sky_.clouds, look.clouds, rate, seconds);
    const float cover = ramp(0.6f, 0.9f, sky_.clouds);
    sky_.rain = approach(sky_.rain, rain * cover, rate * 1.4f, seconds);
    sky_.snow = approach(sky_.snow, snow * cover, rate * 1.4f, seconds);
    sky_.mist = approach(sky_.mist, look.mist, rate * 0.6f, seconds);
    sky_.wind = approach(sky_.wind, look.wind, rate, seconds);
    sky_.heavy = approach(sky_.heavy, kind_ == Storm && !snowing ? 1.0f : 0.0f, rate, seconds);
    // The ground: wet in a minute of rain, dry in a few without it.
    if (sky_.rain > 0.05f) sky_.wetness = std::min(1.0f, sky_.wetness + seconds * sky_.rain / 30);
    else sky_.wetness = std::max(0.0f, sky_.wetness - seconds * (0.2f + 0.8f * (1 - sky_.clouds)) / 150);
    // Standing water, after Pfahli's OpenCiM weather (weather.script,
    // updateGround), its game hours as 30 real seconds: filled by the square of
    // the rain (drizzle hardly adds any), more in heavy rain, drained by the
    // gutters. Puddles from 1 unit (about 50 s of steady rain), full at 3;
    // they last some minutes after the rain, longer than the film.
    constexpr float kHour = 30;
    water_ = std::clamp(water_ + seconds / kHour * (sky_.rain * sky_.rain * (0.8f + 2.2f * sky_.heavy) - (0.15f + 0.1f * water_)), 0.0f, 8.0f);
    const float wantPuddles = std::clamp((water_ - 1) / 2, 0.0f, 1.0f);
    sky_.puddles += std::clamp(wantPuddles - sky_.puddles, -0.1f * seconds, 0.1f * seconds);
    if (sky_.snow > 0.05f) sky_.snowCover = std::min(1.0f, sky_.snowCover + seconds * sky_.snow / 100);
    else if (sky_.temperature > 1 && settings.weather != RemasteredSettings::WeatherSnow) sky_.snowCover = std::max(0.0f, sky_.snowCover - seconds * std::max(0.1f, sky_.temperature) / 400);
    // Melting snow wets the ground.
    if (sky_.snowCover > 0 && sky_.temperature > 1) sky_.wetness = std::max(sky_.wetness, sky_.snowCover * 0.8f);

    // Lightning, after Pfahli's OpenCiM weather (weather.script, strike):
    // 10 to 60 real seconds apart; one soft pulse, up in 0.05 s and gone in
    // about half a second, brighter when nearer, never a white-out.
    flashAge_ += seconds;
    if (kind_ == Storm && !snowing && sky_.rain > 0.4f) {
        nextStrike_ -= seconds;
        if (nextStrike_ <= 0) {
            const float close = unit();
            flashPeak_ = 0.35f + 0.45f * close;
            flashAge_ = 0;
            strike_ = close;
            nextStrike_ = 10 + 50 * unit();
        }
    }
    const float a = flashAge_;
    sky_.flash = a < 0.05f ? flashPeak_ * a / 0.05f : a < 0.8f ? flashPeak_ * std::pow(0.5f, (a - 0.05f) / 0.12f) : 0.0f;
}

float Weather::takeStrike() { return std::exchange(strike_, -1.0f); }

float Weather::visibility() const {
    const float v = 1 - 0.35f * sky_.clouds * 0.5f - 0.45f * std::max(sky_.rain, sky_.snow * 1.3f) - 0.8f * sky_.mist;
    return std::clamp(v, 0.12f, 1.0f);
}

Lighting Weather::apply(Lighting light) const {
    const Sky& s = sky_;
    const float overcast = ramp(0.25f, 1.0f, s.clouds);
    // The sun goes behind the clouds; the light of the sky stays, greyer.
    // Under a covered sky no shadows are left; in the rain the light is the
    // sky's alone (OpenCiM's).
    const float sun = (1 - 0.95f * overcast) * (1 - 0.7f * std::max(s.rain, s.snow));
    const Vec3 grey{0.62f, 0.64f, 0.68f};
    const float level = (light.sunColor.x + light.sunColor.y + light.sunColor.z) / 3 * 0.35f + (light.ambient.x + light.ambient.y + light.ambient.z) / 3 * 0.6f;
    light.sunColor = light.sunColor * sun;
    light.ambient = light.ambient * (1 - 0.35f * overcast) + grey * (level * 0.45f * overcast);
    const float haze = std::clamp(0.75f * overcast + 0.9f * s.mist, 0.0f, 1.0f);
    const float bright = std::clamp((light.fogColor.x + light.fogColor.y + light.fogColor.z) / 3, 0.0f, 1.0f);
    const Vec3 cloudGrey = Vec3{0.58f, 0.60f, 0.63f} * (0.35f + 0.75f * bright) * (1 - 0.3f * std::max(s.rain, s.snow * 0.3f));
    light.fogColor = light.fogColor * (1 - haze) + cloudGrey * haze;
    if (s.snowCover > 0) light.ambient = light.ambient * (1 + 0.12f * s.snowCover); // the snow brightens everything
    // Dark storms light the lamps.
    light.darkness = std::max(light.darkness, ramp(0.75f, 1.0f, s.clouds) * 0.4f * std::max(s.rain, s.snow));
    if (s.flash > 0) {
        // As Pfahli's OpenCiM: the flash lifts the sun and the sky light.
        const Vec3 white{0.85f, 0.88f, 1.0f};
        light.sunColor = light.sunColor * (1 + 1.1f * s.flash);
        light.ambient = light.ambient * (1 + 1.6f * s.flash) + white * (0.25f * s.flash);
        light.fogColor = light.fogColor + white * (0.5f * s.flash);
    }
    return light;
}

} // namespace ocim
