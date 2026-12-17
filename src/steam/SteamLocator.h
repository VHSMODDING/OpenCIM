// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ocim {

constexpr unsigned kCitiesInMotionAppId = 73010;

/// Folder that actually holds the .gs archives, plus what Steam says about it.
struct GameInstall {
    std::filesystem::path installDir; ///< steamapps/common/<installdir>, or the folder the user chose
    std::filesystem::path dataDir;    ///< directory containing metro.gs
    std::string buildId;              ///< empty for a manually selected folder
    std::vector<unsigned> dlcAppIds;  ///< DLC depots Steam reports as installed
};

struct ValidationReport {
    std::vector<std::string> archives; ///< .gs files present, sorted
    std::vector<std::string> missing;  ///< required archives that are absent
    bool ok() const { return missing.empty(); }
};

/// Existing Steam root folders on this machine, most likely first.
std::vector<std::filesystem::path> steamRoots();
/// Every library folder declared by one Steam root, the root itself included.
std::vector<std::filesystem::path> steamLibraries(const std::filesystem::path& root);

std::optional<GameInstall> findInLibrary(const std::filesystem::path& library);
/// Accepts the install folder, the macOS .app bundle, or the data folder itself.
std::optional<GameInstall> inspectFolder(const std::filesystem::path& folder);

/// Folder already chosen: OPENCIM_GAME_DIR, then the one remembered from a previous run.
std::optional<GameInstall> configuredGame();
/// Searches every Steam library.
std::optional<GameInstall> findInSteam();
/// OPENCIM_GAME_DIR, then the remembered folder, then every Steam library.
std::optional<GameInstall> locateGame();

ValidationReport validate(const GameInstall& install);

} // namespace ocim
