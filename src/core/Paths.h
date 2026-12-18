// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <optional>
#include <string>

namespace ocim {

/// Value of an environment variable, or an empty string.
std::string envVar(const char* name);
/// std::filesystem path from UTF-8 text, on every platform.
inline std::filesystem::path utf8Path(const std::string& s) { return std::u8string(s.begin(), s.end()); }
std::filesystem::path homeDir();
/// Per-user directory for OpenCiM's own files. Never inside the Steam install.
std::filesystem::path userDataDir();

/// OpenCiM's own content, part of every game as the add-ons are: the
/// project's content/ folder, or OPENCIM_CONTENT when set. Empty when absent.
std::filesystem::path contentDir();

/// Game folder the user picked by hand, remembered between runs.
std::optional<std::filesystem::path> loadSavedGamePath();
void saveGamePath(const std::filesystem::path& path);

} // namespace ocim
