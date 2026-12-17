// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace ocim::ui {

class UiEngine;

/// clock(time, date), mkdate(day, month, year), mktime(hours, minutes,
/// seconds), current_date(), current_time(). Dates are days as the game
/// counts them (game/Location.h), times milliseconds since midnight. A clock
/// moves at `speed` times real time unless paused, and tells onHour, onDay,
/// onMonth and onYear as it passes them.
void installClocks(UiEngine& engine);

/// The game's day number of a civil date.
long dayOfDate(int year, int month, int day);

} // namespace ocim::ui
