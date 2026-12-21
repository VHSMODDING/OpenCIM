// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/FreeCamera.h"

#include <string_view>

namespace ocim::ui {
namespace {

// In the game's language. The original turns the camera by steps of 45
// degrees and ties its tilt to the zoom (0.6 + zoom * 0.0017). In the free
// camera the direction is any number of those steps and the tilt is its own.
// Dragging to the right turns the view to the right.
constexpr std::string_view kState = R"gs(
// Added by OpenCiM: the free camera.
$freeCamera = MAIN.$settings.$freeCamera : false;
$freeTurning = false;
$freeMouseX = 0.0;
$freeMouseY = 0.0;
function cameraPitch() {
  if ($freeCamera) return $cameraTilt;
  return 0.6 + $cameraZoom * 0.0017;
}
)gs";

constexpr std::string_view kControls = R"gs(

// Added by OpenCiM: the free camera.
function setFreeCamera($value) {
  $freeTurning = false;
  if ($value && !$freeCamera) $cameraTilt = 0.6 + $cameraZoom * 0.0017;
  $freeCamera = $value;
  if ($freeCamera) {
    setCameraTilt($cameraTilt);
    setCameraPos($cameraX, $cameraZ);
  } else {
    setCameraDirection(int($cameraDir + 800.5));
  }
}

event MAIN.$player.keyDown::["MouseRight"]() {
  if ($freeCamera) {
    $freeTurning = true;
    $freeMouseX = $desktop.mouseX;
    $freeMouseY = $desktop.mouseY;
  }
}

event MAIN.$player.keyUp::["MouseRight"]() {
  $freeTurning = false;
}

event MAIN.$player.onMouseMove::($x, $y) {
  if ($freeTurning) {
    stopScrolling(); // the mouse may reach an edge while turning
    $cameraDir = $cameraDir + ($x - $freeMouseX) * 0.01;
    setCameraTilt(min(1.5, max(0.15, $cameraTilt + ($y - $freeMouseY) * 0.005)));
    setCameraPos($cameraX, $cameraZ);
    $freeMouseX = $x;
    $freeMouseY = $y;
  }
}
)gs";

/// Replaces every `from` with `to`; false when there is none.
bool replaceAll(std::string& s, std::string_view from, std::string_view to) {
    bool found = false;
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) {
        s.replace(at, from.size(), to);
        found = true;
    }
    return found;
}

} // namespace

std::string extendGameUi(std::string script) {
    std::string s = script;
    const std::size_t state = s.find("$cameraZ = 0.0;");
    const std::size_t tilt = s.find("function setCameraTilt(");
    const std::size_t shot = tilt == std::string::npos ? tilt : s.find("if ($screenShotMode) {", tilt);
    if (state == std::string::npos || shot == std::string::npos) return script;
    // The tilt is free for screenshots in the original; for the free camera too.
    s.replace(shot, 22, "if ($screenShotMode || $freeCamera) {");
    // Looking towards the horizon needs the view to reach far.
    if (!replaceAll(s, "if ($force) $camera.reset();", "if ($freeCamera) $camera.maxDistance = 6000.0;\n  if ($force) $camera.reset();") ||
        !replaceAll(s, "$cameraDir = $value & 0x7;", "$cameraDir = $freeCamera ? $value : $value & 0x7;") ||
        !replaceAll(s, "quat(0.6 + $cameraZoom * 0.0017, vector(1.0, 0.0, 0.0))", "quat(cameraPitch(), vector(1.0, 0.0, 0.0))"))
        return script;
    // The original altitude correction raises the target below 75 m. For
    // close views, use the terrain at the target and the camera's ground
    // projection instead, so the camera can approach the street.
    replaceAll(s, "$y = max(0.0, $y - ($cameraZoom - 75.0) * 0.3);", R"gs($y = max(0.0, $y - ($cameraZoom - 75.0) * 0.3);
  if ($cameraZoom < 75.0) {
    $groundOffset = $cameraZoom * cos(cameraPitch());
    $y = max(MAIN.$grid.getAreaY($cameraX, $cameraZ, 0.0, 1.0), MAIN.$grid.getAreaY($cameraX - sin($angle) * $groundOffset, $cameraZ + cos($angle) * $groundOffset, 0.0, 1.0));
  })gs");
    replaceAll(s, "\n  $camera.minDistance = 23.0 / 425.0 * ($cameraZoom - 75.0) + 25.0;", "\n  $camera.minDistance = 23.0 / 425.0 * ($cameraZoom - 75.0) + 25.0;\n  if ($cameraZoom < 75.0) $camera.minDistance = $cameraZoom * 0.1;");
    s.insert(state + 15, kState);
    s += kControls;
    return s;
}

std::string extendCameraControls(std::string script) {
    replaceAll(script, "max(75.0, MAIN.$gameUI.$cameraZoom / 1.2)", "max(12.0, MAIN.$gameUI.$cameraZoom / 1.2)");
    return script;
}

} // namespace ocim::ui
