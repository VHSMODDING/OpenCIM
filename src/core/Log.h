// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ocim::log {

enum class Level { Debug, Info, Warning, Error };

/// Also write messages to this file. Failure to open it is itself logged.
void openFile(const std::filesystem::path& path);
/// Messages below this level are not printed to stderr (they still reach the file).
void setConsoleLevel(Level level);

void write(Level level, std::string_view message);
inline void debug(std::string_view m) { write(Level::Debug, m); }
inline void info(std::string_view m) { write(Level::Info, m); }
inline void warning(std::string_view m) { write(Level::Warning, m); }
inline void error(std::string_view m) { write(Level::Error, m); }

/// Most recent messages, for the in-app log window.
std::vector<std::string> recent();

} // namespace ocim::log
