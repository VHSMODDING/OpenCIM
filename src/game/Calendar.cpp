// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/Calendar.h"

#include "game/Location.h"

#include <algorithm>
#include <array>
#include <vector>

namespace ocim {
namespace {

struct Name {
    std::string_view key, en, fr, de, es;
};

constexpr Name kNames[] = {
    {"newYear", "New Year's Day", "Jour de l'An", "Neujahr", "Año Nuevo"},
    {"newYearHoliday", "New Year holidays", "Congés du Nouvel An", "Neujahrsferien", "Vacaciones de Año Nuevo"},
    {"epiphany", "Epiphany", "Épiphanie", "Heilige Drei Könige", "Epifanía"},
    {"goodFriday", "Good Friday", "Vendredi saint", "Karfreitag", "Viernes Santo"},
    {"easterMonday", "Easter Monday", "Lundi de Pâques", "Ostermontag", "Lunes de Pascua"},
    {"labourDay", "Labour Day", "Fête du Travail", "Tag der Arbeit", "Día del Trabajo"},
    {"ascension", "Ascension Day", "Ascension", "Christi Himmelfahrt", "Ascensión"},
    {"whitMonday", "Whit Monday", "Lundi de Pentecôte", "Pfingstmontag", "Lunes de Pentecostés"},
    {"corpusChristi", "Corpus Christi", "Fête-Dieu", "Fronleichnam", "Corpus Christi"},
    {"assumption", "Assumption", "Assomption", "Mariä Himmelfahrt", "Asunción"},
    {"allSaints", "All Saints' Day", "Toussaint", "Allerheiligen", "Todos los Santos"},
    {"immaculate", "Immaculate Conception", "Immaculée Conception", "Mariä Empfängnis", "Inmaculada Concepción"},
    {"christmasEve", "Christmas Eve", "Veille de Noël", "Heiligabend", "Nochebuena"},
    {"christmas", "Christmas Day", "Noël", "Weihnachten", "Navidad"},
    {"stStephen", "Boxing Day", "Saint-Étienne", "Zweiter Weihnachtsfeiertag", "San Esteban"},
    {"newYearsEve", "New Year's Eve", "Saint-Sylvestre", "Silvester", "Nochevieja"},
    {"midsummerEve", "Midsummer Eve", "Veille de la Saint-Jean", "Mittsommerabend", "Víspera de San Juan"},
    {"midsummer", "Midsummer Day", "Saint-Jean", "Mittsommertag", "San Juan"},
    {"independenceFI", "Independence Day", "Fête de l'indépendance", "Unabhängigkeitstag", "Día de la Independencia"},
    {"germanUnity", "German Unity Day", "Jour de l'Unité allemande", "Tag der Deutschen Einheit", "Día de la Unidad Alemana"},
    {"austriaNational", "National Day", "Fête nationale", "Nationalfeiertag", "Fiesta nacional"},
    {"queensDay", "Queen's Day", "Fête de la Reine", "Königinnentag", "Día de la Reina"},
    {"kingsDay", "King's Day", "Fête du Roi", "Königstag", "Día del Rey"},
    {"bankHoliday", "Bank Holiday", "Jour férié (Bank Holiday)", "Bankfeiertag", "Festivo (Bank Holiday)"},
    {"victory1945", "Victory in Europe Day", "Victoire 1945", "Tag der Befreiung", "Día de la Victoria en Europa"},
    {"bastille", "Bastille Day", "Fête nationale", "Französischer Nationalfeiertag", "Fiesta nacional de Francia"},
    {"armistice", "Armistice Day", "Armistice 1918", "Waffenstillstandstag", "Día del Armisticio"},
    {"womensDay", "International Women's Day", "Journée internationale des femmes", "Internationaler Frauentag", "Día Internacional de la Mujer"},
    {"victoryDay", "Victory Day", "Jour de la Victoire", "Tag des Sieges", "Día de la Victoria"},
    {"revolutionDay", "October Revolution Day", "Anniversaire de la révolution d'Octobre", "Jahrestag der Oktoberrevolution", "Aniversario de la Revolución de Octubre"},
    {"constitutionDay", "Constitution Day", "Fête de la Constitution", "Verfassungstag", "Día de la Constitución"},
    {"russiaDay", "Russia Day", "Fête de la Russie", "Tag Russlands", "Día de Rusia"},
    {"unityDayRU", "National Unity Day", "Journée de l'unité nationale", "Tag der Einheit des Volkes", "Día de la Unidad Nacional"},
    {"defenderDay", "Defender of the Fatherland Day", "Jour du défenseur de la patrie", "Tag des Verteidigers des Vaterlandes", "Día del Defensor de la Patria"},
    {"orthodoxChristmas", "Orthodox Christmas", "Noël orthodoxe", "Orthodoxes Weihnachten", "Navidad ortodoxa"},
    {"comingOfAge", "Coming of Age Day", "Fête de la majorité", "Tag der Volljährigkeit", "Día de la Mayoría de Edad"},
    {"foundationDay", "National Foundation Day", "Fête de la fondation de l'État", "Staatsgründungstag", "Día de la Fundación Nacional"},
    {"springEquinox", "Vernal Equinox Day", "Équinoxe de printemps", "Frühlingsanfang", "Equinoccio de primavera"},
    {"autumnEquinox", "Autumnal Equinox Day", "Équinoxe d'automne", "Herbstanfang", "Equinoccio de otoño"},
    {"showaDay", "Shōwa Day", "Jour de Shōwa", "Shōwa-Tag", "Día de Shōwa"},
    {"constitutionJP", "Constitution Memorial Day", "Jour de la Constitution", "Verfassungsgedenktag", "Día de la Constitución"},
    {"greeneryDay", "Greenery Day", "Jour de la verdure", "Tag des Grüns", "Día de la Naturaleza"},
    {"childrensDay", "Children's Day", "Fête des enfants", "Kindertag", "Día de los Niños"},
    {"marineDay", "Marine Day", "Jour de la mer", "Tag des Meeres", "Día del Mar"},
    {"mountainDay", "Mountain Day", "Jour de la montagne", "Tag der Berge", "Día de la Montaña"},
    {"respectAged", "Respect for the Aged Day", "Jour du respect des personnes âgées", "Tag der Achtung vor dem Alter", "Día del Respeto a los Mayores"},
    {"sportsDay", "Sports Day", "Journée du sport", "Tag des Sports", "Día del Deporte"},
    {"cultureDay", "Culture Day", "Jour de la culture", "Tag der Kultur", "Día de la Cultura"},
    {"labourThanksgiving", "Labour Thanksgiving Day", "Fête du travail (Japon)", "Tag des Dankes für die Arbeit", "Día de Acción de Gracias por el Trabajo"},
    {"emperorBirthday", "Emperor's Birthday", "Anniversaire de l'empereur", "Geburtstag des Kaisers", "Cumpleaños del Emperador"},
    {"mlk", "Martin Luther King Jr. Day", "Jour de Martin Luther King", "Martin-Luther-King-Tag", "Día de Martin Luther King"},
    {"presidents", "Presidents' Day", "Jour des présidents", "Presidents' Day", "Día de los Presidentes"},
    {"memorial", "Memorial Day", "Memorial Day", "Memorial Day", "Día de los Caídos"},
    {"juneteenth", "Juneteenth", "Juneteenth", "Juneteenth", "Juneteenth"},
    {"independenceUS", "Independence Day", "Fête de l'indépendance", "Unabhängigkeitstag", "Día de la Independencia"},
    {"labourUS", "Labor Day", "Fête du Travail", "Tag der Arbeit", "Día del Trabajo"},
    {"columbus", "Columbus Day", "Jour de Christophe Colomb", "Columbus Day", "Día de la Raza"},
    {"veterans", "Veterans Day", "Jour des anciens combattants", "Veteranentag", "Día de los Veteranos"},
    {"thanksgiving", "Thanksgiving", "Thanksgiving", "Thanksgiving", "Día de Acción de Gracias"},
    {"blackFriday", "Black Friday", "Black Friday", "Black Friday", "Black Friday"},
};

struct Holiday {
    int month, day;
    std::string_view key;
    bool off = true; ///< a public holiday rather than a notable day
};

long civil(int year, int month, int day) {
    const long y = year - (month <= 2 ? 1 : 0);
    const long era = (y >= 0 ? y : y - 399) / 400;
    const long yoe = y - era * 400;
    const long doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy + 60;
}

int weekdayOf(long day) { return static_cast<int>((day + 5) % 7); } // 0 Monday, as minimap.script counts

/// The n-th weekday (0 Monday) of a month, n from 1; n = -1 for the last.
int nth(int year, int month, int weekday, int n) {
    if (n > 0) {
        const long first = civil(year, month, 1);
        return 1 + (weekday - weekdayOf(first) + 7) % 7 + 7 * (n - 1);
    }
    const int days = static_cast<int>(civil(month == 12 ? year + 1 : year, month == 12 ? 1 : month + 1, 1) - civil(year, month, 1));
    const long last = civil(year, month, days);
    return days - (weekdayOf(last) - weekday + 7) % 7;
}

bool germanSpeaking(std::string_view r) { return r == "germany" || r == "germany2" || r == "ulm"; }
bool american(std::string_view r) { return r == "newyork" || r == "california"; }
bool english(std::string_view r) { return r == "england" || r == "london"; }

std::vector<Holiday> holidays(int year, std::string_view r) {
    std::vector<Holiday> h;
    int em = 0, ed = 0;
    easter(year, em, ed);
    const long sunday = civil(year, em, ed);
    const auto fromEaster = [&](int offset, std::string_view key, bool off = true) {
        const CivilDate d = dateOfDay(sunday + offset);
        h.push_back({d.month, d.day, key, off});
    };
    const auto christian = [&](bool goodFriday, bool whit) {
        h.push_back({1, 1, "newYear"});
        if (goodFriday) fromEaster(-2, "goodFriday");
        fromEaster(1, "easterMonday");
        fromEaster(39, "ascension");
        if (whit) fromEaster(50, "whitMonday");
        h.push_back({12, 24, "christmasEve", false});
        h.push_back({12, 25, "christmas"});
        h.push_back({12, 31, "newYearsEve", false});
    };
    if (r == "finland") {
        christian(true, year < 1973);
        if (year < 1973 || year >= 1991) h.push_back({1, 6, "epiphany"});
        h.push_back({5, 1, "labourDay"});
        const int eve = 19 + (4 - weekdayOf(civil(year, 6, 19)) + 7) % 7; // Friday between 19 and 25 June
        h.push_back({6, year >= 1955 ? eve : 23, "midsummerEve"});
        h.push_back({6, year >= 1955 ? eve + 1 : 24, "midsummer"});
        if (year >= 1919) h.push_back({12, 6, "independenceFI"});
        h.push_back({12, 24, "christmasEve"}); // a day off in Finland
        h.push_back({12, 26, "stStephen"});
    } else if (germanSpeaking(r)) {
        christian(true, true);
        if (year >= 1933) h.push_back({5, 1, "labourDay"});
        if (year >= 1990) h.push_back({10, 3, "germanUnity"});
        h.push_back({12, 26, "stStephen"});
        if (r != "germany") { // Bavaria and Württemberg
            h.push_back({1, 6, "epiphany"});
            fromEaster(60, "corpusChristi");
            h.push_back({11, 1, "allSaints"});
            if (r == "germany2") h.push_back({8, 15, "assumption"});
        }
    } else if (r == "austria") {
        christian(false, true);
        h.push_back({1, 6, "epiphany"});
        h.push_back({5, 1, "labourDay"});
        fromEaster(60, "corpusChristi");
        h.push_back({8, 15, "assumption"});
        if (year >= 1965) h.push_back({10, 26, "austriaNational"});
        h.push_back({11, 1, "allSaints"});
        h.push_back({12, 8, "immaculate"});
        h.push_back({12, 26, "stStephen"});
    } else if (r == "netherlands") {
        christian(false, true);
        if (year < 1949) h.push_back({8, 31, "queensDay"});
        else if (year < 2014) h.push_back({4, 30, "queensDay"});
        else h.push_back({4, 27, "kingsDay"});
        h.push_back({12, 26, "stStephen"});
    } else if (english(r)) {
        if (year >= 1974) h.push_back({1, 1, "newYear"});
        fromEaster(-2, "goodFriday");
        fromEaster(1, "easterMonday");
        if (year >= 1978) h.push_back({5, nth(year, 5, 0, 1), "bankHoliday"});
        if (year >= 1971) h.push_back({5, nth(year, 5, 0, -1), "bankHoliday"});
        else fromEaster(50, "whitMonday");
        if (year >= 1971) h.push_back({8, nth(year, 8, 0, -1), "bankHoliday"});
        else h.push_back({8, nth(year, 8, 0, 1), "bankHoliday"});
        h.push_back({12, 24, "christmasEve", false});
        h.push_back({12, 25, "christmas"});
        h.push_back({12, 26, "stStephen"});
        h.push_back({12, 31, "newYearsEve", false});
    } else if (r == "france") {
        christian(false, true);
        h.push_back({5, 1, "labourDay"});
        if (year >= 1982) h.push_back({5, 8, "victory1945"});
        h.push_back({7, 14, "bastille"});
        h.push_back({8, 15, "assumption"});
        h.push_back({11, 1, "allSaints"});
        if (year >= 1922) h.push_back({11, 11, "armistice"});
    } else if (r == "russia") {
        h.push_back({1, 1, "newYear"});
        if (year >= 1992) h.push_back({1, 2, "newYearHoliday"});
        if (year >= 2005)
            for (int d = 3; d <= 8; ++d) h.push_back({1, d, "newYearHoliday"});
        if (year >= 1991) h.push_back({1, 7, "orthodoxChristmas"});
        if (year >= 2002) h.push_back({2, 23, "defenderDay"});
        if (year >= 1966) h.push_back({3, 8, "womensDay"});
        h.push_back({5, 1, "labourDay"});
        if (year < 2005) h.push_back({5, 2, "labourDay"});
        if (year >= 1965) h.push_back({5, 9, "victoryDay"});
        if (year >= 1992) h.push_back({6, 12, "russiaDay"});
        if (year >= 1918 && year < 2005) h.push_back({11, 7, "revolutionDay"});
        if (year >= 1927 && year < 1992) h.push_back({11, 8, "revolutionDay"});
        if (year >= 2005) h.push_back({11, 4, "unityDayRU"});
        if (year >= 1937 && year < 1977) h.push_back({12, 5, "constitutionDay"});
        if (year >= 1977 && year < 1992) h.push_back({10, 7, "constitutionDay"});
        h.push_back({12, 31, "newYearsEve", false});
    } else if (r == "japan") {
        h.push_back({1, 1, "newYear"});
        h.push_back({1, 2, "newYearHoliday"});
        h.push_back({1, 3, "newYearHoliday"});
        if (year >= 1949) h.push_back({1, year < 2000 ? 15 : nth(year, 1, 0, 2), "comingOfAge"});
        if (year >= 1967) h.push_back({2, 11, "foundationDay"});
        if (year >= 2020) h.push_back({2, 23, "emperorBirthday"});
        const float y = static_cast<float>(year - 1980);
        h.push_back({3, static_cast<int>(20.8431f + 0.242194f * y - static_cast<float>((year - 1980) / 4)), "springEquinox"});
        h.push_back({4, 29, year >= 2007 ? "showaDay" : year >= 1989 ? "greeneryDay" : "emperorBirthday"});
        if (year >= 1948) h.push_back({5, 3, "constitutionJP"});
        if (year >= 1988) h.push_back({5, 4, "greeneryDay"});
        if (year >= 1948) h.push_back({5, 5, "childrensDay"});
        if (year >= 1996) h.push_back({7, year < 2003 ? 20 : nth(year, 7, 0, 3), "marineDay"});
        if (year >= 2016) h.push_back({8, 11, "mountainDay"});
        if (year >= 1966) h.push_back({9, year < 2003 ? 15 : nth(year, 9, 0, 3), "respectAged"});
        h.push_back({9, static_cast<int>(23.2488f + 0.242194f * y - static_cast<float>((year - 1980) / 4)), "autumnEquinox"});
        if (year >= 1966) h.push_back({10, year < 2000 ? 10 : nth(year, 10, 0, 2), "sportsDay"});
        if (year >= 1948) h.push_back({11, 3, "cultureDay"});
        if (year >= 1948) h.push_back({11, 23, "labourThanksgiving"});
        if (year >= 1989 && year < 2019) h.push_back({12, 23, "emperorBirthday"});
        h.push_back({12, 31, "newYearsEve", false});
    } else if (american(r)) {
        h.push_back({1, 1, "newYear"});
        if (year >= 1986) h.push_back({1, nth(year, 1, 0, 3), "mlk"});
        h.push_back({2, year >= 1971 ? nth(year, 2, 0, 3) : 22, "presidents"});
        h.push_back({5, year >= 1971 ? nth(year, 5, 0, -1) : 30, "memorial"});
        if (year >= 2021) h.push_back({6, 19, "juneteenth"});
        h.push_back({7, 4, "independenceUS"});
        h.push_back({9, nth(year, 9, 0, 1), "labourUS"});
        if (year >= 1937) h.push_back({10, year >= 1971 ? nth(year, 10, 0, 2) : 12, "columbus"});
        if (year >= 1938) h.push_back({11, 11, "veterans"});
        const int thanks = year >= 1942 ? nth(year, 11, 3, 4) : nth(year, 11, 3, -1);
        h.push_back({11, thanks, "thanksgiving"});
        h.push_back({11, thanks + 1, "blackFriday", false});
        h.push_back({12, 24, "christmasEve", false});
        h.push_back({12, 25, "christmas"});
        h.push_back({12, 31, "newYearsEve", false});
    } else {
        christian(false, false);
        h.push_back({12, 26, "stStephen"});
    }
    return h;
}

/// Shops open on Sundays (and public holidays) there in that year.
bool sundayShopping(std::string_view r, int year) {
    if (american(r) || r == "japan") return true;
    if (english(r)) return year >= 1994;
    if (r == "russia") return year >= 1992;
    return false;
}

/// Saturday was still a working day before the five-day week.
bool saturdayWork(std::string_view r, int year) {
    if (american(r)) return year < 1940;
    if (r == "japan") return year < 1989;
    if (r == "russia") return year < 1967;
    if (r == "finland") return year < 1966;
    return year < 1960;
}

bool schoolHoliday(std::string_view r, const CivilDate& d, long day, long easterSunday) {
    const int md = d.month * 100 + d.day;
    // Christmas and the New Year.
    if (r == "russia" ? (md >= 1230 || md <= 110) : r == "japan" ? (md >= 1225 || md <= 107) : (md >= 1223 || md <= 106)) return true;
    // Summer.
    if (r == "finland" || r == "russia") { if (md >= 601 && md <= 815) return true; }
    else if (american(r)) { if (md >= 615 && md <= 831) return true; }
    else if (r == "japan") { if (md >= 720 && md <= 831) return true; }
    else if (r == "france") { if (md >= 701 && md <= 831) return true; }
    else if (md >= 715 && md <= 831) return true;
    // Easter week in Europe.
    if (!american(r) && r != "japan" && r != "russia" && day >= easterSunday - 6 && day <= easterSunday + 6) return true;
    return false;
}

} // namespace

void easter(int year, int& month, int& day) {
    // Anonymous Gregorian algorithm (Meeus, Jones, Butcher).
    const int a = year % 19, b = year / 100, c = year % 100, d = b / 4, e = b % 4, f = (b + 8) / 25, g = (b - f + 1) / 3;
    const int h = (19 * a + b - d - g + 15) % 30, i = c / 4, k = c % 4, l = (32 + 2 * e + 2 * i - h - k) % 7;
    const int m = (a + 11 * h + 22 * l) / 451;
    month = (h + l - 7 * m + 114) / 31;
    day = (h + l - 7 * m + 114) % 31 + 1;
}

DayInfo dayInfo(long gameDay, std::string_view r) {
    DayInfo info;
    const CivilDate d = dateOfDay(gameDay);
    info.weekday = weekdayOf(gameDay);
    info.kind = info.weekday == 6 ? DayInfo::Kind::Sunday : info.weekday == 5 ? DayInfo::Kind::Saturday : DayInfo::Kind::Workday;
    info.saturdayWork = saturdayWork(r, d.year);
    for (const Holiday& h : holidays(d.year, r)) {
        if (h.month != d.month || h.day != d.day) continue;
        info.holiday = h.key;
        if (h.off) info.kind = DayInfo::Kind::Holiday;
    }
    const bool sundays = sundayShopping(r, d.year);
    info.shopsOpen = info.kind == DayInfo::Kind::Workday || info.kind == DayInfo::Kind::Saturday || sundays;
    if (info.holiday == "christmas" || info.holiday == "newYear" || info.holiday == "thanksgiving") info.shopsOpen = false;
    if (info.kind == DayInfo::Kind::Saturday && !sundays && d.year < 1990) info.shopsClose = 14; // short Saturdays of the time
    if (info.kind == DayInfo::Kind::Sunday && sundays) info.shopsClose = 17;
    int em = 0, ed = 0;
    easter(d.year, em, ed);
    info.school = !info.dayOff() && !schoolHoliday(r, d, gameDay, civil(d.year, em, ed));
    if (info.kind == DayInfo::Kind::Saturday && !(r == "japan" && d.year < 2002) && !info.saturdayWork) info.school = false;
    // Shopping before Christmas, or before the New Year where that is the feast.
    const int md = d.month * 100 + d.day;
    if (r == "russia" || r == "japan") {
        if (md >= 1220 && md <= 1230) info.shopping = 1.6f;
    } else if (md >= 1201 && md <= 1223) {
        info.shopping = 1.5f;
        info.shopsClose = std::max(info.shopsClose, 20.0f);
    }
    if (info.holiday == "blackFriday") info.shopping = 2.0f;
    if (info.holiday == "christmasEve") {
        info.shopsClose = 14;
        info.leisure = 0.5f; // at home with the family
    }
    if (info.holiday == "christmas") info.leisure = 0.4f;
    if (info.holiday == "newYearsEve") info.leisure = 1.8f;
    if (info.kind == DayInfo::Kind::Holiday && info.leisure == 1) info.leisure = 1.3f;
    return info;
}

std::string holidayName(std::string_view key, std::string_view language) {
    for (const Name& n : kNames) {
        if (n.key != key) continue;
        if (language == "fr") return std::string(n.fr);
        if (language == "de") return std::string(n.de);
        if (language == "es") return std::string(n.es);
        return std::string(n.en);
    }
    return {};
}

} // namespace ocim
