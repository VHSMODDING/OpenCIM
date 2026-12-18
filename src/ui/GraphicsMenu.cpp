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
$agentDistance = $settings.$agentDistance : 100;

$lightModelsText = "Simplified models in the distance";
$renderScaleText = "City resolution: ";
$agentDistanceText = "Vehicles and people up to: ";
if (MAIN.$language == "fr") {
  $lightModelsText = "Modèles simplifiés au loin";
  $renderScaleText = "Résolution de la ville : ";
  $agentDistanceText = "Véhicules et piétons jusqu'à : ";
}
if (MAIN.$language == "de") {
  $lightModelsText = "Vereinfachte Modelle in der Ferne";
  $renderScaleText = "Auflösung der Stadt: ";
  $agentDistanceText = "Fahrzeuge und Fußgänger bis: ";
}
if (MAIN.$language == "es") {
  $lightModelsText = "Modelos simplificados a lo lejos";
  $renderScaleText = "Resolución de la ciudad: ";
  $agentDistanceText = "Vehículos y peatones hasta: ";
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

// In the middle column, beside the shadows: 100 % is the original's distance.
with ($agentDistanceItem = new_control($box.$content)) {
  .setRect(316, 280, 230, 18);
  MAIN.$ui.setTextFont(current);
  .textAlign = ALIGN_MIDDLE | ALIGN_LEFT;
  .text = $agentDistanceText + $agentDistance + " %";
  .visible = true;
  .canActivate = false;
}
$agentDistanceSlider = MAIN.$ui.createSlider($box.$content, $agentDistance * 1.0, 100.0, 400.0, 316, 300, 215, 27);
$agentDistanceSlider.$action = setAgentDistance;
function setAgentDistance() {
  $agentDistance = int($agentDistanceSlider.$value / 25.0 + 0.5) * 25;
  $agentDistanceItem.text = $agentDistanceText + $agentDistance + " %";
}

)";

constexpr std::string_view kSave = R"($settings.$lightModels = $lightModels;
  $settings.$renderScale = $renderScale;
  $settings.$agentDistance = $agentDistance;
  $settings.exportVariables("lightModels", "renderScale", "agentDistance");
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
