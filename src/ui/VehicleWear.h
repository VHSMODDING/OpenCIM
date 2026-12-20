// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>

namespace ocim::ui {

/// OpenCiM's realistic wear (Remastered option) in the game's scripts, as
/// they are read. player.script's month end asks the vehicle for its new
/// condition (Company::realisticWear) instead of the original's formula, and
/// linepanel.script (the game's or Line Statistics Plus's) tells each vehicle put on a line the maintenance level of
/// its kind, which the breakdowns use. Other scripts are returned unchanged;
/// so are these when an anchor is not found.
std::string extendWearScripts(std::string_view path, std::string script);

} // namespace ocim::ui
