// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Log.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <deque>
#include <fstream>
#include <mutex>

namespace ocim::log {
namespace {

struct State {
    std::mutex mutex;
    std::ofstream file;
    std::deque<std::string> recent;
    Level consoleLevel = Level::Info;
};

State& state() {
    static State s;
    return s;
}

const char* name(Level level) {
    switch (level) {
    case Level::Debug: return "DEBUG";
    case Level::Info: return "INFO ";
    case Level::Warning: return "WARN ";
    case Level::Error: return "ERROR";
    }
    return "?";
}

} // namespace

void openFile(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    bool ok;
    {
        std::lock_guard lock(state().mutex);
        state().file.open(path, std::ios::trunc);
        ok = state().file.is_open();
    }
    if (!ok) warning("cannot open log file " + path.string());
}

void setConsoleLevel(Level level) {
    std::lock_guard lock(state().mutex);
    state().consoleLevel = level;
}

void write(Level level, std::string_view message) {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::lock_guard lock(state().mutex);
    char stamp[16] = "";
    if (const std::tm* tm = std::localtime(&now)) std::strftime(stamp, sizeof stamp, "%H:%M:%S", tm);
    std::string line = std::string(stamp) + " " + name(level) + " " + std::string(message);
    if (level >= state().consoleLevel) std::fprintf(stderr, "%s\n", line.c_str());
    if (state().file) state().file << line << std::endl;
    state().recent.push_back(std::move(line));
    if (state().recent.size() > 500) state().recent.pop_front();
}

std::vector<std::string> recent() {
    std::lock_guard lock(state().mutex);
    return {state().recent.begin(), state().recent.end()};
}

} // namespace ocim::log
