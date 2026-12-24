// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/GraphicsSettings.h"

#include <algorithm>
#include <cstdlib>
#include <optional>

namespace ocim {
namespace {

struct Span {
    std::size_t line, lineEnd, value, valueEnd;
};

/// The line `$name = value;`, if there is one.
std::optional<Span> find(std::string_view text, std::string_view name) {
    const auto blank = [](char c) { return c == ' ' || c == '\t'; };
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        std::size_t p = at;
        while (p < end && blank(text[p])) ++p;
        if (p < end && text[p] == '$' && text.substr(p + 1, name.size()) == name) {
            p += 1 + name.size();
            while (p < end && blank(text[p])) ++p;
            if (p < end && text[p] == '=') {
                const std::size_t semicolon = std::min(text.find(';', p), end);
                return Span{at, end, p + 1, semicolon};
            }
        }
        at = end + 1;
    }
    return std::nullopt;
}

std::optional<std::string> valueOf(std::string_view text, std::string_view name) {
    const auto s = find(text, name);
    if (!s) return std::nullopt;
    std::string v(text.substr(s->value, s->valueEnd - s->value));
    std::erase_if(v, [](char c) { return c == ' ' || c == '\t' || c == '\r'; });
    return v;
}

void write(std::string& text, std::string_view name, const std::string& value) {
    const std::string line = "$" + std::string(name) + " = " + value + ";";
    if (const auto s = find(text, name)) {
        text.replace(s->line, s->lineEnd - s->line, line);
        return;
    }
    if (!text.empty() && text.back() != '\n') text += '\n';
    text += line + "\n";
}

} // namespace

WindowSettings WindowSettings::fromScript(std::string_view script) {
    WindowSettings window;
    if (const auto v = valueOf(script, "fullscreen")) window.fullscreen = *v != "false" && *v != "0";
    // Zero means the game has not selected a resolution yet.
    if (const auto v = valueOf(script, "screenwidth"); v && std::atoi(v->c_str()) > 0)
        window.width = std::max(320, std::atoi(v->c_str()));
    if (const auto v = valueOf(script, "screenheight"); v && std::atoi(v->c_str()) > 0)
        window.height = std::max(240, std::atoi(v->c_str()));
    return window;
}

void GraphicsSettings::read(std::string_view script) {
    const auto number = [&](const char* name, int& out, int low, int high) {
        if (const auto v = valueOf(script, name); v && !v->empty()) out = std::clamp(static_cast<int>(std::strtod(v->c_str(), nullptr)), low, high);
    };
    const auto flag = [&](const char* name, bool& out) {
        if (const auto v = valueOf(script, name); v && !v->empty()) out = *v != "false" && *v != "0";
    };
    number("shadows", shadows, 0, 2);
    number("antialiasing", antialiasing, 0, 6);
    number("anisotropy", anisotropy, 0, 32);
    flag("vsync", vsync);
    flag("lightModels", lightModels);
    flag("adaptiveResolution", adaptiveResolution);
    number("renderScale", renderScale, 50, 100);
    number("agentDistance", agentDistance, 100, 400);
    flag("waterReflections", waterReflections);
    flag("bloom", bloom);
    if (const auto v = valueOf(script, "saturation"); v && !v->empty())
        saturation = std::clamp(static_cast<float>(std::strtod(v->c_str(), nullptr)), 0.0f, 1.0f);
}

std::string GraphicsSettings::writeTo(std::string script) const {
    write(script, "shadows", std::to_string(shadows));
    write(script, "antialiasing", std::to_string(antialiasing));
    write(script, "anisotropy", std::to_string(anisotropy));
    write(script, "vsync", vsync ? "true" : "false");
    write(script, "lightModels", lightModels ? "true" : "false");
    write(script, "adaptiveResolution", adaptiveResolution ? "true" : "false");
    write(script, "renderScale", std::to_string(renderScale));
    write(script, "agentDistance", std::to_string(agentDistance));
    write(script, "waterReflections", waterReflections ? "true" : "false");
    return script;
}

} // namespace ocim
