// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "vfs/Vfs.h"

#include <string>
#include <string_view>

namespace ocim {

/// Light and date of a map, as set by its location and scenario scripts. The
/// defaults are those of the game's engine.script.
struct Location {
    /// The original light never moves: each location has one fixed hour. New
    /// York is the only one set at night.
    float sunHour = 8.5f;
    float latitude = 45.0f; ///< degrees; the original default is unknown
    Vec3 fogColor{0.800f, 0.784f, 0.733f};
    Vec3 sunColor{1.0f, 0.941f, 0.816f};
    Vec3 ambient{0.125f, 0.125f, 0.188f};
    float sunStrength = 2.5f;
    /// MAIN.$saturation of the location script, used by the bloom effect's
    /// final pass: 0.5 St Petersburg, 0.6 Germany, 0.8 Finland, Tokyo and
    /// New York, 1.0 the others.
    float saturation = 1.0f;
    int year = 1920; ///< when the map starts
    std::string region; ///< folder of its location, such as "finland"

    static Location load(const Vfs& vfs, std::string_view mapPath, const std::string& locationFolder);

    /// 0 in full daylight, 1 when lamps and windows are lit.
    float darkness() const;
};

/// Year of a date counted in days, as the game stores it. Day 719528 is
/// 1 January 1970.
int yearOfDay(long day);
struct CivilDate { int year = 0, month = 0, day = 0; }; ///< month and day from 1
CivilDate dateOfDay(long day);

/// Unit vector towards the sun at an equinox. It points below the horizon at
/// night. The formula is the astronomical one, not taken from the game.
Vec3 sunDirection(float hour, float latitudeDegrees);

/// Era 1 to 4 of a year, with the limits that the game uses for its music.
int eraOfYear(int year);
/// The original game's updateERA permits neighbouring vehicle eras to overlap.
unsigned vehicleEraMask(int year);

} // namespace ocim
