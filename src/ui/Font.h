// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vfs/Vfs.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ocim::ui {

/// A bitmap font of the game: a folder with `normal.font` (the 256 first
/// characters, places in `normal.dds`) and, for some languages, `<lang>.fnt`
/// (BMFont binary, version 3) with its own pages. See docs/formats/fonts.md.
class Font {
public:
    struct Glyph {
        int page = 0;
        float u0 = 0, v0 = 0, u1 = 0, v1 = 0; ///< in the page, 0..1
        float width = 0, height = 0;          ///< pixels of the page
        float x = 0, y = 0;                   ///< offset from the pen (BMFont)
        float advance = 0;                    ///< pixels of the page
    };

    /// Loads `dir` for `language` (a `.fnt` of that name when the folder has
    /// one, else normal.font). Throws FormatError when there is neither.
    static std::shared_ptr<const Font> load(const Vfs& vfs, const std::string& dir, const std::string& language);

    /// The texture of each page.
    std::vector<std::string> pages;
    /// Height of a line in pixels of the page: setFont's height draws it.
    float cellHeight = 1;
    const Glyph* glyph(char32_t c) const;

private:
    std::unordered_map<char32_t, Glyph> glyphs_;
};

/// The next character of UTF-8 text; bytes that are not UTF-8 count as
/// Latin-1. Moves `at`.
char32_t nextChar(const std::string& text, std::size_t& at);
void appendUtf8(std::string& out, char32_t c);

} // namespace ocim::ui
