// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/FreeCamera.h"

#include <string_view>

namespace ocim::ui {
namespace {

// In the game's language. The original turns the camera by steps of 45
// degrees and ties its tilt to the zoom (0.6 + zoom * 0.0017). In the free
// camera the direction is any number of those steps and the tilt is its own.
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
    $cameraDir = $cameraDir - ($x - $freeMouseX) * 0.01;
    setCameraTilt(min(1.5, max(0.15, $cameraTilt + ($y - $freeMouseY) * 0.005)));
    setCameraPos($cameraX, $cameraZ);
    $freeMouseX = $x;
    $freeMouseY = $y;
  }
}
)gs";

constexpr std::string_view kMenu = R"gs(
// Added by OpenCiM.
$freeCamera = MAIN.$settings.$freeCamera : false;
$freeCameraText = "Free camera (right button)";
if (MAIN.$language == "fr") $freeCameraText = "Caméra libre (clic droit)";
if (MAIN.$language == "de") $freeCameraText = "Freie Kamera (rechte Taste)";
if (MAIN.$language == "es") $freeCameraText = "Cámara libre (botón derecho)";

$freeCameraButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, $itemsArea.top - 28, 16, 16, "", macro :: setFreeCamera(!$freeCamera), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setFreeCamera($value) {
  $freeCamera = $value;
  MAIN.$ui.selectChoiceButton($freeCamera ? $freeCameraButton : null, $freeCameraButton);
}
with ($freeCameraItem = new_control($box.$content)) {
  .setRect(60, $itemsArea.top - 29, int($itemsArea.$content.width / 3) - 20, 18);
  MAIN.$ui.setTextFont(current);
  .textAlign = ALIGN_MIDDLE | ALIGN_LEFT;
  .text = $freeCameraText;
  .visible = true;
  .canActivate = false;
}
setFreeCamera($freeCamera);

)gs";

constexpr std::string_view kSave = R"gs(MAIN.$settings.$freeCamera = $freeCamera;
  MAIN.$settings.exportVariables("freeCamera");
  if (MAIN.$gameUI : false) MAIN.$gameUI.setFreeCamera($freeCamera);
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
    if (!replaceAll(s, "$cameraDir = $value & 0x7;", "$cameraDir = $freeCamera ? $value : $value & 0x7;") ||
        !replaceAll(s, "quat(0.6 + $cameraZoom * 0.0017, vector(1.0, 0.0, 0.0))", "quat(cameraPitch(), vector(1.0, 0.0, 0.0))"))
        return script;
    s.insert(state + 15, kState);
    s += kControls;
    return s;
}

std::string extendControlsMenu(std::string script) {
    const std::size_t controls = script.find("with ($okButton"), save = script.find("$keys.exportVariables(");
    if (controls == std::string::npos || save == std::string::npos || save < controls) return script;
    script.insert(save, kSave);
    script.insert(controls, kMenu);
    return script;
}

} // namespace ocim::ui
