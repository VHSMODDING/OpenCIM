// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vfs/GsArchive.h"

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ocim {

/// Single case-insensitive tree built from archives and loose folders.
/// Whatever is mounted last wins, which is how mods override original files.
class Vfs {
public:
    struct File {
        std::string path; ///< original spelling
        std::uint64_t size = 0;
        const GsArchive* archive = nullptr; ///< null for a loose file
        std::size_t entry = 0;
        std::filesystem::path loose;
        std::shared_ptr<const Bytes> memory;
    };

    /// `mountPoint` (ending with '/') replaces the folder the archive names itself.
    void mountArchive(const std::filesystem::path& path, std::string_view mountPoint = {});
    void mountDirectory(const std::filesystem::path& dir, std::string_view mountPoint = {});
    /// Generated content, read through the same tree as the installed files.
    void mountMemory(std::string path, Bytes data);

    /// Mounts every archive of a data folder, then its "addons" folder: its
    /// archives, then its loose files. An add-on archive that does not name its
    /// folder goes to "addons/<its name>/", where add-ons made outside the
    /// studio expect their files. `content`, when given, is OpenCiM's own
    /// content (contentDir()), laid out as that folder and mounted last; a
    /// folder of it with a patch.txt changes the game add-on of its name and
    /// is left out when that add-on is not installed.
    /// Unreadable archives are logged and skipped. Returns how many were mounted.
    std::size_t mountGame(const std::filesystem::path& dataDir, const std::filesystem::path& content = {});

    const File* find(std::string_view path) const;
    bool exists(std::string_view path) const { return find(path) != nullptr; }
    /// Throws FormatError when the file is missing or corrupt.
    Bytes read(std::string_view path) const;
    Bytes read(const File& file) const;
    std::string readText(std::string_view path) const;

    /// Keyed by normalised path, therefore sorted.
    const std::map<std::string, File>& files() const { return files_; }
    const std::vector<std::unique_ptr<GsArchive>>& archives() const { return archives_; }

    /// Forward slashes, no leading slash, lower case. Empty when the path
    /// tries to climb out with "..".
    static std::string normalise(std::string_view path);
    /// "addons/<name>/<file>" for one add-on's file such as
    /// "scripts/environment.script", as addons.script reads them: only at the
    /// top of each add-on. `key` is normalised.
    static bool isAddonFile(std::string_view key, std::string_view file);

private:
    std::vector<std::unique_ptr<GsArchive>> archives_;
    std::map<std::string, File> files_;
};

} // namespace ocim
