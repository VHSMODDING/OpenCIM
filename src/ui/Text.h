// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "script/Value.h"
#include "ui/Font.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ocim::ui {

/// Alignment bits of `textAlign`, the engine's ALIGN_* values.
enum Align : int {
    AlignTop = 1,
    AlignMiddle = 2,
    AlignBottom = 4,
    AlignLeft = 8,
    AlignCenter = 16,
    AlignRight = 32,
};

/// `expandPattern(pattern, values...)` of the engine: `%0`..`%9` put a value
/// in, `%%` gives `%`, and `%i` formats a number: `t` and a character
/// separate thousands, `d`, a character and a digit give the decimal
/// separator and how many decimals, `p` and a digit pad with zeros to that
/// many digits, then comes the value's digit (`%it,d.20`, `%it d,20`,
/// `%ip25`). `{n:...}` stays for the control that shows the text.
std::string expandPattern(const std::string& pattern, const std::vector<script::Value>& values);
/// Text that expandPattern gives back unchanged.
std::string escapePattern(const std::string& text);

/// How a control writes: setFont(font, color, width, height, spacing,
/// lineOffset).
struct TextStyle {
    std::shared_ptr<const Font> font;
    std::uint32_t color = 0xFFFFFFFF; ///< ARGB
    float width = 15, height = 15;    ///< size of a cell in pixels
    float spacing = 0;                ///< added after each character
    float lineOffset = 0;             ///< added to each line
};

struct PlacedGlyph {
    int page = 0;
    float x = 0, y = 0, w = 0, h = 0;
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    int format = -1; ///< the n of the {n:...} it is in, -1 outside
    std::uint32_t color = 0; ///< ARGB given by formatText to that format, 0: the control's
    std::size_t index = 0; ///< byte of the text it comes from
};

struct TextLayout {
    std::vector<PlacedGlyph> glyphs;
    float width = 0, height = 0; ///< of the text itself
    int lines = 0;
};

/// Lays text out in a box (`boxWidth` 0: no wrapping), lines broken at '\n'
/// and, when too long, between words (assumed: the engine wraps at the
/// box's width). `{n:text}` marks text as format n; formatText writes
/// `{n#AARRGGBB:text}` to give it a colour.
TextLayout layoutText(const TextStyle& style, const std::string& text, float boxWidth, float boxHeight, int align);

/// formatText(text, colours): each `{n:` gets colours[n] (OpenCiM's mark
/// `{n#AARRGGBB:`); `%` patterns stay for setArg.
std::string colourFormats(const std::string& text, const std::vector<std::uint32_t>& colours);

/// Text without its format marks.
std::string plainText(const std::string& text);

} // namespace ocim::ui
