// SPDX-License-Identifier: GPL-3.0-or-later
#include "vfs/GsArchive.h"

#include <zlib.h>

namespace ocim {
namespace {

constexpr std::uint32_t kMagic = 0x30315347; // "GS10"
constexpr std::uint32_t kRootChunk = 0x01000000;
constexpr std::uint32_t kDirectoryChunk = 0x01100000;
constexpr std::uint32_t kEntryChunk = 0x01120000;
constexpr std::uint32_t kParentChunk = 0x01130000;
constexpr std::uint32_t kMountChunk = 0x01140000;
constexpr std::uint32_t kDataChunk = 0x01200000;

constexpr std::uint64_t kRootBody = 16;      // entry offsets are relative to the root chunk's body
constexpr std::uint32_t kMinEntryBody = 17;  // magic, offset, two sizes, at least one name byte
constexpr std::uint32_t kMaxEntrySize = 1u << 30;

} // namespace

GsArchive::GsArchive(const std::filesystem::path& path) : path_(path), file_(path, std::ios::binary) {
    if (!file_) throw FormatError("cannot open " + path.string());
    const std::uint64_t fileSize = std::filesystem::file_size(path);

    Bytes header(24);
    if (!file_.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size())))
        throw FormatError("not a GS archive: file too short");
    ByteReader h(header);
    if (h.u32() != kMagic) throw FormatError("not a GS archive: bad magic");
    if (h.u32() + std::uint64_t(8) != fileSize) throw FormatError("GS archive is truncated or has trailing data");
    if (h.u32() != kRootChunk) throw FormatError("GS archive: unexpected root chunk");
    const std::uint64_t rootEnd = kRootBody + h.u32();
    if (rootEnd > fileSize) throw FormatError("GS archive: root chunk exceeds the file");
    if (h.u32() != kDirectoryChunk) throw FormatError("GS archive: directory expected");
    const std::uint32_t dirSize = h.u32();
    const std::uint64_t dataChunk = header.size() + std::uint64_t(dirSize);
    if (dataChunk + 8 > rootEnd) throw FormatError("GS archive: directory exceeds the file");

    Bytes dir(std::size_t(dirSize) + 8); // plus the header of the data chunk
    if (!file_.read(reinterpret_cast<char*>(dir.data()), static_cast<std::streamsize>(dir.size())))
        throw FormatError("GS archive: cannot read the directory");

    // Archives without a location chunk (metro.gs) mount under their own name.
    mountPoint_ = path.stem().string() + "/";
    const std::uint64_t dataBegin = dataChunk + 8;

    ByteReader d(ByteView(dir).first(dirSize));
    const std::uint32_t count = d.u32();
    if (count > dirSize / (8 + kMinEntryBody)) throw FormatError("GS archive: impossible entry count");
    entries_.reserve(count);
    while (!d.atEnd()) {
        const std::uint32_t type = d.u32();
        const std::uint32_t size = d.u32();
        ByteReader body(d.view(size));
        if (type == kParentChunk) {
            mountPoint_ = body.fixedString(size) + path.stem().string() + "/";
            located_ = true;
        } else if (type == kMountChunk) {
            mountPoint_ = body.fixedString(size);
            located_ = true;
        } else if (type == kEntryChunk) {
            if (size < kMinEntryBody) throw FormatError("GS archive: short directory entry");
            Entry e;
            body.skip(4); // copy of the first four uncompressed bytes
            e.offset = kRootBody + body.u32();
            e.size = body.u32();
            e.packedSize = body.u32();
            e.name = body.fixedString(body.remaining());
            if (e.name.empty() || e.offset < dataBegin || e.offset + e.packedSize > rootEnd || e.size > kMaxEntrySize)
                throw FormatError("GS archive: invalid directory entry '" + e.name + "'");
            entries_.push_back(std::move(e));
        } else {
            throw FormatError("GS archive: unknown directory chunk");
        }
    }
    if (entries_.size() != count) throw FormatError("GS archive: entry count mismatch");

    // The game's archives end their data with the root. Some of the community's
    // declare a data chunk a little short (Line Statistics Plus: 16 bytes); the
    // entries, checked above, stay within the root, which is what reading needs.
    ByteReader tail(ByteView(dir).subspan(dirSize));
    if (tail.u32() != kDataChunk || dataBegin + tail.u32() > rootEnd)
        throw FormatError("GS archive: data chunk does not match the directory");
}

Bytes GsArchive::read(const Entry& entry) const {
    Bytes packed(entry.packedSize);
    {
        std::lock_guard lock(mutex_);
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(entry.offset));
        if (!file_.read(reinterpret_cast<char*>(packed.data()), static_cast<std::streamsize>(packed.size())))
            throw FormatError("cannot read '" + entry.name + "' from " + path_.string());
    }
    Bytes out(entry.size);
    // zlib rejects a null output buffer, even for an empty entry.
    std::uint8_t dummy = 0;
    uLongf outSize = static_cast<uLongf>(out.size());
    const int rc = uncompress(out.empty() ? &dummy : out.data(), &outSize, packed.data(),
                              static_cast<uLong>(packed.size()));
    if (rc != Z_OK || outSize != out.size()) throw FormatError("corrupt entry '" + entry.name + "' in " + path_.string());
    return out;
}

} // namespace ocim
