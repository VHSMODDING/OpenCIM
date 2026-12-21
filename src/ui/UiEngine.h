// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "script/Interpreter.h"
#include "ui/Controls.h"
#include "ui/DisplayCutout.h"
#include "ui/Sound.h"
#include "vfs/Vfs.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ocim::ui {

/// Runs the game's interface: the interpreter with the engine's functions
/// (new_control, new_window, loadStateMachine...), the display tree, the
/// mouse and the keys. Starts with metro/scripts/init.script as the game
/// does; what it shows is drawn by UiRenderer.
class UiEngine {
public:
    /// `userDir` holds what the game keeps in its "userdata" folder.
    UiEngine(Vfs& vfs, std::filesystem::path userDir);
    ~UiEngine();
    UiEngine(const UiEngine&) = delete;
    UiEngine& operator=(const UiEngine&) = delete;

    /// Runs init.script for a window of that size. `parameter` is the
    /// command line as MAIN.parameter gives it.
    void start(int width, int height, const std::string& parameter = "");
    /// One frame: timers, threads, blends.
    void update(double seconds);
    /// The window changed size.
    void resize(int width, int height);
    void setDisplayCutout(DisplayCutout cutout) { displayCutout_ = cutout; }

    // Input, in window pixels. Buttons: 0 left, 1 middle, 2 right.
    void mouseMove(float x, float y);
    void mouseButton(int button, bool down);
    void mouseWheel(float steps);
    /// Key names as the game's scripts write them ("Esc", "Enter", "F1", "a").
    void key(const std::string& name, bool down, bool repeat);
    void text(const std::string& utf8);
    /// Clicks the visible control showing `text` (case ignored), as a player
    /// would; false if none shows it. For tests and scripted screenshots.
    bool clickText(const std::string& text);
    /// One scripted action: "click:TEXT", "key:NAME", "move:X,Y",
    /// "run:STATEMENTS" in the game's language. False if it failed.
    bool act(const std::string& action);

    /// The screen modes display_modes() lists (the embedding gives the real
    /// ones); without them, only the window's own size.
    struct DisplayMode {
        int width = 0, height = 0, freq = 60;
    };
    std::vector<DisplayMode> displayModes;
    DisplayMode desktopMode{};

    script::Interpreter& interpreter() { return in_; }
    /// The grid of the game being played (new_grid), or null.
    std::shared_ptr<class Grid> grid() const { return grid_.lock(); }
    void setGrid(const std::shared_ptr<class Grid>& g) { grid_ = g; }
    /// The view the player builds with: keys of its own reach it (";" and ":"
    /// turn the object being placed).
    void setPlayer(const std::shared_ptr<class GridPlayer>& p) { player_ = p; }
    std::shared_ptr<class GridPlayer> player() const { return player_.lock(); }
    const Vfs& vfs() const { return vfs_; }
    std::shared_ptr<Window> window() const { return window_; }
    /// The script asked to quit (quit()).
    bool quitting() const { return quit_; }
    /// The size the interface was laid out for, in window points.
    int width() const { return width_; }
    int height() const { return height_; }
    float mouseX() const { return mouseX_; }
    float mouseY() const { return mouseY_; }
    bool systemCursor() const;
    /// URL a script asked to open; taken once.
    std::optional<std::string> takeUrl();

    // Files as scripts see them: "userdata/..." in the user's folder,
    // "memory/..." kept while the game runs, the rest from the game.
    std::optional<std::string> readFile(const std::string& path) const;
    bool writeFile(const std::string& path, const std::string& text, bool append);
    bool fileExists(const std::string& path) const;
    std::vector<std::string> listFiles(const std::string& dir, const std::string& extension) const;
    /// How often userdata/settings.script was written: a script changed a setting.
    int settingsWrites() const { return settingsWrites_; }
    std::filesystem::path diskPath(const std::string& userPath) const;
    /// Makes a folder of userdata (or the archive that stands for it) part of
    /// the game's files, for what reads them there: a saved game's map.
    bool mountUserFolder(const std::string& dir);
    /// writePackage(): an archive of these files, named after their last part.
    bool writePackage(const std::string& path, const std::vector<std::string>& files);

    std::shared_ptr<const Font> font(const std::string& dir, const std::string& language);
    /// Size of a texture of the game, without uploading it.
    std::pair<int, int> textureSize(const std::string& path);

    /// For the engine objects: register them for ticks, and the hovered,
    /// pressed and active controls.
    void forget(const Module* module);
    std::shared_ptr<Control> active() const { return active_.lock(); }
    void setActive(const std::shared_ptr<Control>& control);
    std::shared_ptr<Control> hovered() const { return hovered_.lock(); }
    void resetMouseDown();

    /// Sounds play through this (the embedding's); none: silence.
    void setSoundOutput(SoundOutput* output) { output_ = output; }
    SoundOutput* soundOutput() const { return output_; }
    std::shared_ptr<const Bytes> soundData(const std::string& path);
    void enableSounds(bool on);
    bool soundsEnabled() const { return sounds_; }
    void setMasterVolume(float volume);
    void setListenerVolume(float volume);

    /// Notes a part of the engine a script used that OpenCiM only pretends
    /// to have (see Stub).
    void stub(const std::string& what) { ++stubbed_[what]; }
    const std::map<std::string, int>& stubbed() const { return stubbed_; }

    /// Engine work each frame (clocks) while `owner` lives.
    void every(std::weak_ptr<script::Object> owner, std::function<void(double)> fn);

    /// Number of frames updated so far.
    std::uint64_t frame() const { return frame_; }
    /// Seconds updated so far: what the timer of the shaders says.
    double seconds() const { return seconds_; }

    /// A picture a script asked for with renderViewport: the models of a small
    /// scene seen from its camera, drawn by the embedding into `texture`
    /// (its pixels, rows from the bottom as the engine's render targets).
    struct SceneShot {
        struct Model {
            std::string mesh; ///< .object file, without the leading slash
            Vec3 position;
            float yaw = 0;
            std::uint32_t color = 0; ///< colorize, ARGB; 0: none
        };
        std::shared_ptr<TextureRef> texture;
        std::vector<Model> models;
        Vec3 target; ///< the camera's, as an orbit
        float tilt = 0, direction = 0, distance = 10, fovDegrees = 60, farPlane = 1000;
    };
    void addSceneShot(SceneShot shot);
    /// The pictures asked for since the last call; the embedding draws them.
    std::vector<SceneShot> takeSceneShots() { return std::exchange(sceneShots_, {}); }

    /// Extra natives an embedding adds (the city, sounds). Called by start()
    /// after the engine's own.
    std::function<void(UiEngine&)> extend;

private:
    void install();
    std::shared_ptr<Control> hit(float x, float y) const;
    std::shared_ptr<Desktop> inputDesktop() const;
    void sendKey(const std::string& event, const std::string& name);

    Vfs& vfs_;
    /// A file inside the archive that stands for a folder of userdata
    /// (userdata/saves/NAME.gs for userdata/saves/NAME/), read or only found.
    std::optional<std::string> packed(const std::string& path, bool read) const;
    std::filesystem::path userDir_;
    script::Interpreter in_;
    std::shared_ptr<script::Object> main_;
    DisplayCutout displayCutout_;
    CutoutLayout cutoutLayout_;
    std::shared_ptr<Window> window_;
    std::weak_ptr<class Grid> grid_;
    std::weak_ptr<class GridPlayer> player_;
    std::map<std::string, std::string> memory_;
    std::map<std::string, std::pair<int, int>> textureSizes_;
    std::weak_ptr<Control> hovered_, pressed_, active_;
    int pressedButton_ = -1;
    float mouseX_ = 0, mouseY_ = 0, pressX_ = 0, pressY_ = 0;
    bool quit_ = false;
    int settingsWrites_ = 0;
    std::optional<std::string> url_;
    std::uint64_t frame_ = 0;
    double seconds_ = 0;
    int width_ = 1024, height_ = 768;
    SoundOutput* output_ = nullptr;
    std::map<std::string, int> stubbed_;
    std::vector<SceneShot> sceneShots_;
    std::vector<std::pair<std::weak_ptr<script::Object>, std::function<void(double)>>> tickers_;
    bool sounds_ = false;
    float master_ = 1, listener_ = 1;
    std::map<std::string, std::shared_ptr<const Bytes>> sounds;
};

/// "MouseLeft", "MouseMiddle", "MouseRight".
const char* mouseButtonName(int button);

} // namespace ocim::ui
