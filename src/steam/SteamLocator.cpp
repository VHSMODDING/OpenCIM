// SPDX-License-Identifier: GPL-3.0-or-later
#include "steam/SteamLocator.h"

#include "core/Log.h"
#include "core/Paths.h"
#include "core/Text.h"
#include "steam/Vdf.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace ocim {
namespace {

// Archives present in the base-game depot (73015). See docs/formats/gs-archive.md.
constexpr const char* kRequiredArchives[] = {"data.gs",          "location-data.gs", "maps.gs",  "metro.gs",
                                             "music.gs",         "objects.gs",       "sounds.gs"};

std::optional<VdfNode> readVdf(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::stringstream ss;
    ss << in.rdbuf();
    try {
        return VdfNode::parse(ss.str());
    } catch (const std::exception& e) {
        log::warning("ignoring " + path.string() + ": " + e.what());
        return std::nullopt;
    }
}

/// The folder is spelled "steamapps" or, in old installs, "SteamApps".
fs::path steamApps(const fs::path& library) {
    std::error_code ec;
    for (const char* name : {"steamapps", "SteamApps"})
        if (fs::is_directory(library / name, ec)) return library / name;
    return library / "steamapps";
}

void addUnique(std::vector<fs::path>& list, const fs::path& p) {
    std::error_code ec;
    if (p.empty() || !fs::is_directory(p, ec)) return;
    const fs::path canonical = fs::weakly_canonical(p, ec);
    const fs::path& value = ec ? p : canonical;
    if (std::find(list.begin(), list.end(), value) == list.end()) list.push_back(value);
}

#ifdef _WIN32
fs::path registrySteamPath() {
    wchar_t buffer[MAX_PATH];
    DWORD size = sizeof buffer;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, buffer,
                     &size) == ERROR_SUCCESS)
        return buffer;
    return {};
}
#endif

/// metro.gs sits at the top of the Windows install but inside
/// "Cities In Motion.app/Contents/MacOS" on macOS, so look a few levels down.
std::optional<fs::path> findDataDir(const fs::path& folder, int depth) {
    std::error_code ec;
    if (fs::is_regular_file(folder / "metro.gs", ec)) return folder;
    if (depth == 0) return std::nullopt;
    for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        std::error_code typeEc;
        if (!it->is_directory(typeEc) || it->is_symlink(typeEc)) continue;
        if (auto found = findDataDir(it->path(), depth - 1)) return found;
    }
    return std::nullopt;
}

} // namespace

std::vector<fs::path> steamRoots() {
    std::vector<fs::path> roots;
    if (const std::string custom = envVar("OPENCIM_STEAM_DIR"); !custom.empty()) addUnique(roots, custom);
#if defined(_WIN32)
    addUnique(roots, registrySteamPath());
    for (const char* v : {"ProgramFiles(x86)", "ProgramFiles"})
        if (const std::string dir = envVar(v); !dir.empty()) addUnique(roots, fs::path(dir) / "Steam");
#elif defined(__APPLE__)
    addUnique(roots, homeDir() / "Library/Application Support/Steam");
#else
    const fs::path home = homeDir();
    for (const char* p : {".local/share/Steam", ".steam/steam", ".steam/root", ".steam/debian-installation",
                          ".var/app/com.valvesoftware.Steam/.local/share/Steam", "snap/steam/common/.local/share/Steam"})
        addUnique(roots, home / p);
#endif
    return roots;
}

std::vector<fs::path> steamLibraries(const fs::path& root) {
    std::vector<fs::path> libraries;
    addUnique(libraries, root);
    for (const fs::path& file : {steamApps(root) / "libraryfolders.vdf", root / "config" / "libraryfolders.vdf"}) {
        const auto vdf = readVdf(file);
        if (!vdf) continue;
        const VdfNode* folders = vdf->find("libraryfolders");
        if (!folders) continue;
        for (const auto& [key, node] : folders->children) {
            // Current layout: "0" { "path" "..." }. Before 2021: "1" "D:\\Games".
            const bool numeric = !key.empty() && std::all_of(key.begin(), key.end(), [](char c) { return c >= '0' && c <= '9'; });
            if (!numeric) continue;
            const std::string path = node.children.empty() ? node.value : node.text("path");
            if (!path.empty()) addUnique(libraries, utf8Path(path));
        }
    }
    return libraries;
}

std::optional<GameInstall> findInLibrary(const fs::path& library) {
    const fs::path apps = steamApps(library);
    const auto manifest = readVdf(apps / ("appmanifest_" + std::to_string(kCitiesInMotionAppId) + ".acf"));
    if (!manifest) return std::nullopt;
    const VdfNode* state = manifest->find("AppState");
    if (!state) return std::nullopt;

    // The manifest is outside our control: only accept a plain folder name.
    const std::string dir = state->text("installdir");
    if (dir.empty() || dir == ".." || dir.find_first_of("/\\") != std::string::npos) return std::nullopt;

    auto install = inspectFolder(apps / "common" / utf8Path(dir));
    if (!install) {
        log::warning("Steam lists Cities in Motion in " + apps.string() + " but its archives were not found");
        return std::nullopt;
    }
    install->buildId = state->text("buildid");
    if (const VdfNode* depots = state->find("InstalledDepots"))
        for (const auto& [depot, node] : depots->children) {
            const std::string id = node.text("dlcappid");
            unsigned value = 0;
            if (std::from_chars(id.data(), id.data() + id.size(), value).ec == std::errc() && value)
                install->dlcAppIds.push_back(value);
        }
    return install;
}

std::optional<GameInstall> inspectFolder(const fs::path& folder) {
    const auto data = findDataDir(folder, 4);
    if (!data) return std::nullopt;
    GameInstall install;
    install.installDir = folder;
    install.dataDir = *data;
    return install;
}

std::optional<GameInstall> configuredGame() {
    if (const std::string dir = envVar("OPENCIM_GAME_DIR"); !dir.empty()) {
        if (auto install = inspectFolder(utf8Path(dir))) return install;
        log::warning("OPENCIM_GAME_DIR does not contain Cities in Motion: " + dir);
    }
    if (const auto saved = loadSavedGamePath()) {
        if (auto install = inspectFolder(*saved)) return install;
        log::warning("remembered game folder is no longer valid: " + saved->string());
    }
    return std::nullopt;
}

std::optional<GameInstall> findInSteam() {
    for (const fs::path& root : steamRoots())
        for (const fs::path& library : steamLibraries(root))
            if (auto install = findInLibrary(library)) return install;
    return std::nullopt;
}

std::optional<GameInstall> locateGame() {
    if (auto install = configuredGame()) return install;
    return findInSteam();
}

ValidationReport validate(const GameInstall& install) {
    ValidationReport report;
    std::error_code ec;
    for (fs::directory_iterator it(install.dataDir, ec), end; !ec && it != end; it.increment(ec))
        if (toLower(it->path().extension().string()) == ".gs") report.archives.push_back(it->path().filename().string());
    std::sort(report.archives.begin(), report.archives.end());
    for (const char* name : kRequiredArchives)
        if (std::none_of(report.archives.begin(), report.archives.end(),
                         [&](const std::string& a) { return toLower(a) == name; }))
            report.missing.emplace_back(name);
    return report;
}

} // namespace ocim
