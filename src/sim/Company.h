// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/City.h"
#include "game/Location.h"
#include "game/ObjectCatalog.h"
#include "sim/Agent.h"
#include "vfs/Vfs.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ocim {

/// Amounts of money, in cents as the game counts them.
using Money = std::int64_t;

/// The player's transport company: its cash, its calendar and its monthly
/// accounts. The formulas are those of the game's scripts (player.script,
/// economy.script, linepanel.script, vehiclepanel.script); see
/// docs/formats/economy.md for what was checked against the saved games.
class Company {
public:
    /// The game's "unlimited money": spending does not lower it.
    static constexpr Money kUnlimited = 2000000000;
    /// Seconds of play for a day at normal speed: the game's clock runs 10 000 times faster than real time.
    static constexpr float kDay = 86400.0f / 10000.0f;
    /// Kinds of transport the accounts keep apart: 0 bus, 1 tram, 2 metro, 3 boat, 4 helicopter.
    static constexpr std::size_t kTransports = 5;
    static constexpr std::size_t kStaff = 4; ///< drivers, inspectors, technical personnel, office staff

    struct Ledger {
        std::array<Money, kTransports> tickets{};
        Money fines = 0, sales = 0;             ///< earned, positive
        Money purchases = 0, vehicleUpkeep = 0; ///< spent, negative
        Money stopUpkeep = 0, energy = 0, wages = 0;
        Money loans = 0;                        ///< repayments with interest, negative
        Money income() const;
        Money expenses() const;
        Money profit() const { return income() + expenses(); }
    };
    /// A vehicle in service on a line, for the monthly costs.
    struct InService {
        int price = 0;
        float fuel = 0, electricity = 0;
        int transport = 0;
        int operatingPremium = 0;
    };
    static int capacityPremium(int original, int places);
    static Money operatingCost(Money base, int premium) { return base + base * premium / 10000; }
    /// A stop or station that the company owns.
    struct Owned {
        int maintenance = 0;
        int transport = 0;
    };
    /// What the player decides. Defaults from gamedata.script.
    struct Policy {
        std::array<Money, kTransports> tickets{380, 420, 520, 650, 1250};
        std::array<Money, kStaff> wages{1600, 1700, 1700, 1900};
        std::array<int, kTransports> vehicleCare{50, 50, 50, 50, 50}; ///< 0 to 100
        std::array<int, kTransports> stopCare{50, 50, 50, 50, 50};
    };

    /// A bank that lends money (banks.script). Its rate follows the economy.
    struct Bank {
        std::string name, image, title;
        float margin = 0; ///< percent a year, before the economy
        int months = 0;   ///< length of its loans
        int count = 0;    ///< loans taken from it so far, for their ids
    };
    struct Loan {
        std::string bank, id;
        Money amount = 0, original = 0; ///< still owed, and borrowed
        float interest = 0;             ///< percent a year, fixed when taken
        int months = 0;                 ///< payments left
    };
    static constexpr Money kLoanStep = 25000; ///< loans are taken by 250.00
    static constexpr std::size_t kMaxLoans = 14;

    Company() = default;
    /// The game's starting values, then the company saved with the map, if any.
    /// The banks are those of the location folder, as the difficulty allows.
    static Company load(const Vfs& vfs, std::string_view mapPath, std::uint64_t seed = 1, const std::string& locationFolder = {});

    Money money() const { return money_; }
    /// The cash ceiling is sticky, even for repairs and monthly expenses.
    bool unlimited() const { return money_ >= kUnlimited; }
    void setMoney(Money money);

    long day() const { return day_; } ///< days, as the game counts them
    void setDay(long day) { day_ = day; }
    CivilDate date() const { return dateOfDay(day_); }
    /// Moves the calendar on. Returns how many months ended; close each with closeMonth().
    int advance(float seconds);

    Policy policy;
    float fuelPrice() const { return fuelPrice_; }
    float electricityPrice() const { return electricityPrice_; }
    void setFuelPrices(float fuel, float electricity) { fuelPrice_ = fuel; electricityPrice_ = electricity; }
    const std::array<float, kStaff>& staffMood() const { return staffMood_; }

    /// A catalogue price after the economy's inflation, rounded as the game shows it.
    Money price(Money base) const;
    /// Pays for something. False, and nothing paid, if the money is not there.
    bool buy(Money amount);
    /// Selling something back.
    void sell(Money amount);
    /// What a used vehicle brings back.
    Money resale(int price, float condition) const;

    /// What repairing a broken vehicle costs (linepanel.script, onBroken).
    Money repairCost(int base, float condition) const { return price(static_cast<Money>(static_cast<double>(base) * condition * 0.1)); }
    /// Pays a repair: taken from the money even when it is not there.
    void repair(Money amount);
    /// Seconds a broken vehicle stays still: better paid technicians are quicker.
    float repairTime() const { return 120 - staffMood_[2] * 100; }

    /// A passenger gets on: the fare, a fine for one caught without a ticket, or 0.
    Money board(Citizen kind, int transport);

    /// Running costs of a month: upkeep, energy and wages, negative.
    Ledger runningCosts(const std::vector<InService>& vehicles, const std::vector<Owned>& stops) const;
    /// Pays the running costs and ends the month's accounts.
    void closeMonth(const Ledger& costs);
    const Ledger& thisMonth() const { return month_; }
    const Ledger& lastMonth() const { return last_; }
    /// Costs of one vehicle for a month, negative.
    Money upkeep(int price, int transport) const;
    Money energy(float fuel, float electricity) const;
    /// The wage bill of a fleet, negative. A metro train counts twice.
    Money wages(int vehicles) const;

    // Loans.
    const std::vector<Bank>& banks() const { return banks_; }
    const std::vector<Loan>& loans() const { return loans_; }
    void setBanks(std::vector<Bank> banks) { banks_ = std::move(banks); }
    int bankLevel() const { return bankLevel_; } ///< 1 to 4, from the difficulty
    void setBankLevel(int level) { bankLevel_ = level; }
    /// The rate a bank asks today, in percent a year, by steps of 0.25.
    float interest(float margin) const;
    /// The fixed monthly payment that pays a loan back, interest included.
    static Money monthlyPayment(Money amount, float interest, int months);
    /// What the company is worth: its money, what it built, its vehicles at
    /// their condition (given), minus its debts. Never below 0.
    Money value(Money vehicles) const;
    /// The most that one more loan from this bank can bring.
    Money loanLimit(std::size_t bank, Money vehicles) const;
    /// Borrows a multiple of kLoanStep. False if the bank refuses.
    bool borrow(std::size_t bank, Money amount, Money vehicles);
    /// Pays back what is left of a loan at once. False without the money.
    bool repay(std::size_t loan);
    Money debt() const;

    /// Wear of a vehicle after a month, from its whole distance in metres.
    static float wear(float condition, double metres, float reliability, int care);
    /// OpenCiM's realistic wear (Remastered option, not the original's rule).
    /// The same curve as wear(), but upkeep repairs part of the wear every
    /// month: the condition settles where upkeep and use balance, instead of
    /// falling towards 0 whatever is spent. The repair slows down as the
    /// vehicle ages (half as effective at 15 years). `worn`: the metres of
    /// wear still in the vehicle, the original's whole distance less what was
    /// repaired, updated; below 0 when not known (a saved game), then taken
    /// from the condition. `monthMetres`: driven this month; `ageYears`: since
    /// it was bought. Without upkeep it is the original's rule.
    static float realisticWear(float condition, double& worn, double monthMetres, float reliability, int care, double ageYears);
    /// State of the economy some months ago, as economy.script's $economyHistory; 1: latest.
    float history(std::size_t back) const;

private:
    void updateEconomy();

    Money money_ = kUnlimited;
    /// Adds money as the game's earnMoney does: up to the unlimited amount.
    void earn(Money amount);
    std::vector<Bank> banks_;
    std::vector<Loan> loans_;
    int bankLevel_ = 3;       // the game's normal difficulty
    Money builtValue_ = 0;    // $baseCompanyValue
    long day_ = 701265; // 1 January 1920
    float clock_ = 0;   // seconds into the day
    float fuelPrice_ = 120, electricityPrice_ = 70;
    std::array<float, kStaff> staffMood_{0.5f, 0.5f, 0.5f, 0.5f};
    std::vector<float> economy_ = std::vector<float>(8, 0.0f);
    float economyTarget_ = 3;
    Ledger month_, last_;
    Random random_{1};
};

/// The running costs of a company saved with a campaign map, as the game wrote
/// them down and as Company computes them from what it owned then.
struct SavedAccounts {
    Company::Ledger game, computed;
    std::size_t vehicles = 0, stops = 0;
    std::vector<std::string> unknown; ///< vehicles that are not in the catalogue
    /// Something was bought or sold since the month was closed ($currentPurchases,
    /// $currentSales): the map's stops may not be those the accounts paid for.
    bool changedSince = false;
    bool sameVehicleCosts() const {
        return game.wages == computed.wages && game.vehicleUpkeep == computed.vehicleUpkeep && game.energy == computed.energy;
    }
    /// Nothing for a map without a saved company.
    static std::optional<SavedAccounts> compare(const Vfs& vfs, const City& city);
};

} // namespace ocim
