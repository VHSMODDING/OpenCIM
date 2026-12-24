// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/GraphicsMenu.h"

#include <string_view>

namespace ocim::ui {
namespace {

// In the game's language, with the helpers the menu uses for its own controls.
constexpr std::string_view kControls = R"script(
// Added by OpenCiM.
$lightModels = $settings.$lightModels : true;
$renderScale = $settings.$renderScale : 100;
$adaptiveResolution = $settings.$adaptiveResolution : true;
$agentDistance = $settings.$agentDistance : 100;
$waterReflections = $settings.$waterReflections : false;

$lightModelsText = "Simplified models in the distance";
$renderScaleText = "Maximum city resolution: ";
$adaptiveResolutionText = "Adaptive resolution (60 FPS)";
$agentDistanceText = "Vehicles and people up to: ";
$waterReflectionsText = "City mirrored in the water";
if (MAIN.$language == "fr") {
  $lightModelsText = "Modèles simplifiés au loin";
  $renderScaleText = "Résolution maximale de la ville : ";
  $adaptiveResolutionText = "Résolution adaptative (60 FPS)";
  $agentDistanceText = "Véhicules et piétons jusqu'à : ";
  $waterReflectionsText = "Reflets de la ville dans l'eau";
}
if (MAIN.$language == "de") {
  $lightModelsText = "Vereinfachte Modelle in der Ferne";
  $renderScaleText = "Maximale Auflösung der Stadt: ";
  $adaptiveResolutionText = "Adaptive Auflösung (60 FPS)";
  $agentDistanceText = "Fahrzeuge und Fußgänger bis: ";
  $waterReflectionsText = "Stadt im Wasser gespiegelt";
}
if (MAIN.$language == "es") {
  $lightModelsText = "Modelos simplificados a lo lejos";
  $renderScaleText = "Resolución máxima de la ciudad: ";
  $adaptiveResolutionText = "Resolución adaptativa (60 FPS)";
  $agentDistanceText = "Vehículos y peatones hasta: ";
  $waterReflectionsText = "Ciudad reflejada en el agua";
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

$adaptiveResolutionButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 491, 16, 16, "", macro :: setAdaptiveResolution(!$adaptiveResolution), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setAdaptiveResolution($value) {
  $adaptiveResolution = $value;
  MAIN.$ui.selectChoiceButton($adaptiveResolution ? $adaptiveResolutionButton : null, $adaptiveResolutionButton);
}
with (new_control($box.$content)) {
  .setRect(60, 490, 400, 18);
  MAIN.$ui.setTextFont(current);
  .textAlign = ALIGN_MIDDLE | ALIGN_LEFT;
  .text = $adaptiveResolutionText;
  .visible = true;
  .canActivate = false;
}
setAdaptiveResolution($adaptiveResolution);

$waterReflectionsButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 521, 16, 16, "", macro :: setWaterReflections(!$waterReflections), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setWaterReflections($value) {
  $waterReflections = $value;
  MAIN.$ui.selectChoiceButton($waterReflections ? $waterReflectionsButton : null, $waterReflectionsButton);
}
with (new_control($box.$content)) {
  .setRect(60, 520, 400, 18);
  MAIN.$ui.setTextFont(current);
  .textAlign = ALIGN_MIDDLE | ALIGN_LEFT;
  .text = $waterReflectionsText;
  .visible = true;
  .canActivate = false;
}
setWaterReflections($waterReflections);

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

)script";

// CityRenderer, TextureCache and the SDL window consume the saved settings live.
constexpr std::string_view kSave = R"($requireRestart = false;
  $settings.$lightModels = $lightModels;
  $settings.$renderScale = $renderScale;
  $settings.$adaptiveResolution = $adaptiveResolution;
  $settings.$agentDistance = $agentDistance;
  $settings.$waterReflections = $waterReflections;
  $settings.exportVariables("lightModels", "renderScale", "agentDistance", "adaptiveResolution", "waterReflections");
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
