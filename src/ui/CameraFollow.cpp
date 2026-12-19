// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/CameraFollow.h"

#include <string_view>

namespace ocim::ui {
namespace {

// In the game's language, at the top of ui.script so that setCameraPos can
// call stopFollowing. setCameraPos with $force is how the scripts jump the
// view somewhere (the small map, the panels' buttons): following stops then.
// The thread moves the view without $force, so it glides along.
constexpr std::string_view kFollow = R"gs(// Added by OpenCiM: the camera follows what the secondary view shows.
$followThread = null;
$followPos = vector();
function followTarget() {
  stopFollowing();
  $followThread = thread "gameUI" :: loop {
    if (MAIN.$secondaryView : false) {
      if (MAIN.$secondaryView.$secondaryCamera.target) {
        $followPos = MAIN.$secondaryView.$secondaryCamera.target.globalPos;
        setCameraPos(vector_x($followPos), vector_z($followPos));
      }
    }
    skip_frame;
  };
}
function stopFollowing() {
  if ($followThread) {
    delete $followThread;
    $followThread = null;
  }
}
// The right button turns the free camera when dragged: the view keeps
// following then, a right click without moving lets go.
$followDownX = 0.0;
$followDownY = 0.0;
event MAIN.$player.keyDown::["MouseRight"]() {
  $followDownX = $desktop.mouseX;
  $followDownY = $desktop.mouseY;
}
event MAIN.$player.keyUp::["MouseRight"]() {
  if (abs($desktop.mouseX - $followDownX) + abs($desktop.mouseY - $followDownY) < 6) stopFollowing();
}

)gs";

/// Puts `text` after the first `anchor` found from `from`; false when there
/// is none. The game's scripts end their lines with CR LF: the anchors hold
/// no line ends.
bool insertAfter(std::string& s, std::string_view anchor, std::string_view text, std::size_t from = 0) {
    const std::size_t at = s.find(anchor, from);
    if (at == std::string::npos) return false;
    s.insert(at + anchor.size(), text);
    return true;
}

// In the game's language, at the end of secondaryview.script: a right click
// on the city, without dragging, lets go of what the query tool picked (a
// vehicle, a walker, a building). The original keeps it until something else
// is picked. Dragging with the right button turns the free camera: that does
// not let go. Only with the query tool: the building tools keep their own use
// of the button.
constexpr std::string_view kDeselect = R"gs(

// Added by OpenCiM: the right button lets go of the target.
$deselectX = 0.0;
$deselectY = 0.0;
event $player.mouseDown::["MouseRight"]() {
  $deselectX = $desktop.mouseX;
  $deselectY = $desktop.mouseY;
}
event $player.mouseUp::["MouseRight"]() {
  if ($player.editMode == 1 && abs($desktop.mouseX - $deselectX) + abs($desktop.mouseY - $deselectY) < 6) {
    MAIN.$gameUI.stopFollowing();
    setCameraTarget(null);
  }
}
)gs";

} // namespace

std::string addCameraFollow(std::string script) {
    std::string s = script;
    // Moving the view by hand: keys, the edges of the screen, the middle
    // button; a jump of the view.
    if (!insertAfter(s, "function setCameraPos($x, $z, $force = false) {", "\n  if ($force) stopFollowing();") ||
        !insertAfter(s, "function scrollKey($key) {", "\n  stopFollowing();") ||
        !insertAfter(s, "function startPanning() {", "\n  stopFollowing();") ||
        !insertAfter(s, "function startScrolling() {", "\n  if (!($freeTurning : false)) stopFollowing(); // not an edge reached while turning"))
        return script;
    return std::string(kFollow) + s;
}

std::string extendSecondaryView(std::string script) {
    std::string s = script;
    const std::size_t click = s.find("event $secondaryViewport.mouseDown::[\"MouseLeft\"]() {");
    if (click == std::string::npos ||
        !insertAfter(s, "MAIN.$gameUI.setCameraPos(vector_x($secondaryCamera.target.globalPos), vector_z($secondaryCamera.target.globalPos), true);",
                     "\n    MAIN.$gameUI.followTarget(); // added by OpenCiM", click) ||
        !insertAfter(s, "function clickObject($object) {", "\n  MAIN.$gameUI.stopFollowing(); // added by OpenCiM"))
        return script;
    return s + std::string(kDeselect);
}

} // namespace ocim::ui
