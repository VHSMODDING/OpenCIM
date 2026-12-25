// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Remastered.h"

#include "script/StateMachine.h"

#include <string_view>

namespace ocim::ui {

std::string extendWaterEditor(std::string script) {
    script += R"gs(
// OpenCiM water profiles. Uses the same HUD and buttons as the native tools.
$waterNames = ["Add / remove", "River", "Lake", "Sea"];
$waterHelp = "Choose a type, then click a connected body of water.";
if (MAIN.$language == "fr") {
  $waterNames = ["Ajouter / retirer", "Rivière", "Lac", "Mer"];
  $waterHelp = "Choisir un type, puis cliquer sur un plan d'eau.";
}
if (MAIN.$language == "de") {
  $waterNames = ["Hinzufügen / entfernen", "Fluss", "See", "Meer"];
  $waterHelp = "Typ wählen, dann auf ein zusammenhängendes Gewässer klicken.";
}
if (MAIN.$language == "es") {
  $waterNames = ["Añadir / quitar", "Río", "Lago", "Mar"];
  $waterHelp = "Elige un tipo y pulsa sobre una masa de agua.";
}
$waterPanel = MAIN.$ui.createHudElement(0, 100, 200, 190, 4);
$waterPanel.visible = false;
$waterButtons = [];
$waterIndex = 0;
foreach ($waterNames) {
  $waterButtons[] = MAIN.$ui.createChoiceButton($waterPanel.$content, $waterPanel, 5, 5 + $waterIndex * 32, 180, 28, current, macro($waterIndex) :: selectWaterProfile($0));
  $waterIndex++;
}
function selectWaterProfile($index) {
  MAIN.$player.waterProfile = $index;
  MAIN.$ui.selectChoiceButton($waterButtons[$index], $waterPanel);
}
with (new_control($waterPanel.$content)) {
  .setRect(8, 138, 175, 40);
  MAIN.$ui.setTextFont(current);
  .text = $waterHelp;
  .visible = true;
  .canActivate = false;
}
selectWaterProfile(0);
event MAIN.$player.onModeChange::($old) {
  $waterPanel.visible = MAIN.$player.editMode == GRIDMODE_TOGGLE_WATER;
}
event this.onDestroy::() { delete $waterPanel; }
)gs";
    return script;
}

namespace {

// In the game's language, laid out as its audio menu (audio.script).
constexpr std::string_view kMenu = R"gs($desktop = MAIN.$desktop;
$strings = MAIN.$strings;
$settings = MAIN.$settings;
$menu = MAIN.$main.$menu;

$freeCamera = $settings.$freeCamera : false;
$dayNight = $settings.$dayNight : false;
$dayMinutes = $settings.$dayMinutes : 24;
$seasons = $settings.$seasons : false;
$weather = $settings.$weather : 0;
$realisticCapacity = $settings.$realisticCapacity : false;
$allDoors = $settings.$allDoors : false;
$servicesTraffic = $settings.$servicesTraffic : false;
$realisticCity = $settings.$realisticCity : false;
$realisticWear = $settings.$realisticWear : false;
$realisticEconomy = $settings.$realisticEconomy : false;
$realisticTime = $settings.$realisticTime : false;
$lockYear = $settings.$lockYear : false;
$buildMod = $settings.$buildMod : true;
$lineStatisticsPlus = $settings.$lineStatisticsPlus : false;
$language = MAIN.$language;

$requireRestart = false;

$languageText = "Language";
$freeCameraText = "Free camera (right button turns and tilts the view)";
$dayNightText = "Day and night";
$dayMinutesText = "Length of a day: ";
$fixedDayText = "24 min (realistic time)";
$seasonsText = "Seasons (trees, grass and snow follow the date)";
$weatherText = "Weather";
$weatherNames = ["Off (as the original)", "Changing", "Clear", "Cloudy", "Rain", "Storm", "Snow", "Fog", "Partly cloudy", "Overcast"];
$titleText = "GENERAL";
$interfaceText = "Interface";
$worldText = "World";
$simulationText = "Simulation";
$noteText = "OpenCiM's own options: the original game has none of them.";
$gameText = "From the next city loaded.";
$realisticCapacityText = "Realistic vehicle capacities";
$allDoorsText = "Passengers get on and off through every door";
$servicesTrafficText = "Services Traffic (emergency responses)";
$realisticCityText = "Realistic city (inhabitants, jobs, cars and walkers)";
$realisticWearText = "Realistic wear (upkeep repairs, fewer breakdowns)";
$realisticEconomyText = "Realistic economy (fleet costs and traffic)";
$realisticTimeText = "Realistic time (sandbox: hours, weekdays, holidays)";
$lockYearText = "Lock the year (sandbox, applies immediately)";
$buildModText = "Build Mod (from the next city loaded)";
$lineStatisticsPlusText = "Line Statistics Plus (from the next city loaded)";
if (MAIN.$language == "fr") {
  $languageText = "Langue";
  $freeCameraText = "Caméra libre (le clic droit tourne et incline la vue)";
  $dayNightText = "Cycle jour et nuit";
  $dayMinutesText = "Durée d'une journée : ";
  $fixedDayText = "24 min (temps réaliste)";
  $seasonsText = "Saisons (arbres, herbe et neige suivent la date)";
  $weatherText = "Météo";
  $weatherNames = ["Désactivée (comme l'original)", "Changeante", "Beau temps", "Nuageux", "Pluie", "Orage", "Neige", "Brouillard", "Éclaircies", "Ciel couvert"];
  $titleText = "GÉNÉRAL";
  $interfaceText = "Interface";
  $worldText = "Monde";
  $simulationText = "Simulation";
  $noteText = "Options propres à OpenCiM : le jeu d'origine n'en a aucune.";
  $gameText = "À partir de la prochaine ville chargée.";
  $realisticCapacityText = "Capacités réalistes des véhicules";
  $allDoorsText = "Montée et descente par toutes les portes";
  $servicesTrafficText = "Circulation des secours (interventions)";
  $realisticCityText = "Ville réaliste (habitants, emplois, voitures et piétons)";
  $realisticWearText = "Usure réaliste (l'entretien répare, moins de pannes)";
  $realisticEconomyText = "Économie réaliste (charges et circulation)";
  $realisticTimeText = "Temps réaliste (bac à sable : heures, semaine, jours fériés)";
  $lockYearText = "Bloquer l'année (bac à sable, effet immédiat)";
  $buildModText = "Build Mod (à partir de la prochaine ville chargée)";
  $lineStatisticsPlusText = "Line Statistics Plus (prochaine ville chargée)";
}
if (MAIN.$language == "de") {
  $languageText = "Sprache";
  $freeCameraText = "Freie Kamera (rechte Taste dreht und neigt die Ansicht)";
  $dayNightText = "Tag und Nacht";
  $dayMinutesText = "Dauer eines Tages: ";
  $fixedDayText = "24 min (realistische Zeit)";
  $seasonsText = "Jahreszeiten (Bäume, Gras und Schnee folgen dem Datum)";
  $weatherText = "Wetter";
  $weatherNames = ["Aus (wie das Original)", "Wechselnd", "Klar", "Bewölkt", "Regen", "Gewitter", "Schnee", "Nebel", "Heiter bis wolkig", "Bedeckt"];
  $titleText = "ALLGEMEIN";
  $interfaceText = "Oberfläche";
  $worldText = "Welt";
  $simulationText = "Simulation";
  $noteText = "Eigene Optionen von OpenCiM: das Originalspiel hat keine davon.";
  $gameText = "Ab der nächsten geladenen Stadt.";
  $realisticCapacityText = "Realistische Fahrzeugkapazitäten";
  $allDoorsText = "Ein- und Aussteigen durch alle Türen";
  $servicesTrafficText = "Einsatzfahrzeuge (Notfalleinsätze)";
  $realisticCityText = "Realistische Stadt (Einwohner, Arbeitsplätze, Autos, Fußgänger)";
  $realisticWearText = "Realistischer Verschleiß (Wartung repariert, weniger Pannen)";
  $realisticEconomyText = "Realistische Wirtschaft (Kosten und Verkehr)";
  $realisticTimeText = "Realistische Zeit (Sandkasten: Stunden, Woche, Feiertage)";
  $lockYearText = "Jahr sperren (Sandkasten, sofort wirksam)";
  $buildModText = "Build Mod (ab der nächsten geladenen Stadt)";
  $lineStatisticsPlusText = "Line Statistics Plus (ab der nächsten Stadt)";
}
if (MAIN.$language == "es") {
  $languageText = "Idioma";
  $freeCameraText = "Cámara libre (el botón derecho gira e inclina la vista)";
  $dayNightText = "Ciclo de día y noche";
  $dayMinutesText = "Duración de un día: ";
  $fixedDayText = "24 min (tiempo realista)";
  $seasonsText = "Estaciones (árboles, hierba y nieve siguen la fecha)";
  $weatherText = "Tiempo";
  $weatherNames = ["Desactivado (como el original)", "Cambiante", "Despejado", "Nublado", "Lluvia", "Tormenta", "Nieve", "Niebla", "Parcialmente nublado", "Cubierto"];
  $titleText = "GENERAL";
  $interfaceText = "Interfaz";
  $worldText = "Mundo";
  $simulationText = "Simulación";
  $noteText = "Opciones propias de OpenCiM: el juego original no tiene ninguna.";
  $gameText = "Desde la próxima ciudad cargada.";
  $realisticCapacityText = "Capacidad realista de los vehículos";
  $allDoorsText = "Subir y bajar por todas las puertas";
  $servicesTrafficText = "Tráfico de emergencias (intervenciones)";
  $realisticCityText = "Ciudad realista (habitantes, empleos, coches y peatones)";
  $realisticWearText = "Desgaste realista (el mantenimiento repara, menos averías)";
  $realisticEconomyText = "Economía realista (costes y tráfico)";
  $realisticTimeText = "Tiempo realista (modo libre: horas, semana, festivos)";
  $lockYearText = "Bloquear el año (modo libre, efecto inmediato)";
  $buildModText = "Build Mod (desde la próxima ciudad cargada)";
  $lineStatisticsPlusText = "Line Statistics Plus (desde la próxima ciudad)";
}

$box = MAIN.$ui.createHudElement(int(($desktop.width - 1000) * 0.5), int(($desktop.height - 600) * 0.5), 1000, 600, 1 | 2 | 4 | 8, $desktop);

$title = MAIN.$ui.createHeadingBar($box, $titleText);

function textItem($x, $y, $width, $text) {
  with ($item = new_control($box.$content)) {
    .setRect($x, $y, $width, 18);
    MAIN.$ui.setTextFont(current);
    .textAlign = ALIGN_MIDDLE | ALIGN_LEFT;
    .text = $text;
    .visible = true;
    .canActivate = false;
  }
  return $item;
}

function headerItem($x, $y, $width, $text) {
  with ($item = new_control($box.$content)) {
    .setRect($x, $y, $width, 24);
    MAIN.$ui.setSmallHeaderFont(current);
    .textAlign = ALIGN_MIDDLE | ALIGN_LEFT;
    .text = $text;
    .visible = true;
    .canActivate = false;
  }
  return $item;
}

$half = int($box.$content.width * 0.5);

$freeCameraButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 226, 16, 16, "", macro :: setFreeCamera(!$freeCamera), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setFreeCamera($value) {
  $freeCamera = $value;
  MAIN.$ui.selectChoiceButton($freeCamera ? $freeCameraButton : null, $freeCameraButton);
}
$freeCameraItem = textItem(60, 225, $half - 80, $freeCameraText);

$dayNightButton = MAIN.$ui.createChoiceButton($box.$content, "self", $half, 71, 16, 16, "", macro :: setDayNight(!$dayNight), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setDayNight($value) {
  $dayNight = $value;
  MAIN.$ui.selectChoiceButton($dayNight ? $dayNightButton : null, $dayNightButton);
}
$dayNightItem = textItem($half + 20, 70, $half - 60, $dayNightText);

$dayMinutesItem = textItem($half + 20, 100, $half - 60, $dayMinutesText + $dayMinutes + " min");
$dayMinutesSlider = MAIN.$ui.createSlider($box.$content, $dayMinutes * 1.0, 6.0, 60.0, $half + 20, 120, 215, 27);
$dayMinutesSlider.$action = setDayMinutes;
function setDayMinutes() {
  if ($realisticTime) return;
  $dayMinutes = int($dayMinutesSlider.$value / 2.0 + 0.5) * 2;
  $dayMinutesItem.text = $dayMinutesText + $dayMinutes + " min";
}

$seasonsButton = MAIN.$ui.createChoiceButton($box.$content, "self", $half, 166, 16, 16, "", macro :: setSeasons(!$seasons), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setSeasons($value) {
  $seasons = $value;
  MAIN.$ui.selectChoiceButton($seasons ? $seasonsButton : null, $seasonsButton);
}
$seasonsItem = textItem($half + 20, 165, $half - 60, $seasonsText);

$languageItem = textItem(40, 70, $half - 80, $languageText);
with ($languageArea = new_control($box.$content)) {
  .setRect(40, 90, $half - 80, 5 * 18 + 4);
  .setBorder(0xFF777777, 2);
  .visible = true;
  .canActivate = false;
}
with ($languageBox = MAIN.$ui.createScrollArea($languageArea, 2, 2, $languageArea.width - 4, $languageArea.height - 4)) {
  .$content.background = 0;
  $i = 0;
  foreach (list_files("metro/strings", ".strings")) {
    $code = changeFileExt(current, "");
    $languageStrings = load "/metro/strings/" + current;
    $name = $languageStrings.$language_name;
    delete $languageStrings;
    $button = MAIN.$ui.createChoiceButton($languageBox.$content, $languageArea, 0, $i * 18, $languageBox.$content.width, 18, $name, macro($code) :: selectLanguage($0));
    if ($language == $code) MAIN.$ui.selectChoiceButton($button, $languageArea);
    $i++;
  }
}
function selectLanguage($value) {
  $language = $value;
}

$weatherItem = textItem($half, 200, $half - 40, $weatherText);
with ($weatherArea = new_control($box.$content)) {
  .setRect($half, 220, 420, 7 * 18 + 4);
  .setBorder(0xFF777777, 2);
  .visible = true;
  .canActivate = false;
}
with ($weatherBox = MAIN.$ui.createScrollArea($weatherArea, 2, 2, $weatherArea.width - 4, $weatherArea.height - 4)) {
  .$content.background = 0;
  $i = 0;
  foreach ($weatherNames) {
    $button = MAIN.$ui.createChoiceButton($weatherBox.$content, $weatherArea, 0, $i * 18, $weatherBox.$content.width, 18, current, macro($i) :: selectWeather($0));
    if ($weather == $i) MAIN.$ui.selectChoiceButton($button, $weatherArea);
    $i++;
  }
}
function selectWeather($value) {
  $weather = $value;
}

$lineStatisticsPlusButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 247, 16, 16, "", macro :: setLineStatisticsPlus(!$lineStatisticsPlus), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setLineStatisticsPlus($value) {
  $lineStatisticsPlus = $value;
  MAIN.$ui.selectChoiceButton($lineStatisticsPlus ? $lineStatisticsPlusButton : null, $lineStatisticsPlusButton);
}
$lineStatisticsPlusItem = textItem(60, 246, $half - 80, $lineStatisticsPlusText);

$interfaceItem = headerItem(40, 40, $half - 80, $interfaceText);
$worldItem = headerItem($half, 40, $half - 40, $worldText);
$simulationItem = headerItem(40, 265, $half - 80, $simulationText);
$gameItem = textItem(40, 292, $half - 80, $gameText);
$realisticCapacityButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 317, 16, 16, "", macro :: setRealisticCapacity(!$realisticCapacity), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setRealisticCapacity($value) {
  $realisticCapacity = $value;
  MAIN.$ui.selectChoiceButton($realisticCapacity ? $realisticCapacityButton : null, $realisticCapacityButton);
}
$realisticCapacityItem = textItem(60, 316, $half - 80, $realisticCapacityText);

$allDoorsButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 343, 16, 16, "", macro :: setAllDoors(!$allDoors), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setAllDoors($value) {
  $allDoors = $value;
  MAIN.$ui.selectChoiceButton($allDoors ? $allDoorsButton : null, $allDoorsButton);
}
$allDoorsItem = textItem(60, 342, $half - 80, $allDoorsText);

$servicesTrafficButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 369, 16, 16, "", macro :: setServicesTraffic(!$servicesTraffic), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setServicesTraffic($value) {
  $servicesTraffic = $value;
  MAIN.$ui.selectChoiceButton($servicesTraffic ? $servicesTrafficButton : null, $servicesTrafficButton);
}
$servicesTrafficItem = textItem(60, 368, $half - 80, $servicesTrafficText);

$realisticCityButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 395, 16, 16, "", macro :: setRealisticCity(!$realisticCity), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setRealisticCity($value) {
  $realisticCity = $value;
  MAIN.$ui.selectChoiceButton($realisticCity ? $realisticCityButton : null, $realisticCityButton);
}
$realisticCityItem = textItem(60, 394, $half - 80, $realisticCityText);

$realisticTimeButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 421, 16, 16, "", macro :: setRealisticTime(!$realisticTime), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setRealisticTime($value) {
  $realisticTime = $value;
  MAIN.$ui.selectChoiceButton($realisticTime ? $realisticTimeButton : null, $realisticTimeButton);
  $dayMinutesSlider.enabled = !$realisticTime;
  $dayMinutesSlider.$handle.enabled = !$realisticTime;
  $dayMinutesSlider.visibility = $realisticTime ? 0.45 : 1.0;
  MAIN.$ui.setSliderPos($dayMinutesSlider, $realisticTime ? 24 : $dayMinutes);
  $dayMinutesItem.text = $dayMinutesText + ($realisticTime ? $fixedDayText : $dayMinutes + " min");
}
$realisticTimeItem = textItem(60, 420, $half - 80, $realisticTimeText);

$realisticWearButton = MAIN.$ui.createChoiceButton($box.$content, "self", $half, 369, 16, 16, "", macro :: setRealisticWear(!$realisticWear), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setRealisticWear($value) {
  $realisticWear = $value;
  MAIN.$ui.selectChoiceButton($realisticWear ? $realisticWearButton : null, $realisticWearButton);
}
$realisticWearItem = textItem($half + 20, 368, $half - 60, $realisticWearText);

$lockYearButton = MAIN.$ui.createChoiceButton($box.$content, "self", $half, 395, 16, 16, "", macro :: setLockYear(!$lockYear), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setLockYear($value) {
  $lockYear = $value;
  MAIN.$ui.selectChoiceButton($lockYear ? $lockYearButton : null, $lockYearButton);
}
$lockYearItem = textItem($half + 20, 394, $half - 60, $lockYearText);

$buildModButton = MAIN.$ui.createChoiceButton($box.$content, "self", $half, 421, 16, 16, "", macro :: setBuildMod(!$buildMod), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setBuildMod($value) {
  $buildMod = $value;
  MAIN.$ui.selectChoiceButton($buildMod ? $buildModButton : null, $buildModButton);
}
$buildModItem = textItem($half + 20, 420, $half - 60, $buildModText);

$realisticEconomyButton = MAIN.$ui.createChoiceButton($box.$content, "self", 40, 447, 16, 16, "", macro :: setRealisticEconomy(!$realisticEconomy), "/metro/ui/menus/checkbox.dds", "/metro/ui/menus/checkbox_se.dds", "/metro/ui/menus/checkbox.dds");
function setRealisticEconomy($value) {
  $realisticEconomy = $value;
  MAIN.$ui.selectChoiceButton($realisticEconomy ? $realisticEconomyButton : null, $realisticEconomyButton);
}
$realisticEconomyItem = textItem(60, 446, $half - 80, $realisticEconomyText);

$noteItem = textItem(40, $box.$content.height - 88, $box.$content.width - 80, $noteText);

setFreeCamera($freeCamera);
setDayNight($dayNight);
setSeasons($seasons);
setRealisticCapacity($realisticCapacity);
setAllDoors($allDoors);
setServicesTraffic($servicesTraffic);
setRealisticCity($realisticCity);
setRealisticWear($realisticWear);
setRealisticEconomy($realisticEconomy);
setRealisticTime($realisticTime);
setLockYear($lockYear);
setBuildMod($buildMod);
setLineStatisticsPlus($lineStatisticsPlus);

with ($okButton = $menu.createMenuButton($box.$content, $strings.$menu_ok_button, "ok")) {
  .setRect(40, $box.$content.height - .height - 20, .width, .height);
}

with ($backButton = $menu.createMenuButton($box.$content, $strings.$menu_cancel_button, "back")) {
  .setRect($box.$content.width - .width - 40, $box.$content.height - .height - 20, .width, .height);
}

// Rebuild the same translation layers as addons.script without re-running
// add-on initialization or replacing the object held by existing scripts.
function mergeTranslations($table, $root) {
  foreach (list_dirs($root)) {
    $dir = "/" + $root + "/" + current + "/strings/";
    $path = $dir + $language + ".strings";
    if (!file_exists($path)) $path = $dir + "en_US.strings";
    if (file_exists($path)) {
      $extra = load $path;
      $table.mergeVariables($extra);
      delete $extra;
    }
  }
}

function applyLanguage() {
  $table = load "/metro/strings/" + $language + ".strings";
  mergeTranslations($table, "addons");
  mergeTranslations($table, "metro/addons");
  mergeTranslations($table, "userdata/addons");
  foreach ($table.listVariables()) {
    $strings.setVariable(current, $table.getVariable(current));
  }
  delete $table;
  MAIN.$language = $language;
  MAIN.$window.title = $strings.$window_title;
}

function save() {
  if ($language != MAIN.$language) applyLanguage();
  $settings.$freeCamera = $freeCamera;
  $settings.$dayNight = $dayNight;
  $settings.$dayMinutes = $dayMinutes;
  $settings.$seasons = $seasons;
  $settings.$weather = $weather;
  $settings.$realisticCapacity = $realisticCapacity;
  $settings.$allDoors = $allDoors;
  $settings.$servicesTraffic = $servicesTraffic;
  $settings.$realisticCity = $realisticCity;
  $settings.$realisticWear = $realisticWear;
  $settings.$realisticEconomy = $realisticEconomy;
  $settings.$realisticTime = $realisticTime;
  $settings.$lockYear = $lockYear;
  $settings.$buildMod = $buildMod;
  $settings.$lineStatisticsPlus = $lineStatisticsPlus;
  $settings.$language = $language;
  $settings.exportVariables("freeCamera", "dayNight", "dayMinutes", "seasons", "weather", "realisticCapacity", "allDoors", "servicesTraffic", "realisticCity", "realisticWear", "realisticEconomy", "realisticTime", "lockYear", "buildMod", "lineStatisticsPlus", "language");
  if (MAIN.$mainClock : false) MAIN.$mainClock.lockYear = $lockYear && (MAIN.$campaign.$campaign.$current : "") == "sandbox";
  if (MAIN.$gameUI : false) MAIN.$gameUI.setFreeCamera($freeCamera);
}

event this.onDestroy::() {
  delete $box;
}
)gs";

constexpr std::string_view kButton = R"gs($generalText = "GENERAL";
  if (MAIN.$language == "fr") $generalText = "GÉNÉRAL";
  if (MAIN.$language == "de") $generalText = "ALLGEMEIN";
  $menu.createButton($generalText, "general");
  $menu.createButton($strings.$menu_graphics_button, "graphics");)gs";

} // namespace

std::string generalMenu() { return std::string(kMenu); }

void extendMainStates(script::MachineDef& def) {
    int audio = -1;
    for (std::size_t i = 0; i < def.states.size(); ++i) {
        if (def.states[i].name == "AudioMenu") audio = static_cast<int>(i);
        if (def.states[i].name == "GeneralMenu") return;
    }
    if (audio < 0) return;
    const int added = static_cast<int>(def.states.size());
    script::MachineDef::State state = def.states[static_cast<std::size_t>(audio)];
    state.name = "GeneralMenu";
    def.states.push_back(state);
    // Every way in and out of the audio menu, for this one.
    const std::size_t count = def.transitions.size();
    for (std::size_t i = 0; i < count; ++i) {
        script::MachineDef::Transition t = def.transitions[i];
        if (t.from != audio && t.to != audio) continue;
        if (t.from == audio) t.from = added;
        if (t.to == audio) t.to = added;
        if (t.action == "audio") t.action = "general";
        for (std::size_t at = t.code.find("loadSubMenu(\"audio\")"); at != std::string::npos; at = t.code.find("loadSubMenu(\"audio\")", at))
            t.code.replace(at, 20, "loadSubMenu(\"general\")");
        def.transitions.push_back(std::move(t));
    }
}

std::string extendMainScript(std::string script) {
    const std::size_t settings = script.find("event this.enter::[\"SettingsMenu\"]()");
    if (settings == std::string::npos) return script;
    constexpr std::string_view graphics = R"gs($menu.createButton($strings.$menu_graphics_button, "graphics");)gs";
    const std::size_t at = script.find(graphics, settings);
    if (at == std::string::npos) return script;
    script.replace(at, graphics.size(), kButton);
    return script;
}

} // namespace ocim::ui
