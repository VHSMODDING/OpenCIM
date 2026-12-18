// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace ocim {

/// Read-only access to a "GS10" archive. Layout: docs/formats/gs-archive.md.
class GsArchive {
public:
    struct Entry {
        std::string name;             ///< path inside the archive, '/' separated
        std::uint64_t offset = 0;     ///< absolute file offset of the compressed data
        std::uint32_t size = 0;       ///< uncompressed size
        std::uint32_t packedSize = 0;
    };

    /// Reads the directory only. Throws FormatError when the layout is wrong.
    explicit GsArchive(const std::filesystem::path& path);

    const std::filesystem::path& path() const { return path_; }
    /// Virtual folder the entries belong to, with a trailing '/', or "".
    const std::string& mountPoint() const { return mountPoint_; }
    /// The archive names its folder (a parent or mount chunk). Those that do
    /// not mount under their own name, in "addons/" when they are add-ons.
    bool located() const { return located_; }
    const std::vector<Entry>& entries() const { return entries_; }

    /// Decompresses one entry and checks its size. Safe to call from any thread.
    Bytes read(const Entry& entry) const;

private:
    std::filesystem::path path_;
    std::string mountPoint_;
    bool located_ = false;
    std::vector<Entry> entries_;
    mutable std::mutex mutex_;
    mutable std::ifstream file_;
};

} // namespace ocim
