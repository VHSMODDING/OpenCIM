// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/CompanyPanel.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace ocim {

std::string formatMoney(Money cents) {
    const bool negative = cents < 0;
    const unsigned long long n = static_cast<unsigned long long>(negative ? -cents : cents);
    std::string whole = std::to_string(n / 100);
    for (int i = static_cast<int>(whole.size()) - 3; i > 0; i -= 3) whole.insert(static_cast<std::size_t>(i), ",");
    char tail[4];
    std::snprintf(tail, sizeof tail, ".%02llu", n % 100);
    return (negative ? "-" : "") + whole + tail;
}

std::string formatDate(const CivilDate& d) {
    constexpr const char* kMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    return std::to_string(d.day) + " " + kMonths[std::clamp(d.month, 1, 12) - 1] + " " + std::to_string(d.year);
}

namespace {

void row(const char* title, Money a, Money b) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(title);
    for (const Money m : {a, b}) {
        ImGui::TableNextColumn();
        const std::string text = formatMoney(m);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetColumnWidth() - ImGui::CalcTextSize(text.c_str()).x);
        if (m < 0) ImGui::TextColored({1, 0.55f, 0.45f, 1}, "%s", text.c_str());
        else ImGui::TextUnformatted(text.c_str());
    }
}

/// An amount in cents, edited in units with two decimals.
bool moneyInput(const char* label, Money& cents, Money step, Money low, Money high) {
    int value = static_cast<int>(cents);
    ImGui::SetNextItemWidth(130);
    if (!ImGui::InputInt(label, &value, static_cast<int>(step), static_cast<int>(step * 10))) return false;
    cents = std::clamp<Money>(value, low, high);
    return true;
}

} // namespace

void CompanyPanel::draw(bool* open, Simulation& simulation) {
    Company& company = simulation.company();
    ImGui::SetNextWindowPos({12, 420}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Company", open, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    ImGui::Text("%s", formatDate(company.date()).c_str());
    ImGui::SameLine(200);
    if (company.unlimited()) ImGui::Text("Unlimited money");
    else if (company.money() < 0) ImGui::TextColored({1, 0.4f, 0.3f, 1}, "Cash %s", formatMoney(company.money()).c_str());
    else ImGui::Text("Cash %s", formatMoney(company.money()).c_str());

    // This month: what was earned and bought so far, and the costs that its end will bring.
    Company::Ledger now = company.thisMonth();
    const Company::Ledger costs = simulation.runningCosts();
    now.vehicleUpkeep = costs.vehicleUpkeep;
    now.stopUpkeep = costs.stopUpkeep;
    now.energy = costs.energy;
    now.wages = costs.wages;
    now.loans = costs.loans;
    const Company::Ledger& last = company.lastMonth();
    if (ImGui::BeginTable("accounts", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("");
        ImGui::TableSetupColumn("This month", ImGuiTableColumnFlags_WidthFixed, 110);
        ImGui::TableSetupColumn("Last month", ImGuiTableColumnFlags_WidthFixed, 110);
        ImGui::TableHeadersRow();
        row("Bus tickets", now.tickets[0], last.tickets[0]);
        row("Fines", now.fines, last.fines);
        row("Vehicles sold", now.sales, last.sales);
        row("Purchases", now.purchases, last.purchases);
        row("Vehicle upkeep", now.vehicleUpkeep, last.vehicleUpkeep);
        row("Stop upkeep", now.stopUpkeep, last.stopUpkeep);
        row("Fuel and power", now.energy, last.energy);
        row("Wages", now.wages, last.wages);
        row("Loan payments", now.loans, last.loans);
        row("Profit", now.profit(), last.profit());
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Costs of this month are paid on its last day, for what you have then.");

    ImGui::SeparatorText("Policy");
    Company::Policy& p = company.policy;
    moneyInput("Bus ticket", p.tickets[0], p.tickets[0] >= 1000 ? 50 : 10, 10, 9950);
    ImGui::SetItemTooltip("In cents. %s by default.", formatMoney(380).c_str());
    constexpr const char* kStaff[] = {"Drivers", "Inspectors", "Technical personnel", "Office staff"};
    for (std::size_t i = 0; i < Company::kStaff; ++i) {
        ImGui::PushID(static_cast<int>(i));
        moneyInput("##wage", p.wages[i], 50, 0, 100000);
        ImGui::SameLine();
        ImGui::Text("%s, mood %.0f %%", kStaff[i], static_cast<double>(company.staffMood()[i]) * 100);
        ImGui::PopID();
    }
    ImGui::TextDisabled("Monthly wages in cents. Moods change at the end of the month.");
    ImGui::SetNextItemWidth(130);
    ImGui::SliderInt("Bus maintenance", &p.vehicleCare[0], 0, 100, "%d %%");
    ImGui::SetItemTooltip("Costs more, and buses wear more slowly");
    ImGui::SetNextItemWidth(130);
    ImGui::SliderInt("Stop maintenance", &p.stopCare[0], 0, 100, "%d %%");
    ImGui::Text("Fuel %s, electricity %s a unit", formatMoney(static_cast<Money>(company.fuelPrice())).c_str(), formatMoney(static_cast<Money>(company.electricityPrice())).c_str());
    drawBanks(simulation);
    ImGui::End();
}

void CompanyPanel::drawBanks(Simulation& simulation) {
    const Company& company = simulation.company();
    ImGui::SeparatorText("Banks");
    ImGui::Text("Company value %s", formatMoney(simulation.companyValue()).c_str());
    const auto& banks = company.banks();
    if (banks.empty()) {
        ImGui::TextDisabled("No bank lends money on this map.");
        return;
    }
    bank_ = std::clamp(bank_, 0, static_cast<int>(banks.size()) - 1);
    for (std::size_t i = 0; i < banks.size(); ++i) {
        const Company::Bank& b = banks[i];
        char label[160];
        std::snprintf(label, sizeof label, "%s: %.2f %%, %d years##bank%zu", b.title.c_str(), static_cast<double>(company.interest(b.margin)), b.months / 12, i);
        if (ImGui::RadioButton(label, bank_ == static_cast<int>(i))) bank_ = static_cast<int>(i);
    }
    const Company::Bank& b = banks[static_cast<std::size_t>(bank_)];
    const int most = static_cast<int>(simulation.loanLimit(static_cast<std::size_t>(bank_)) / Company::kLoanStep);
    const int limit = std::min(most, 80); // the game's slider goes up to 80 steps
    if (limit <= 0) {
        ImGui::TextDisabled(company.loans().size() >= Company::kMaxLoans ? "No more than 14 loans at a time." : "This bank lends nothing more to the company.");
    } else {
        steps_ = std::clamp(steps_, 1, limit);
        const Money amount = steps_ * Company::kLoanStep;
        const float rate = company.interest(b.margin);
        const Money payment = Company::monthlyPayment(amount, rate, b.months);
        ImGui::SetNextItemWidth(200);
        ImGui::SliderInt("##amount", &steps_, 1, limit, formatMoney(amount).c_str());
        ImGui::SameLine();
        if (ImGui::Button("Borrow")) simulation.borrow(static_cast<std::size_t>(bank_), amount);
        ImGui::Text("%s a month for %d months, %s in all", formatMoney(payment).c_str(), b.months, formatMoney(payment * b.months).c_str());
    }
    const auto& loans = company.loans();
    for (std::size_t i = 0; i < loans.size(); ++i) {
        const Company::Loan& l = loans[i];
        ImGui::PushID(static_cast<int>(i));
        std::string bank = l.bank;
        for (const Company::Bank& k : banks)
            if (k.name == l.bank) bank = k.title;
        ImGui::Text("%s: %s left, %.2f %%, %s a month, %d months", bank.c_str(), formatMoney(l.amount).c_str(), static_cast<double>(l.interest),
                    formatMoney(Company::monthlyPayment(l.amount, l.interest, l.months)).c_str(), l.months);
        ImGui::SameLine();
        if (ImGui::SmallButton("Pay back")) simulation.repay(i);
        ImGui::PopID();
    }
    if (!simulation.refusal().empty()) ImGui::TextColored({1, 0.55f, 0.45f, 1}, "%s", simulation.refusal().c_str());
}

} // namespace ocim
