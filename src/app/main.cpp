// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/UpdateCheck.h"
#include "app/App.h"
#include "app/MacIcon.h"
#include "core/Log.h"
#include "core/Paths.h"

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

constexpr const char* kUsage = R"(OpenCiM - open source engine for Cities in Motion

Usage: opencim [options]
  --game DIR          use the game installed in DIR
  --map FILE          open a map (.grid) or a mesh (.object) at start
  --camera LIST       x,z,yaw,pitch,distance in metres and degrees
  --size WxH          window size
  --screenshot FILE   render one frame to a BMP file and exit
  --hour H            light of that hour instead of the map's own (screenshots)
  --date YYYY-MM-DD   calendar date for screenshot lighting and celebrations
  --render-time SEC   animation time of the screenshot (beacons, flashes, weather)
  --simulate SEC      let the city live that long before the screenshot
  --benchmark         time the drawing of --map at several heights, then exit
  --graphics LIST     settings for screenshots and benchmarks instead of the default ones, such as
                      "$shadows = 0; $antialiasing = 2; $lightModels = false; $renderScale = 75;"
  --stops LIST        x,z,way,look,...: build stops at these points first, after the rails
                      (way 0 bus, 1 tram; look 0 to 2) (screenshots)
  --rails LIST        x,z,x,z...: lay tram rails between these points first (screenshots)
  --original-ui       start in the game's own interface (menus run by its scripts)
  --ui-actions LIST   with --original-ui and --screenshot: ';' between actions,
                      click:TEXT, key:NAME, wait:SEC, move:X,Y, down:X,Y,BUTTON, up:X,Y,BUTTON,
                      run:STATEMENTS, shot:FILE.bmp, frames:N (N frames timed, in the log),
                      pace:N (N frames as one plays them: frames a second, in the log)
  --ui-seconds SEC    with --original-ui and --screenshot: how long to run it (15)
  --metro LIST        build metro first (screenshots), ';' between: "subway,x,z,x,z" (or ground,
                      elevated) for tracks, "station NAME,x,z,turns" for a station
  --underground       the screenshot shows the underground view
)";

} // namespace

int main(int argc, char** argv) {
    ocim::AppOptions options;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto value = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--game") options.gameDir = value();
        else if (a == "--map") options.map = value();
        else if (a == "--camera") options.camera = value();
        else if (a == "--screenshot") options.screenshot = value();
        else if (a == "--date") options.date = value();
        else if (a == "--render-time") options.renderTime = std::stof(value());
        else if (a == "--underground") options.underground = true;
        else if (a == "--hour") options.hour = static_cast<float>(std::atof(value().c_str()));
        else if (a == "--benchmark") options.benchmark = true;
        else if (a == "--graphics") options.graphics = value();
        else if (a == "--original-ui") options.originalUi = true;
        else if (a == "--ui-seconds") options.uiSeconds = std::atof(value().c_str());
        else if (a == "--ui-actions") {
            const std::string list = value();
            for (std::size_t at = 0; at <= list.size();) {
                const std::size_t semi = std::min(list.find(';', at), list.size());
                if (semi > at) options.uiActions.push_back(list.substr(at, semi - at));
                at = semi + 1;
            }
        }
        else if (a == "--simulate") options.simulate = std::atoi(value().c_str());
        else if (a == "--rails" || a == "--stops") {
            auto& numbers = a == "--rails" ? options.rails : options.stops;
            const std::string list = value();
            for (std::size_t at = 0; at < list.size();) {
                numbers.push_back(std::strtof(list.c_str() + at, nullptr));
                const std::size_t comma = list.find(',', at);
                at = comma == std::string::npos ? list.size() : comma + 1;
            }
        }
        else if (a == "--metro") {
            const std::string list = value();
            for (std::size_t at = 0; at <= list.size();) {
                const std::size_t semi = std::min(list.find(';', at), list.size());
                if (semi > at) options.metro.push_back(list.substr(at, semi - at));
                at = semi + 1;
            }
        }
        else if (a == "--size" && std::sscanf(value().c_str(), "%dx%d", &options.width, &options.height) == 2 && options.width > 0 && options.height > 0) continue;
        else {
            std::fputs(kUsage, a == "--help" ? stdout : stderr);
            return a == "--help" ? 0 : 2;
        }
    }
    // Normal launches go straight to the game's menus. Explicit map and
    // screenshot tools retain their existing viewer behaviour.
    if (options.map.empty() && !options.benchmark && options.screenshot.empty()) options.originalUi = true;
    const bool quiet = options.benchmark || !options.screenshot.empty();
    ocim::log::openFile(ocim::userDataDir() / "opencim.log");
    ocim::log::info("OpenCiM " OPENCIM_VERSION);
    // Ask GitHub for a newer release, every launch, while the game loads.
    if (!quiet) ocim::ui::update::start();
    // Full screen of its own rather than a macOS Space: the menu bar does not
    // come down when the pointer reaches the top edge to scroll the map.
    SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "0");
    try {
        ocim::App app(std::move(options));
        ocim::useMacIcon();
        return app.run();
    } catch (const std::exception& e) {
        ocim::log::error(e.what());
        if (!quiet) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenCiM", e.what(), nullptr);
        return 1;
    }
}
