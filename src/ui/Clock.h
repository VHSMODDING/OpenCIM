// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>

namespace ocim::ui {

class UiEngine;

/// clock(time, date), mkdate(day, month, year), mktime(hours, minutes,
/// seconds), current_date(), current_time(). Dates are days as the game
/// counts them (game/Location.h), times milliseconds since midnight. A clock
/// moves at `speed` times real time unless paused, and tells onHour, onDay,
/// onMonth and onYear as it passes them.
void installClocks(UiEngine& engine);

/// OpenCiM's realistic time in the game's scripts, as they are read:
/// player.script and annualreport.script keep their accounts on
/// onAccountsMonth and onAccountsYear (the calendar's months and years, or
/// the original's pace when the date runs slower, see Clock's timeScale);
/// minimap.script shows the weekday, the hour and the holiday when the grid
/// runs in realistic time. Other scripts are returned unchanged.
std::string extendTimeScripts(std::string_view path, std::string script);

/// The game's day number of a civil date.
long dayOfDate(int year, int month, int day);

} // namespace ocim::ui
