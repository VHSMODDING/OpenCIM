// SPDX-License-Identifier: GPL-3.0-or-later
#include "vfs/Vfs.h"

#include "core/Log.h"
#include "core/Text.h"

#include <algorithm>
#include <fstream>

namespace fs = std::filesystem;

namespace ocim {

std::string Vfs::normalise(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    std::size_t i = 0;
    while (i < path.size()) {
        std::size_t end = i;
        while (end < path.size() && path[end] != '/' && path[end] != '\\') ++end;
        const std::string_view part = path.substr(i, end - i);
        if (part == "..") return {};
        if (!part.empty() && part != ".") {
            if (!out.empty()) out += '/';
            out += toLower(part);
        }
        i = end + 1;
    }
    return out;
}

void Vfs::mountArchive(const fs::path& path, std::string_view mountPoint) {
    auto archive = std::make_unique<GsArchive>(path);
    for (std::size_t i = 0; i < archive->entries().size(); ++i) {
        const auto& e = archive->entries()[i];
        File f;
        f.path = (mountPoint.empty() ? archive->mountPoint() : std::string(mountPoint)) + e.name;
        f.size = e.size;
        f.archive = archive.get();
        f.entry = i;
        const std::string key = normalise(f.path);
        if (key.empty()) {
            log::warning("ignoring unsafe path '" + f.path + "' in " + path.string());
            continue;
        }
        files_[key] = std::move(f);
    }
    archives_.push_back(std::move(archive));
}

void Vfs::mountDirectory(const fs::path& dir, std::string_view mountPoint) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc)) continue;
        File f;
        f.path = std::string(mountPoint) + it->path().lexically_relative(dir).generic_string();
        f.size = it->file_size(fileEc);
        f.loose = it->path();
        files_[normalise(f.path)] = std::move(f);
    }
}

std::size_t Vfs::mountGame(const fs::path& dataDir) {
    const auto mountAll = [&](const fs::path& dir) {
        std::vector<fs::path> paths;
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            if (toLower(it->path().extension().string()) == ".gs") paths.push_back(it->path());
        std::sort(paths.begin(), paths.end());
        std::size_t mounted = 0;
        for (const auto& p : paths) {
            try {
                mountArchive(p);
                ++mounted;
            } catch (const std::exception& e) {
                log::error("cannot mount " + p.filename().string() + ": " + e.what());
            }
        }
        return mounted;
    };
    std::size_t mounted = mountAll(dataDir);
    if (fs::is_directory(dataDir / "addons")) {
        mounted += mountAll(dataDir / "addons");
        mountDirectory(dataDir / "addons", "addons/");
    }
    log::info("mounted " + std::to_string(mounted) + " archives, " + std::to_string(files_.size()) + " files");
    return mounted;
}

const Vfs::File* Vfs::find(std::string_view path) const {
    const auto it = files_.find(normalise(path));
    return it == files_.end() ? nullptr : &it->second;
}

Bytes Vfs::read(const File& file) const {
    if (file.archive) return file.archive->read(file.archive->entries()[file.entry]);
    std::ifstream in(file.loose, std::ios::binary);
    Bytes data(static_cast<std::size_t>(file.size));
    if (!in || !in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())))
        throw FormatError("cannot read " + file.loose.string());
    return data;
}

Bytes Vfs::read(std::string_view path) const {
    const File* f = find(path);
    if (!f) throw FormatError("no such game file: " + std::string(path));
    return read(*f);
}

std::string Vfs::readText(std::string_view path) const {
    const Bytes b = read(path);
    return {b.begin(), b.end()};
}

} // namespace ocim
