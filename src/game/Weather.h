// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/Lighting.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace ocim {

/// OpenCiM's own additions, chosen in the "Remastered" menu and kept with the
/// game's settings in userdata/settings.script. The original game has none of
/// them: with the defaults the picture is the original's.
struct RemasteredSettings {
    enum Weather { WeatherOff, WeatherDynamic, WeatherClear, WeatherCloudy, WeatherRain, WeatherStorm, WeatherSnow, WeatherFog, WeatherPartlyCloudy, WeatherOvercast, WeatherCount };
    bool freeCamera = false; ///< turn and tilt the camera freely (right button)
    bool dayNight = false;   ///< the light follows a clock of its own
    int dayMinutes = 24;     ///< real minutes for a whole day and night, 6 to 60
    bool seasons = false;    ///< trees and ground follow the game's date
    int weather = WeatherOff;
    // Of the game rather than the picture; applied to the next city loaded.
    bool realisticCapacity = false; ///< vehicles hold as many as real ones (VehicleCapacity.h)
    bool allDoors = false;          ///< people get on and off through every door at once
    bool servicesTraffic = false;   ///< emergency vehicles respond to occasional calls
    bool realisticCity = false;     ///< real numbers of inhabitants, jobs, cars and walkers (RealisticCity.h)
    /// Upkeep repairs part of the vehicles' wear and breakdowns stay bounded
    /// (Company::realisticWear, Transit::realisticBreakdownChance).
    bool realisticWear = false;
    bool realisticEconomy = false; ///< close current accounts and scale fleet costs and city traffic
    /// Sandbox games: the calendar turns with the day and night cycle, a day
    /// lasting 24 real minutes, and the citizens follow hours, weekdays and
    /// holidays (Calendar.h). Scenarios keep the original's time.
    bool realisticTime = false;
    bool lockYear = false; ///< repeat the current year in sandbox games
    bool lineStatisticsPlus = false; ///< optional replacement line panel, next city
    bool buildMod = true; ///< CiMx construction tools in games, next city

    /// One real second per simulated minute in realistic time. Keep the
    /// custom visual cycle duration for when the option is switched off.
    int effectiveDayMinutes() const { return realisticTime ? 24 : dayMinutes; }

    /// Reads `$freeCamera`, `$dayNight`, `$dayMinutes`, `$seasons`,
    /// `$weather`, `$realisticCapacity` and `$allDoors` where they are found,
    /// limited to valid values.
    void read(std::string_view script);
    /// Anything that needs the sky drawn rather than the plain fog colour.
    bool changesSky() const { return freeCamera || dayNight || seasons || weather != WeatherOff; }
    bool operator==(const RemasteredSettings&) const = default;
};

/// The real climate of a location's region: monthly mean temperatures of
/// January and July and the share of days with rain or snow (rounded
/// climate normals of the city each region stands for).
struct Climate {
    float january = 0.6f, july = 19.0f; ///< degrees C
    float wetDays = 0.45f;
    bool drySummer = false; ///< Mediterranean: the rain falls in winter
    bool wetSummer = false; ///< monsoon: the rain is more frequent in summer
    /// Leaves fall in autumn where winters are cold enough.
    bool bareWinter() const { return january < 6; }

    /// By the folder of the location (location-data or locations), such as
    /// "finland" or "newyork". Unknown regions get Berlin's.
    static Climate of(std::string_view region);
    /// Degrees C on a day of the year (0 is 1 January) at an hour.
    float temperature(int dayOfYear, float hour) const;
    /// Share of wet days at that time of the year.
    float wetness(int dayOfYear) const;
};

/// How far the year has turned the trees and the grass, 0 to 1 each.
struct Season {
    float spring = 0; ///< fresh leaves
    float autumn = 0; ///< leaves turning yellow and red
    float bare = 0;   ///< leaves fallen
    float dry = 0;    ///< grass of a dry summer or of winter
    static Season of(int dayOfYear, const Climate& climate);
};

/// The sky and what falls from it at one moment.
struct Sky {
    float clouds = 0;   ///< cover, 0 to 1
    float rain = 0;     ///< falling, 0 to 1
    float snow = 0;     ///< falling, 0 to 1
    float mist = 0;     ///< 0 to 1
    float wind = 1;     ///< 1: the breeze that sways the original's trees
    float wetness = 0;  ///< of the ground, 0 to 1: the water film that darkens it
    float puddles = 0;  ///< standing water in puddles, 0 to 1 (the gutters' last)
    float heavy = 0;    ///< share of heavy rain (a storm), 0 to 1
    float snowCover = 0;
    float flash = 0;    ///< lightning, 0 to 1
    float temperature = 15;
    Season season;
};

/// Weather that changes by itself, or stays as chosen. Lasts in real time,
/// while the seasons follow the game's date.
class Weather {
public:
    enum Kind { Clear, Cloudy, Rain, Storm, Snow, Fog, PartlyCloudy, Overcast, KindCount };

    explicit Weather(std::uint64_t seed = 1);
    /// Forgets the past: a new city starts with the weather of its season.
    void reset(const RemasteredSettings& settings, const Climate& climate, int dayOfYear, float hour);
    /// `seconds` of real time pass.
    void update(float seconds, const RemasteredSettings& settings, const Climate& climate, int dayOfYear, float hour);
    const Sky& sky() const { return sky_; }
    Kind kind() const { return kind_; }
    /// The light under these clouds, in this mist, with this lightning.
    Lighting apply(Lighting light) const;
    /// How far one sees, as a share of the clear day's distance.
    float visibility() const;
    /// A lightning struck since the last call: how near, 0 far to 1 overhead,
    /// or a negative value. Its thunder follows (Soundscape::thunder).
    float takeStrike();

private:
    Kind pick(const Climate& climate, int dayOfYear, float hour);
    float unit();

    std::uint64_t state_;
    Kind kind_ = Clear;
    float left_ = 0;      ///< seconds before the next change
    float snowTime_ = 0;
    float nextStrike_ = 0;
    float flashAge_ = 10;
    float flashPeak_ = 0;
    float strike_ = -1;   ///< closeness of a strike not yet taken
    float water_ = 0;     ///< standing water, about millimetres, 0 to 8
    bool started_ = false;
    Sky sky_;
};

} // namespace ocim
