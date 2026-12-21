// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace ocim::ui {

/// Adds OpenCiM's free camera to metro/scripts/ui.script: with the setting
/// `freeCamera`, the right mouse button held turns the view to any angle and
/// tilts it, and the arrows up and down tilt it too. Without it the camera is
/// the original's, in eight directions with a tilt that follows the zoom. The
/// setting is in the Remastered menu (ui/Remastered.h).
/// Returned unchanged when it is not the script expected.
std::string extendGameUi(std::string script);
/// Allows the regular keyboard and wheel controls to approach street level.
std::string extendCameraControls(std::string script);

} // namespace ocim::ui
