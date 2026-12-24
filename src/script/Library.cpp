// SPDX-License-Identifier: GPL-3.0-or-later
#include "script/Library.h"

#include "script/Code.h"
#include "script/Interpreter.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

namespace ocim::script {

namespace {

using Args = std::vector<Value>;

const Value& arg(const Args& a, std::size_t i) {
    static const Value none;
    return i < a.size() ? a[i] : none;
}

std::mt19937& rng() {
    static std::mt19937 r(std::random_device{}());
    return r;
}

std::shared_ptr<List> needList(const Value& v, const char* fn) {
    const auto l = v.list();
    if (!l) throw ScriptError(std::string(fn) + ": not a list");
    return l;
}

/// Variable names given one by one or as a list.
std::vector<std::string> names(const Args& a, std::size_t from) {
    std::vector<std::string> out;
    for (std::size_t i = from; i < a.size(); ++i) {
        if (const auto l = a[i].list())
            for (const Value& v : l->items) out.push_back(v.toString());
        else
            out.push_back(a[i].toString());
    }
    return out;
}

/// Writes the script the object came from into a file, with `$name = value;`
/// for each variable: a line already there for the variable is replaced, others
/// are added at the end (assumed layout: the game's own files have one variable
/// per line). That the object's own script is the start, functions and all, is
/// assumed: scenario.script saves a scenario this way and later calls its
/// functions from the saved file, then makes that file the object's script.
void exportTo(Interpreter& in, const std::shared_ptr<Object>& o, const std::string& file, const std::vector<std::string>& vars) {
    if (!in.writer) throw ScriptError("cannot write " + file);
    const auto bare = [](const std::string& f) { return f.starts_with('/') ? f.substr(1) : f; };
    const std::string path = bare(file);
    std::optional<std::string> source;
    if (const auto so = std::dynamic_pointer_cast<ScriptObject>(o); so && !so->scriptFilename.empty() && in.reader)
        source = in.reader(bare(so->scriptFilename));
    if (!source && in.reader) source = in.reader(path);
    std::string text = source.value_or("");
    for (const std::string& n : vars) {
        const auto v = o->variables.find(n);
        if (v == o->variables.end()) continue;
        const std::string line = "$" + n + " = " + toSource(v->second) + ";";
        bool replaced = false;
        std::size_t at = 0;
        while (at < text.size()) {
            const std::size_t end = std::min(text.find('\n', at), text.size());
            std::size_t p = at;
            while (p < end && (text[p] == ' ' || text[p] == '\t')) ++p;
            if (text.compare(p, n.size() + 1, "$" + n) == 0) {
                std::size_t q = p + n.size() + 1;
                while (q < end && (text[q] == ' ' || text[q] == '\t')) ++q;
                if (q < end && text[q] == '=' && (q + 1 >= end || text[q + 1] != '=')) {
                    text.replace(at, end - at, line);
                    replaced = true;
                    break;
                }
            }
            at = end + 1;
        }
        if (!replaced) {
            if (!text.empty() && text.back() != '\n') text += '\n';
            text += line + "\n";
        }
    }
    if (!in.writer(path, text, false)) throw ScriptError("cannot write " + file);
}

/// Upper or lower case of UTF-8 text, for ASCII, Latin-1, Latin Extended-A
/// (Polish) and Cyrillic (Russian) letters.
std::string changeCase(const std::string& s, bool upper) {
    std::string out;
    for (std::size_t i = 0; i < s.size();) {
        const auto b = static_cast<unsigned char>(s[i]);
        std::size_t n = b < 0x80 ? 1 : b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        if (i + n > s.size()) n = 1;
        char32_t c = n == 1 ? b : (b & (0x7F >> n));
        for (std::size_t k = 1; k < n; ++k) c = c << 6 | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        i += n;
        if (upper) {
            if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) c -= 0x20;
            else if (c == 0xFF) c = 0x178;
            else if (c >= 0x100 && c <= 0x17F && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17F) {
                const bool odd = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
                if (odd ? (c % 2 == 0) : (c % 2 == 1)) --c;
            } else if (c >= 0x430 && c <= 0x44F) c -= 0x20;
            else if (c >= 0x450 && c <= 0x45F) c -= 0x50;
        } else {
            if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)) c += 0x20;
            else if (c >= 0x100 && c <= 0x17F && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17F) {
                const bool odd = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
                if (odd ? (c % 2 == 1) : (c % 2 == 0)) ++c;
            } else if (c >= 0x410 && c <= 0x42F) c += 0x20;
            else if (c >= 0x400 && c <= 0x40F) c += 0x50;
        }
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | c >> 6);
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | c >> 12);
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | c >> 18);
            out += static_cast<char>(0x80 | (c >> 12 & 0x3F));
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

std::string number(double d) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.9g", d);
    std::string s = buf;
    if (s.find_first_of(".eEn") == std::string::npos) s += ".0";
    return s;
}

} // namespace

std::string toSource(const Value& v) {
    switch (v.type()) {
    case Value::Type::Null:
    case Value::Type::Undefined: return "null";
    case Value::Type::Bool: return v.truthy() ? "true" : "false";
    case Value::Type::Int: return std::to_string(v.toInt());
    case Value::Type::Float: return number(v.toFloat());
    case Value::Type::String: {
        std::string out = "\"";
        for (const char c : v.string()) {
            if (c == '"' || c == '\\') out += '\\';
            if (c == '\n') out += "\\n";
            else out += c;
        }
        return out + "\"";
    }
    case Value::Type::List: {
        std::string out = "[";
        const auto l = v.list();
        for (std::size_t i = 0; i < l->items.size(); ++i) out += (i ? ", " : "") + toSource(l->items[i]);
        return out + "]";
    }
    case Value::Type::Map: {
        std::string out = "map [";
        const auto m = v.map();
        for (std::size_t i = 0; i < m->items.size(); ++i)
            out += (i ? ", " : "") + toSource(m->items[i].first) + ", " + toSource(m->items[i].second);
        return out + "]";
    }
    case Value::Type::Object: return v.object() ? v.object()->source() : "null";
    default: return "null";
    }
}

void installLibrary(Interpreter& in) {
    // Text.
    in.define("string", [](Interpreter&, const Args& a) { return Value(arg(a, 0).toString()); });
    in.define("int", [](Interpreter&, const Args& a) { return Value(arg(a, 0).toInt()); });
    in.define("float", [](Interpreter&, const Args& a) { return Value(arg(a, 0).toFloat()); });
    in.define("bool", [](Interpreter&, const Args& a) { return Value(arg(a, 0).truthy()); });
    in.define("uppercase", [](Interpreter&, const Args& a) { return Value(changeCase(arg(a, 0).toString(), true)); });
    in.define("lowercase", [](Interpreter&, const Args& a) { return Value(changeCase(arg(a, 0).toString(), false)); });
    in.define("findstr", [](Interpreter&, const Args& a) {
        const std::size_t p = arg(a, 0).toString().find(arg(a, 1).toString());
        return Value(p == std::string::npos ? std::int64_t{-1} : static_cast<std::int64_t>(p));
    });
    in.define("substr", [](Interpreter&, const Args& a) {
        const std::string s = arg(a, 0).toString();
        const auto from = static_cast<std::size_t>(std::clamp<std::int64_t>(arg(a, 1).toInt(), 0, static_cast<std::int64_t>(s.size())));
        // A negative length (findstr found nothing) takes the rest.
        if (a.size() < 3 || a[2].toInt() < 0) return Value(s.substr(from));
        return Value(s.substr(from, static_cast<std::size_t>(a[2].toInt())));
    });
    in.define("replacestr", [](Interpreter&, const Args& a) {
        std::string s = arg(a, 0).toString();
        const std::string from = arg(a, 1).toString(), to = arg(a, 2).toString();
        if (from.empty()) return Value(s);
        for (std::size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + to.size())) s.replace(p, from.size(), to);
        return Value(s);
    });
    in.define("trimFirstLines", [](Interpreter&, const Args& a) {
        // Keeps the last lines, at most the number given.
        std::string s = arg(a, 0).toString();
        const std::int64_t keep = arg(a, 1).toInt();
        std::int64_t lines = std::count(s.begin(), s.end(), '\n') + (!s.empty() && s.back() != '\n');
        std::size_t at = 0;
        while (lines > keep && at < s.size()) {
            at = s.find('\n', at);
            at = at == std::string::npos ? s.size() : at + 1;
            --lines;
        }
        return Value(s.substr(at));
    });
    // The Russian version shows names in Cyrillic; the others keep them.
    in.define("latinToRussian", [](Interpreter&, const Args& a) { return Value(arg(a, 0).toString()); });

    // Lists and maps.
    in.define("array_splice", [](Interpreter&, const Args& a) {
        const auto l = needList(arg(a, 0), "array_splice");
        const auto n = static_cast<std::int64_t>(l->items.size());
        const std::int64_t from = std::clamp<std::int64_t>(arg(a, 1).toInt(), 0, n);
        const std::int64_t count = std::clamp<std::int64_t>(a.size() > 2 ? a[2].toInt() : n - from, 0, n - from);
        l->items.erase(l->items.begin() + from, l->items.begin() + from + count);
        return Value();
    });
    in.define("array_erase", [](Interpreter&, const Args& a) {
        const auto l = needList(arg(a, 0), "array_erase");
        const auto it = std::find(l->items.begin(), l->items.end(), arg(a, 1));
        const bool found = it != l->items.end();
        if (found) l->items.erase(it);
        return Value(found);
    });
    in.define("array_shuffle", [](Interpreter&, const Args& a) {
        const auto l = needList(arg(a, 0), "array_shuffle");
        std::shuffle(l->items.begin(), l->items.end(), rng());
        return Value();
    });
    in.define("map_erase", [](Interpreter&, const Args& a) {
        const auto m = arg(a, 0).map();
        if (!m) throw ScriptError("map_erase: not a map");
        return Value(m->erase(arg(a, 1)));
    });

    // Maths.
    in.define("abs", [](Interpreter&, const Args& a) {
        const Value& v = arg(a, 0);
        return v.type() == Value::Type::Int ? Value(std::abs(v.toInt())) : Value(std::fabs(v.toFloat()));
    });
    in.define("sign", [](Interpreter&, const Args& a) {
        const double d = arg(a, 0).toFloat();
        return Value(static_cast<std::int64_t>((d > 0) - (d < 0)));
    });
    const auto pick = [](bool larger) {
        return [larger](Interpreter&, const Args& a) {
            if (a.empty()) return Value();
            Value best = a[0];
            for (std::size_t i = 1; i < a.size(); ++i)
                if (larger ? a[i].toFloat() > best.toFloat() : a[i].toFloat() < best.toFloat()) best = a[i];
            return best;
        };
    };
    in.define("max", pick(true));
    in.define("min", pick(false));
    in.define("clamp", [](Interpreter&, const Args& a) {
        const Value& v = arg(a, 0);
        if (v.toFloat() < arg(a, 1).toFloat()) return arg(a, 1);
        if (v.toFloat() > arg(a, 2).toFloat()) return arg(a, 2);
        return v;
    });
    in.define("pow", [](Interpreter&, const Args& a) { return Value(std::pow(arg(a, 0).toFloat(), arg(a, 1).toFloat())); });
    in.define("sin", [](Interpreter&, const Args& a) { return Value(std::sin(arg(a, 0).toFloat())); });
    in.define("cos", [](Interpreter&, const Args& a) { return Value(std::cos(arg(a, 0).toFloat())); });
    in.define("tan", [](Interpreter&, const Args& a) { return Value(std::tan(arg(a, 0).toFloat())); });
    // The angle of the point (x, y).
    in.define("arg", [](Interpreter&, const Args& a) { return Value(std::atan2(arg(a, 1).toFloat(), arg(a, 0).toFloat())); });
    // random(): 0 to 1; random(n): a whole number below n; random(a, b):
    // between a and b.
    in.define("random", [](Interpreter&, const Args& a) {
        std::uniform_real_distribution<double> unit(0.0, 1.0);
        if (a.empty()) return Value(unit(rng()));
        if (a.size() == 1 && a[0].type() == Value::Type::Int) {
            const std::int64_t n = a[0].toInt();
            if (n <= 0) return Value(std::int64_t{0});
            return Value(std::uniform_int_distribution<std::int64_t>(0, n - 1)(rng()));
        }
        const double lo = a.size() == 1 ? 0.0 : a[0].toFloat(), hi = a.size() == 1 ? a[0].toFloat() : a[1].toFloat();
        return Value(lo + (hi - lo) * unit(rng()));
    });

    // The rest.
    in.define("print", [](Interpreter& in, const Args& a) {
        if (in.log) in.log(arg(a, 0).toString());
        return Value();
    });
    in.define("export_variant", [](Interpreter&, const Args& a) { return Value(toSource(arg(a, 0))); });
    in.define("getenv", [](Interpreter&, const Args& a) {
        const char* v = std::getenv(arg(a, 0).toString().c_str());
        return Value(std::string(v ? v : ""));
    });
    in.define("setRunSpeed", [](Interpreter& in, const Args& a) {
        in.setRunSpeed(arg(a, 0).toString(), arg(a, 1).toFloat());
        return Value();
    });
    in.define("fappend", [](Interpreter& in, const Args& a) {
        return Value(in.writer && in.writer(arg(a, 0).toString(), arg(a, 1).toString(), true));
    });
    in.define("freset", [](Interpreter& in, const Args& a) { return Value(in.writer && in.writer(arg(a, 0).toString(), "", false)); });
}

bool commonMethod(Interpreter& in, const std::shared_ptr<Object>& o, const std::string& n, const Args& a, Value& result) {
    if (n == "className") {
        result = Value(o->className());
    } else if (n == "hasMember") {
        try {
            o->get(in, arg(a, 0).toString());
            result = Value(true);
        } catch (const ScriptError&) {
            result = Value(false);
        }
    } else if (n == "getMember") {
        const std::string m = arg(a, 0).toString();
        result = in.method(o, m);
        if (result.isNull()) result = o->get(in, m);
    } else if (n == "getVariable") {
        const auto it = o->variables.find(arg(a, 0).toString());
        result = it == o->variables.end() ? Value::undefined() : it->second;
    } else if (n == "setVariable") {
        o->variables[arg(a, 0).toString()] = arg(a, 1);
        result = arg(a, 1);
    } else if (n == "listVariables") {
        auto l = std::make_shared<List>();
        for (const auto& [k, v] : o->variables) l->items.emplace_back(k);
        std::sort(l->items.begin(), l->items.end(), [](const Value& x, const Value& y) { return x.string() < y.string(); });
        result = Value(l);
    } else if (n == "mergeVariables") {
        // Adds the other's variables this one lacks (assumed: the strings
        // of a language fall back on English ones).
        if (const auto other = arg(a, 0).object())
            for (const auto& [k, v] : other->variables) o->variables.try_emplace(k, v);
        result = Value();
    } else if (n == "getFunction") {
        // Missing: undefined, scripts test it (`if (!defined $f) return;`).
        // Only the object's own script: scenario.script's callFunction asks
        // each part of a scenario for its own, and a script loaded by
        // another sees that one's functions too.
        const std::string name = arg(a, 0).toString();
        result = o->unit && o->unit->named.contains(name) ? in.method(o, name) : Value::undefined();
        if (result.isNull()) result = Value::undefined();
    } else if (n == "exportVariables") {
        const auto so = std::dynamic_pointer_cast<ScriptObject>(o);
        if (!so || so->scriptFilename.empty()) throw ScriptError("exportVariables: no file");
        exportTo(in, o, so->scriptFilename, names(a, 0));
        result = Value();
    } else if (n == "exportVariablesTo") {
        exportTo(in, o, arg(a, 0).toString(), names(a, 1));
        result = Value();
    } else {
        return false;
    }
    return true;
}

} // namespace ocim::script
