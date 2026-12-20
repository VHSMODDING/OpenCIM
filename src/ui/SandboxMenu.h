// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace ocim::ui {

/// Adds a start month beside the start year of the game's sandbox menu:
/// `script` is metro/ui/menus/sandbox.script as read from the game. Returned
/// unchanged when it is not the script expected.
std::string extendSandboxMenu(std::string script);

} // namespace ocim::ui
