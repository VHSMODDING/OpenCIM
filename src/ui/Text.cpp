// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Text.h"

#include <cctype>
#include <cmath>
#include <cstdio>

namespace ocim::ui {

namespace {

// `%i` prints an integer; `d` puts the decimal separator that many digits
// from the right, so amounts kept in cents (all the game's money) print as
// 18 000,00 from 1800000. Read from the patterns and the values the scripts
// give them.
std::string formatNumber(std::int64_t v, char thousands, char decimal, int decimals, int pad) {
    const bool negative = v < 0;
    const auto total = static_cast<unsigned long long>(negative ? -v : v);
    unsigned long long scale = 1;
    for (int i = 0; i < decimals; ++i) scale *= 10;
    std::string digits = std::to_string(total / scale);
    while (static_cast<int>(digits.size()) < pad) digits.insert(0, "0");
    std::string out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (thousands && i > 0 && (digits.size() - i) % 3 == 0) out += thousands;
        out += digits[i];
    }
    if (decimals > 0) {
        std::string frac = std::to_string(total % scale);
        while (static_cast<int>(frac.size()) < decimals) frac.insert(0, "0");
        out += decimal ? decimal : '.';
        out += frac;
    }
    return (negative && total != 0 ? "-" : "") + out;
}

} // namespace

std::string expandPattern(const std::string& p, const std::vector<script::Value>& values) {
    std::string out;
    const auto value = [&](char digit) -> const script::Value* {
        const auto i = static_cast<std::size_t>(digit - '0');
        return i < values.size() ? &values[i] : nullptr;
    };
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (p[i] != '%' || i + 1 >= p.size()) {
            out += p[i];
            continue;
        }
        const char c = p[i + 1];
        if (c == '%') {
            out += '%';
            ++i;
        } else if (c == '!') {
            // %!NN: the value of two digits (FUN_100a9cb0), as the time bar's actions use.
            if (i + 3 < p.size() && std::isdigit(static_cast<unsigned char>(p[i + 2])) && std::isdigit(static_cast<unsigned char>(p[i + 3]))) {
                const auto n = static_cast<std::size_t>((p[i + 2] - '0') * 10 + (p[i + 3] - '0'));
                if (n < values.size()) out += values[n].toString();
            }
            i += 3;
        } else if (c >= '0' && c <= '9') {
            if (const auto* v = value(c)) out += v->toString();
            ++i;
        } else if (c == 'i') {
            std::size_t j = i + 2;
            char thousands = 0, decimal = '.';
            int decimals = 0, pad = 0;
            for (;;) {
                if (j + 1 < p.size() && p[j] == 't') {
                    thousands = p[j + 1];
                    j += 2;
                } else if (j + 2 < p.size() && p[j] == 'd' && p[j + 2] >= '0' && p[j + 2] <= '9') {
                    decimal = p[j + 1];
                    decimals = p[j + 2] - '0';
                    j += 3;
                } else if (j + 1 < p.size() && p[j] == 'p' && p[j + 1] >= '0' && p[j + 1] <= '9') {
                    pad = p[j + 1] - '0';
                    j += 2;
                } else {
                    break;
                }
            }
            if (j < p.size() && p[j] >= '0' && p[j] <= '9') {
                if (const auto* v = value(p[j])) out += formatNumber(v->toInt(), thousands, decimal, decimals, pad);
                i = j;
            } else {
                out += '%';
            }
        } else {
            out += '%';
        }
    }
    return out;
}

std::string escapePattern(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c == '%') out += '%';
        out += c;
    }
    return out;
}

namespace {

/// `{n:` or `{n#AARRGGBB:` at i: its end (after ':'), n and colour.
bool formatMark(const std::string& text, std::size_t i, std::size_t& end, int& n, std::uint32_t& colour) {
    if (text[i] != '{' || i + 2 >= text.size() || !std::isdigit(static_cast<unsigned char>(text[i + 1]))) return false;
    std::size_t j = i + 1;
    n = 0;
    while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) n = n * 10 + (text[j++] - '0');
    colour = 0;
    if (j < text.size() && text[j] == '#' && j + 9 < text.size()) {
        colour = static_cast<std::uint32_t>(std::stoul(text.substr(j + 1, 8), nullptr, 16));
        j += 9;
    }
    if (j >= text.size() || text[j] != ':') return false;
    end = j + 1;
    return true;
}

} // namespace

std::string colourFormats(const std::string& text, const std::vector<std::uint32_t>& colours) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::size_t end = 0;
        int n = 0;
        std::uint32_t c = 0;
        if (formatMark(text, i, end, n, c) && c == 0 && n >= 0 && static_cast<std::size_t>(n) < colours.size()) {
            char mark[24];
            std::snprintf(mark, sizeof mark, "{%d#%08X:", n, colours[static_cast<std::size_t>(n)]);
            out += mark;
            i = end - 1;
            continue;
        }
        out += text[i];
    }
    return out;
}

std::string plainText(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::size_t end = 0;
        int n = 0;
        std::uint32_t c = 0;
        if (formatMark(text, i, end, n, c)) {
            i = end - 1;
            continue;
        }
        if (text[i] == '}') continue;
        out += text[i];
    }
    return out;
}

TextLayout layoutText(const TextStyle& style, const std::string& text, float boxWidth, float boxHeight, int align) {
    TextLayout out;
    if (!style.font || text.empty()) return out;
    const Font& font = *style.font;
    const float sy = style.height / font.cellHeight;
    const float sx = style.width / font.cellHeight;
    const float lineHeight = style.height + style.lineOffset;

    // Characters with their format, then lines.
    struct Ch {
        char32_t c;
        int format;
        std::uint32_t colour;
        std::size_t index;
    };
    std::vector<Ch> chars;
    std::vector<std::pair<int, std::uint32_t>> formats;
    for (std::size_t i = 0; i < text.size();) {
        std::size_t end = 0;
        int n = 0;
        std::uint32_t colour = 0;
        if (formatMark(text, i, end, n, colour)) {
            formats.emplace_back(n, colour);
            i = end;
            continue;
        }
        if (text[i] == '}' && !formats.empty()) {
            formats.pop_back();
            ++i;
            continue;
        }
        const std::size_t at = i;
        const char32_t c = nextChar(text, i);
        chars.push_back({c, formats.empty() ? -1 : formats.back().first, formats.empty() ? 0u : formats.back().second, at});
    }
    const auto advance = [&](char32_t c) {
        const Font::Glyph* g = font.glyph(c);
        if (!g) g = font.glyph('?');
        return g ? g->advance * sx + style.spacing : 0.0f;
    };

    std::vector<std::pair<std::size_t, std::size_t>> lines; // [begin, end)
    std::size_t begin = 0;
    while (begin <= chars.size()) {
        float w = 0;
        std::size_t end = begin, lastSpace = std::string::npos;
        while (end < chars.size() && chars[end].c != '\n') {
            const float a = advance(chars[end].c);
            if (boxWidth > 0 && w + a > boxWidth && end > begin) break;
            if (chars[end].c == ' ') lastSpace = end;
            w += a;
            ++end;
        }
        if (end < chars.size() && chars[end].c != '\n') {
            // Too long: back to the last space when there is one.
            if (lastSpace != std::string::npos && lastSpace > begin) {
                lines.emplace_back(begin, lastSpace);
                begin = lastSpace + 1;
            } else {
                lines.emplace_back(begin, end);
                begin = end;
            }
            continue;
        }
        lines.emplace_back(begin, end);
        if (end >= chars.size()) break;
        begin = end + 1;
    }

    out.lines = static_cast<int>(lines.size());
    out.height = static_cast<float>(lines.size()) * lineHeight;
    float top = 0;
    if (align & AlignMiddle) top = std::floor((boxHeight - out.height) * 0.5f + style.lineOffset * 0.5f);
    else if (align & AlignBottom) top = boxHeight - out.height;
    for (std::size_t l = 0; l < lines.size(); ++l) {
        const auto [b, e] = lines[l];
        float w = 0;
        for (std::size_t i = b; i < e; ++i) w += advance(chars[i].c);
        if (e > b) w -= style.spacing;
        out.width = std::max(out.width, w);
        float x = 0;
        if (align & AlignCenter) x = std::floor((boxWidth - w) * 0.5f);
        else if (align & AlignRight) x = boxWidth - w;
        const float y = top + static_cast<float>(l) * lineHeight;
        for (std::size_t i = b; i < e; ++i) {
            const Font::Glyph* g = font.glyph(chars[i].c);
            if (!g) g = font.glyph('?');
            if (g && chars[i].c != ' ') {
                PlacedGlyph p;
                p.page = g->page;
                p.x = x + g->x * sx;
                p.y = y + g->y * sy;
                p.w = g->width * sx;
                p.h = g->height * sy;
                p.u0 = g->u0;
                p.v0 = g->v0;
                p.u1 = g->u1;
                p.v1 = g->v1;
                p.format = chars[i].format;
                p.color = chars[i].colour;
                p.index = chars[i].index;
                out.glyphs.push_back(p);
            }
            x += advance(chars[i].c);
        }
    }
    return out;
}

} // namespace ocim::ui
