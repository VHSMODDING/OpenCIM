// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Font.h"

#include "core/ByteReader.h"
#include "core/Error.h"

#include <map>
#include <mutex>

namespace ocim::ui {

namespace {

/// Width and height from a DDS header, without decoding the image.
std::pair<float, float> ddsSize(const Vfs& vfs, const std::string& path) {
    const Bytes b = vfs.read(path);
    ByteReader r(b);
    r.skip(12);
    const float h = static_cast<float>(r.u32());
    const float w = static_cast<float>(r.u32());
    return {w, h};
}

std::string folder(const std::string& dir) {
    std::string d = dir;
    while (!d.empty() && d.front() == '/') d.erase(0, 1);
    while (!d.empty() && d.back() == '/') d.pop_back();
    return d;
}

} // namespace

char32_t nextChar(const std::string& s, std::size_t& at) {
    const auto b = static_cast<unsigned char>(s[at]);
    const std::size_t extra = b >= 0xF0 && b < 0xF8 ? 3 : b >= 0xE0 && b < 0xF0 ? 2 : b >= 0xC0 && b < 0xE0 ? 1 : 0;
    if (extra && at + extra < s.size()) {
        char32_t c = b & (0x3F >> extra);
        bool ok = true;
        for (std::size_t i = 1; i <= extra; ++i) {
            const auto n = static_cast<unsigned char>(s[at + i]);
            if ((n & 0xC0) != 0x80) ok = false;
            c = c << 6 | (n & 0x3F);
        }
        if (ok) {
            at += extra + 1;
            return c;
        }
    }
    ++at;
    return b;
}

void appendUtf8(std::string& out, char32_t c) {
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

const Font::Glyph* Font::glyph(char32_t c) const {
    const auto it = glyphs_.find(c);
    return it == glyphs_.end() ? nullptr : &it->second;
}

std::shared_ptr<const Font> Font::load(const Vfs& vfs, const std::string& dirIn, const std::string& language) {
    static std::mutex mutex;
    static std::map<std::pair<const Vfs*, std::string>, std::shared_ptr<const Font>> cache;
    const std::string dir = folder(dirIn);
    const std::string fnt = dir + "/" + language + ".fnt";
    const bool bm = !language.empty() && vfs.exists(fnt);
    const std::string key = bm ? fnt : dir + "/normal.font";
    std::lock_guard lock(mutex);
    if (const auto it = cache.find({&vfs, key}); it != cache.end()) return it->second;

    auto font = std::make_shared<Font>();
    if (bm) {
        // BMFont binary: "BMF", version 3, then blocks (type u8, size u32).
        const Bytes b = vfs.read(fnt);
        ByteReader r(b);
        if (r.u8() != 'B' || r.u8() != 'M' || r.u8() != 'F' || r.u8() != 3) throw FormatError(fnt + ": not a BMFont file");
        float scaleW = 1, scaleH = 1;
        while (r.remaining() >= 5) {
            const std::uint8_t type = r.u8();
            const std::uint32_t size = r.u32();
            ByteReader block(r.view(size));
            if (type == 2) {
                font->cellHeight = block.u16();
                block.skip(2); // base
                scaleW = block.u16();
                scaleH = block.u16();
            } else if (type == 3) {
                std::string name;
                while (block.remaining()) {
                    const char c = static_cast<char>(block.u8());
                    if (c) {
                        name += c;
                    } else {
                        font->pages.push_back(dir + "/" + name);
                        name.clear();
                    }
                }
            } else if (type == 4) {
                while (block.remaining() >= 20) {
                    const std::uint32_t id = block.u32();
                    Glyph g;
                    const float x = block.u16(), y = block.u16();
                    g.width = block.u16();
                    g.height = block.u16();
                    g.x = block.i16();
                    g.y = block.i16();
                    g.advance = block.i16();
                    g.page = block.u8();
                    block.skip(1);
                    g.u0 = x / scaleW;
                    g.v0 = y / scaleH;
                    g.u1 = (x + g.width) / scaleW;
                    g.v1 = (y + g.height) / scaleH;
                    font->glyphs_[id] = g;
                }
            }
        }
    } else {
        // normal.font: 16 bytes, then for each of the 256 characters its
        // place in normal.dds as left, top, width, height (floats, 0..1).
        // The drawn cell is the whole box: no offset, advance = width.
        const Bytes b = vfs.read(key);
        ByteReader r(b);
        r.skip(16);
        const std::string page = dir + "/normal.dds";
        const auto [w, h] = ddsSize(vfs, page);
        font->pages.push_back(page);
        for (char32_t c = 0; c < 256 && r.remaining() >= 16; ++c) {
            Glyph g;
            g.u0 = r.f32();
            g.v0 = r.f32();
            const float gw = r.f32(), gh = r.f32();
            g.u1 = g.u0 + gw;
            g.v1 = g.v0 + gh;
            g.width = gw * w;
            g.height = gh * h;
            g.advance = g.width;
            if (c == 'A') font->cellHeight = g.height;
            if (gw > 0 && gh > 0) font->glyphs_[c] = g;
        }
        // The 256 cells follow Windows-1252, whose 0x80-0x9F hold the
        // typographic quotes, dashes, ellipsis and euro sign.
        static constexpr char32_t kCp1252[32] = {0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                                 0x2039, 0x0152, 0, 0x017D, 0, 0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                                 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};
        for (char32_t c = 0x80; c < 0xA0; ++c)
            if (const auto it = font->glyphs_.find(c); it != font->glyphs_.end() && kCp1252[c - 0x80]) font->glyphs_[kCp1252[c - 0x80]] = it->second;
    }
    cache[{&vfs, key}] = font;
    return font;
}

} // namespace ocim::ui
