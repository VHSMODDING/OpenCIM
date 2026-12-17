// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/GraphicsMenu.h"

#include <string_view>

namespace ocim::ui {
namespace {

// In the game's language, with the helpers the menu uses for its own controls.
constexpr std::string_view kControls = R"(
// Added by OpenCiM.
$lightModels = $settings.$lightModels : true;
$renderScale = $settings.$renderScale : 100;

$lightModelsText = "Simplified models in the distance";
$renderScaleText = "City resolution: ";
if (MAIN.$language == "fr") {
  $lightModelsText = "Modèles simplifiés au loin";
  $renderScaleText = "Résolution de la ville : ";
}
if (MAIN.$language == "de") {
  $lightModelsText = "Vereinfachte Modelle in der Ferne";
  $renderScaleText = "Auflösung der Stadt: ";
}
if (MAIN.$language == "es") {
  $lightModelsText = "Modelos simplificados a lo lejos";
  $renderScaleText = "Resolución de la ciudad: ";
}

$lightModelsButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 461, 16, 16, "", macro :: setLightModels(!$lightModels), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setLightModels($value) {
  $lightModels = $value;
  MAIN.$ui.selectChoiceButton($lightModels ? $lightModelsButton : null, $lightModelsButton);
}
with ($lightModelsItem = new_control($box.$content)) {
  .setRect(60, 460, $box.$content.width - 80, 18);
  MAIN.$ui.setTextFont(current);
  .textAlign = ALIGN_MIDDLE | ALIGN_LEFT;
  .text = $lightModelsText;
  .visible = true;
  .canActivate = false;
}
setLightModels($lightModels);

with ($renderScaleItem = new_control($box.$content)) {
  .setRect(int($box.$content.width*0.5) + 60, 450, 400, 18);
  MAIN.$ui.setTextFont(current);
  .textAlign = ALIGN_MIDDLE | ALIGN_LEFT;
  .text = $renderScaleText + $renderScale + " %";
  .visible = true;
  .canActivate = false;
}
$renderScaleSlider = MAIN.$ui.createSlider($box.$content, $renderScale * 1.0, 50.0, 100.0, int($box.$content.width*0.5) + 60, 470, 215, 27);
$renderScaleSlider.$action = setRenderScale;
function setRenderScale() {
  $renderScale = int($renderScaleSlider.$value / 5.0 + 0.5) * 5;
  $renderScaleItem.text = $renderScaleText + $renderScale + " %";
}

)";

constexpr std::string_view kSave = R"($settings.$lightModels = $lightModels;
  $settings.$renderScale = $renderScale;
  $settings.exportVariables("lightModels", "renderScale");
  )";

} // namespace

std::string extendGraphicsMenu(std::string script) {
    const std::size_t controls = script.find("with ($okButton"), save = script.find("$settings.exportVariables(");
    if (controls == std::string::npos || save == std::string::npos || save < controls) return script;
    script.insert(save, kSave);
    script.insert(controls, kControls);
    return script;
}

} // namespace ocim::ui
