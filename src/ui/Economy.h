// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>

namespace ocim::ui {

/// Apply after the clock and wear extensions, only to the player's script.
std::string extendEconomyScript(std::string script);

/// Match the headquarters forecast, vehicle list and inspector to the ledger.
std::string extendEconomyPanel(std::string_view path, std::string script);

} // namespace ocim::ui
