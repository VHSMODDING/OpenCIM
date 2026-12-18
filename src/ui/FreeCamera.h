// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace ocim::ui {

/// Adds OpenCiM's free camera to metro/scripts/ui.script: with the setting
/// `freeCamera`, the right mouse button held turns the view to any angle and
/// tilts it, and the arrows up and down tilt it too. Without it the camera is
/// the original's, in eight directions with a tilt that follows the zoom.
/// Returned unchanged when it is not the script expected.
std::string extendGameUi(std::string script);

/// Adds the free camera's box to the game's controls menu,
/// metro/ui/menus/controls.script. Returned unchanged when it is not the
/// script expected.
std::string extendControlsMenu(std::string script);

} // namespace ocim::ui
