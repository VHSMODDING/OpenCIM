// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace ocim::script {
struct MachineDef;
}

namespace ocim::ui {

/// OpenCiM's "General" settings, first beside the game's graphics, audio and
/// controls menus, in three sections: interface (language, free camera),
/// world (day and night, seasons, weather) and simulation (realistic
/// capacities, boarding through every door, services traffic, realistic city).
/// Its settings go to userdata/settings.script with the game's own
/// (see RemasteredSettings).

/// The menu, in the game's language, served as metro/ui/menus/general.script.
std::string generalMenu();
/// Adds the state GeneralMenu to metro/scripts/main.states, made as the
/// audio menu's: opened by "general" from the settings, closed by "ok" or
/// "back". Unchanged when that file is not the one expected.
void extendMainStates(script::MachineDef& def);
/// Adds the menu's button to the settings of metro/scripts/main.script.
/// Returned unchanged when it is not the script expected.
std::string extendMainScript(std::string script);
/// Adds the river/lake/sea panel to the map editor's native water tool.
std::string extendWaterEditor(std::string script);

} // namespace ocim::ui
