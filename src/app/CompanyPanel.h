// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sim/Simulation.h"

#include <string>

namespace ocim {

/// "1,234.56", as the game writes its amounts.
std::string formatMoney(Money cents);
/// "18 March 1920".
std::string formatDate(const CivilDate& date);

/// The company's accounts and what the player decides about them: a window.
class CompanyPanel {
public:
    void draw(bool* open, Simulation& simulation);

private:
    void drawBanks(Simulation& simulation);
    int bank_ = 0;
    int steps_ = 40; ///< of 250.00, as the game's slider starts
};

} // namespace ocim
