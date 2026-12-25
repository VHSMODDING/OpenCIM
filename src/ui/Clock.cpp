// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Log.h"
#include "ui/Clock.h"

#include "game/Location.h"
#include "script/Interpreter.h"
#include "ui/UiEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace ocim::ui {

namespace {

using script::Interpreter;
using Args = std::vector<Value>;
constexpr double kDay = 86400000.0;
constexpr double kAccountsMonth = kDay * 365.2425 / 12;

const Value& arg(const Args& a, std::size_t i) {
    static const Value none;
    return i < a.size() ? a[i] : none;
}

std::tm now() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm;
}

class Clock : public script::Object {
public:
    Clock(UiEngine& engine, double time, long date) : engine_(engine), time_(time), date_(date) { normalise(false); }
    std::string className() const override { return "Clock"; }

    Value get(Interpreter& in, const std::string& name) override {
        const CivilDate d = dateOfDay(date_);
        const auto ms = static_cast<long long>(time_);
        if (name == "time") return Value(time_);
        if (name == "date") return Value(static_cast<std::int64_t>(date_));
        if (name == "years") return Value(static_cast<std::int64_t>(d.year));
        if (name == "months") return Value(static_cast<std::int64_t>(d.month));
        if (name == "days") return Value(static_cast<std::int64_t>(d.day));
        if (name == "hours") return Value(static_cast<std::int64_t>(ms / 3600000));
        if (name == "minutes") return Value(static_cast<std::int64_t>(ms / 60000 % 60));
        if (name == "seconds") return Value(static_cast<std::int64_t>(ms / 1000 % 60));
        if (name == "weekday") return Value(static_cast<std::int64_t>((date_ + 5) % 7));
        if (name == "speed") return Value(speed_);
        if (name == "paused") return Value(paused_);
        if (name == "accountingPhase") {
            // Milliseconds within the financial year, independent of the displayed date.
            return Value(static_cast<std::int64_t>(static_cast<double>(accountsMonths_ % 12) * kAccountsMonth + accountsMs_));
        }
        if (name == "timeScale") return Value(timeScale_);
        if (name == "lockYear") return Value(lockYear_);
        return Object::get(in, name);
    }
    void set(Interpreter& in, const std::string& name, const Value& v) override {
        if (name == "time" || name == "date") {
            // FUN_10073c40: setting the time or the date tells of what changed,
            // as time going by does (timebar.script waits for onDay).
            const CivilDate before = dateOfDay(date_);
            const long beforeDay = date_;
            const auto beforeHour = lastHour_;
            if (name == "time") time_ = v.toFloat();
            else date_ = static_cast<long>(v.toInt());
            normalise(false);
            const CivilDate after = dateOfDay(date_);
            const auto self = shared_from_this_or_null();
            if (!self || (date_ == beforeDay && lastHour_ == beforeHour)) return;
            in.fire(self, "onHour");
            if (date_ == beforeDay) return;
            in.fire(self, "onDay");
            if (after.month != before.month || after.year != before.year) in.fire(self, "onMonth");
            if (after.year != before.year) in.fire(self, "onYear");
        } else if (name == "lockYear") {
            lockYear_ = v.truthy();
        } else if (name == "speed") {
            speed_ = v.toFloat();
        } else if (name == "paused") {
            paused_ = v.truthy();
        } else if (name == "accountingPhase") {
            const double phase = v.toFloat();
            if (phase >= 0 && phase < 12 * kAccountsMonth) {
                accountsMonths_ = static_cast<long>(phase / kAccountsMonth);
                accountsMs_ = phase - static_cast<double>(accountsMonths_) * kAccountsMonth;
            }
        } else if (name == "timeScale") {
            // OpenCiM's realistic time: the date runs this much slower than
            // `speed` says, the accounts keep the original's pace.
            const double scale = std::clamp(v.toFloat(), 1e-6, 1.0);
            // player.script may restore the phase before the grid sets its scale.
            if (scale == 1 && scale != timeScale_) accountsMs_ = 0, accountsMonths_ = 0;
            timeScale_ = scale;
        } else {
            Object::set(in, name, v);
        }
    }
    bool call(Interpreter&, const std::string& name, const Args& a, Value& result) override {
        if (name != "format") return false;
        // strftime's %d %m %Y %H %M %S.
        const CivilDate d = dateOfDay(date_);
        const auto ms = static_cast<long long>(time_);
        const std::string f = arg(a, 0).toString();
        std::string out;
        char buf[16];
        for (std::size_t i = 0; i < f.size(); ++i) {
            if (f[i] != '%' || i + 1 >= f.size()) {
                out += f[i];
                continue;
            }
            switch (f[++i]) {
            case 'd': std::snprintf(buf, sizeof buf, "%02d", d.day); break;
            case 'm': std::snprintf(buf, sizeof buf, "%02d", d.month); break;
            case 'Y': std::snprintf(buf, sizeof buf, "%04d", d.year); break;
            case 'H': std::snprintf(buf, sizeof buf, "%02lld", ms / 3600000); break;
            case 'M': std::snprintf(buf, sizeof buf, "%02lld", ms / 60000 % 60); break;
            case 'S': std::snprintf(buf, sizeof buf, "%02lld", ms / 1000 % 60); break;
            case '%': std::snprintf(buf, sizeof buf, "%%"); break;
            default: std::snprintf(buf, sizeof buf, "%%%c", f[i]); break;
            }
            out += buf;
        }
        result = Value(out);
        return true;
    }

    void advance(double seconds) {
        if (paused_ || speed_ == 0) return;
        const auto hour = static_cast<long long>(time_ / 3600000);
        time_ += seconds * 1000 * speed_ * timeScale_;
        if (static_cast<long long>(time_ / 3600000) != hour || time_ >= kDay) normalise(true);
        if (timeScale_ == 1) return;
        // The accounts of player.script and annualreport.script, every
        // month of the original's time (30.44 days of 8.64 s at normal speed).
        accountsMs_ += seconds * 1000 * speed_;
        const auto self = shared_from_this_or_null();
        while (accountsMs_ >= kAccountsMonth && self) {
            accountsMs_ -= kAccountsMonth;
            ++accountsMonths_;
            engine_.interpreter().fire(self, "onAccountsMonth");
            if (accountsMonths_ % 12 == 0) engine_.interpreter().fire(self, "onAccountsYear");
        }
    }

private:
    /// Carries whole days into the date, telling the handlers what passed.
    void normalise(bool tell) {
        Interpreter& in = engine_.interpreter();
        const auto self = shared_from_this_or_null();
        while (time_ >= kDay) {
            time_ -= kDay;
            const CivilDate before = dateOfDay(date_);
            ++date_;
            const bool newYear = dateOfDay(date_).year != before.year;
            if (lockYear_ && newYear) date_ = dayOfDate(before.year, 1, 1);
            if (tell && self) {
                const CivilDate after = dateOfDay(date_);
                in.fire(self, "onDay");
                if (after.month != before.month) in.fire(self, "onMonth");
                if (newYear) in.fire(self, "onYear");
                // Without realistic time the accounts follow the calendar.
                if (timeScale_ == 1 && after.month != before.month) in.fire(self, "onAccountsMonth");
                if (timeScale_ == 1 && newYear) in.fire(self, "onAccountsYear");
            }
        }
        while (time_ < 0) {
            time_ += kDay;
            --date_;
        }
        const auto hour = static_cast<long long>(time_ / 3600000);
        if (tell && self && hour != lastHour_) in.fire(self, "onHour");
        lastHour_ = hour;
    }
    std::shared_ptr<script::Object> shared_from_this_or_null() {
        try {
            return shared_from_this();
        } catch (const std::bad_weak_ptr&) {
            return nullptr;
        }
    }

    UiEngine& engine_;
    double time_ = 0;
    long date_ = 0;
    double speed_ = 1;
    double timeScale_ = 1;
    double accountsMs_ = 0;
    long accountsMonths_ = 0;
    bool paused_ = false;
    bool lockYear_ = false;
    long long lastHour_ = -1;
};

} // namespace

std::string extendTimeScripts(std::string_view path, std::string script) {
    const auto replace = [&](std::string_view from, std::string_view to) {
        if (const std::size_t at = script.find(from); at != std::string::npos) script.replace(at, from.size(), to);
    };
    if (path.ends_with("metro/scripts/player.script")) {
        replace("checkExtraVehicles();", R"gs(if (defined $data.$opencimAccountingPhase) {
  MAIN.$mainClock.accountingPhase = $data.$opencimAccountingPhase;
}
checkExtraVehicles();)gs");
        replace("$data.exportVariablesTo($dataFileName,", R"gs($data.$opencimAccountingPhase = MAIN.$mainClock.accountingPhase;
  $data.exportVariablesTo($dataFileName, "opencimAccountingPhase",)gs");
        replace("event MAIN.$mainClock.onMonth::() {", "event MAIN.$mainClock.onAccountsMonth::() {");
    } else if (path.ends_with("metro/ui/annualreport/annualreport.script")) {
        replace("event MAIN.$mainClock.onYear::() {", "event MAIN.$mainClock.onAccountsYear::() {");
    } else if (path.ends_with("metro/ui/minimap/minimap.script")) {
        replace(R"gs(MAIN.$ui.setTooltip($date, "-", 0, -1);)gs", R"gs(MAIN.$ui.setTooltip($date, "-", 0, -1);
function showRealisticDate() {
  $weekdayNames = ["Mon.", "Tue.", "Wed.", "Thu.", "Fri.", "Sat.", "Sun."];
  if (MAIN.$language == "fr") $weekdayNames = ["Lun.", "Mar.", "Mer.", "Jeu.", "Ven.", "Sam.", "Dim."];
  if (MAIN.$language == "de") $weekdayNames = ["Mo.", "Di.", "Mi.", "Do.", "Fr.", "Sa.", "So."];
  if (MAIN.$language == "es") $weekdayNames = ["Lun.", "Mar.", "Mié.", "Jue.", "Vie.", "Sáb.", "Dom."];
  $date.setRect(0, 2, 133, $bottomArea.height);
  $date.text = "%3 %1 %0 %2";
  $date.setArg(3, macro(@MAIN.$mainClock.weekday) :: $weekdayNames[$0]);
  with ($hour = new_control($bottomArea)) {
    .setRect(225, 2, 31, $bottomArea.height);
    MAIN.$ui.setTextFont(current);
    .textAlign = ALIGN_MIDDLE | ALIGN_LEFT;
    .text = "%0:%1";
    .setArg(0, macro(@MAIN.$mainClock.hours) :: (($0 < 10) ? "0" : "") + $0);
    .setArg(1, macro(@MAIN.$mainClock.minutes) :: (($0 < 10) ? "0" : "") + $0);
    .visible = true;
    .canActivate = false;
  }
}
// The grid knows once its city is loaded, which may come after this panel.
thread "gameUI" :: {
  while (!(MAIN.$grid.realisticTime : false)) wait 1.0;
  showRealisticDate();
})gs");
        replace(R"gs($strings.$map_date_weekdays[(MAIN.$mainClock.date + 5) % 7]));)gs",
                R"gs($strings.$map_date_weekdays[(MAIN.$mainClock.date + 5) % 7]));
  if ((MAIN.$grid.holiday : "") != "") .$toolTipText = .$toolTipText + "
" + escapePattern(MAIN.$grid.holiday);)gs");
    }
    return script;
}

long dayOfDate(int year, int month, int day) {
    // Days since 1 March of year 0 (Howard Hinnant's method), shifted as
    // dateOfDay counts them.
    const long y = year - (month <= 2 ? 1 : 0);
    const long era = (y >= 0 ? y : y - 399) / 400;
    const long yoe = y - era * 400;
    const long doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe + 60;
}

void installClocks(UiEngine& engine) {
    Interpreter& in = engine.interpreter();
    in.define("mkdate", [](Interpreter&, const Args& a) {
        return Value(static_cast<std::int64_t>(dayOfDate(static_cast<int>(arg(a, 2).toInt()), static_cast<int>(arg(a, 1).toInt()),
                                                         static_cast<int>(arg(a, 0).toInt()))));
    });
    in.define("mktime", [](Interpreter&, const Args& a) {
        return Value(static_cast<double>(arg(a, 0).toInt() * 3600000 + arg(a, 1).toInt() * 60000 + arg(a, 2).toInt() * 1000));
    });
    in.define("current_date", [](Interpreter&, const Args&) {
        const std::tm t = now();
        return Value(static_cast<std::int64_t>(dayOfDate(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday)));
    });
    in.define("current_time", [](Interpreter&, const Args&) {
        const std::tm t = now();
        return Value(static_cast<double>(t.tm_hour * 3600000 + t.tm_min * 60000 + t.tm_sec * 1000));
    });
    in.define("clock", [&engine](Interpreter&, const Args& a) {
        const std::tm t = now();
        const long today = dayOfDate(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
        auto c = std::make_shared<Clock>(engine, arg(a, 0).toFloat(), a.size() > 1 ? static_cast<long>(a[1].toInt()) : today);
        std::weak_ptr<Clock> weak = c;
        engine.every(c, [weak](double seconds) {
            if (const auto clock = weak.lock()) clock->advance(seconds);
        });
        return Value(std::static_pointer_cast<script::Object>(c));
    });
}

} // namespace ocim::ui
