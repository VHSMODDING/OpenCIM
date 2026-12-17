// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace ocim::ui {

/// Adds OpenCiM's settings (simplified models, resolution of the city) to the
/// game's own graphics menu: `script` is metro/ui/menus/graphics.script as read
/// from the game. Returned unchanged when it is not the script expected.
std::string extendGraphicsMenu(std::string script);

} // namespace ocim::ui
