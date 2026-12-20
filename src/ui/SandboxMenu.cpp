// SPDX-License-Identifier: GPL-3.0-or-later
// The start month of a sandbox game. The original menu only chooses the year
// (mkdate(1, 1, year)); OpenCiM adds a month box beside it, laid out as the
// year's own number box, with the game's month names ($map_date_months).
#include "ui/SandboxMenu.h"

#include <string>
#include <string_view>

namespace ocim::ui {
namespace {

constexpr std::string_view kYearAction = "$yearEdit.$action = selectYear;";

constexpr std::string_view kMonthControls = R"(
$monthTitleText = "Month:";
if (MAIN.$language == "fr") $monthTitleText = "Mois :";
if (MAIN.$language == "de") $monthTitleText = "Monat:";
if (MAIN.$language == "es") $monthTitleText = "Mes:";
with ($monthTitle = new_control($box.$content)) {
  .setRect(380, 60, 115, 18);
  MAIN.$ui.setTextFont(current);
  .textAlign = ALIGN_MIDDLE | ALIGN_LEFT;
  .text = $monthTitleText;
  .visible = true;
  .canActivate = false;
}
$monthEdit = MAIN.$ui.createNumberEdit($box.$content, 380, 80, 115, 25, 0, 13, 1, "%0", 1);
$monthEdit.setBorder(0xFF777777, 2);
$monthEdit.background = 0;
$monthEdit.$action = selectMonth;
selectMonth();

function selectMonth() {
  // From December up comes January, and the other way round.
  if ($monthEdit.$value > 12) $monthEdit.$value = 1;
  if ($monthEdit.$value < 1) $monthEdit.$value = 12;
  $monthEdit.setArg(0, $strings.$map_date_months[$monthEdit.$value - 1]);
  $selectedDate = mkdate(1, $monthEdit.$value, $yearEdit.$value);
}
)";

} // namespace

std::string extendSandboxMenu(std::string script) {
    const std::size_t at = script.find(kYearAction);
    if (at == std::string::npos) return script;
    constexpr std::string_view firstOfJanuary = "mkdate(1, 1, $yearEdit.$value)";
    for (std::size_t from = script.find(firstOfJanuary); from != std::string::npos; from = script.find(firstOfJanuary, from))
        script.replace(from, firstOfJanuary.size(), "mkdate(1, $monthEdit.$value, $yearEdit.$value)");
    script.insert(at + kYearAction.size(), "\n" + std::string(kMonthControls));
    return script;
}

} // namespace ocim::ui
