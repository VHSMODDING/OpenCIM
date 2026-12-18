// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Paths.h"
#include "core/Log.h"

#include <cstdlib>
#include <fstream>

namespace fs = std::filesystem;

namespace ocim {

std::string envVar(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

fs::path homeDir() {
#ifdef _WIN32
    return envVar("USERPROFILE");
#else
    return envVar("HOME");
#endif
}

fs::path contentDir() {
    const std::string chosen = envVar("OPENCIM_CONTENT");
    std::error_code ec;
    if (!chosen.empty()) return fs::is_directory(utf8Path(chosen), ec) ? utf8Path(chosen) : fs::path();
#ifdef OPENCIM_CONTENT_DIR
    if (fs::is_directory(utf8Path(OPENCIM_CONTENT_DIR), ec)) return utf8Path(OPENCIM_CONTENT_DIR);
#endif
    return {};
}

fs::path userDataDir() {
#if defined(_WIN32)
    return fs::path(envVar("APPDATA")) / "OpenCiM";
#elif defined(__APPLE__)
    return homeDir() / "Library/Application Support/OpenCiM";
#else
    const std::string xdg = envVar("XDG_DATA_HOME");
    return (xdg.empty() ? homeDir() / ".local/share" : fs::path(xdg)) / "opencim";
#endif
}

std::optional<fs::path> loadSavedGamePath() {
    std::ifstream in(userDataDir() / "game-path.txt");
    std::string line;
    if (!std::getline(in, line) || line.empty()) return std::nullopt;
    return utf8Path(line);
}

void saveGamePath(const fs::path& path) {
    std::error_code ec;
    fs::create_directories(userDataDir(), ec);
    std::ofstream out(userDataDir() / "game-path.txt", std::ios::trunc);
    const auto text = path.u8string();
    out.write(reinterpret_cast<const char*>(text.data()), static_cast<std::streamsize>(text.size()));
    if (!out) log::warning("could not remember the game folder");
}

} // namespace ocim
