// SPDX-License-Identifier: GPL-3.0-or-later
// The amounts below are worked out by hand from the formulas of the game's scripts.
#include "sim/Company.h"
#include "sim/Transit.h"
#include "ui/VehicleWear.h"

#include <doctest/doctest.h>

using namespace ocim;

TEST_CASE("wages: one driver a vehicle, and staff by groups of vehicles") {
    const Company c;
    // 5 drivers, 1 inspector, 2 technicians, 2 office staff at the default wages.
    CHECK(c.wages(5) == -(5 * 1600 + 1 * 1700 + 2 * 1700 + 2 * 1900));
    CHECK(c.wages(0) == 0);
    CHECK(c.wages(1) == -(1600 + 1700 + 1700 + 1900));
}

TEST_CASE("upkeep and energy of a vehicle") {
    Company c;
    CHECK(c.upkeep(20000, 0) == -500); // 50 % care: 2.5 % of the price a month
    c.policy.vehicleCare[0] = 100;
    CHECK(c.upkeep(20000, 0) == -1000);
    c.setFuelPrices(138, 70);
    CHECK(c.energy(9, 0) == -1242);
    CHECK(c.energy(0, 80) == -5600);
}

TEST_CASE("prices are rounded as the game shows them") {
    const Company c; // a flat economy: no inflation
    CHECK(c.price(20000) == 20000);
    CHECK(c.price(12345) == 12000);
    CHECK(c.price(1234) == 1200);
    CHECK(c.price(123) == 120);
    CHECK(c.price(99) == 99);
    CHECK(c.price(Company::kUnlimited) == Company::kUnlimited);
}

TEST_CASE("unlimited money is never spent") {
    Company c;
    REQUIRE(c.unlimited());
    CHECK(c.buy(500000));
    CHECK(c.money() == Company::kUnlimited);
    CHECK(c.thisMonth().purchases == -500000);
}

TEST_CASE("a purchase is refused without the money") {
    Company c;
    c.setMoney(10000);
    CHECK_FALSE(c.unlimited());
    CHECK_FALSE(c.buy(20000));
    CHECK(c.money() == 10000);
    CHECK(c.buy(5000));
    CHECK(c.money() == 5000);
    c.sell(c.resale(20000, 0.5f)); // 9000 back
    CHECK(c.money() == 14000);
}

TEST_CASE("the calendar ends a month after its last day") {
    Company c;
    REQUIRE(c.date().month == 1);
    REQUIRE(c.date().day == 1);
    CHECK(c.advance(Company::kDay * 30.5f) == 0);
    CHECK(c.date().day == 31);
    CHECK(c.advance(Company::kDay) == 1);
    CHECK(c.date().month == 2);
    CHECK(c.advance(Company::kDay * (29 + 31)) == 2); // 1920 is a leap year
    CHECK(c.date().month == 4);
}

TEST_CASE("passengers pay, and some travel without a ticket") {
    Company c;
    c.setMoney(0);
    Money paid = 0;
    constexpr int kPassengers = 10000;
    for (int i = 0; i < kPassengers; ++i) paid += c.board(Citizen::Unemployed, 0);
    const Company::Ledger& month = c.thisMonth();
    CHECK(c.money() == paid);
    CHECK(month.tickets[0] + month.fines == paid);
    // 25 % of the unemployed try, times 1.2 in a flat economy; about 5 % of them are caught.
    const double share = static_cast<double>(month.tickets[0]) / 380 / kPassengers;
    CHECK(share == doctest::Approx(0.7).epsilon(0.03));
    CHECK(month.fines > 0);
}

TEST_CASE("a month's costs are paid at its end") {
    Company c;
    c.setMoney(1000000);
    c.setFuelPrices(120, 70);
    const std::vector<Company::InService> fleet(5, {20000, 9, 0, 0});
    const std::vector<Company::Owned> stops(23, {800, 0});
    const Company::Ledger costs = c.runningCosts(fleet, stops);
    CHECK(costs.wages == -16900);
    CHECK(costs.vehicleUpkeep == -2500);
    CHECK(costs.stopUpkeep == -9200);
    CHECK(costs.energy == -5400);
    c.closeMonth(costs);
    CHECK(c.money() == 1000000 - 16900 - 2500 - 9200 - 5400);
    CHECK(c.lastMonth().profit() == -34000);
    CHECK(c.thisMonth().profit() == 0);
}

TEST_CASE("vehicles wear with distance, slower with care") {
    const float worn = Company::wear(1, 2196, 0.5f, 50);
    CHECK(worn == doctest::Approx(0.993).epsilon(0.001));
    CHECK(Company::wear(1, 100000, 0.5f, 100) > Company::wear(1, 100000, 0.5f, 0));
    CHECK(Company::wear(1, 0, 0.5f, 50) == 1);
}

namespace {
// Ten years at the pace measured on scenario 9's saved buses, 1.5 km a month.
float afterYears(int years, float reliability, int care, bool realistic) {
    float condition = 1;
    double metres = 0, worn = 0;
    for (int month = 1; month <= years * 12; ++month) {
        metres += 1500;
        condition = realistic ? Company::realisticWear(condition, worn, 1500, reliability, care, month / 12.0) : Company::wear(condition, metres, reliability, care);
    }
    return condition;
}
} // namespace

TEST_CASE("realistic wear: upkeep repairs, the condition settles") {
    // A new vehicle's first month is the original's.
    double worn = 0;
    CHECK(Company::realisticWear(1, worn, 1500, 0.5f, 50, 0) == doctest::Approx(Company::wear(1, 1500, 0.5f, 50)));
    CHECK(worn == 1500);
    // A saved vehicle: its wear is taken from its condition.
    worn = -1;
    Company::realisticWear(0.5f, worn, 0, 0.5f, 50, 0);
    CHECK(worn == doctest::Approx(60500 * 0.94));
    // The original falls towards 0 whatever is spent.
    CHECK(afterYears(10, 0.5f, 100, false) < 0.4f);
    // Realistic: settles at a level set by the upkeep, still lower with age.
    const float low = afterYears(10, 0.5f, 25, true), normal = afterYears(10, 0.5f, 50, true), high = afterYears(10, 0.5f, 100, true);
    CHECK(low < normal);
    CHECK(normal < high);
    CHECK(normal > 0.55f);
    CHECK(high > 0.8f);
    CHECK(afterYears(25, 0.5f, 50, true) < normal);
    // Without upkeep it is the original's rule.
    CHECK(afterYears(10, 0.5f, 0, true) == doctest::Approx(afterYears(10, 0.5f, 0, false)));
    // A more reliable model keeps a better condition.
    CHECK(afterYears(10, 0.9f, 50, true) > normal);
}

TEST_CASE("realistic breakdowns: bounded, fewer with upkeep") {
    CHECK(Transit::realisticBreakdownChance(1, 50) == 0);
    CHECK(Transit::realisticBreakdownChance(0.6f, 50) == doctest::Approx(Transit::breakdownChance(0.6f)));
    CHECK(Transit::realisticBreakdownChance(0.6f, 100) == doctest::Approx(Transit::breakdownChance(0.6f) * 0.5f));
    CHECK(Transit::realisticBreakdownChance(0.6f, 0) == doctest::Approx(Transit::breakdownChance(0.6f) * 1.5f));
    // A worn vehicle: at most about 0.004 a second of driving, not 0.019 as at 5 %.
    CHECK(Transit::realisticBreakdownChance(0.05f, 0) < 0.0041f);
    CHECK(Transit::breakdownChance(0.05f) > 0.018f);
}

TEST_CASE("realistic wear in the game's scripts") {
    const std::string month = "      $maintenanceLevel = MAIN.$gameData.$maintenanceLevel[$vehicle.$type];\r\n"
                              "      $targetCondition = 1.0 / (1.0 + $transportVehicle.travelDistance / (200000.0 * (0.1 + $vehicle.$reliability * 0.9) * (0.1 + $maintenanceLevel * 0.009)));\r\n"
                              "      $vehicleData[\"condition\"] = $transportVehicle.condition = $vehicleData[\"condition\"] * 0.8 + $targetCondition * 0.2;\r\n";
    const std::string player = ui::extendWearScripts("metro/scripts/player.script", month);
    CHECK(player.find("$targetCondition") == std::string::npos);
    CHECK(player.find("$transportVehicle.opencimWear($vehicle.$reliability, $maintenanceLevel,") != std::string::npos);
    const std::string bus = "  $bus.passengersTransported = $vehicleData[\"passengersTransported\"];\r\n";
    CHECK(ui::extendWearScripts("metro/ui/linepanel/linepanel.script", bus).find("$bus.opencimUpkeep = MAIN.$gameData.$maintenanceLevel[$object.$type];") != std::string::npos);
    CHECK(ui::extendWearScripts("addons/linestatisticsplus/scripts/linepanel.script", bus).find("opencimUpkeep") != std::string::npos);
    CHECK(ui::extendWearScripts("metro/scripts/other.script", month) == month);
}

TEST_CASE("unlimited money stays at the ceiling and still records repairs and wages") {
    Company c;
    c.repair(500);
    CHECK(c.unlimited());
    Company::Ledger costs;
    costs.wages = -16900;
    c.closeMonth(costs);
    CHECK(c.lastMonth().profit() == -17400);
    CHECK(c.money() == Company::kUnlimited);
    CHECK(c.buy(100));
    CHECK(c.unlimited());
    c.setMoney(Company::kUnlimited - 1);
    c.repair(500);
    c.closeMonth(costs);
    CHECK(c.money() == Company::kUnlimited - 17401);
    c.sell(20000);
    CHECK(c.unlimited());
}

TEST_CASE("bank rates follow the margin and the difficulty") {
    Company c; // a flat economy
    CHECK(c.interest(8) == 8.0f);
    CHECK(c.interest(5) == 5.0f);
    c.setBankLevel(2); // harder: 1.3 times
    CHECK(c.interest(8) == 10.25f); // int(8 * 4 * 1.3) / 4 = 41 / 4
    c.setBankLevel(4); // easier: half
    CHECK(c.interest(10) == 5.0f);
}

TEST_CASE("a loan is an annuity") {
    // 100.00 at 12 % a year over 12 months: 1.01^12 * 0.01 / (1.01^12 - 1) * 10000 = 888.49
    CHECK(Company::monthlyPayment(10000, 12, 12) == 888);
    CHECK(Company::monthlyPayment(100000, 8, 36) == 3133);
}

TEST_CASE("borrowing, paying monthly and paying back") {
    Company c;
    c.setMoney(500000);
    c.setBanks({{"bauern", "", "Bauernbank", 5, 24, 0}, {"interglobal", "", "Interglobal", 8, 36, 0}});
    // The company is worth its money: 5,000.00, so 20 steps of 250.00 at most from one bank.
    CHECK(c.loanLimit(0, 0) == 500000);
    CHECK(c.loanLimit(0, 30000) == 525000); // and its vehicles
    CHECK_FALSE(c.borrow(0, 600000, 0));
    REQUIRE(c.borrow(1, 100000, 0));
    CHECK(c.money() == 600000);
    CHECK(c.thisMonth().sales == 100000);
    REQUIRE(c.loans().size() == 1);
    CHECK(c.loans()[0].id == "interglobal:1");
    CHECK(c.loans()[0].interest == 8.0f);
    // Worth 6,000.00 minus 1,000.00 owed: 5,000.00, less what this bank lent already.
    CHECK(c.value(0) == 500000);
    CHECK(c.loanLimit(1, 0) == 400000);

    const Company::Ledger costs = c.runningCosts({}, {});
    CHECK(costs.loans == -3133);
    c.closeMonth(costs);
    CHECK(c.money() == 600000 - 3133);
    CHECK(c.lastMonth().loans == -3133);
    // 666 of interest (100000 * 8 / 1200), the rest pays the loan back.
    CHECK(c.loans()[0].amount == 100000 - (3133 - 666));
    CHECK(c.loans()[0].months == 35);

    REQUIRE(c.repay(0));
    CHECK(c.loans().empty());
    CHECK(c.money() == 600000 - 3133 - (100000 - 2467));
}

TEST_CASE("a loan ends with its last payment") {
    Company c;
    c.setMoney(1000000);
    c.setBanks({{"bauern", "", "Bauernbank", 5, 24, 0}});
    REQUIRE(c.borrow(0, 250000, 0));
    for (int month = 0; month < 24; ++month) c.closeMonth(c.runningCosts({}, {}));
    CHECK(c.loans().empty());
    // About 5 % a year over two years: some 5 % of interest paid in all.
    CHECK(c.money() < 1000000);
    CHECK(c.money() > 1000000 - 250000 * 6 / 100);
}

TEST_CASE("no more than 14 loans") {
    Company c;
    c.setMoney(100000000);
    c.setBanks({{"bauern", "", "Bauernbank", 5, 24, 0}});
    for (std::size_t i = 0; i < Company::kMaxLoans; ++i) REQUIRE(c.borrow(0, Company::kLoanStep, 0));
    CHECK_FALSE(c.borrow(0, Company::kLoanStep, 0));
}

TEST_CASE("a breakdown costs a tenth of the vehicle at its condition") {
    Company c; // a flat economy, technicians at the middle mood
    c.setMoney(1000);
    CHECK(c.repairCost(20000, 0.8f) == 1600);
    CHECK(c.repairTime() == doctest::Approx(70));
    c.repair(1600); // paid even without the money
    CHECK(c.money() == -600);
    CHECK(c.thisMonth().purchases == -1600);
}

TEST_CASE("realistic economy scales vehicle costs once and leaves wages and stops unchanged") {
    CHECK(Company::capacityPremium(0, 100) == 0);
    CHECK(Company::capacityPremium(30, 20) == 0);
    CHECK(Company::capacityPremium(20, 63) == 1075);
    CHECK(Company::capacityPremium(34, 205) == 2500);
    const Company c;
    const auto base = c.runningCosts({{100000, 10, 0, 0}}, {{800, 0}});
    const auto scaled = c.runningCosts({{100000, 10, 0, 0, 1075}}, {{800, 0}});
    CHECK(scaled.vehicleUpkeep == -2768);
    CHECK(scaled.energy == base.energy * 11075 / 10000);
    CHECK(scaled.wages == base.wages);
    CHECK(scaled.stopUpkeep == base.stopUpkeep);
}
