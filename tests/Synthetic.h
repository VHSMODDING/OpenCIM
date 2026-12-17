// SPDX-License-Identifier: GPL-3.0-or-later
// SYNTHETIC DATA. Everything built here is invented for the tests and follows
// the layouts described in docs/formats. Nothing comes from the original game.
#pragma once
#include "core/ByteReader.h"

#include <zlib.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace synthetic {

using ocim::Bytes;

class Writer {
public:
    Writer& u8(unsigned v) { data.push_back(static_cast<std::uint8_t>(v)); return *this; }
    Writer& u16(unsigned v) { return u8(v & 255).u8(v >> 8 & 255); }
    Writer& i16(int v) { return u16(static_cast<unsigned>(v) & 0xFFFF); }
    Writer& u32(std::uint32_t v) { return u16(v & 0xFFFF).u16(v >> 16); }
    Writer& f32(float v) {
        std::uint32_t bits;
        std::memcpy(&bits, &v, sizeof bits);
        return u32(bits);
    }
    Writer& floats(std::initializer_list<float> values) {
        for (const float v : values) f32(v);
        return *this;
    }
    Writer& zeros(std::size_t n) { data.insert(data.end(), n, 0); return *this; }
    Writer& text(std::string_view s) { data.insert(data.end(), s.begin(), s.end()); return *this; }
    Writer& fixed(std::string_view s, std::size_t n) { return text(s).zeros(n - s.size()); }
    Writer& raw(const Bytes& b) { data.insert(data.end(), b.begin(), b.end()); return *this; }
    Writer& chunk(std::uint32_t type, const Writer& body) {
        return u32(type).u32(static_cast<std::uint32_t>(body.data.size())).raw(body.data);
    }
    Bytes data;
};

/// Temporary folder removed at the end of the test.
class TempDir {
public:
    TempDir() {
        static std::atomic<int> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("opencim-test-" + std::to_string(stamp) + "-" + std::to_string(counter++));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    std::filesystem::path write(const std::string& name, const Bytes& content) const {
        const auto file = path / name;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(content.data()), static_cast<std::streamsize>(content.size()));
        return file;
    }
    std::filesystem::path write(const std::string& name, std::string_view content) const {
        return write(name, Bytes(content.begin(), content.end()));
    }

    std::filesystem::path path;
};

enum class Mount { None, Parent, Complete };

/// Builds a GS10 archive.
inline Bytes archive(const std::vector<std::pair<std::string, std::string>>& files, Mount kind = Mount::None, std::string_view mount = {}) {
    Writer location;
    if (kind == Mount::Parent) location.chunk(0x01130000, Writer().fixed(mount, 128));
    if (kind == Mount::Complete) location.chunk(0x01140000, Writer().fixed(mount, 128));

    const std::size_t directorySize = 4 + location.data.size() + files.size() * (8 + 0x90);
    std::size_t offset = 8 + directorySize + 8; // from the root chunk's body
    Writer entries, packed;
    for (const auto& [name, content] : files) {
        uLongf size = compressBound(static_cast<uLong>(content.size()));
        Bytes z(size);
        compress(z.data(), &size, reinterpret_cast<const Bytef*>(content.data()), static_cast<uLong>(content.size()));
        z.resize(size);
        Writer e;
        e.fixed(content.substr(0, 4), 4);
        e.u32(static_cast<std::uint32_t>(offset + packed.data.size())).u32(static_cast<std::uint32_t>(content.size()));
        e.u32(static_cast<std::uint32_t>(size)).fixed(name, 128);
        entries.chunk(0x01120000, e);
        packed.raw(z).zeros((4 - size % 4) % 4);
    }
    Writer directory;
    directory.u32(static_cast<std::uint32_t>(files.size())).raw(location.data).raw(entries.data);
    Writer root;
    root.chunk(0x01100000, directory).chunk(0x01200000, packed);
    Writer body;
    body.chunk(0x01000000, root).chunk(1, Writer().fixed("synthetic test archive", 44));
    return Writer().text("GS10").u32(static_cast<std::uint32_t>(body.data.size())).raw(body.data).data;
}

struct GridItem { unsigned name, rotation, x, z; int height = 512; std::uint32_t parent = 0, flags = 0; };

inline Bytes grid(unsigned width, unsigned depth, const std::vector<std::string>& names, const std::vector<GridItem>& items,
                  int height = 512, unsigned attributes = 0) {
    Writer cells;
    for (unsigned i = 0; i < width * depth; ++i) cells.i16(height).u16(attributes);
    Writer nameTable, itemTable;
    for (const auto& n : names) nameTable.text(n).u8(0);
    for (const GridItem& i : items)
        itemTable.u16(i.name | i.rotation << 14).u16(i.x).i16(i.height).u16(i.z).u32(i.parent).u32(i.flags);
    Writer section;
    section.u32(static_cast<std::uint32_t>(names.size())).u32(static_cast<std::uint32_t>(items.size()));
    section.chunk(0x07020100, nameTable).chunk(0x07020210, itemTable);
    section.chunk(0x07020310, Writer().text("Elm").u8(0).text("Oak Road").zeros(4));
    Writer body;
    body.u32(width).u32(depth).f32(3).u32(4).u32(512).u32(0).chunk(0x07010000, cells).chunk(0x07020000, section);
    return Writer().chunk(0x07000000, body).data;
}

/// One triangle with one material slot, two UV sets and a lane node.
inline Bytes object(std::uint32_t lastIndex = 2) {
    Writer vertices;
    vertices.u32(3);
    for (const float x : {-1.0f, 0.0f, 2.0f}) vertices.floats({x, x * 2, 1, 0, 1, 0}).u32(0xFF112233).floats({0.25f, 0.5f});
    vertices.chunk(0x02011200, Writer().u32(2).floats({0, 0, 0.5f, 0.5f, 1, 1}));
    Writer slot;
    slot.fixed("paint", 32).zeros(24).u32(0).u32(3).u32(0).u32(3);
    Writer mesh;
    mesh.chunk(0x02011000, vertices).chunk(0x02012000, Writer().u32(3).u32(0).u32(1).u32(lastIndex));
    mesh.chunk(0x02013000, Writer().u32(1).chunk(0x02013100, slot));
    Writer body;
    body.fixed("shape", 32).zeros(28).chunk(0x02010000, mesh);
    body.chunk(0x02600000, Writer().u32(0).fixed("s-1", 32).floats({1, 2, 3, 0, 0, 0, 1}));
    return Writer().chunk(0x02000000, body).data;
}

inline Bytes material(unsigned alphaMode, bool cutOut, std::uint32_t flags = 0) {
    Writer map;
    map.u8(0).u8(0xFF).u8(cutOut).u8(alphaMode).u16(0xFFFF).u16(0).fixed("paint.dds", 32);
    Writer body;
    body.fixed("paint", 32).u32(0xFF000000 | flags).zeros(8).u32(0x80808080).zeros(24);
    body.chunk(0x02013110, map).chunk(0x02013120, Writer().zeros(8).fixed("paint_n.dds", 32));
    return Writer().chunk(0x02013100, body).data;
}

inline Writer ddsHeader(unsigned width, unsigned height, unsigned mips, std::string_view code, unsigned bits = 0) {
    Writer w;
    w.text("DDS ").u32(124).u32(0).u32(height).u32(width).zeros(8).u32(mips).zeros(52).fixed(code, 4).u32(bits);
    w.u32(bits ? 0x00FF0000 : 0).zeros(12 + 4 + 4 + 12);
    return w;
}

inline Bytes bmp24(int width, int height, const std::vector<std::uint32_t>& rgb) {
    Writer w;
    w.text("BM").zeros(8).u32(54).u32(40).u32(static_cast<std::uint32_t>(width)).u32(static_cast<std::uint32_t>(height));
    w.u16(1).u16(24).zeros(24);
    const std::size_t columns = static_cast<std::size_t>(width);
    for (std::size_t i = 0; i < rgb.size(); ++i) {
        w.u8(rgb[i] & 255).u8(rgb[i] >> 8 & 255).u8(rgb[i] >> 16 & 255);
        if ((i + 1) % columns == 0) w.zeros((4 - columns * 3 % 4) % 4);
    }
    return w.data;
}

} // namespace synthetic
