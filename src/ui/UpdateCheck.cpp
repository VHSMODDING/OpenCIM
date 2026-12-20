// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/UpdateCheck.h"
#include "core/Log.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#define OCIM_POPEN _popen
#define OCIM_PCLOSE _pclose
#else
#define OCIM_POPEN popen
#define OCIM_PCLOSE pclose
#endif

namespace ocim::ui::update {
namespace {

constexpr const char* kLatest = "https://api.github.com/repos/VHSMODDING/OpenCIM/releases/latest";

std::atomic<State> state_{State::Idle};
std::mutex mutex_;
std::string latest_;

/// The value of a string member of a JSON answer, or "".
std::string member(const std::string& json, const std::string& name) {
    const auto key = json.find("\"" + name + "\"");
    if (key == std::string::npos) return {};
    const auto open = json.find('"', json.find(':', key) + 1);
    if (open == std::string::npos) return {};
    const auto close = json.find('"', open + 1);
    return close == std::string::npos ? std::string() : json.substr(open + 1, close - open - 1);
}

void check() {
    // curl comes with macOS, Windows 10 and later and the Linux desktops.
#ifdef _WIN32
    const std::string command = std::string("curl -s -L -m 8 -H \"Accept: application/vnd.github+json\" -H \"User-Agent: OpenCiM\" -w \"\\n%{http_code}\" ") + kLatest + " 2>NUL";
#else
    const std::string command = std::string("curl -s -L -m 8 -H 'Accept: application/vnd.github+json' -H 'User-Agent: OpenCiM' -w '\\n%{http_code}' ") + kLatest + " 2>/dev/null";
#endif
    std::string answer;
    if (FILE* pipe = OCIM_POPEN(command.c_str(), "r")) {
        char buffer[4096];
        while (const std::size_t n = std::fread(buffer, 1, sizeof buffer, pipe)) answer.append(buffer, n);
        OCIM_PCLOSE(pipe);
    }
    const auto line = answer.rfind('\n');
    const std::string code = line == std::string::npos ? std::string() : answer.substr(line + 1);
    if (code == "404") {
        // No release yet: nothing newer than this build.
        state_ = State::UpToDate;
        log::info("update: no release on GitHub yet");
        return;
    }
    const std::string tag = code == "200" ? member(answer.substr(0, line), "tag_name") : std::string();
    if (tag.empty()) {
        state_ = State::Failed;
        log::info("update: GitHub could not be reached");
        return;
    }
    {
        const std::lock_guard lock(mutex_);
        latest_ = clean(tag);
    }
    state_ = compare(clean(tag), current()) > 0 ? State::Available : State::UpToDate;
    log::info("update: latest release " + tag + (state_ == State::Available ? ", newer than " : ", this build is ") + current());
}

} // namespace

void start() {
    State idle = State::Idle;
    if (!state_.compare_exchange_strong(idle, State::Checking)) return;
    std::thread(check).detach();
}

State state() { return state_; }

std::string latest() {
    const std::lock_guard lock(mutex_);
    return latest_;
}

std::string current() {
    return clean(buildVersion());
}

std::string buildVersion() {
#ifdef OPENCIM_VERSION
    return OPENCIM_VERSION;
#else
    return "0";
#endif
}

std::string installedText(const std::string& language) {
    const auto lang = language.substr(0, 2);
    if (lang == "fr") return "Version installée : " + buildVersion();
    if (lang == "de") return "Installierte Version: " + buildVersion();
    if (lang == "es") return "Versión instalada: " + buildVersion();
    if (lang == "ja") return "インストール済み: " + buildVersion();
    return "Installed version: " + buildVersion();
}

std::string downloadText(const std::string& language) {
    const auto lang = language.substr(0, 2);
    if (lang == "fr") return "Télécharger la mise à jour";
    if (lang == "de") return "Update herunterladen";
    if (lang == "es") return "Descargar actualización";
    if (lang == "ja") return "更新をダウンロード";
    return "Download update";
}

std::string downloadUrl() {
    return "https://github.com/VHSMODDING/OpenCIM/releases/latest";
}

std::string clean(std::string v) {
    while (!v.empty() && !std::isdigit(static_cast<unsigned char>(v.front()))) v.erase(0, 1);
    while (v.ends_with(".0") && std::count(v.begin(), v.end(), '.') > 1) v.erase(v.size() - 2);
    return v;
}

int compare(const std::string& a, const std::string& b) {
    const auto numbers = [](const std::string& v) {
        std::vector<long> out;
        long n = -1;
        for (const char c : v) {
            if (std::isdigit(static_cast<unsigned char>(c))) n = (n < 0 ? 0 : n * 10) + (c - '0');
            else if (c == '.') out.push_back(n < 0 ? 0 : n), n = -1;
            else break;
        }
        if (n >= 0) out.push_back(n);
        return out;
    };
    const auto x = numbers(a), y = numbers(b);
    for (std::size_t i = 0; i < std::max(x.size(), y.size()); ++i) {
        const long p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

std::string text(const std::string& language) {
    const std::string lang = language.substr(0, 2);
    const std::string mine = "V" + current();
    switch (state_.load()) {
    case State::Checking:
        if (lang == "fr") return mine + " - recherche de mise à jour...";
        if (lang == "de") return mine + " - Suche nach Updates...";
        if (lang == "es") return mine + " - buscando actualizaciones...";
        if (lang == "ja") return mine + " - 更新を確認中...";
        return mine + " - checking for updates...";
    case State::UpToDate:
        if (lang == "fr") return mine + " à jour";
        if (lang == "de") return mine + " aktuell";
        if (lang == "es") return mine + " actualizado";
        if (lang == "ja") return mine + " 最新版です";
        return mine + " up to date";
    case State::Available: {
        const std::string next = "V" + latest();
        if (lang == "fr") return next + " disponible";
        if (lang == "de") return next + " verfügbar";
        if (lang == "es") return next + " disponible";
        if (lang == "ja") return next + " が利用可能です";
        return next + " available";
    }
    default:
        return mine;
    }
}

} // namespace ocim::ui::update
