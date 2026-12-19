// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace ocim::ui {

/// The main camera follows what the secondary view shows (a vehicle, a
/// walker, a car, a stop, a building), whatever the query tool picked.
/// A click on the secondary view's picture centres the main view on it, as
/// in the original, and from then on the view goes along with it, also while
/// the camera is turned (right button dragged, keys) or zoomed. A right click
/// without dragging stops it, so does moving the view by hand (keys, edges,
/// middle button, small map) or picking something else.

/// Adds followTarget() and stopFollowing() to metro/scripts/ui.script, which
/// stop on a right click (not a drag) and when the view is moved by hand. Returned
/// unchanged when it is not the script expected.
std::string addCameraFollow(std::string script);

/// metro/ui/secondaryview/secondaryview.script: a click on the picture
/// follows, picking something else stops following, a right click on the
/// city (without dragging) lets go of what was picked. Returned unchanged when
/// it is not the script expected.
std::string extendSecondaryView(std::string script);

} // namespace ocim::ui
