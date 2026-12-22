// SPDX-License-Identifier: GPL-3.0-or-later
#include "vfs/Vfs.h"
#include "game/TramRoads.h"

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

bool Vfs::isAddonFile(std::string_view key, std::string_view file) {
    constexpr std::string_view prefix = "addons/";
    if (!key.starts_with(prefix) || key.size() <= prefix.size() + file.size() + 1 || !key.ends_with(file)) return false;
    const std::string_view name = key.substr(prefix.size(), key.size() - prefix.size() - file.size());
    return name.size() > 1 && name.back() == '/' && name.find('/') == name.size() - 1;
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
        const std::string key = normalise(f.path);
        if (key.empty()) continue;
        f.size = it->file_size(fileEc);
        if (fileEc) continue;
        f.loose = it->path();
        files_[key] = std::move(f);
    }
}

std::size_t Vfs::mountGame(const fs::path& dataDir, const fs::path& content) {
    const auto mountAll = [&](const fs::path& dir, bool addons) {
        std::vector<fs::path> paths;
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            if (toLower(it->path().extension().string()) == ".gs") paths.push_back(it->path());
        std::sort(paths.begin(), paths.end());
        std::size_t mounted = 0;
        for (const auto& p : paths) {
            try {
                // Read twice for an add-on that does not name its folder: cheap, only the directory.
                if (addons && !GsArchive(p).located()) mountArchive(p, "addons/" + p.stem().string() + "/");
                else mountArchive(p);
                ++mounted;
            } catch (const std::exception& e) {
                log::error("cannot mount " + p.filename().string() + ": " + e.what());
            }
        }
        return mounted;
    };
    const auto mountAddons = [&](const fs::path& dir) {
        if (!fs::is_directory(dir)) return std::size_t{0};
        const std::size_t mounted = mountAll(dir, true);
        mountDirectory(dir, "addons/");
        return mounted;
    };
    std::size_t mounted = mountAll(dataDir, false);
    mounted += mountAddons(dataDir / "addons");
    if (!content.empty() && fs::is_directory(content)) {
        const std::size_t archives = mountAll(content, true);
        // Each folder goes to addons/<folder>/. One holding a patch.txt
        // changes a game add-on of that name (Tokyo's monorail and trams in
        // every city): left out when the add-on is not installed.
        std::error_code ec;
        for (fs::directory_iterator it(content, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code dirEc;
            if (!it->is_directory(dirEc)) continue;
            const std::string name = it->path().filename().string();
            const std::string prefix = "addons/" + toLower(name) + "/";
            const auto there = files_.lower_bound(prefix);
            if (fs::exists(it->path() / "patch.txt") && (there == files_.end() || !there->first.starts_with(prefix))) {
                log::info("OpenCiM content: " + name + " left out, the add-on it changes is not installed");
                continue;
            }
            mountDirectory(it->path(), prefix);
        }
        mounted += archives;
        log::info("OpenCiM content: " + std::to_string(archives) + " archives and the folders of " + content.string());
    }
    if (!content.empty()) mountTramRoads(*this);
    log::info("mounted " + std::to_string(mounted) + " archives, " + std::to_string(files_.size()) + " files");
    return mounted;
}

const Vfs::File* Vfs::find(std::string_view path) const {
    const std::string key = normalise(path);
    if (key.empty()) return nullptr;
    const auto it = files_.find(key);
    return it == files_.end() ? nullptr : &it->second;
}

Bytes Vfs::read(const File& file) const {
    if (file.memory) return *file.memory;
    if (file.archive) return file.archive->read(file.archive->entries()[file.entry]);
    std::ifstream in(file.loose, std::ios::binary);
    Bytes data(static_cast<std::size_t>(file.size));
    if (!in || !in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())))
        throw FormatError("cannot read " + file.loose.string());
    return data;
}

void Vfs::mountMemory(std::string path, Bytes data) {
    const std::string key = normalise(path);
    if (key.empty()) throw FormatError("unsafe generated file path");
    File file;
    file.path = std::move(path);
    file.size = data.size();
    file.memory = std::make_shared<const Bytes>(std::move(data));
    files_[key] = std::move(file);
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
