// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>

namespace ocim {
/// Correct the Paris TTS registration in both the catalogue and live scripts.
/// Paris's two tram model numbers and display-name numbers are reversed.
inline std::string correctVehicleAvailability(std::string_view path, std::string script) {
    if (path != "addons/paris/scripts/environment.script") return script;
    constexpr std::string_view registration = "loadPlayerVehicle(\"xparis-tram02\"";
    const auto at = script.find(registration);
    if (at == std::string::npos) return script;
    const auto end = script.find(';', at);
    constexpr std::string_view date = "mkdate(1,1,1920)";
    const auto from = script.find(date, at);
    if (from != std::string::npos && from < end)
        script.replace(from, date.size(), "mkdate(1,1,1980)");
    return script;
}
} // namespace ocim
