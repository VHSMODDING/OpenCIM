// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace ocim {

/// What kind of day a date is in the country of a city: the week, public
/// holidays, school holidays and the weeks before Christmas, as they were in
/// that year. OpenCiM's own (the original has no weekday rules); used by the
/// realistic time option of sandbox games. The holidays are the official
/// ones of the country each location stands for, with the years they were
/// kept (docs/formats/grid.md, "Realistic time").
struct DayInfo {
    enum class Kind : std::uint8_t { Workday, Saturday, Sunday, Holiday };
    Kind kind = Kind::Workday;
    int weekday = 0;               ///< 0 Monday ... 6 Sunday
    bool saturdayWork = false;     ///< Saturday still a working day (before the five-day week)
    bool shopsOpen = true;         ///< shops open at all that day
    float shopsClose = 19;         ///< hour the shops close
    bool school = true;            ///< pupils and students have lessons
    float shopping = 1;            ///< more shopping before Christmas (or the New Year)
    float leisure = 1;             ///< more going out (eves, holidays)
    std::string_view holiday;      ///< key of a public holiday or a notable day, or empty

    bool dayOff() const { return kind == Kind::Sunday || kind == Kind::Holiday || (kind == Kind::Saturday && !saturdayWork); }
};

/// The day `gameDay` (days as the game counts them, 719528 is 1 January 1970)
/// in the region of a location (its folder: "finland", "france", "newyork"...).
DayInfo dayInfo(long gameDay, std::string_view region);
/// The holiday's name in a language of the game ("fr", "de", "es", else English).
std::string holidayName(std::string_view key, std::string_view language);
/// Day of the year of Easter Sunday (Gregorian), as month and day.
void easter(int year, int& month, int& day);

} // namespace ocim
