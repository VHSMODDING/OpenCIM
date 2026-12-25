// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Company.h"

#include "core/Log.h"
#include "core/Text.h"
#include "game/Texts.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

namespace ocim {
namespace {

/// Every number in `[1, 2.5, -3]`, or in a single value.
std::vector<double> numbers(const std::string& text) {
    std::vector<double> out;
    const char* p = text.c_str();
    while (*p) {
        if ((*p >= '0' && *p <= '9') || ((*p == '-' || *p == '.') && p[1] >= '0' && p[1] <= '9')) {
            char* end = nullptr;
            out.push_back(std::strtod(p, &end));
            p = end;
        } else {
            ++p;
        }
    }
    return out;
}

/// Quoted strings and numbers of a script value, in order: `["a", [5, 24]]`
/// gives "a", 5, 24.
struct Token { std::string text; double number = 0; bool quoted = false; };
std::vector<Token> tokens(const std::string& text) {
    std::vector<Token> out;
    const char* p = text.c_str();
    while (*p) {
        if (*p == '"') {
            const char* end = std::strchr(p + 1, '"');
            if (!end) break;
            out.push_back({std::string(p + 1, end), 0, true});
            p = end + 1;
        } else if ((*p >= '0' && *p <= '9') || ((*p == '-' || *p == '.') && p[1] >= '0' && p[1] <= '9')) {
            char* end = nullptr;
            out.push_back({{}, std::strtod(p, &end), false});
            p = end;
        } else {
            ++p;
        }
    }
    return out;
}

/// `40000*100` and the like, as the campaign scripts write amounts.
std::optional<double> amount(const std::string& text) {
    if (text.empty()) return {};
    const auto n = numbers(text);
    if (n.empty()) return {};
    return text.find('*') != std::string::npos && n.size() == 2 ? n[0] * n[1] : n[0];
}

template <std::size_t N, typename T>
void readArray(const std::string& source, std::string_view name, std::array<T, N>& out) {
    const auto n = numbers(scanAssignment(source, name));
    for (std::size_t i = 0; i < std::min(N, n.size()); ++i) out[i] = static_cast<T>(n[i]);
}

// Chance that a citizen travels without a ticket, by kind (linepanel.script).
constexpr std::array<float, kCitizenKinds> kCheats{0.10f, 0.05f, 0.01f, 0.20f, 0.10f, 0.05f, 0.25f};
// Wages against which the staff judge their own (player.script).
constexpr std::array<int, Company::kStaff> kBaseWages{1100, 1200, 1100, 1600};
// Rates by bank level (economy.script): easier games borrow cheaper.
constexpr std::array<float, 7> kInterestMultiplier{1.3f, 1.3f, 1.3f, 1.0f, 0.5f, 0.5f, 0.5f};

} // namespace

Money Company::Ledger::income() const {
    Money sum = fines + sales;
    for (const Money t : tickets) sum += t;
    return sum;
}

Money Company::Ledger::expenses() const { return purchases + vehicleUpkeep + stopUpkeep + energy + wages + loans; }

Company Company::load(const Vfs& vfs, std::string_view mapPath, std::uint64_t seed, const std::string& locationFolder) {
    Company c;
    c.random_ = Random(seed ^ 0xC0FFEEull);
    const auto apply = [&](const std::string& path) {
        if (!vfs.exists(path)) return false;
        const std::string src = stripComments(vfs.readText(path));
        readArray(src, "$ticketPrices", c.policy.tickets);
        readArray(src, "$wageLevel", c.policy.wages);
        readArray(src, "$maintenanceLevel", c.policy.vehicleCare);
        readArray(src, "$maintenanceLevel2", c.policy.stopCare);
        readArray(src, "$employeeHappiness", c.staffMood_);
        if (const auto v = amount(scanAssignment(src, "$fuelPrice"))) c.fuelPrice_ = static_cast<float>(*v);
        if (const auto v = amount(scanAssignment(src, "$electricityPrice"))) c.electricityPrice_ = static_cast<float>(*v);
        if (const auto h = numbers(scanAssignment(src, "$economyHistory")); h.size() >= 8)
            c.economy_.assign(h.begin(), h.end());
        if (const auto v = amount(scanAssignment(src, "$economyTarget"))) c.economyTarget_ = static_cast<float>(*v);
        if (const auto v = amount(scanAssignment(src, "$baseCompanyValue"))) c.builtValue_ = static_cast<Money>(*v);
        // map ["name", [margin, months, "image", count], ...]
        const auto banks = tokens(scanAssignment(src, "$availableBanks"));
        for (std::size_t i = 0; i + 4 < banks.size(); i += 5) {
            if (!banks[i].quoted) break;
            c.banks_.push_back({banks[i].text, banks[i + 3].text, {}, static_cast<float>(banks[i + 1].number),
                                static_cast<int>(banks[i + 2].number), static_cast<int>(banks[i + 4].number)});
        }
        // [map ["bank", "x", "amount", 1, "interest", 8.5, "months", 36, "id", "x:1", "origAmount", 1], ...]
        const auto loans = tokens(scanAssignment(src, "$loanPayments"));
        Loan loan;
        for (std::size_t i = 0; i + 1 < loans.size(); i += 2) {
            const std::string& key = loans[i].text;
            const Token& v = loans[i + 1];
            if (key == "bank") {
                if (!loan.bank.empty()) c.loans_.push_back(loan);
                loan = {};
                loan.bank = v.text;
            } else if (key == "amount") loan.amount = static_cast<Money>(v.number);
            else if (key == "interest") loan.interest = static_cast<float>(v.number);
            else if (key == "months") loan.months = static_cast<int>(v.number);
            else if (key == "id") loan.id = v.text;
            else if (key == "origAmount") loan.original = static_cast<Money>(v.number);
        }
        if (!loan.bank.empty()) c.loans_.push_back(loan);
        return true;
    };
    apply("metro/scripts/gamedata.script");

    // A campaign map keeps its own company next to it: <folder>/map.grid.
    const std::string folder = parentPath(mapPath);
    bool saved = false;
    if (std::string(mapPath).ends_with("/map.grid")) {
        const std::string campaign = folder + "/game.campaign";
        if (vfs.exists(campaign))
            if (const auto v = amount(scanAssignment(stripComments(vfs.readText(campaign)), "$bankLevel")))
                c.bankLevel_ = std::clamp(static_cast<int>(*v), 0, static_cast<int>(kInterestMultiplier.size()) - 1);
        saved = apply(folder + "/gamedata.script");
        const std::string level = folder + "/level.scenario";
        if (vfs.exists(level)) {
            const std::string src = stripComments(vfs.readText(level));
            if (const auto m = amount(scanAssignment(src, "$money"))) c.setMoney(static_cast<Money>(*m));
            if (const auto d = amount(scanAssignment(src, "$currentDate")); d && *d > 0) c.day_ = static_cast<long>(*d);
        }
    }
    // A new game: the banks of the location that the difficulty allows (environment.script).
    if (!saved && !locationFolder.empty() && vfs.exists(locationFolder + "/location.script")) {
        const auto banks = tokens(scanAssignment(stripComments(vfs.readText(locationFolder + "/location.script")), "$availableBanks"));
        for (std::size_t i = 0; i + 4 < banks.size(); i += 5)
            if (banks[i].quoted && banks[i + 4].number <= c.bankLevel_)
                c.banks_.push_back({banks[i].text, banks[i + 1].text, {}, static_cast<float>(banks[i + 2].number), static_cast<int>(banks[i + 3].number), 0});
    }
    if (!c.banks_.empty()) {
        const Texts texts = Texts::load(vfs);
        for (Bank& b : c.banks_) {
            b.title = texts.find("$banks_" + b.name + "_name");
            if (b.title.empty()) b.title = b.name;
        }
    }
    if (c.unlimited()) {
        const std::string scenario = stripExtension(mapPath) + ".scenario";
        if (vfs.exists(scenario))
            if (const auto d = amount(scanAssignment(stripComments(vfs.readText(scenario)), "$currentDate")); d && *d > 0) c.day_ = static_cast<long>(*d);
    }
    // As level.script does when a game starts: sixty months of economy, so that prices have a past.
    if (!saved && c.economy_.size() < 60) {
        const float target = c.economyTarget_;
        for (int i = 0; i < 60; ++i) {
            if (target != 0) c.economyTarget_ = target;
            c.updateEconomy();
        }
    }
    return c;
}

void Company::setMoney(Money money) { money_ = std::min(money, kUnlimited); }

void Company::earn(Money amount) {
    // player.script, earnMoney: reaching the unlimited amount keeps it there.
    if (money_ - kUnlimited + amount >= 0) money_ = kUnlimited;
    else money_ += amount;
}

int Company::advance(float seconds) {
    int ended = 0;
    clock_ += seconds;
    while (clock_ >= kDay) {
        clock_ -= kDay;
        const int month = dateOfDay(day_).month;
        ++day_;
        if (dateOfDay(day_).month != month) ++ended;
    }
    return ended;
}

float Company::history(std::size_t back) const {
    return economy_.size() >= back ? economy_[economy_.size() - back] : 0.0f;
}

void Company::updateEconomy() {
    // economy.script: a random walk towards a target that moves when reached.
    const float last = history(1);
    if (economyTarget_ > last) {
        const float r = random_.range(-0.4f, 0.8f);
        economy_.push_back(last + r * std::abs(r));
        if (economy_.back() >= economyTarget_) economyTarget_ = random_.range(-3.0f, 0.0f);
    } else {
        const float r = random_.range(-1.333f, 0.4f);
        economy_.push_back(last + r * std::abs(r));
        if (economy_.back() <= economyTarget_) economyTarget_ = random_.range(1.0f, 5.0f);
    }
    const float h = history(1);
    fuelPrice_ = std::floor(120 * (1 + h * random_.range(0.03f, 0.08f)));
    electricityPrice_ = std::floor(70 * (1 + h * random_.range(0.02f, 0.04f)));
}

Money Company::price(Money base) const {
    if (base == kUnlimited) return base;
    Money p = static_cast<Money>(std::min(2e9, static_cast<double>(base) * (1.0 + history(1) * 0.05)));
    if (p > 1000000) p = p / 50000 * 50000;
    else if (p > 100000) p = p / 5000 * 5000;
    else if (p > 10000) p = p / 500 * 500;
    else if (p > 1000) p = p / 50 * 50;
    else if (p > 100) p = p / 10 * 10;
    return p;
}

bool Company::buy(Money amount) {
    // player.script, spendMoney.
    if (amount == 0) return true;
    if (money_ < amount) return false;
    if (money_ != kUnlimited) money_ -= amount;
    month_.purchases -= amount;
    return true;
}

void Company::sell(Money amount) {
    earn(amount);
    month_.sales += amount;
}

void Company::repair(Money amount) {
    if (!unlimited()) money_ -= amount;
    month_.purchases -= amount;
}

Money Company::resale(int base, float condition) const { return price(static_cast<Money>(static_cast<double>(base) * condition * 0.9)); }

Money Company::board(Citizen kind, int transport) {
    const std::size_t t = std::clamp<std::size_t>(static_cast<std::size_t>(std::max(0, transport)), 0, kTransports - 1);
    const float cheats = (1.2f - history(7) * 0.1f) * kCheats[static_cast<std::size_t>(kind)];
    Money paid = 0;
    if (random_.unit() < cheats) {
        if (random_.range(0, 10) < staffMood_[1]) { // caught by an inspector
            paid = policy.tickets[t] * 15;
            month_.fines += paid;
        }
    } else {
        paid = policy.tickets[t];
        month_.tickets[t] += paid;
    }
    earn(paid);
    return paid;
}

// Five percent per extra multiple of the original seats, capped at 25%.
int Company::capacityPremium(int original, int places) {
    if (original <= 0 || places <= original) return 0;
    return static_cast<int>(std::min<Money>(2500, 500LL * (places - original) / original));
}

Money Company::upkeep(int base, int transport) const {
    const std::size_t t = static_cast<std::size_t>(std::clamp(transport, 0, static_cast<int>(kTransports) - 1));
    return -static_cast<Money>(policy.vehicleCare[t] * base * 0.0005);
}

Money Company::energy(float fuel, float electricity) const {
    return -static_cast<Money>(std::floor(fuel) * fuelPrice_) - static_cast<Money>(std::floor(electricity) * electricityPrice_);
}

Money Company::wages(int n) const {
    return -n * policy.wages[0] - (n + 4) / 5 * policy.wages[1] - (n + 2) / 3 * policy.wages[2] - (n + 3) / 4 * policy.wages[3];
}

float Company::wear(float condition, double metres, float reliability, int care) {
    const double target = 1.0 / (1.0 + metres / (200000.0 * (0.1 + reliability * 0.9) * (0.1 + care * 0.009)));
    return static_cast<float>(condition * 0.8 + target * 0.2);
}

float Company::realisticWear(float condition, double& worn, double monthMetres, float reliability, int care, double ageYears) {
    const double scale = 200000.0 * (0.1 + reliability * 0.9) * (0.1 + std::clamp(care, 0, 100) * 0.009);
    // Not known: the distance that the original's curve gives this condition for.
    if (worn < 0) worn = scale * (1.0 / std::clamp(static_cast<double>(condition), 0.02, 1.0) - 1.0);
    // 6 % of the wear repaired a month at the default upkeep of 50, 12 % at 100.
    const double repaired = 0.0012 * std::clamp(care, 0, 100) / (1.0 + std::max(0.0, ageYears) / 15.0);
    worn = worn * (1.0 - repaired) + std::max(0.0, monthMetres);
    const double target = 1.0 / (1.0 + worn / scale);
    return static_cast<float>(condition * 0.8 + target * 0.2);
}

Company::Ledger Company::runningCosts(const std::vector<InService>& vehicles, const std::vector<Owned>& stops) const {
    Ledger l;
    int staffed = 0;
    for (const InService& v : vehicles) {
        l.energy += operatingCost(energy(v.fuel, v.electricity), v.operatingPremium);
        l.vehicleUpkeep += operatingCost(upkeep(v.price, v.transport), v.operatingPremium);
        staffed += v.transport == 2 ? 2 : 1;
    }
    l.wages = wages(staffed);
    for (const Loan& loan : loans_) l.loans -= monthlyPayment(loan.amount, loan.interest, loan.months);
    for (const Owned& s : stops) {
        const std::size_t t = static_cast<std::size_t>(std::clamp(s.transport, 0, static_cast<int>(kTransports) - 1));
        l.stopUpkeep -= static_cast<Money>(policy.stopCare[t] * s.maintenance * 0.01);
    }
    return l;
}

void Company::closeMonth(const Ledger& costs) {
    month_.vehicleUpkeep = costs.vehicleUpkeep;
    month_.stopUpkeep = costs.stopUpkeep;
    month_.energy = costs.energy;
    month_.wages = costs.wages;
    month_.loans = costs.loans;
    // Unlimited companies still record expenses and amortize loans.
    if (!unlimited()) money_ += month_.vehicleUpkeep + month_.stopUpkeep + month_.energy + month_.wages + month_.loans;
    // Each payment pays the month's interest first, the rest pays the loan back.
    for (std::size_t i = loans_.size(); i-- > 0;) {
        Loan& loan = loans_[i];
        const Money payment = monthlyPayment(loan.amount, loan.interest, loan.months);
        loan.amount -= payment - static_cast<Money>(static_cast<double>(loan.amount) * (loan.interest / 1200.0));
        if (--loan.months <= 0) loans_.erase(loans_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    last_ = month_;
    month_ = {};

    updateEconomy();
    for (std::size_t i = 0; i < kStaff; ++i) {
        const double fair = std::min(2e9, kBaseWages[i] * (1.0 + history(4) * 0.05));
        staffMood_[i] = std::clamp(static_cast<float>(0.5 + (static_cast<double>(policy.wages[i]) - std::floor(fair)) * static_cast<double>(i + 2) * 0.00025), 0.0f, 1.0f);
    }
}

float Company::interest(float margin) const {
    const float level = kInterestMultiplier[static_cast<std::size_t>(std::clamp(bankLevel_, 0, 6))];
    return static_cast<float>(std::floor(margin * (1.0 + history(1) * 0.1) * 4.0 * level)) * 0.25f;
}

Money Company::monthlyPayment(Money amount, float interest, int months) {
    // hqpanel.script, calculateMonthlyPayment: an annuity.
    if (months <= 0) return amount;
    const double rate = interest / 1200.0;
    if (rate <= 0) return amount / months;
    const double growth = std::pow(1.0 + rate, months);
    return static_cast<Money>(growth * rate / (growth - 1.0) * static_cast<double>(amount));
}

Money Company::debt() const {
    Money sum = 0;
    for (const Loan& l : loans_) sum += l.amount;
    return sum;
}

Money Company::value(Money vehicles) const {
    return std::max<Money>(0, money_ + builtValue_ + vehicles - debt());
}

Money Company::loanLimit(std::size_t bank, Money vehicles) const {
    if (bank >= banks_.size() || loans_.size() >= kMaxLoans) return 0;
    Money max = value(vehicles);
    for (const Loan& l : loans_)
        if (l.bank == banks_[bank].name) max -= l.amount;
    return std::max<Money>(0, max / kLoanStep * kLoanStep);
}

bool Company::borrow(std::size_t bank, Money amount, Money vehicles) {
    amount = amount / kLoanStep * kLoanStep;
    if (amount <= 0 || amount > loanLimit(bank, vehicles)) return false;
    Bank& b = banks_[bank];
    earn(amount); // banks.script counts it with the month's sales
    month_.sales += amount;
    loans_.push_back({b.name, b.name + ":" + std::to_string(++b.count), amount, amount, interest(b.margin), b.months});
    return true;
}

bool Company::repay(std::size_t loan) {
    if (loan >= loans_.size()) return false;
    if (!buy(loans_[loan].amount)) return false;
    loans_.erase(loans_.begin() + static_cast<std::ptrdiff_t>(loan));
    return true;
}

namespace {

/// Kind of transport of a stop or station, from its name, for its upkeep.
int stopTransport(const std::string& name) {
    if (name.starts_with("stop_bus")) return 0;
    if (name.starts_with("stop_tram") || name.starts_with("stop_trolley")) return 1;
    if (name.starts_with("station_metro")) return 2;
    if (name.starts_with("dock")) return 3;
    if (name.starts_with("heliport")) return 4;
    return -1;
}

} // namespace

std::optional<SavedAccounts> SavedAccounts::compare(const Vfs& vfs, const City& city) {
    const std::string folder = parentPath(city.path);
    if (!city.path.ends_with("/map.grid") || !vfs.exists(folder + "/gamedata.script")) return {};
    const Company company = Company::load(vfs, city.path);
    const std::string data = stripComments(vfs.readText(folder + "/gamedata.script"));
    const auto recorded = [&](const char* name) { return static_cast<Money>(std::atoll(scanAssignment(data, name).c_str())); };
    SavedAccounts out;
    out.game.wages = recorded("$wageExpenses");
    out.game.vehicleUpkeep = recorded("$vMaintenanceExpenses");
    out.game.stopUpkeep = recorded("$sMaintenanceExpenses");
    out.game.energy = recorded("$energyExpenses");
    out.changedSince = recorded("$currentPurchases") != 0 || recorded("$currentSales") != 0;

    // The vehicles the company owns, by name, as gamedata.script lists them.
    // Those bought since the accounts were closed are not in them.
    std::vector<Company::InService> fleet;
    const std::string owned = scanAssignment(data, "$ownVehicles");
    const std::string key = "\"name\", \"";
    const long monthStart = company.day() - (company.date().day - 1);
    for (std::size_t at = owned.find(key); at != std::string::npos; at = owned.find(key, at + 1)) {
        const std::size_t from = at + key.size(), to = owned.find('"', from);
        const std::size_t next = owned.find(key, to), bought = owned.find("\"purchaseDate\", ", to);
        if (bought < next && std::atol(owned.c_str() + bought + 16) >= monthStart) continue;
        const std::string name = owned.substr(from, to - from);
        if (const ObjectDef* def = city.catalog.find(name)) fleet.push_back({def->price, def->fuel, def->electricity, def->transport});
        else out.unknown.push_back(name);
    }
    std::vector<Company::Owned> stops;
    for (const GridMap::Item& item : city.map.items) {
        const std::string& name = city.map.names[item.name];
        const ObjectDef* def = city.catalog.find(name);
        if (def && def->maintenance > 0 && stopTransport(name) >= 0) stops.push_back({def->maintenance, stopTransport(name)});
    }
    out.vehicles = fleet.size();
    out.stops = stops.size();

    // The game closes the month with the prices that the economy then changes:
    // the last but one of the history. It also redoes these accounts when its
    // headquarters panel opens, with the prices of that day.
    const auto secondLast = [&](const char* name, float fallback) {
        const auto v = numbers(scanAssignment(data, name));
        return v.size() >= 2 ? static_cast<float>(v[v.size() - 2]) : fallback;
    };
    Company then = company;
    then.setFuelPrices(secondLast("$fuelPriceHistory", company.fuelPrice()), secondLast("$electricityPriceHistory", company.electricityPrice()));
    out.computed = then.runningCosts(fleet, stops);
    if (const Money now = company.runningCosts(fleet, stops).energy; now == out.game.energy) out.computed.energy = now;
    return out;
}

} // namespace ocim
