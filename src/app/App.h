// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app/AssetExplorer.h"
#include "app/CompanyPanel.h"
#include "app/LinePanel.h"
#include "app/Soundscape.h"
#include "game/City.h"
#include "game/GraphicsSettings.h"
#include "game/Weather.h"
#include "game/MapList.h"
#include "render/CityRenderer.h"
#include "render/UiRenderer.h"
#include "sim/Simulation.h"
#include "steam/SteamLocator.h"

#include <SDL3/SDL.h>

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace ocim {

struct AppOptions {
    std::string gameDir;
    std::string map;         ///< map or .object to open at start
    std::string screenshot;  ///< render one frame off-screen to this BMP file, then exit
    std::string camera;      ///< "x,z,yaw,pitch,distance" in metres and degrees
    float hour = -1;         ///< light of that hour instead of the map's own
    std::string date;        ///< optional civil date for screenshot lighting
    float renderTime = 0;    ///< animation time for reproducible screenshots
    int simulate = 0;        ///< seconds to simulate before a screenshot
    std::vector<float> stops; ///< x,z,way,look: stops to build at these points before a screenshot
    std::vector<float> rails; ///< x,z pairs: tram rails to lay between them before a screenshot
    /// Metro to build before a screenshot: "ground|subway|elevated,x,z,x,z" for
    /// tracks, "station NAME,x,z,quarter turns" for a station; ';' between them.
    std::vector<std::string> metro;
    bool underground = false; ///< the screenshot shows the underground view
    int width = 1440, height = 900;
    bool benchmark = false;  ///< time the drawing of the map at several heights, then exit
    std::string graphics;    ///< settings for screenshots and benchmarks, as in settings.script
    /// Start in the game's own interface (its scripts), not OpenCiM's.
    bool originalUi = false;
    /// For a screenshot of the original interface: seconds to run it, and
    /// what to do meanwhile ("click:TEXT", "key:NAME", "wait:SEC").
    double uiSeconds = 15;
    std::vector<std::string> uiActions;
};

class App {
public:
    explicit App(AppOptions options);
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    int run();

private:
    enum class Mode { Classic, Enhanced };

    void openGame(const std::optional<GameInstall>& install);
    void openMap(const std::string& path);
    void openMesh(const std::string& path);
    void applyCameraOption();
    void handleEvent(const SDL_Event& event);
    void moveCamera(float seconds);
    void drawInterface();
    void drawInstallScreen();
    void drawMenu();
    void drawCityChoice();
    void requestMap(const std::string& path);
    void drawViewWindow();
    void chooseFolder();
    void useFolder(const std::filesystem::path& folder);
    int takeScreenshot();
    int runBenchmark();
    bool hidden() const { return options_.benchmark || !options_.screenshot.empty(); }
    /// The settings shared with the original's graphics menu.
    void loadGraphics();
    void saveGraphics();
    void applyGraphics();
    void adjustRenderScale(double elapsed, bool cityActive);
    void drawGraphicsSettings();
    void clampCamera();
    void updateLight(double elapsed = 0);
    void showAgents();
    /// Brings what was built and demolished to the renderer.
    void showChanges(const City& city, const Simulation& simulation);
    void drawOverlay();
    void startOriginalUi();
    void applyGameWindow();
    float uiScaleX() const;
    float uiScaleY() const;
    void stopOriginalUi();
    void uiEvent(const SDL_Event& event);
    bool uiAction(const std::string& action);
    bool saveScreenshot(int w, int h, const std::string& file);
    /// The game's city under its interface: draws it if a grid is loaded
    /// and a viewport shows it. False when there is nothing to draw.
    /// Moves the fires' flames and smoke on by `seconds` of the interface's time.
    void stepParticles(float seconds);
    bool drawUiScene(int pixelsW, int pixelsH, float seconds);
    /// `frames:N` of --ui-actions: N frames of the game as the window runs them, timed, in the log.
    void measureFrames(int count, int w, int h);
    /// The same played in real time, for the frame rate one gets.
    void measurePace(int count, int w, int h);
    /// Runs the game's interface and city for the time since the last frame,
    /// or less at the fast speeds if the processor cannot follow. Returns the time lived.
    double updateUi(double elapsed);
    double updateSeconds_ = 0; ///< of work, the last time
    double updateCost_ = 0; ///< seconds of work for a second lived at a fast speed, followed slowly
    /// A small 3D scene of the interface (the trams of the main menu), see UiRenderer::SceneDrawer.
    bool drawMenuScene(const ui::Viewport& viewport, int x, int y, int width, int height);
    /// The picture of a render target of the interface: the city as the
    /// viewport's camera sees it (the secondary view). 0: nothing drawn.
    GLuint drawTargetScene(const ui::Viewport& viewport, int width, int height);
    /// Draws the pictures the scripts asked for with renderViewport (the vehicles of the shop).
    void drawSceneShots();
    float uiSeconds_ = 0;    ///< time of the city's last frame
    /// The Remastered settings: day and night, weather. `elapsed`: real seconds.
    void updateRemastered(double elapsed);
    void advanceRemastered(const City& city, int dayOfYear, double playbackSpeed, double elapsed);
    void applyRemasteredLighting(const Location& location);
    /// The HDR lighting option: the light in the game's shader values and the
    /// bloom pass's settings. `cycle`: the light comes from the day and night.
    void finishLight(const City& city, double elapsed, bool cycle);
    Lighting plainLight_;      ///< the light before finishLight, for the secondary views
    std::uint64_t bloomCity_ = 0;
    float bloomSeconds_ = 0;   ///< since the city was loaded, for the saturation's fade in
    /// The game's date, as a day of its year (0: 1 January).
    int gameDayOfYear();
    RemasteredSettings remastered_;
    Weather weather_;
    Climate climate_;
    std::uint64_t weatherCity_ = 0; ///< City::serial the weather and the clock belong to
    float dayHour_ = 8.5f;          ///< the clock of the day and night, 0 to 24
    int dayOfYear_ = 180;
    std::optional<int> screenshotDay_;
    std::optional<long> screenshotDate_;
    long windowDate_ = 0;
    float landmarkDaySeconds_ = 1440;
    /// Realistic time: the hour of the game's own clock, which the light then follows.
    std::optional<float> clockHour_;
    bool dayNightOn() const { return remastered_.dayNight || clockHour_.has_value(); }
    bool uiCityDrawn_ = false; ///< the city was drawn in this frame

    AppOptions options_;
    SDL_Window* window_ = nullptr;
    SDL_GLContext context_ = nullptr;
    bool running_ = true;

    std::optional<GameInstall> suggestion_; ///< Steam install offered when asking for the folder
    std::unique_ptr<Vfs> vfs_;
    std::unique_ptr<TextureCache> textures_;
    std::unique_ptr<CityRenderer> renderer_;
    std::unique_ptr<AssetExplorer> explorer_;
    std::unique_ptr<Soundscape> sound_;
    std::unique_ptr<ui::UiEngine> ui_;          ///< the game's own interface, when shown
    std::unique_ptr<UiRenderer> uiRenderer_;
    std::unique_ptr<CityRenderer> menuRenderer_; ///< for drawMenuScene, apart from the city's
    std::unique_ptr<CityRenderer> shotRenderer_; ///< for drawSceneShots
    std::unique_ptr<ui::SoundOutput> uiSound_;
    std::uint64_t uiCity_ = 0; ///< City::serial of the grid's city the renderer holds
    std::size_t sceneKinds_ = 0; ///< kinds of simulation_ the renderer has
    std::size_t uiKinds_ = 0;  ///< kinds of the simulation the renderer knows (the timeline adds some)
    /// The flames and smoke of the fires burning (fire-medium.script's emitters).
    ParticleField fireParticles_, wreckParticles_;
    std::uint64_t fireParticlesCity_ = 0; ///< City::serial whose fire object gave the emitters
    std::vector<MapInfo> maps_;
    std::optional<City> city_;
    std::unique_ptr<Simulation> simulation_; ///< refers to city_
    std::size_t hiddenItems_ = 0, changedCells_ = 0; ///< how much showChanges() has shown
    bool movingHidden_ = false;
    void buildMetro(const std::string& order); ///< one of AppOptions::metro            ///< of simulation_->removedItems(), already hidden
    LinePanel lines_;
    CompanyPanel company_;
    float dragged_ = 0;        ///< points moved since the left button went down
    int speed_ = 1;            ///< 0: paused
    bool dayAndNight_ = false; ///< the light follows the clock
    std::string title_;

    Camera camera_;
    RenderOptions render_;
    WindowSettings windowSettings_;
    GraphicsSettings graphics_;
    int adaptiveScale_ = 100;
    double slowFrames_ = 0, fastFrames_ = 0;
    bool graphicsChanged_ = false; ///< and not saved yet
    int uiSettingsWrites_ = 0; ///< of ui_, already applied
    RenderStats stats_;
    Mode mode_ = Mode::Enhanced;
    bool showExplorer_ = false, showView_ = true, showLines_ = true, showCompany_ = true, showLog_ = false;
    std::string pendingMap_;   ///< loaded on the next frame, once "Loading" is visible
    int pendingFrames_ = 0;
    std::string problem_;

    std::mutex folderMutex_; ///< the folder dialog may answer from another thread
    std::optional<std::string> chosenFolder_;
};

} // namespace ocim
