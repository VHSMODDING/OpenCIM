// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Economy.h"
#include "core/Log.h"

#include <string_view>

namespace ocim::ui {

std::string extendEconomyScript(std::string script) {
    // Close the fare counters before computing totals. Compute fuel before
    // recording individual annual profits. The budget also calls the same
    // calculation, so it must never move counters or compound the premium.
    const auto month = script.find("event MAIN.$mainClock.onAccountsMonth::()");
    const auto fleet = script.find("foreach ($grid.lines.children())", month);
    constexpr std::string_view calculate = "updateMonthlyProfit();";
    const auto totals = script.find(calculate, fleet);
    const auto fares = script.find("for ($i = 0; $i < 5; ++$i)", totals);
    constexpr std::string_view reset = "$data.$currentPenalties = 0;";
    const auto end = script.find(reset, fares);
    constexpr std::string_view energy = R"($data.$energyExpenses += $vehicleData["fuelExpenses"];)";
    constexpr std::string_view upkeep = "int($data.$maintenanceLevel[$vehicle.$type] * $vehicle.$price * 0.0005)";
    if (end == std::string::npos || script.find(energy) == std::string::npos || script.find(upkeep) == std::string::npos ||
        script.find("$data.$monthlyTicketProfit[$i] = $data.$currentProfit[$i];", fares) >= end) {
        log::warning("realistic economy: unrecognized player.script, keeping original accounts");
        return script;
    }
    const auto counters = script.substr(fares, end + reset.size() - fares);
    script.erase(fares, counters.size());
    script.erase(totals, calculate.size());
    script.insert(fleet, counters + "\n  updateMonthlyProfit();\n  ");
    // ownVehicles is serialized by player.script, including vehicles in the
    // depot. Start old saves at calendar age, then count financial months.
    constexpr std::string_view age = R"gs((MAIN.$mainClock.date - $vehicleData["purchaseDate"]) / 365.0)gs";
    if (const auto wear = script.find("$transportVehicle.opencimWear("); wear != std::string::npos) {
        if (const auto at = script.find(age, wear); at != std::string::npos) {
            script.replace(at, age.size(), R"gs($vehicleData["opencimAgeMonths"] / 12.0)gs");
            script.insert(fleet, R"gs(foreach (values $data.$ownVehicles) {
    $ownedVehicle = current;
    if (defined $ownedVehicle["opencimAgeMonths"]) {
      $ownedVehicle["opencimAgeMonths"] += 1;
    } else {
      $ownedVehicle["opencimAgeMonths"] = max(1, int((MAIN.$mainClock.date - $ownedVehicle["purchaseDate"]) * 12.0 / 365.0));
    }
  }
  )gs");
        }
    }
    script.insert(script.find(energy), R"gs($vehicleData["fuelExpenses"] = $transportVehicle.opencimOperatingCost($vehicleData["fuelExpenses"]);
      )gs");
    const auto scaled = "$transportVehicle.opencimOperatingCost(" + std::string(upkeep) + ")";
    for (auto at = script.find(upkeep); at != std::string::npos; at = script.find(upkeep, at + scaled.size()))
        script.replace(at, upkeep.size(), scaled);

    return script;
}

std::string extendEconomyPanel(std::string_view path, std::string script) {
    const auto replace = [&](std::string_view from, std::string_view to) {
        if (const auto at = script.find(from); at != std::string::npos) script.replace(at, from.size(), to);
    };
    if (path.ends_with("/policy.script")) {
        replace("int(MAIN.$gameData.$maintenanceLevel[$vehicle.$type] * $vehicle.$price * 0.0005)",
                ".opencimOperatingCost(int(MAIN.$gameData.$maintenanceLevel[$vehicle.$type] * $vehicle.$price * 0.0005))");
    } else {
        // The macro evaluates later, outside the vehicle's scope.
        if (path.ends_with("/linevehicles.script")) {
            replace("int(.$vehicle.getModel().$price * MAIN.$gameData.$maintenanceLevel[.$vehicle.getModel().$type] * 0.0005)",
                    ".$vehicle.opencimOperatingCost(int(.$vehicle.getModel().$price * MAIN.$gameData.$maintenanceLevel[.$vehicle.getModel().$type] * 0.0005))");
            replace("[$object.$type]) :: ($0 - int($1 * $2 * 0.0005))", "[$object.$type], $item.$vehicle) :: ($0 - $3.opencimOperatingCost(int($1 * $2 * 0.0005)))");
        } else if (path.ends_with("/secondaryview.script")) {
            replace("[$o.$type]) :: $0 - int($1 * $2 * 0.0005)", "[$o.$type], $target) :: $0 - $3.opencimOperatingCost(int($1 * $2 * 0.0005))");
        }
    }
    return script;
}

} // namespace ocim::ui
