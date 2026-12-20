// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/Location.h"

#include "core/Log.h"
#include "core/Text.h"
#include "game/ObjectCatalog.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace ocim {
namespace {

/// 0xAARRGGBB or 0xRRGGBB.
bool readColor(const std::string& text, Vec3& out) {
    if (!text.starts_with("0x")) return false;
    const unsigned long v = std::strtoul(text.c_str(), nullptr, 16);
    const auto channel = [&](int shift) { return static_cast<float>(v >> shift & 255) / 255; };
    out = {channel(16), channel(8), channel(0)};
    return true;
}

} // namespace

CivilDate dateOfDay(long day) {
    // Civil calendar from days since 1 March of year 0 (Howard Hinnant's method).
    const long z = day - 60;
    const long era = (z >= 0 ? z : z - 146096) / 146097;
    const long doe = z - era * 146097;
    const long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long mp = (5 * doy + 2) / 153;
    const int month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    return {static_cast<int>(yoe + era * 400 + (month <= 2 ? 1 : 0)), month, static_cast<int>(doy - (153 * mp + 2) / 5 + 1)};
}

int yearOfDay(long day) { return dateOfDay(day).year; }

int eraOfYear(int year) { return year < 1945 ? 1 : year < 1970 ? 2 : year < 1995 ? 3 : 4; }

unsigned vehicleEraMask(int year) {
    return (year <= 1947 ? 1u : 0u) | (year >= 1943 && year <= 1972 ? 2u : 0u) |
           (year >= 1968 && year <= 1997 ? 4u : 0u) | (year >= 1993 ? 8u : 0u);
}

Vec3 sunDirection(float hour, float latitudeDegrees) {
    const float angle = (hour - 12) / 12 * kPi, latitude = latitudeDegrees / 180 * kPi;
    // x is east and z is south.
    return {-std::sin(angle), std::cos(latitude) * std::cos(angle), std::sin(latitude) * std::cos(angle)};
}

float Location::darkness() const {
    const Vec3 c = sunColor * sunStrength;
    return std::clamp(1.6f - (c.x + c.y + c.z) / 3, 0.0f, 1.0f);
}

Location Location::load(const Vfs& vfs, std::string_view mapPath, const std::string& folder) {
    Location l;
    l.region = folder.substr(folder.find_last_of('/') + 1);
    try {
        const std::string s = stripComments(vfs.readText(folder + "/location.script"));
        int h = 0, m = 0;
        if (std::sscanf(scanAssignment(s, "MAIN.$sceneClock.time").c_str(), "mktime(%d,%d", &h, &m) == 2)
            l.sunHour = static_cast<float>(h) + static_cast<float>(m) / 60;
        readColor(scanAssignment(s, "MAIN.$sky.fogColor"), l.fogColor);
        readColor(scanAssignment(s, "MAIN.$sun.light.diffuse"), l.sunColor);
        readColor(scanAssignment(s, "MAIN.$sun.light.ambient"), l.ambient);
        if (const double v = std::strtod(scanAssignment(s, "MAIN.$sun.light.magnitude").c_str(), nullptr); v > 0)
            l.sunStrength = static_cast<float>(v);
        if (const std::string v = scanAssignment(s, "MAIN.$saturation"); !v.empty())
            l.saturation = std::clamp(static_cast<float>(std::strtod(v.c_str(), nullptr)), 0.0f, 4.0f);
        // MAIN.$sun.latitude = 23.0 / 180.0 * PI;
        if (const double v = std::strtod(scanAssignment(s, "MAIN.$sun.latitude").c_str(), nullptr); v > 0)
            l.latitude = static_cast<float>(v);
    } catch (const std::exception& e) {
        log::warning("location " + folder + ": " + e.what());
    }
    const std::string scenario = stripExtension(mapPath) + ".scenario";
    if (vfs.exists(scenario)) {
        const std::string date = scanAssignment(stripComments(vfs.readText(scenario)), "$currentDate");
        int a = 0, b = 0, year = 0;
        if (std::sscanf(date.c_str(), "mkdate(%d,%d,%d)", &a, &b, &year) == 3) l.year = year;
        else if (const long day = std::strtol(date.c_str(), nullptr, 10); day > 0) l.year = yearOfDay(day);
    }
    return l;
}

} // namespace ocim
