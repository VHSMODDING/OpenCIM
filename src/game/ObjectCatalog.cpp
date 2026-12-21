// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/ObjectCatalog.h"
#include "game/VehicleAvailability.h"

#include "core/Log.h"
#include "core/Text.h"
#include "formats/Bmp.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <optional>

namespace ocim {
namespace {

constexpr double kSqrt2 = 1.4142135623730951;
constexpr const char* kDefaultLocation = "metro/locations/germany";

bool isIdent(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$'; }

std::string trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

/// Text of a "..." literal starting at the opening quote; moves i past the end.
std::string stringLiteral(std::string_view s, std::size_t& i) {
    std::string out;
    for (++i; i < s.size() && s[i] != '"'; ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) ++i;
        out += s[i];
    }
    if (i < s.size()) ++i;
    return out;
}

/// The literal groups of five `$c[] = ...;` in an onPlace handler. A group with
/// a variable in it (the stairs of a station, placed in a loop) is skipped.
std::vector<ObjectDef::Child> parseChildren(std::string_view src) {
    std::vector<ObjectDef::Child> out;
    std::vector<std::string> values;
    constexpr std::string_view kPush = "$c[] =";
    for (std::size_t at = src.find(kPush); at != std::string_view::npos; at = src.find(kPush, at + 1)) {
        const std::size_t end = src.find(';', at);
        if (end == std::string_view::npos) break;
        values.push_back(trim(src.substr(at + kPush.size(), end - at - kPush.size())));
        if (values.size() < 5) continue;
        ObjectDef::Child c;
        bool ok = true;
        if (values[0].starts_with('"')) {
            std::size_t i = 0;
            c.name = stringLiteral(values[0], i);
        } else if (values[0].starts_with("GRID_ITEM_")) {
            // GRID_ITEM_ELEVATED_METRO | (1 << 16): the variation in the bits from 16 (the monorail).
            c.name = values[0].substr(0, values[0].find_first_of(" |"));
            c.track = true;
            if (const std::size_t shift = values[0].find("<< 16"); shift != std::string::npos) {
                const std::size_t open = values[0].rfind('(', shift);
                if (open != std::string::npos) c.variation = std::atoi(values[0].c_str() + open + 1);
            }
        } else {
            ok = false;
        }
        float numbers[4] = {};
        for (int k = 0; k < 4 && ok; ++k) {
            const std::string& v = values[static_cast<std::size_t>(k) + 1];
            char* stop = nullptr;
            const bool hex = v.starts_with("0x");
            numbers[k] = hex ? static_cast<float>(std::strtoul(v.c_str(), &stop, 16)) : std::strtof(v.c_str(), &stop);
            ok = stop != v.c_str() && *stop == 0;
            if (k == 3 && hex) c.value = static_cast<std::uint32_t>(std::strtoul(v.c_str(), nullptr, 16));
        }
        if (ok) {
            c.x = numbers[0];
            c.y = numbers[1];
            c.z = numbers[2];
            if (!values[4].starts_with("0x")) c.value = static_cast<std::uint32_t>(numbers[3]);
            out.push_back(std::move(c));
        }
        values.clear();
    }
    return out;
}

ScriptValue literal(const std::string& text) {
    if (text.empty()) return {};
    if (text.front() == '"') {
        std::size_t i = 0;
        std::string s = stringLiteral(text, i);
        return i == text.size() ? ScriptValue(std::move(s)) : ScriptValue();
    }
    if (text == "true") return 1.0;
    if (text == "false") return 0.0;
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end == text.c_str()) return {};
    while (*end == ' ') ++end;
    if (*end == '/') {
        const char* divisor = end + 1;
        const double d = std::strtod(divisor, &end);
        return end != divisor && *end == 0 && d != 0 ? ScriptValue(v / d) : ScriptValue();
    }
    return *end == 0 ? ScriptValue(v) : ScriptValue();
}

std::string stringArg(const ScriptCall& call, std::size_t i) {
    const std::string* s = i < call.args.size() ? std::get_if<std::string>(&call.args[i]) : nullptr;
    return s ? *s : std::string();
}

int intArg(const ScriptCall& call, std::size_t i) {
    const double* d = i < call.args.size() ? std::get_if<double>(&call.args[i]) : nullptr;
    return d && std::abs(*d) < 1e9 ? static_cast<int>(*d) : 0; // colours do not fit
}

void addOnce(std::vector<std::string>& list, const std::string& name) {
    if (std::find(list.begin(), list.end(), name) == list.end()) list.push_back(name);
}

/// The GRID_ITEM_* names of an expression such as "GRID_ITEM_COVER |
/// GRID_ITEM_LOCK_GROUND", ORed with the engine's values. Item types (small
/// numbers) come back as they are: "GRID_ITEM_BUILDING" gives 20.
std::uint32_t itemBits(std::string_view expression) {
    static constexpr std::pair<std::string_view, std::uint32_t> kNames[] = {
        {"GRID_ITEM_ENABLE_BASE", 0x1}, {"GRID_ITEM_COVER", 0x4}, {"GRID_ITEM_LOCK_GROUND", 0x8},
        {"GRID_ITEM_SLOPE_1p16", 0x10}, {"GRID_ITEM_SLOPE_1p8", 0x20}, {"GRID_ITEM_SLOPE_1p4", 0x40}, {"GRID_ITEM_SLOPE_1p2", 0x80},
        {"GRID_ITEM_ERROR", 0x200}, {"GRID_ITEM_CONCAVE", 0x400}, {"GRID_ITEM_CROSS_TRACK", 0x1000}, {"GRID_ITEM_STOP", 0x2000},
        {"GRID_ITEM_BRIDGE", 0x4000}, {"GRID_ITEM_TUNNEL", 0x8000}, {"GRID_ITEM_BLOCK", 0x10000}, {"GRID_ITEM_DISABLE_TRAM", 0x20000},
        {"GRID_ITEM_SPECIAL0", 0x40000}, {"GRID_ITEM_SPECIAL1", 0x80000}, {"GRID_ITEM_TEMP", 0x100000}, {"GRID_ITEM_OPTIONAL", 0x200000},
        {"GRID_ITEM_PILLAR", 0x800000}, {"GRID_ITEM_PAVEMENT", 0x1000000}, {"GRID_ITEM_HIDE_LOD", 0x4000000},
        {"GRID_ITEM_ALIGN_4", 0x8000000}, {"GRID_ITEM_SHOW_CHARACTER", 0x80000000u},
        // Item types.
        {"GRID_ITEM_NONE", 0}, {"GRID_ITEM_ALLEY", 1}, {"GRID_ITEM_SMALL_ROAD", 2}, {"GRID_ITEM_GROUND_RAMP", 3},
        {"GRID_ITEM_ELEVATED_RAMP", 4}, {"GRID_ITEM_LARGE_ROAD", 5}, {"GRID_ITEM_AVENUE_ROAD", 6}, {"GRID_ITEM_EXPRESS_ROAD", 7},
        {"GRID_ITEM_SINGLE_TRACK", 8}, {"GRID_ITEM_DOUBLE_TRACK", 9}, {"GRID_ITEM_SMALL_TRAM", 10}, {"GRID_ITEM_LARGE_TRAM", 11},
        {"GRID_ITEM_AVENUE_TRAM", 12}, {"GRID_ITEM_GROUND_METRO", 13}, {"GRID_ITEM_SUBWAY_METRO", 14}, {"GRID_ITEM_ELEVATED_METRO", 15},
        {"GRID_ITEM_METRO_STATION", 16}, {"GRID_ITEM_DOCK", 17}, {"GRID_ITEM_HELIPORT", 18}, {"GRID_ITEM_TREE", 19},
        {"GRID_ITEM_BUILDING", 20}, {"GRID_ITEM_MARKER", 21}, {"GRID_ITEM_SPAWNPOINT", 22}, {"GRID_ITEM_TIMER", 23},
    };
    std::uint32_t bits = 0;
    for (std::size_t i = 0; i < expression.size();) {
        if (!expression.substr(i).starts_with("GRID_ITEM_")) {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < expression.size() && (std::isalnum(static_cast<unsigned char>(expression[end])) || expression[end] == '_')) ++end;
        const std::string_view word = expression.substr(i, end - i);
        for (const auto& [name, value] : kNames)
            if (name == word) bits |= value;
        i = end;
    }
    return bits;
}

/// A cell count along a diagonal; same rounding as the game's loadBuilding().
int diagonalSteps(int cells) { return static_cast<int>(cells / kSqrt2 + 0.5); }

void readMetadata(const Vfs& vfs, const std::string& scriptPath, ObjectDef& def) {
    if (!vfs.exists(scriptPath)) return;
    const std::string src = stripComments(vfs.readText(scriptPath));
    const auto number = [&](const char* name, int fallback) {
        const std::string v = scanAssignment(src, name);
        char* end = nullptr;
        const long n = std::strtol(v.c_str(), &end, 0);
        return end == v.c_str() ? fallback : static_cast<int>(n);
    };
    def.width = number("this.width", 1);
    def.length = number("this.length", 1);
    const auto real = [&](const char* name) {
        const std::string v = scanAssignment(src, name);
        const double d = std::strtod(v.c_str(), nullptr);
        return d > 0 ? static_cast<float>(d) : 1.0f;
    };
    def.speed = real("this.speed");
    def.acceleration = real("this.acceleration");
    const auto offset = [&](const char* name) { return static_cast<float>(std::strtod(scanAssignment(src, name).c_str(), nullptr)); };
    if (const float braking = offset("this.braking"); braking > 0) def.braking = braking;
    def.frontOffset = offset("this.frontOffset");
    def.rearOffset = offset("this.rearOffset");
    // Values that may be written as a quotient ("70.0 / 30.0"); `fallback` when absent.
    const auto quotient = [&](const char* name, float fallback) {
        const ScriptValue v = literal(scanAssignment(src, name));
        const double* d = std::get_if<double>(&v);
        return d ? static_cast<float>(*d) : fallback;
    };
    def.frontAnchor = quotient("this.frontAnchor", 2); // the engine's default (FUN_10105fa0)
    def.rearAnchor = quotient("this.rearAnchor", 2);
    def.doorTimes = {quotient("this.doorOpenStart", 0), quotient("this.doorOpenLen", 0), quotient("this.doorCloseStart", 0), quotient("this.doorCloseLen", 0)};
    def.doorTimes2 = {quotient("this.doorOpenStart2", 0), quotient("this.doorOpenLen2", 0), quotient("this.doorCloseStart2", 0), quotient("this.doorCloseLen2", 0)};
    {
        const std::string folder = scriptPath.substr(0, scriptPath.rfind('/') + 1);
        // with (this.loadSkeleton("bus01_scene.skeleton")) { .loadAnimation("default", "bus01_anim.animation", 0); }
        if (std::size_t at = src.find("loadSkeleton(\""); at != std::string::npos) {
            std::size_t q = at + 13;
            def.skeleton = folder + stringLiteral(src, q);
            if (std::size_t a = src.find("loadAnimation(\"default\"", q); a != std::string::npos)
                if (std::size_t q2 = src.find('"', a + 24); q2 != std::string::npos) def.animation = folder + stringLiteral(src, q2);
        }
        // with (this.engineSound = new_sound(this)) { .load("..."); .volume = 0.25; .minDistance = 50.0; .maxDistance = 300.0; }
        const std::pair<const char*, ObjectDef::Sound*> sounds[] = {
            {"engineSound", &def.engineSound}, {"moveSound", &def.moveSound}, {"moveTunnelSound", &def.moveTunnelSound},
            {"doorOpenSound", &def.doorOpenSound}, {"doorCloseSound", &def.doorCloseSound}, {"hornSound", &def.hornSound}, {"bellSound", &def.bellSound}};
        for (const auto& [name, sound] : sounds) {
            const std::string key = std::string("this.") + name + " = new_sound(";
            const std::size_t at = src.find(key);
            if (at == std::string::npos) continue;
            const std::size_t end = src.find('}', at);
            const std::string block = src.substr(at, end == std::string::npos ? std::string::npos : end - at);
            std::size_t q = block.find(".load(\"");
            if (q == std::string::npos) continue;
            q += 6;
            std::string path = stringLiteral(block, q);
            if (!path.empty() && path.front() == '/') path.erase(0, 1);
            sound->path = path;
            const auto field = [&](const char* f, float fallback) {
                const std::size_t i = block.find(f);
                if (i == std::string::npos) return fallback;
                const std::size_t eq = block.find('=', i);
                return eq == std::string::npos ? fallback : std::strtof(block.c_str() + eq + 1, nullptr);
            };
            sound->volume = field(".volume", 1);
            sound->minDistance = field(".minDistance", 50);
            sound->maxDistance = field(".maxDistance", 300);
        }
    }
    if (src.find("Places(") != std::string::npos) def.places = Places::parse(src);
    def.parking = src.find("GRID_PATH_PARK") != std::string::npos;
    def.capacity = number("this.capacity", 0);
    {
        // addPath("doorR0-enter", ...): a door, its side and number, and what it is for.
        std::vector<std::string> doors, entrances;
        for (std::size_t at = src.find("\"door"); at != std::string::npos; at = src.find("\"door", at + 1)) {
            const std::size_t end = src.find('"', at + 1);
            if (end == std::string::npos) break;
            const std::string path = src.substr(at + 1, end - at - 1);
            const std::size_t dash = path.find('-');
            if (dash == std::string::npos) continue;
            const std::string door = path.substr(0, dash);
            if (std::find(doors.begin(), doors.end(), door) == doors.end()) doors.push_back(door);
            if (path.substr(dash + 1) == "enter" && std::find(entrances.begin(), entrances.end(), door) == entrances.end()) entrances.push_back(door);
            // this.addPath(name, flags, vector(from), turn, vector(to), turn)
            const std::string kind = path.substr(dash + 1);
            const std::size_t close = src.find(");", end);
            if ((kind != "enter" && kind != "exit") || close == std::string::npos) continue;
            const std::string call = src.substr(end, close - end);
            const auto vectorAt = [&](std::size_t& from) -> std::optional<Vec3> {
                const std::size_t v = call.find("vector(", from);
                if (v == std::string::npos) return std::nullopt;
                const char* c = call.c_str() + v + 7;
                char* e = nullptr;
                Vec3 out;
                out.x = std::strtof(c, &e);
                if (*e != ',') return std::nullopt;
                out.y = std::strtof(e + 1, &e);
                if (*e != ',') return std::nullopt;
                out.z = std::strtof(e + 1, &e);
                from = static_cast<std::size_t>(e - call.c_str());
                return out;
            };
            std::size_t at2 = 0;
            const auto a = vectorAt(at2), b = vectorAt(at2);
            if (a && b) def.doorPaths.push_back({kind == "enter", *a, *b});
        }
        def.doors = static_cast<int>(doors.size());
        def.entrances = static_cast<int>(entrances.size());
    }
    def.price = number("$price", 0);
    def.priced = !scanAssignment(src, "$price").empty();
    def.transport = number("$type", -1);
    const auto value = [&](const char* name) { return static_cast<float>(std::strtod(scanAssignment(src, name).c_str(), nullptr)); };
    def.fuel = value("$fuelConsumption");
    def.electricity = value("$electricityConsumption");
    def.reliability = value("$reliability");
    def.attractiveness = value("$attractiveness");
    def.maintenance = number("$maintenanceCost", 0);
    const std::string display = scanAssignment(src, "this.displayName"); // MAIN.$strings.$vehicle_bus01
    if (const std::size_t dollar = display.rfind('$'); dollar != std::string::npos) def.displayName = display.substr(dollar);
    const std::string trailers = scanAssignment(src, "$trailers"); // [["bus13b", false], ["bus13c", false]]
    for (std::size_t q = trailers.find('"'); q != std::string::npos; q = trailers.find('"', q)) {
        def.trailers.push_back(stringLiteral(trailers, q));
        const std::size_t close = trailers.find(']', q);
        def.trailerTurned.push_back(trailers.substr(q, close == std::string::npos ? std::string::npos : close - q).find("true") != std::string::npos);
    }
    def.diagonals = static_cast<std::uint32_t>(std::strtoul(scanAssignment(src, "this.diagonals").c_str(), nullptr, 0));
    def.hasDiagonalShape = def.diagonals != 0;
    def.type = scanAssignment(src, "this.type");
    // 8 bits per kind of way (small, large, avenue), one per direction 45 degrees apart.
    def.connections = static_cast<std::uint32_t>(std::strtoul(scanAssignment(src, "this.connections").c_str(), nullptr, 0));
    const std::string flags = scanAssignment(src, "this.flags");
    def.covers = flags.find("GRID_ITEM_COVER") != std::string::npos;
    def.paved = flags.find("GRID_ITEM_ENABLE_BASE") != std::string::npos;
    def.stop = flags.find("GRID_ITEM_STOP") != std::string::npos;
    def.tunnel = flags.find("GRID_ITEM_TUNNEL") != std::string::npos;
    def.bridge = flags.find("GRID_ITEM_BRIDGE") != std::string::npos;
    // Values of the engine's constants (GSystem.dll registers them by name).
    for (const auto& [name, bit] : {std::pair{"GRID_ITEM_SLOPE_1p16", 0x10u}, {"GRID_ITEM_SLOPE_1p8", 0x20u}, {"GRID_ITEM_SLOPE_1p4", 0x40u}, {"GRID_ITEM_SLOPE_1p2", 0x80u}})
        if (flags.find(name) != std::string::npos) def.slope |= bit;
    def.connections2 = static_cast<std::uint32_t>(std::strtoul(scanAssignment(src, "this.connections2").c_str(), nullptr, 0));
    def.keyFlags = def.slope;
    for (const auto& [name, bit] : {std::pair{"GRID_ITEM_CROSS_TRACK", 0x1000u}, {"GRID_ITEM_STOP", 0x2000u}, {"GRID_ITEM_BRIDGE", 0x4000u},
                                    {"GRID_ITEM_TUNNEL", 0x8000u}, {"GRID_ITEM_SPECIAL0", 0x40000u}, {"GRID_ITEM_SPECIAL1", 0x80000u}})
        if (flags.find(name) != std::string::npos) def.keyFlags |= bit;
    def.hiddenFar = flags.find("GRID_ITEM_HIDE_LOD") != std::string::npos;
    def.optional = flags.find("GRID_ITEM_OPTIONAL") != std::string::npos;
    def.disableTram = flags.find("GRID_ITEM_DISABLE_TRAM") != std::string::npos;
    def.align4 = flags.find("GRID_ITEM_ALIGN_4") != std::string::npos;
    def.concave = flags.find("GRID_ITEM_CONCAVE") != std::string::npos;
    def.flags = itemBits(flags);
    def.typeCode = static_cast<int>(itemBits(def.type) & 0xFFFF);
    def.height = number("this.height", 1);
    def.negHeight = number("this.negHeight", 0);
    def.children = parseChildren(src);
    def.variation = number("this.variation", 0);
    def.offsetX = number("this.offsetx", 0);
    def.offsetZ = number("this.offsetz", 0);

    const std::string palette = scanAssignment(src, "this.colorMap"); // colormap("path.bmp")
    if (std::size_t q = palette.find('"'); q != std::string::npos) def.colorMap = stringLiteral(palette, q);

    // if ($mat = this.getMaterial("glow")) { $mat.flags |= MATERIAL_ADDITIVE_A; }
    constexpr std::string_view kMaterial = "getMaterial(\"";
    for (std::size_t at = src.find(kMaterial); at != std::string::npos;) {
        const std::size_t next = src.find(kMaterial, at + 1);
        std::size_t quote = at + kMaterial.size() - 1;
        const std::string material = stringLiteral(src, quote);
        if (src.find("MATERIAL_ADDITIVE", at) < next) def.additiveMaterials.push_back(material);
        at = next;
    }

    // this.setTextureVariation(1, loadMaterial(..., "path.material"));
    constexpr std::string_view kVariation = "setTextureVariation(";
    for (std::size_t at = src.find(kVariation); at != std::string::npos; at = src.find(kVariation, at + 1)) {
        const int index = std::atoi(src.c_str() + at + kVariation.size());
        const std::size_t end = src.find(';', at);
        std::size_t quote = src.find('"', at);
        if (index >= 1 && index <= 3 && quote != std::string::npos && quote < end)
            def.variationMaterials[static_cast<std::size_t>(index - 1)] = stringLiteral(src, quote);
    }
}

} // namespace

int citizenKind(std::string_view constant) {
    constexpr const char* kNames[kCitizenKinds] = {"BLUE_COLLAR", "WHITE_COLLAR", "BUSINESS", "STUDENT", "TOURIST", "PENSIONER", "UNEMPLOYED"};
    constexpr std::string_view kPrefix = "GRID_CITIZEN_";
    if (!constant.starts_with(kPrefix)) return -1;
    for (std::size_t i = 0; i < kCitizenKinds; ++i)
        if (constant.substr(kPrefix.size()) == kNames[i]) return static_cast<int>(i);
    return -1;
}

bool Places::any() const {
    const auto filled = [](const auto& a) { return std::any_of(a.begin(), a.end(), [](std::uint16_t n) { return n > 0; }); };
    return filled(homes) || filled(works) || filled(visits);
}

Visit visitKind(std::string_view c) {
    constexpr std::string_view kNames[kVisitKinds] = {"", "SHOPPING", "LEISURE", "GOVERNMENT", "DELIVERY", "EMERGENCY", "HEAVY_INDUSTRIAL",
                                                      "EMERGENCY_INJURY", "EMERGENCY_FIRE", "EMERGENCY_POLICE", "ARMY"};
    constexpr std::string_view kPrefix = "GRID_VISIT_";
    if (!c.starts_with(kPrefix)) return Visit::None;
    const auto* it = std::find(std::begin(kNames) + 1, std::end(kNames), c.substr(kPrefix.size()));
    return it == std::end(kNames) ? Visit::None : static_cast<Visit>(it - std::begin(kNames));
}

Places Places::parse(std::string_view script) {
    Places p;
    const auto add = [](std::uint16_t& place, int n) { place = static_cast<std::uint16_t>(std::clamp(place + n, 0, 65535)); };
    for (const ScriptCall& call : scanCalls(script)) {
        if (call.function == "preventVisitors") {
            for (const std::string& raw : call.raw)
                if (const int kind = citizenKind(raw); kind >= 0) p.barred = static_cast<std::uint8_t>(p.barred | 1u << kind);
            continue;
        }
        if (call.raw.size() < 2) continue;
        const int count = intArg(call, 1), kind = citizenKind(call.raw[0]);
        const auto k = static_cast<std::size_t>(std::max(kind, 0));
        if (call.function == "addHomePlaces" && kind >= 0) add(p.homes[k], count);
        else if (call.function == "addWorkPlaces" && kind >= 0) {
            add(p.works[k], count);
            if (const Visit v = call.raw.size() > 2 ? visitKind(call.raw[2]) : Visit::None; v != Visit::None) {
                p.duties[k].visit = v;
                add(p.duties[k].jobs, count);
            }
        } else if (const Visit v = visitKind(call.raw[0]); call.function == "addVisitPlaces" && v != Visit::None) {
            add(p.visits[static_cast<std::size_t>(v)], count);
            // addVisitPlaces (FUN_100e8500) with four arguments: the opening times.
            if (call.raw.size() > 3) {
                p.open = static_cast<std::uint16_t>(std::clamp(intArg(call, 2), 0, 65535));
                p.period = static_cast<std::uint16_t>(std::clamp(intArg(call, 3), 0, 65535));
            }
        }
    }
    return p;
}

std::string stripComments(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '"') {
            const std::size_t start = i;
            stringLiteral(s, i);
            out += s.substr(start, i - start);
        } else if (s.substr(i, 2) == "//") {
            while (i < s.size() && s[i] != '\n') ++i;
        } else if (s.substr(i, 2) == "/*") {
            const std::size_t end = s.find("*/", i + 2);
            i = end == std::string_view::npos ? s.size() : end + 2;
            out += ' ';
        } else {
            out += s[i++];
        }
    }
    return out;
}

std::vector<ScriptCall> scanCalls(std::string_view source) {
    const std::string s = stripComments(source);
    std::vector<ScriptCall> calls;
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '"') {
            stringLiteral(s, i);
            continue;
        }
        if (s[i] != '.') {
            ++i;
            continue;
        }
        std::size_t j = i + 1;
        while (j < s.size() && isIdent(s[j])) ++j;
        if (j == i + 1 || j >= s.size() || s[j] != '(') {
            i = j;
            continue;
        }
        ScriptCall call{s.substr(i + 1, j - i - 1), {}, {}};
        std::string arg;
        int depth = 1;
        std::size_t k = j + 1;
        while (k < s.size() && depth > 0) {
            const char c = s[k];
            if (c == '"') {
                const std::size_t start = k;
                stringLiteral(s, k);
                arg += s.substr(start, k - start);
                continue;
            }
            if (c == '(' || c == '[') ++depth;
            else if (c == ')' || c == ']') --depth;
            if (depth == 0) break;
            if (c == ',' && depth == 1) {
                call.raw.push_back(trim(arg));
                call.args.push_back(literal(call.raw.back()));
                arg.clear();
            } else {
                arg += c;
            }
            ++k;
        }
        if (const std::string last = trim(arg); !last.empty() || !call.args.empty()) {
            call.raw.push_back(last);
            call.args.push_back(literal(last));
        }
        calls.push_back(std::move(call));
        i = j + 1; // arguments may contain further calls
    }
    return calls;
}

std::string scanAssignment(std::string_view s, std::string_view name) {
    for (std::size_t at = s.find(name); at != std::string_view::npos; at = s.find(name, at + 1)) {
        if (at > 0 && (isIdent(s[at - 1]) || s[at - 1] == '.')) continue;
        std::size_t i = at + name.size();
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i + 1 >= s.size() || s[i] != '=' || s[i + 1] == '=') continue;
        const std::size_t end = s.find(';', i);
        return end == std::string_view::npos ? std::string() : trim(s.substr(i + 1, end - i - 1));
    }
    return {};
}

void ObjectCatalog::add(const Vfs& vfs, const std::string& name, const std::string& mesh) {
    ObjectDef def;
    def.name = name;
    def.meshPath = mesh;
    readMetadata(vfs, stripExtension(mesh) + ".script", def);
    def.walkPath = stripExtension(mesh) + ".bmp";
    def.gridWidth = def.width;
    def.gridLength = def.length;
    // A tram dead end looks and runs as OpenCiM's terminus (the crossover the
    // trams turn on, scripts/make_tram_terminus.py); the item stays the game's.
    if (def.type.ends_with("_TRAM") && !def.stop && mesh.starts_with("metro/objects/tracks/") && mesh.ends_with("_deadend.object")) {
        const std::string stem = mesh.substr(21, mesh.size() - 21 - 15);
        if (const std::string terminus = "addons/opencim/tracks/" + stem + "_terminus.object"; vfs.exists(terminus)) def.meshPath = terminus;
    }
    // The stairs of a metro entrance go down through paved ground: where it is open.
    if (def.tunnel && def.covers && def.paved)
        if (const std::string bmp = stripExtension(mesh) + ".bmp"; vfs.exists(bmp)) try {
                const BmpImage image = BmpImage::parse(vfs.read(bmp));
                def.groundMaskWidth = static_cast<int>(image.width);
                def.groundMaskHeight = static_cast<int>(image.height);
                for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4)
                    def.groundMask.push_back(image.rgba[i] | image.rgba[i + 1] | image.rgba[i + 2]);
            } catch (const std::exception& e) {
                log::warning("mask " + bmp + ": " + e.what());
            }
    // A trailer is painted as the vehicle it belongs to (metro01b with metro01).
    if (const auto it = trailerOf_.find(name); it != trailerOf_.end()) def.trailerTransport = it->second;
    if (def.transport >= 0)
        for (const std::string& t : def.trailers) {
            trailerOf_[t] = def.transport;
            if (const auto d = defs_.find(t); d != defs_.end()) d->second.trailerTransport = def.transport;
        }
    defs_[name] = std::move(def);
}

void ObjectCatalog::addDiagonal(const Vfs& vfs, const std::string& name, const std::string& mesh,
                                const std::string& source, int width, int length, int targetWidth, int targetLength) {
    // Turned from the source even when a mesh of that name is there: the
    // roofad10b to 12b of the game are drawn the other way, and stood across
    // the roofs of its maps.
    ObjectDef def;
    def.name = name;
    def.meshPath = source;
    // loadGridObject with a fallback: the variant's own script when there is
    // one (often its cells cut along the diagonals), else the source's.
    const std::string own = stripExtension(mesh) + ".script";
    const std::string from = vfs.exists(own) ? stripExtension(mesh) : stripExtension(source);
    readMetadata(vfs, from + ".script", def);
    def.generatedDiagonal = true;
    def.walkPath = from + ".bmp"; // read with the script, from the same place
    def.gridWidth = def.width;
    def.gridLength = def.length;
    if (width > 0 && length > 0) {
        def.width = targetWidth ? targetWidth : diagonalSteps(width);
        def.length = targetLength ? targetLength : diagonalSteps(length);
        def.scaleX = static_cast<float>(def.width * kSqrt2 / width);
        def.scaleZ = static_cast<float>(def.length * kSqrt2 / length);
    } else {
        def.width = std::max(1, diagonalSteps(def.width));
        def.length = std::max(1, diagonalSteps(def.length));
    }
    defs_[name] = std::move(def);
}

void ObjectCatalog::addBuilding(const Vfs& vfs, const std::string& category, const std::string& name, const std::string& model,
                                int width, int length, int targetWidth, int targetLength) {
    // environment.script, loadBuilding().
    add(vfs, name, model + ".object");
    const std::string diagonal = model + "b.object";
    if (vfs.exists(diagonal)) add(vfs, name + "b", diagonal);
    else if (width > 0 && length > 0) addDiagonal(vfs, name + "b", diagonal, model + ".object", width, length, targetWidth, targetLength);
    for (const std::string& n : {name, name + "b"})
        if (const auto it = defs_.find(n); it != defs_.end()) it->second.category = category;
}

void ObjectCatalog::addAllLocations(const Vfs& vfs) {
    // Every location of the game and its add-ons: metro/locations/x,
    // metro/location-data/x, addons/y/locations/x...
    std::vector<std::string> locations;
    for (const auto& [key, file] : vfs.files()) {
        if (!key.ends_with("/location.script")) continue;
        const std::string dir = file.path.substr(0, file.path.size() - std::string("/location.script").size());
        const std::string parent = toLower(dir.substr(0, dir.rfind('/')));
        if (!parent.ends_with("/locations") && !parent.ends_with("/location-data")) continue;
        if (toLower(dir) != toLower(location_)) locations.push_back(dir);
    }
    const auto folder = [](const std::string& dir) { return toLower(dir.substr(dir.rfind('/') + 1)); };
    std::sort(locations.begin(), locations.end(), [&](const std::string& a, const std::string& b) { return folder(a) < folder(b); });
    locations.insert(locations.begin(), location_);

    std::unordered_map<std::string, std::string> byModel; // lower-case mesh path, name
    for (const auto& [name, def] : defs_)
        if (!def.category.empty() && !def.generatedDiagonal) byModel.emplace(toLower(def.meshPath), name);
    for (std::size_t l = 0; l < locations.size(); ++l) {
        const std::string place = folder(locations[l]);
        const std::string list = scanAssignment(stripComments(vfs.readText(locations[l] + "/location.script")), "$envsets");
        for (std::size_t i = list.find('"'); i != std::string::npos; i = list.find('"', i)) {
            const std::string script = stringLiteral(list, i);
            if (!vfs.exists(script)) continue;
            for (const ScriptCall& call : scanCalls(vfs.readText(script))) {
                if (call.function != "loadBuilding") continue;
                LocationBuilding b;
                b.location = place;
                b.category = stringArg(call, 0);
                std::string model = stringArg(call, 2);
                if (b.category.empty() || stringArg(call, 1).empty() || model.empty()) continue;
                model = model.front() == '/' ? model.substr(1) : "metro/objects/" + model;
                b.model = "/" + model;
                b.width = intArg(call, 3), b.length = intArg(call, 4), b.targetWidth = intArg(call, 5), b.targetLength = intArg(call, 6);
                if (l == 0) {
                    b.name = stringArg(call, 1);
                } else if (const auto it = byModel.find(toLower(model + ".object")); it != byModel.end()) {
                    b.name = it->second;
                } else {
                    b.name = place + ":" + stringArg(call, 1);
                    b.foreign = true;
                    addBuilding(vfs, b.category, b.name, model, b.width, b.length, b.targetWidth, b.targetLength);
                    byModel.emplace(toLower(model + ".object"), b.name);
                }
                locationBuildings_.push_back(std::move(b));
            }
        }
    }
}

void ObjectCatalog::loadEnvironment(const Vfs& vfs, const std::string& scriptPath) {
    for (const ScriptCall& call : scanCalls(correctVehicleAvailability(scriptPath, vfs.readText(scriptPath)))) {
        if (call.function == "loadGridObject") {
            const std::string name = stringArg(call, 0), mesh = stringArg(call, 1);
            if (name.empty() || mesh.empty()) continue;
            add(vfs, name, mesh);
            if (toLower(mesh).find("/characters/") != std::string::npos) addOnce(pedestrians_, name);
            continue;
        }
        // loadX(category, name, model, ...) or loadX(name, model, ...); these
        // helpers are defined in the game's environment script.
        const bool categorised = call.function == "loadBuilding" || call.function == "loadProp";
        const bool simple = call.function == "loadTree" || call.function == "loadAIVehicle" || call.function == "loadPlayerVehicle";
        if (!categorised && !simple) continue;
        const std::size_t first = categorised ? 1 : 0;
        const std::string name = stringArg(call, first);
        std::string model = stringArg(call, first + 1);
        if (name.empty() || model.empty()) continue;
        model = model.front() == '/' ? model.substr(1) : "metro/objects/" + model;

        add(vfs, name, model + ".object");
        if (call.function == "loadAIVehicle") addOnce(trafficVehicles_, name);
        if (call.function == "loadPlayerVehicle" && call.raw.size() >= 4) {
            PlayerVehicle v{name};
            std::sscanf(call.raw[2].c_str(), "mkdate( %d , %d , %d", &v.fromDay, &v.fromMonth, &v.from);
            std::sscanf(call.raw[3].c_str(), "mkdate( %d , %d , %d", &v.toDay, &v.toMonth, &v.to);
            std::erase_if(playerVehicles_, [&](const PlayerVehicle& other) { return other.name == name; });
            playerVehicles_.push_back(std::move(v));
        }
        if (call.function == "loadBuilding") {
            addBuilding(vfs, stringArg(call, 0), name, model, intArg(call, 3), intArg(call, 4), intArg(call, 5), intArg(call, 6));
            continue;
        }
        const std::string diagonal = model + "b.object";
        if ((call.function == "loadProp" || call.function == "loadTree") && intArg(call, first + 2))
            addDiagonal(vfs, name + "b", diagonal, model + ".object", 0, 0, 0, 0);
        else if (!call.function.ends_with("Vehicle") && vfs.exists(diagonal))
            add(vfs, name + "b", diagonal);
        if (categorised)
            for (const std::string& n : {name, name + "b"})
                if (const auto it = defs_.find(n); it != defs_.end()) it->second.category = stringArg(call, 0);
    }
}

ObjectCatalog ObjectCatalog::forMap(const Vfs& vfs, std::string_view mapPath) {
    ObjectCatalog catalog;
    catalog.location_ = kDefaultLocation;
    const std::string scenario = stripExtension(mapPath) + ".scenario";
    if (vfs.exists(scenario)) {
        const ScriptValue v = literal(scanAssignment(stripComments(vfs.readText(scenario)), "$locationSetup"));
        if (const auto* s = std::get_if<std::string>(&v); s && vfs.exists(*s + "/location.script")) catalog.location_ = *s;
        else log::warning("map has no usable location, using " + catalog.location_);
    }
    return forLocation(vfs, catalog.location_);
}

ObjectCatalog ObjectCatalog::forLocation(const Vfs& vfs, const std::string& location) {
    ObjectCatalog catalog;
    catalog.location_ = vfs.exists(location + "/location.script") ? location : kDefaultLocation;
    // $envsets = [ "a.script", "b.script" ];
    const std::string list = scanAssignment(stripComments(vfs.readText(catalog.location_ + "/location.script")), "$envsets");
    std::vector<std::string> scripts;
    for (std::size_t i = list.find('"'); i != std::string::npos; i = list.find('"', i)) scripts.push_back(stringLiteral(list, i));
    scripts.emplace_back("metro/scripts/environment.script"); // markers, crash and fire effects
    // Add-ons may extend every environment, see addons.script.
    for (const auto& [key, file] : vfs.files())
        if (Vfs::isAddonFile(key, "scripts/environment.script")) scripts.push_back(file.path);

    for (const std::string& script : scripts) {
        try {
            catalog.loadEnvironment(vfs, script);
        } catch (const std::exception& e) {
            log::warning("environment " + script + ": " + e.what());
        }
    }
    try {
        catalog.addAllLocations(vfs);
    } catch (const std::exception& e) {
        log::warning("buildings of the other locations: " + std::string(e.what()));
    }
    log::info("catalog: " + std::to_string(catalog.size()) + " objects from " + catalog.location_);
    return catalog;
}

std::vector<const ObjectDef*> ObjectCatalog::ofType(std::string_view type) const {
    std::vector<const ObjectDef*> out;
    for (const auto& [name, def] : defs_)
        if (def.type == type) out.push_back(&def);
    std::sort(out.begin(), out.end(), [](const ObjectDef* a, const ObjectDef* b) { return a->name < b->name; });
    return out;
}

const ObjectDef* ObjectCatalog::find(const std::string& name) const {
    const auto it = defs_.find(name);
    return it == defs_.end() ? nullptr : &it->second;
}

ObjectDef* ObjectCatalog::edit(const std::string& name) {
    const auto it = defs_.find(name);
    return it == defs_.end() ? nullptr : &it->second;
}

} // namespace ocim
