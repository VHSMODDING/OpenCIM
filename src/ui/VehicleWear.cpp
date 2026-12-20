// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/VehicleWear.h"

namespace ocim::ui {
namespace {

// player.script, onMonth: the original's wear, from the whole distance.
constexpr std::string_view kWear =
    R"gs($targetCondition = 1.0 / (1.0 + $transportVehicle.travelDistance / (200000.0 * (0.1 + $vehicle.$reliability * 0.9) * (0.1 + $maintenanceLevel * 0.009)));)gs";
constexpr std::string_view kCondition =
    R"gs($vehicleData["condition"] = $transportVehicle.condition = $vehicleData["condition"] * 0.8 + $targetCondition * 0.2;)gs";
// In the game's language: the vehicle computes its month (GridVehicle, opencimWear).
constexpr std::string_view kRealistic =
    R"gs($vehicleData["condition"] = $transportVehicle.condition = $transportVehicle.opencimWear($vehicle.$reliability, $maintenanceLevel, (MAIN.$mainClock.date - $vehicleData["purchaseDate"]) / 365.0);)gs";

// linepanel.script, createBus: every vehicle put on a line passes there.
constexpr std::string_view kCreateBus = R"gs($bus.passengersTransported = $vehicleData["passengersTransported"];)gs";
constexpr std::string_view kUpkeep = R"gs(
  $bus.opencimUpkeep = MAIN.$gameData.$maintenanceLevel[$object.$type];)gs";

} // namespace

std::string extendWearScripts(std::string_view path, std::string script) {
    if (path.ends_with("metro/scripts/player.script")) {
        const std::size_t wear = script.find(kWear);
        const std::size_t condition = script.find(kCondition);
        if (wear == std::string::npos || condition == std::string::npos || condition < wear) return script;
        script.replace(condition, kCondition.size(), kRealistic);
        script.erase(wear, kWear.size());
    } else if (path.ends_with("/linepanel.script")) { // the game's, or Line Statistics Plus's copy
        if (const std::size_t at = script.find(kCreateBus); at != std::string::npos) script.insert(at + kCreateBus.size(), kUpkeep);
    }
    return script;
}

} // namespace ocim::ui
