// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/App.h"
#include "app/MacDisplay.h"
#include "ui/Grid.h"
#include "ui/Clock.h"
#include "ui/Scene.h"

#include "core/Log.h"
#include "core/Paths.h"
#include "core/Text.h"
#include "game/VehicleCapacity.h"
#include "game/RealisticCity.h"
#include "game/Calendar.h"

#include <backends/imgui_impl_opengl3.h>
#include <backends/imgui_impl_sdl3.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>

namespace ocim {
namespace {

constexpr float kMinPitch = 0.12f, kMaxPitch = 1.55f;

int dayIndex(CivilDate d) {
    constexpr int before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    const bool leap = d.year % 4 == 0 && (d.year % 100 != 0 || d.year % 400 == 0);
    return before[std::clamp(d.month, 1, 12) - 1] + d.day - 1 + (leap && d.month > 2 ? 1 : 0);
}

void illuminateWindows(Atmosphere& atmosphere, float hour, long date, std::string_view region) {
    const WindowActivity activity = windowActivityAt(hour, dayInfo(date, region), date);
    atmosphere.windowShare = activity.share;
    atmosphere.windowParty = activity.party;
    atmosphere.windowNight = activity.night;
}

// Remastered night lighting is available throughout the sandbox timeline.
void illuminateLandmarks(Atmosphere& atmosphere, float hour, float darkness, int dayOfYear, float realSecondsPerDay) {
    if (darkness <= 0.25f) return;
    atmosphere.landmarkLight = 2;
    atmosphere.landmarkBeacon = true;
    const LandmarkShow show = landmarkShowAt(hour, dayOfYear, realSecondsPerDay);
    atmosphere.sparkle = show.sparkle;
    atmosphere.newYear = show.newYear;
}

[[noreturn]] void fail(const char* what) { throw std::runtime_error(std::string(what) + ": " + SDL_GetError()); }

/// The interface's sounds through the city's mixer.
class MixerOutput final : public ui::SoundOutput {
public:
    explicit MixerOutput(Mixer& mixer) : mixer_(mixer) {}
    std::uint32_t start(std::shared_ptr<const Bytes> sound, float volume, bool loop) override { return mixer_.start(std::move(sound), volume, loop); }
    double duration(std::shared_ptr<const Bytes> sound) const override { return Mixer::duration(std::move(sound)); }
    double position(std::uint32_t id) const override { return mixer_.position(id); }
    void stop(std::uint32_t id) override { mixer_.stop(id); }
    void setVolume(std::uint32_t id, float volume) override { mixer_.setVoiceVolume(id, volume); }
    bool playing(std::uint32_t id) const override { return mixer_.playing(id); }
    void setMasterVolume(float volume) override { mixer_.voicesVolume = volume; }

private:
    Mixer& mixer_;
};

/// The engine's name of a key (GSystem.dll's key table: "Esc", "Enter",
/// "PageUp", "Numpad0", "A", "0"...), empty for keys it has no name for.
std::string keyName(SDL_Keycode key) {
    if (key >= SDLK_A && key <= SDLK_Z) return std::string(1, static_cast<char>('A' + (key - SDLK_A)));
    if (key >= SDLK_0 && key <= SDLK_9) return std::string(1, static_cast<char>('0' + (key - SDLK_0)));
    if (key >= SDLK_F1 && key <= SDLK_F12) return "F" + std::to_string(1 + key - SDLK_F1);
    if (key >= SDLK_F13 && key <= SDLK_F24) return "F" + std::to_string(13 + key - SDLK_F13);
    if (key >= SDLK_KP_1 && key <= SDLK_KP_9) return "Numpad" + std::to_string(1 + key - SDLK_KP_1);
    switch (key) {
    case SDLK_ESCAPE: return "Esc";
    case SDLK_RETURN: case SDLK_KP_ENTER: return "Enter";
    case SDLK_TAB: return "Tab";
    case SDLK_BACKSPACE: return "Backspace";
    case SDLK_DELETE: return "Delete";
    case SDLK_INSERT: return "Insert";
    case SDLK_SPACE: return "Space";
    case SDLK_LEFT: return "Left";
    case SDLK_RIGHT: return "Right";
    case SDLK_UP: return "Up";
    case SDLK_DOWN: return "Down";
    case SDLK_HOME: return "Home";
    case SDLK_END: return "End";
    case SDLK_PAGEUP: return "PageUp";
    case SDLK_PAGEDOWN: return "PageDown";
    case SDLK_PAUSE: return "Pause";
    case SDLK_LSHIFT: case SDLK_RSHIFT: return "Shift";
    case SDLK_LCTRL: case SDLK_RCTRL: return "Control";
    case SDLK_LALT: case SDLK_RALT: return "Alt";
    case SDLK_KP_0: return "Numpad0";
    case SDLK_KP_PLUS: return "Add";
    case SDLK_KP_MINUS: return "Subtract";
    case SDLK_KP_MULTIPLY: return "Multiply";
    case SDLK_KP_DIVIDE: return "Divide";
    case SDLK_KP_PERIOD: return "Decimal";
    case SDLK_PERIOD: return "Period";
    case SDLK_COMMA: return "Comma";
    case SDLK_SEMICOLON: return "Semicolon"; // OpenCiM: turn the object being placed
    case SDLK_COLON: return "Colon";
    case SDLK_MINUS: return "Minus";
    case SDLK_PLUS: case SDLK_EQUALS: return "Plus";
    case SDLK_CAPSLOCK: return "CapsLock";
    case SDLK_PRINTSCREEN: return "PrintScreen";
    default: return {};
    }
}

std::string displayPath(const std::filesystem::path& p) {
    const auto text = p.u8string();
    return {text.begin(), text.end()};
}

} // namespace

App::App(AppOptions options) : options_(std::move(options)) {
    if (!options_.date.empty()) {
        CivilDate date;
        char extra = 0;
        if (std::sscanf(options_.date.c_str(), "%d-%d-%d%c", &date.year, &date.month, &date.day, &extra) != 3 ||
            date.month < 1 || date.month > 12 || date.day < 1 || date.day > 31)
            throw std::runtime_error("--date requires YYYY-MM-DD");
        const CivilDate roundTrip = dateOfDay(ui::dayOfDate(date.year, date.month, date.day));
        if (roundTrip.year != date.year || roundTrip.month != date.month || roundTrip.day != date.day)
            throw std::runtime_error("invalid calendar date for --date");
        screenshotDay_ = dayIndex(date);
        screenshotDate_ = ui::dayOfDate(date.year, date.month, date.day);
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) fail("cannot initialise SDL");
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    // No antialiasing here: CityRenderer does its own, which can change at any time.

    const bool noWindow = hidden();
    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE;
    flags |= noWindow ? SDL_WINDOW_HIDDEN : SDL_WINDOW_HIGH_PIXEL_DENSITY;
    window_ = SDL_CreateWindow("OpenCiM", options_.width, options_.height, flags);
    if (!window_) fail("cannot create a window");
    context_ = SDL_GL_CreateContext(window_);
    if (!context_) fail("OpenGL 4.1 is required");
    SDL_GL_SetSwapInterval(noWindow ? 0 : 1);
    gl::load();
    log::info(std::string("OpenGL ") + reinterpret_cast<const char*>(glGetString(GL_VERSION)) + " on " + reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
    glEnable(GL_MULTISAMPLE);

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui::GetStyle().WindowRounding = 4;
    ImGui_ImplSDL3_InitForOpenGL(window_, context_);
    ImGui_ImplOpenGL3_Init("#version 410 core");

    // Options that skip the interface cannot ask, so they search on their own.
    const bool ask = options_.map.empty() && !hidden();
    if (!options_.gameDir.empty()) {
        openGame(inspectFolder(utf8Path(options_.gameDir)));
        if (!vfs_) problem_ = "No usable game files in this folder: " + options_.gameDir;
    }
    else openGame(ask ? configuredGame() : locateGame());
    if (!vfs_) suggestion_ = findInSteam();
}

App::~App() {
    stopOriginalUi();
    sound_.reset();
    explorer_.reset();
    renderer_.reset();
    textures_.reset();
    if (ImGui::GetCurrentContext()) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
    }
    if (context_) SDL_GL_DestroyContext(context_);
    if (window_) SDL_DestroyWindow(window_);
    SDL_Quit();
}

void App::openGame(const std::optional<GameInstall>& install) {
    if (!install) return;
    const ValidationReport report = validate(*install);
    log::info("game data: " + displayPath(install->dataDir));
    for (const auto& m : report.missing) log::error("missing archive: " + m);
    if (!report.ok()) return;

    stopOriginalUi();
    sound_.reset();
    explorer_.reset();
    renderer_.reset();
    textures_.reset();
    vfs_ = std::make_unique<Vfs>();
    vfs_->mountGame(install->dataDir, contentDir());
    textures_ = std::make_unique<TextureCache>(*vfs_);
    renderer_ = std::make_unique<CityRenderer>(*vfs_, *textures_);
    explorer_ = std::make_unique<AssetExplorer>(*vfs_, *textures_);
    loadGraphics();
    if (!hidden()) sound_ = std::make_unique<Soundscape>(*vfs_);
    maps_ = listMaps(*vfs_);
}

void App::loadGraphics() {
    if (hidden()) {
        // The same pictures and times on every computer, whatever its settings.
        std::string lines = options_.graphics;
        std::replace(lines.begin(), lines.end(), ';', '\n');
        graphics_ = {};
        graphics_.read(lines);
        remastered_ = {};
        remastered_.read(lines);
    } else {
        std::ifstream file(userDataDir() / "userdata/settings.script", std::ios::binary);
        const std::string text(std::istreambuf_iterator<char>(file), {});
        windowSettings_ = WindowSettings::fromScript(text);
        graphics_.read(text);
        remastered_ = {};
        remastered_.read(text);
    }
    applyGraphics();
}

void App::saveGraphics() {
    const auto path = userDataDir() / "userdata/settings.script";
    std::string text;
    {
        std::ifstream file(path, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(file), {});
    }
    // A first start of the original interface copies this file too.
    if (text.empty() && vfs_ && vfs_->exists("metro/defaults/settings.script")) text = vfs_->readText("metro/defaults/settings.script");
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << graphics_.writeTo(std::move(text));
    if (!file) log::warning("could not save the graphics settings");
}

void App::applyGraphics() {
    // The game's shadows are 1024 and 2048 texels wide around what the camera
    // sees (engine.script). OpenCiM's map reaches further: it is kept between frames.
    render_.shadowSize = graphics_.shadows * 2048;
    render_.samples = graphics_.antialiasing;
    adaptiveScale_ = graphics_.renderScale;
    slowFrames_ = fastFrames_ = 0;
    render_.scale = static_cast<float>(adaptiveScale_) / 100;
    render_.lightModels = graphics_.lightModels;
    render_.waterReflections = graphics_.waterReflections;
    render_.agentDistance = static_cast<float>(graphics_.agentDistance) / 100;
    if (textures_) textures_->setAnisotropy(graphics_.anisotropy);
    if (!hidden()) SDL_GL_SetSwapInterval(graphics_.vsync ? 1 : 0);
}

void App::adjustRenderScale(double elapsed, bool cityActive) {
    if (!graphics_.adaptiveResolution || !cityActive) {
        adaptiveScale_ = graphics_.renderScale;
        slowFrames_ = fastFrames_ = 0;
    } else {
        // Aim for a stable 60 FPS. Wait for sustained slow frames so a map
        // load or a brief simulation spike does not resize the framebuffer.
        if (elapsed > 0.022) {
            slowFrames_ += elapsed;
            fastFrames_ = 0;
        } else {
            slowFrames_ = std::max(0.0, slowFrames_ - elapsed);
            fastFrames_ = elapsed < 0.0185 ? fastFrames_ + elapsed : 0;
        }
        if (slowFrames_ >= 0.8) {
            adaptiveScale_ = std::max(50, adaptiveScale_ - 10);
            slowFrames_ = fastFrames_ = 0;
        } else if (fastFrames_ >= 5.0) {
            adaptiveScale_ = std::min(graphics_.renderScale, adaptiveScale_ + 5);
            fastFrames_ = 0;
        }
    }
    render_.scale = static_cast<float>(adaptiveScale_) / 100;
}

void App::drawGraphicsSettings() {
    if (!ImGui::CollapsingHeader("Graphics")) return;
    const GraphicsSettings before = graphics_;
    const auto combo = [](const char* label, int& value, std::initializer_list<std::pair<const char*, int>> choices) {
        const char* shown = "";
        for (const auto& [name, v] : choices)
            if (v == value) shown = name;
        ImGui::SetNextItemWidth(160);
        if (!ImGui::BeginCombo(label, shown)) return;
        for (const auto& [name, v] : choices)
            if (ImGui::Selectable(name, v == value)) value = v;
        ImGui::EndCombo();
    };
    combo("Shadows", graphics_.shadows, {{"Off", 0}, {"Low", 1}, {"High", 2}});
    combo("Antialiasing", graphics_.antialiasing, {{"Off", 0}, {"2x", 2}, {"4x", 4}, {"6x", 6}});
    combo("Anisotropic filtering", graphics_.anisotropy, {{"Off", 0}, {"2x", 2}, {"4x", 4}, {"8x", 8}, {"16x", 16}});
    ImGui::SetNextItemWidth(160);
    ImGui::SliderInt("Resolution", &graphics_.renderScale, 50, 100, "%d %%", ImGuiSliderFlags_AlwaysClamp);
    const bool dragging = ImGui::IsItemActive();
    ImGui::SetItemTooltip("Of the city, the interface stays sharp");
    ImGui::Checkbox("Adaptive resolution (60 FPS)", &graphics_.adaptiveResolution);
    if (graphics_.adaptiveResolution) ImGui::TextDisabled("Current city resolution: %d %%", adaptiveScale_);
    ImGui::Checkbox("Simplified models in the distance", &graphics_.lightModels);
    ImGui::SliderInt("Vehicles and people drawn up to", &graphics_.agentDistance, 100, 400, "%d %%", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("Beyond 300 m, as the original game does");
    ImGui::Checkbox("Vertical synchronisation", &graphics_.vsync);
    if (graphics_ != before) {
        applyGraphics();
        graphicsChanged_ = true;
    }
    if (graphicsChanged_ && !dragging) {
        saveGraphics();
        graphicsChanged_ = false;
    }
}

void App::openMap(const std::string& path) {
    try {
        problem_.clear();
        City loaded = City::load(*vfs_, path);
        if (remastered_.realisticCapacity) RealisticCapacity::apply(loaded.catalog, *vfs_);
        float populationScale = 1;
        if (remastered_.realisticCity) populationScale = RealisticCity::apply(loaded, *vfs_).populationScale();
        simulation_.reset();
        renderer_->setCity(loaded);
        city_.emplace(std::move(loaded));
        Simulation::Options options;
        options.allDoors = remastered_.allDoors;
        options.realisticWear = remastered_.realisticWear;
        options.realisticEconomy = remastered_.realisticEconomy;
        options.servicesTraffic = remastered_.servicesTraffic;
        options.realisticCity = remastered_.realisticCity;
        options.populationScale = populationScale;
        simulation_ = std::make_unique<Simulation>(*vfs_, *city_, options);
        hiddenItems_ = changedCells_ = 0;
        movingHidden_ = false;
        std::vector<CityRenderer::AgentKind> kinds;
        for (const Simulation::Kind& k : simulation_->kinds()) kinds.push_back({k.def, k.walk ? &*k.walk : nullptr, k.fixed, k.motion.get(), k.mesh.get()});
        renderer_->setAgentKinds(kinds);
        sceneKinds_ = kinds.size();
        lines_.reset();
        showAgents();
        title_ = path;
        camera_ = Camera{};
        camera_.target = city_->center();
        SDL_SetWindowTitle(window_, ("OpenCiM - " + path).c_str());
    } catch (const std::exception& e) {
        problem_ = "This map could not be opened: " + std::string(e.what());
        log::error(problem_);
    }
}

void App::openMesh(const std::string& path) {
    simulation_.reset();
    city_.reset();
    const float radius = renderer_->setSingleObject(path, remastered_.servicesTraffic);
    problem_ = radius > 0 ? std::string() : "This object has no mesh that can be shown.";
    title_ = path;
    camera_ = Camera{};
    camera_.yaw = 2.6f;
    camera_.pitch = 0.4f;
    camera_.distance = std::max(0.5f, radius * 3.2f);
}

void App::applyCameraOption() {
    float x, z, yaw, pitch, distance;
    if (std::sscanf(options_.camera.c_str(), "%f,%f,%f,%f,%f", &x, &z, &yaw, &pitch, &distance) != 5)
        throw std::runtime_error("--camera expects x,z,yaw,pitch,distance");
    camera_.target = {x, city_ ? city_->groundHeight(x, z) : 0, z};
    camera_.yaw = yaw * kPi / 180;
    camera_.pitch = pitch * kPi / 180;
    camera_.distance = distance;
}

void App::clampCamera() {
    camera_.pitch = std::clamp(camera_.pitch, kMinPitch, kMaxPitch);
    if (city_) {
        const bool classic = mode_ == Mode::Classic; // limits from the game's engine.script
        camera_.distance = std::clamp(camera_.distance, classic ? 12.0f : 4.0f, classic ? 310.0f : 3000.0f);
        camera_.farPlane = classic ? 600.0f : std::max(4000.0f, camera_.distance * 3);
        if (!classic && camera_.distance > 300.0f) {
            const float diagonal = std::hypot(static_cast<float>(city_->map.width), static_cast<float>(city_->map.depth)) * city_->map.cellSize;
            camera_.farPlane = std::max(camera_.farPlane, camera_.distance + diagonal + 100.0f);
        }
        camera_.target.x = std::clamp(camera_.target.x, 0.0f, static_cast<float>(city_->map.width) * city_->map.cellSize);
        camera_.target.z = std::clamp(camera_.target.z, 0.0f, static_cast<float>(city_->map.depth) * city_->map.cellSize);
        camera_.target.y = std::max(city_->groundHeight(camera_.target.x, camera_.target.z), GridMap::kWaterLevel * GridMap::kHeightUnit);
        render_.fogStart = classic ? 300.0f : std::max(600.0f, camera_.distance * 1.5f);
        render_.fogLength = classic ? 1500.0f : 3400.0f;
    } else {
        camera_.distance = std::clamp(camera_.distance, 0.1f, 2000.0f);
        camera_.farPlane = camera_.distance * 4 + 100;
        render_.fogStart = 1e6f;
    }
}

void App::showChanges(const City& city, const Simulation& simulation) {
    // Its moving pieces are drawn among the agents.
    if (!movingHidden_)
        for (const std::uint32_t item : simulation.animatedItems()) renderer_->hideItem(item);
    movingHidden_ = true;
    for (; hiddenItems_ < simulation.removedItems().size(); ++hiddenItems_) renderer_->hideItem(simulation.removedItems()[hiddenItems_]);
    for (; changedCells_ < city.changedCells.size(); ++changedCells_) renderer_->updateGround(city, city.changedCells[changedCells_]);
}

void App::showAgents() {
    simulation_->settleGround(*city_);
    showChanges(*city_, *simulation_);
    const auto preview = lines_.preview(*simulation_);
    // A stop bent to its slope or a tram crossover brings a model of its own.
    if (sceneKinds_ != simulation_->kinds().size()) {
        std::vector<CityRenderer::AgentKind> kinds;
        for (const Simulation::Kind& k : simulation_->kinds()) kinds.push_back({k.def, k.walk ? &*k.walk : nullptr, k.fixed, k.motion.get(), k.mesh.get()});
        renderer_->setAgentKinds(kinds);
        sceneKinds_ = kinds.size();
    }
    if (!preview) return renderer_->setAgents(simulation_->agents());
    std::vector<Agent> agents = simulation_->agents();
    agents.push_back(*preview);
    renderer_->setAgents(agents);
}

void App::drawOverlay() {
    if (!simulation_ || !city_ || !showLines_) return;
    const ImGuiIO& io = ImGui::GetIO();
    lines_.drawOverlay(*simulation_, *city_, camera_, io.DisplaySize.x, io.DisplaySize.y, {io.MousePos.x, io.MousePos.y}, !io.WantCaptureMouse);
}

void App::updateLight(double elapsed) {
    render_.atmosphere = {};
    render_.overview = city_ && mode_ == Mode::Enhanced;
    render_.weatherFog = false;
    render_.fogStrength = render_.overview ? 0.0f : 1.0f;
    if (!city_) {
        // Asset previews support the same day/night lighting when an hour is
        // explicitly requested (for inspecting DLC vehicle materials).
        if (options_.hour >= 0) {
            render_.light = lightingAt(Location{}, options_.hour);
            render_.atmosphere.windows = render_.atmosphere.headlights = true;
            illuminateWindows(render_.atmosphere, options_.hour, screenshotDate_.value_or(windowDate_), "");
            illuminateLandmarks(render_.atmosphere, options_.hour, render_.light.darkness, screenshotDay_.value_or(dayOfYear_), landmarkDaySeconds_);
        } else render_.light = {};
    }
    else if (simulation_ && remastered_.changesSky()) {
        const CivilDate date = simulation_->company().date();
        windowDate_ = screenshotDate_.value_or(ui::dayOfDate(date.year, date.month, date.day));
        advanceRemastered(*city_, dayIndex(date), speed_, elapsed);
        applyRemasteredLighting(city_->location);
        render_.overview = mode_ == Mode::Enhanced;
        finishLight(*city_, elapsed, dayNightOn());
    } else if (dayAndNight_ && mode_ == Mode::Enhanced) {
        render_.light = lightingAt(city_->location, simulation_->hour());
        render_.atmosphere.windows = render_.atmosphere.headlights = true;
        const CivilDate date = simulation_->company().date();
        illuminateWindows(render_.atmosphere, simulation_->hour(),
                          screenshotDate_.value_or(ui::dayOfDate(date.year, date.month, date.day)), city_->location.region);
        illuminateLandmarks(render_.atmosphere, simulation_->hour(), render_.light.darkness, screenshotDay_.value_or(dayIndex(simulation_->company().date())),
                            1440.0f / std::max(1, speed_));
        finishLight(*city_, elapsed, true);
    } else {
        render_.light = classicLighting(city_->location);
        finishLight(*city_, elapsed, false);
    }
    if (!city_) render_.hdr = false;
}

void App::finishLight(const City& city, double elapsed, bool cycle) {
    plainLight_ = render_.light;
    render_.hdr = graphics_.bloom;
    if (!render_.hdr) return;
    if (bloomCity_ != city.serial) {
        bloomCity_ = city.serial;
        bloomSeconds_ = 0;
        if (renderer_) renderer_->resetExposure();
    }
    bloomSeconds_ += static_cast<float>(elapsed);
    render_.light = hdrLighting(render_.light, city.location, cycle);
    BloomParams& b = render_.bloom;
    // engine.script: the saturation rises from grey in half a second once the
    // city is shown, to the location's times the menu's.
    // (In a scenario the engine first waits 3 s, grey, and turns to colour in
    // 3 s; OpenCiM does not tell scenarios apart here yet.)
    const float rise = hidden() ? 1.0f : std::clamp(bloomSeconds_ * 2.0f, 0.0f, 1.0f);
    b.saturation = rise * city.location.saturation * graphics_.saturation;
    b.saturationWeight = 1.0f;
    // The original has a fixed hour; at night its exposure would light up the
    // dark city: OpenCiM keeps it from going below a daylight value.
    b.exposureFloor = cycle ? 0.12f : 0.0f;
    b.strength = 1.0f - 0.75f * render_.light.darkness;
    b.settle = hidden();
}

void App::handleEvent(const SDL_Event& event) {
    ImGui_ImplSDL3_ProcessEvent(&event);
    const ImGuiIO& io = ImGui::GetIO();
    switch (event.type) {
    case SDL_EVENT_QUIT: running_ = false; break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (!io.WantCaptureMouse) camera_.distance *= std::exp(-0.12f * event.wheel.y);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event.button.button == SDL_BUTTON_LEFT) dragged_ = io.WantCaptureMouse ? 1e6f : 0;
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        // A click, as opposed to the end of a drag.
        if (event.button.button == SDL_BUTTON_LEFT && dragged_ < 5 && simulation_ && city_ && showLines_ && !io.WantCaptureMouse) {
            int width = 0, height = 0;
            SDL_GetWindowSize(window_, &width, &height);
            lines_.click(*simulation_, *city_, camera_, static_cast<float>(width), static_cast<float>(height), {event.button.x, event.button.y});
        }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        dragged_ += std::abs(event.motion.xrel) + std::abs(event.motion.yrel);
        if (io.WantCaptureMouse) break;
        if (event.motion.state & SDL_BUTTON_RMASK) {
            camera_.yaw -= event.motion.xrel * 0.005f;
            camera_.pitch += event.motion.yrel * 0.005f;
        } else if (event.motion.state & (SDL_BUTTON_LMASK | SDL_BUTTON_MMASK)) {
            const float scale = camera_.distance * 0.0012f;
            if (city_) camera_.pan(-event.motion.xrel * scale, event.motion.yrel * scale);
            else camera_.yaw -= event.motion.xrel * 0.005f;
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        if (event.key.key == SDLK_ESCAPE) lines_.stopBuilding();
        if (event.key.key == SDLK_R && !ImGui::GetIO().WantTextInput) lines_.turn();
        if (event.key.key == SDLK_F11) SDL_SetWindowFullscreen(window_, !(SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN));
        break;
    default: break;
    }
}

void App::applyGameWindow() {
    // Keep the live script layout and scene. UiRenderer and uiScaleX/Y map
    // drawing and pointer input between that layout and the new window.
    const auto& want = windowSettings_;
    SDL_SetWindowResizable(window_, false);
    if (want.fullscreen) {
        SDL_SetWindowFullscreenMode(window_, nullptr); // the desktop's own size
        SDL_SetWindowFullscreen(window_, true);
    } else {
        SDL_SetWindowFullscreen(window_, false);
        SDL_SyncWindow(window_);
        int w = want.width, h = want.height;
        SDL_Rect usable{};
        if (const SDL_DisplayID display = SDL_GetDisplayForWindow(window_); display && SDL_GetDisplayUsableBounds(display, &usable)) {
            int top = 0, left = 0, bottom = 0, right = 0;
            SDL_GetWindowBordersSize(window_, &top, &left, &bottom, &right);
            // Larger than the screen: the window the screen can show whole.
            w = std::min(w, usable.w - left - right);
            h = std::min(h, usable.h - top - bottom);
        }
        SDL_SetWindowSize(window_, w, h);
        SDL_SetWindowPosition(window_, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }
    SDL_SyncWindow(window_);
}

void App::startOriginalUi() {
    if (!vfs_ || ui_) return;
    ui_ = std::make_unique<ui::UiEngine>(*vfs_, userDataDir() / "userdata");
    uiRenderer_ = std::make_unique<UiRenderer>(*textures_);
    uiRenderer_->setSceneDrawer([this](const ui::Viewport& v, int x, int y, int w, int h) { return drawMenuScene(v, x, y, w, h); });
    uiRenderer_->setTargetDrawer([this](const ui::Viewport& v, int w, int h) { return drawTargetScene(v, w, h); });
    if (sound_ && sound_->available()) {
        uiSound_ = std::make_unique<MixerOutput>(sound_->mixer());
        ui_->setSoundOutput(uiSound_.get());
    }
    ui_->interpreter().log = [](const std::string& line) { log::info("script: " + line); };
    if (!options_.screenshot.empty()) {
        // A picture of a given size: the game sees a screen of that size.
        ui_->displayModes.push_back({options_.width, options_.height, 60});
        ui_->desktopMode = {options_.width, options_.height, 60};
    } else if (const SDL_DisplayID display = SDL_GetDisplayForWindow(window_)) {
        int count = 0;
        if (SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &count)) {
            // The game lists them from the smallest; SDL from the largest.
            for (int i = count - 1; i >= 0; --i)
                ui_->displayModes.push_back({modes[i]->w, modes[i]->h, static_cast<int>(std::lround(modes[i]->refresh_rate))});
            SDL_free(modes);
        }
        if (const SDL_DisplayMode* d = SDL_GetDesktopDisplayMode(display)) ui_->desktopMode = {d->w, d->h, static_cast<int>(std::lround(d->refresh_rate))};
    }
    int w = options_.width, h = options_.height;
    if (options_.screenshot.empty()) {
        applyGameWindow();
        SDL_GetWindowSize(window_, &w, &h);
        log::info("interface laid out for " + std::to_string(w) + "x" + std::to_string(h) +
                  ((SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) ? ", full screen" : ", in a window"));
    }
    try {
        ui_->start(w, h);
    } catch (const std::exception& e) {
        log::error(std::string("the game's interface cannot start: ") + e.what());
        stopOriginalUi();
        return;
    }
    if (options_.screenshot.empty()) SDL_StartTextInput(window_);
}

void App::measureFrames(int count, int w, int h) {
    // As the window does, at 60 frames a second: the interface and the
    // simulation, then the city and the interface drawn, waiting for the GPU.
    using Clock = std::chrono::steady_clock;
    double update = 0, draw = 0, worst = 0;
    for (int f = 0; f < count && ui_; ++f) {
        const auto a = Clock::now();
        ui_->update(1.0 / 60);
        updateRemastered(1.0 / 60);
        const auto b = Clock::now();
        const bool scene = drawUiScene(w, h, static_cast<float>(ui_->seconds()));
        drawSceneShots();
        uiRenderer_->draw(*ui_, w, h, w, h, !scene);
        glFinish();
        const auto c = Clock::now();
        const double u = std::chrono::duration<double, std::milli>(b - a).count(), d = std::chrono::duration<double, std::milli>(c - b).count();
        update += u;
        draw += d;
        worst = std::max(worst, u + d);
    }
    char line[200];
    std::snprintf(line, sizeof line, "frames: %d, update %.2f ms, drawing %.2f ms a frame, worst %.1f ms; %zu agents, %zu draw calls", count, update / std::max(1, count),
                  draw / std::max(1, count), worst, ui_ && ui_->grid() && ui_->grid()->simulation() ? ui_->grid()->simulation()->agents().size() : std::size_t{0}, stats_.drawCalls);
    log::info(line);
}

double App::updateUi(double elapsed) {
    // At the fast speeds a late frame would ask the next one for more of the
    // city's life, later still, down to a few frames a second. Each frame
    // lives what the simulation can do in kBudget instead: when a city is too
    // much for the processor, the game slows down, its clock with it.
    constexpr double kBudget = 0.018, kLeast = 1.0 / 120, kMost = 1.0 / 30;
    const auto grid = ui_->grid();
    const bool fast = grid && grid->timeSpeed() > 1;
    double lived = std::min(elapsed, 0.1);
    if (fast) lived = std::min(lived, std::clamp(kBudget / std::max(updateCost_, 1e-3), kLeast, kMost));
    const Uint64 before = SDL_GetTicksNS();
    ui_->update(lived);
    updateSeconds_ = static_cast<double>(SDL_GetTicksNS() - before) * 1e-9;
    if (!fast) updateCost_ = 0;
    else if (lived > 1e-4) updateCost_ += 0.15 * (updateSeconds_ / lived - updateCost_);
    return lived;
}

void App::measurePace(int count, int w, int h) {
    // As one plays: each frame lives the time the one before took, and the
    // graphics card works beside the simulation.
    const Uint64 start = SDL_GetTicksNS();
    Uint64 last = start;
    double elapsed = 1.0 / 60, worst = 0, played = 0;
    for (int f = 0; f < count && ui_; ++f) {
        const double lived = updateUi(elapsed);
        played += lived;
        updateRemastered(lived);
        const bool scene = drawUiScene(w, h, static_cast<float>(ui_->seconds()));
        drawSceneShots();
        uiRenderer_->draw(*ui_, w, h, w, h, !scene);
        SDL_GL_SwapWindow(window_);
        const Uint64 now = SDL_GetTicksNS();
        elapsed = static_cast<double>(now - last) * 1e-9;
        worst = std::max(worst, elapsed);
        last = now;
    }
    glFinish();
    const double seconds = static_cast<double>(SDL_GetTicksNS() - start) * 1e-9;
    char line[160];
    std::snprintf(line, sizeof line, "pace: %d frames, %.1f a second, worst %.1f ms; the game ran at %.0f %% of its speed", count, count / seconds, worst * 1000, 100 * played / seconds);
    log::info(line);
}

void App::stepParticles(float seconds) {
    // The fires: their object's emitters at each, in the interface's time
    // (real time in the game); still while the game is paused.
    const auto grid = ui_ ? ui_->grid() : nullptr;
    if (!grid || !grid->city() || !grid->simulation()) {
        fireParticles_.clear();
        wreckParticles_.clear();
        return;
    }
    const auto& fires = grid->simulation()->fires();
    if (fireParticlesCity_ != grid->city()->serial || (fireParticles_.empty() && !fires.empty())) {
        fireParticles_.setEffect(grid->fireEffect());
        fireParticlesCity_ = grid->city()->serial;
    }
    std::vector<ParticleField::Site> sites;
    for (const Simulation::Fire& f : fires) sites.push_back({f.id, f.position, kPi}); // placed unturned: yaw pi, as placeItem
    fireParticles_.update(sites, grid->timeSpeed() > 0 ? seconds : 0.0f);
    // The wrecks smoke: the scripts give every vehicle the same emitter for it.
    const auto wrecks = grid->simulation()->wrecks();
    if (wreckParticles_.empty() && !wrecks.empty())
        if (const ObjectDef* def = grid->simulation()->kinds()[wrecks.front().kind].def) wreckParticles_.setEffect(grid->wreckEffect(def->name));
    sites.clear();
    for (const auto& w : wrecks) sites.push_back({w.id, w.position, w.yaw});
    wreckParticles_.update(sites, grid->timeSpeed() > 0 ? seconds : 0.0f);
}

bool App::drawUiScene(int pixelsW, int pixelsH, float seconds) {
    uiCityDrawn_ = false;
    const float sinceLast = std::clamp(seconds - uiSeconds_, 0.0f, 0.1f);
    uiSeconds_ = seconds;
    const auto grid = ui_ ? ui_->grid() : nullptr;
    if (!grid || !grid->city() || !renderer_) return false;
    const auto view = grid->view();
    if (!view) return false;
    const bool newCity = uiCity_ != grid->city()->serial;
    if (newCity) {
        renderer_->setCity(*grid->city());
        uiCity_ = grid->city()->serial;
        hiddenItems_ = changedCells_ = 0;
        movingHidden_ = false;
    }
    if (newCity || uiKinds_ != grid->simulation()->kinds().size()) {
        std::vector<CityRenderer::AgentKind> kinds;
        for (const Simulation::Kind& k : grid->simulation()->kinds()) kinds.push_back({k.def, k.walk ? &*k.walk : nullptr, k.fixed, k.motion.get(), k.mesh.get()});
        renderer_->setAgentKinds(kinds);
        uiKinds_ = kinds.size();
    }
    showChanges(*grid->city(), *grid->simulation());
    renderer_->previewReplacements(grid->previewReplaced);
    renderer_->markItems(grid->marked);
    renderer_->overlayItems(grid->dataOverlay());
    renderer_->setLinePaths(grid->linePaths());
    if (!grid->preview.empty()) {
        std::vector<Agent> agents = grid->preview; // first: they win over the same model at the same place
        for (const Agent& agent : grid->simulation()->agents())
            if (!agent.builtItem || !grid->previewReplaced.contains(agent.builtItem)) agents.push_back(agent);
        renderer_->setAgents(agents);
    } else {
        renderer_->setAgents(grid->simulation()->agents());
    }
    std::vector<Particle> particles = fireParticles_.particles();
    std::vector<ParticleField::Flat> emitters = fireParticles_.emitters();
    const auto after = static_cast<std::uint16_t>(emitters.size());
    for (Particle p : wreckParticles_.particles()) {
        p.emitter = static_cast<std::uint16_t>(p.emitter + after);
        particles.push_back(p);
    }
    emitters.insert(emitters.end(), wreckParticles_.emitters().begin(), wreckParticles_.emitters().end());
    // A continuous ballistic spray from each crew member's hose.
    EmitterDef hose;
    hose.additive = false;
    hose.texture = "effects/particles/lightsmoke.dds";
    const auto hoseEmitter = static_cast<std::uint16_t>(emitters.size());
    emitters.push_back({&hose, {}});
    for (const auto& crew : grid->simulation()->firefighters()) {
        // A flexible dark hose runs from the engine's coupling, lies on the
        // pavement, then rises to the inlet held in the firefighter's hands.
        const Vec3 back{std::sin(crew.agent.yaw), 0, std::cos(crew.agent.yaw)};
        const Vec3 across{back.z, 0, -back.x};
        const Vec3 inlet = crew.nozzle + back * 0.38f + Vec3{0, -0.07f, 0};
        Vec3 ground = crew.agent.position + back * 0.55f;
        ground.y = grid->city()->groundHeight(ground.x, ground.z) + 0.045f;
        const int hoseSteps = std::clamp(static_cast<int>(std::ceil(length(ground - crew.hoseOrigin) / 0.035f)), 24, 512);
        for (int i = 0; i <= hoseSteps; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(hoseSteps);
            Vec3 at = crew.hoseOrigin * (1 - t) + ground * t + across * (std::sin(t * kPi) * 0.6f);
            const float floor = grid->city()->groundHeight(at.x, at.z) + 0.045f;
            at.y = floor + (crew.hoseOrigin.y - floor) * std::pow(1 - t, 5.0f);
            particles.push_back({at, 0.042f, 0, 0xFF383632u, hoseEmitter});
        }
        for (int i = 0; i <= 40; ++i) {
            const float t = static_cast<float>(i) / 40;
            Vec3 at = ground * (1 - t) + inlet * t;
            at.y -= std::sin(t * kPi) * 0.12f;
            particles.push_back({at, 0.042f, 0, 0xFF383632u, hoseEmitter});
        }
        if (!crew.spraying) continue;
        const Vec3 from = crew.nozzle;
        const Vec3 target = crew.target + across * (std::sin(crew.elapsed * 0.7f) * 0.25f);
        const Vec3 along = target - from;
        const Vec3 side = normalize(Vec3{along.z, 0, -along.x});
        // Overlapping soft drops form a continuous stream at every hose length.
        // Only the fine spray travels: the core never opens into dashed squares.
        const int count = std::clamp(static_cast<int>(std::ceil(length(along) / 0.06f)), 32, 1024);
        for (int i = 0; i <= count; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(count);
            const float phase = t * 73.0f - crew.elapsed * 16.0f;
            Vec3 at = from + along * t;
            at.y += 3 * t * (1 - t);
            const float spread = t * t * 0.16f;
            at = at + side * (std::sin(phase * 1.7f) * spread);
            at.y += std::cos(phase * 2.3f) * spread;
            const auto alpha = static_cast<std::uint32_t>(95.0f * (1.0f - 0.65f * t));
            particles.push_back({at, 0.06f + t * 0.10f, phase, (alpha << 24) | 0xD6EAF4u, hoseEmitter});
            if (t > 0.75f && i % 4 == 0) {
                const Vec3 mist = at + side * (std::sin(phase * 3.1f) * t * 0.4f);
                particles.push_back({mist, 0.12f + t * 0.18f, phase, 0x16D6EAF4u, hoseEmitter});
            }
        }
    }
    renderer_->setParticles(particles, emitters);
    Camera camera;
    camera.target = view->target;
    camera.pitch = view->tilt;
    camera.yaw = view->direction;
    camera.distance = view->distance;
    camera.fovY = view->fovDegrees * kPi / 180.0f;
    const Location& location = grid->city()->location;
    applyRemasteredLighting(location);
    finishLight(*grid->city(), sinceLast, dayNightOn());
    render_.overview = remastered_.freeCamera;
    if (remastered_.freeCamera) {
        const City& city = *grid->city();
        const float diagonal = std::hypot(static_cast<float>(city.map.width), static_cast<float>(city.map.depth)) * city.map.cellSize;
        camera.farPlane = std::max(camera.farPlane, camera.distance + diagonal + 100.0f);
    }
    render_.underground = grid->underground();
    render_.waterDisturbances = grid->timeSpeed() > 0;
    stats_ = renderer_->draw(camera, pixelsW, pixelsH, seconds, render_);
    render_.underground = false;
    uiCityDrawn_ = true;
    if (sound_) {
        const bool weather = remastered_.weather != RemasteredSettings::WeatherOff && !grid->underground();
        sound_->hearVehicles(grid->simulation(), camera.eye(), camera.yaw, camera.distance,
                             sinceLast * static_cast<float>(grid->timeSpeed()), grid->underground(),
                             grid->focusedSoundVehicle(), grid->timeSpeed() > 0 && ui_->soundsEnabled(),
                             camera.target, weather ? weather_.sky().wetness : 0);
        sound_->weather(weather ? &weather_.sky() : nullptr, weather_.takeStrike(), sinceLast);
    }
    return true;
}

void App::applyRemasteredLighting(const Location& location) {
    render_.light = dayNightOn() ? lightingAt(location, dayHour_, dayOfYear_) : classicLighting(location);
    render_.fogStart = 300; // the game's engine.script
    render_.fogLength = 1500;
    render_.fogStrength = 1.0f;
    render_.weatherFog = false;
    render_.atmosphere = {};
    if (remastered_.changesSky() || clockHour_) {
        const Sky& sky = weather_.sky();
        render_.light = weather_.apply(render_.light);
        Atmosphere& a = render_.atmosphere;
        a.sky = true;
        a.sunDirection = dayNightOn() ? skySunAt(location, dayHour_, dayOfYear_)
                                     : render_.light.toSun * (render_.light.darkness > 0.5f ? -1.0f : 1.0f);
        a.clouds = sky.clouds;
        a.rain = sky.rain;
        a.snow = sky.snow;
        a.mist = sky.mist;
        a.wind = sky.wind;
        a.wetness = sky.wetness;
        a.puddles = sky.puddles;
        a.heavy = sky.heavy;
        a.snowCover = sky.snowCover;
        a.flash = sky.flash;
        a.spring = sky.season.spring;
        a.autumn = sky.season.autumn;
        a.bare = sky.season.bare;
        a.dry = sky.season.dry;
        // A free camera or seasonal foliage alone must keep vanilla lighting.
        a.windows = a.headlights = dayNightOn() || remastered_.weather != RemasteredSettings::WeatherOff;
        if (dayNightOn()) illuminateWindows(a, dayHour_, screenshotDate_.value_or(windowDate_), location.region);
        illuminateLandmarks(a, dayHour_, render_.light.darkness, dayOfYear_, landmarkDaySeconds_);
        // Deep blue overhead by day, dark at night, grey under clouds and in the mist.
        const float day = 1 - render_.light.darkness;
        const float summer = 0.5f + 0.5f * std::cos((static_cast<float>(dayOfYear_) - 172.0f) * 2.0f * kPi / 365.0f);
        const Vec3 daylight = Vec3{0.19f, 0.34f, 0.62f} * (1 - summer) + Vec3{0.25f, 0.45f, 0.82f} * summer;
        const Vec3 blue = daylight * day + Vec3{0.012f, 0.018f, 0.045f} * (1 - day);
        const float grey = std::clamp(0.85f * sky.clouds + sky.mist, 0.0f, 1.0f);
        a.zenith = blue * (1 - grey) + render_.light.fogColor * (0.85f * grey);
        // Darkness and camera distance alone never create atmospheric fog.
        const float haze = std::clamp(sky.mist * 0.95f + sky.rain * 0.30f + sky.snow * 0.42f, 0.0f, 0.92f);
        render_.fogStrength = haze;
        render_.weatherFog = true;
        render_.fogStart = 100.0f + 500.0f * (1.0f - haze);
        render_.fogLength = 400.0f + 2400.0f * (1.0f - haze);
    }
}

int App::gameDayOfYear() {
    const long day = static_cast<long>(ui_->interpreter().evaluate("return MAIN.$mainClock.date;", "opencim#date", nullptr).toInt());
    if (day <= 0) return dayOfYear_;
    return dayIndex(dateOfDay(day));
}

void App::updateRemastered(double elapsed) {
    const auto grid = ui_ ? ui_->grid() : nullptr;
    if (!grid || !grid->city()) return;
    clockHour_.reset();
    windowDate_ = grid->clockDate();
    if (grid->realisticTime()) {
        clockHour_ = grid->clockHour();
    }
    advanceRemastered(*grid->city(), gameDayOfYear(), grid->timeSpeed(), elapsed);
}

void App::advanceRemastered(const City& city, int dayOfYear, double playbackSpeed, double elapsed) {
    const bool running = playbackSpeed > 0;
    const Location& location = city.location;
    dayOfYear_ = screenshotDay_.value_or(dayOfYear);
    if (running) landmarkDaySeconds_ = static_cast<float>(remastered_.effectiveDayMinutes()) * 60.0f /
        (clockHour_ ? static_cast<float>(playbackSpeed) : 1.0f);
    if (weatherCity_ != city.serial) {
        weatherCity_ = city.serial;
        dayHour_ = options_.hour >= 0 ? options_.hour : location.sunHour; // --hour for screenshots
        climate_ = Climate::of(location.region);
        weather_.reset(remastered_, climate_, dayOfYear_, dayHour_);
    }
    // Both stand still while the game is paused.
    if (clockHour_) dayHour_ = *clockHour_; // realistic time: the game's clock
    else if (!remastered_.dayNight) dayHour_ = location.sunHour;
    else if (options_.hour >= 0 && !options_.screenshot.empty()) dayHour_ = options_.hour;
    else if (running) dayHour_ = std::fmod(dayHour_ + static_cast<float>(elapsed) * 24 / (static_cast<float>(remastered_.effectiveDayMinutes()) * 60), 24.0f);
    weather_.update(running ? static_cast<float>(elapsed) : 0, remastered_, climate_, dayOfYear_, dayHour_);
}

GLuint App::drawTargetScene(const ui::Viewport& viewport, int width, int height) {
    const auto grid = ui_ ? ui_->grid() : nullptr;
    if (!uiCityDrawn_ || !grid || !renderer_) return 0;
    const auto eye = std::dynamic_pointer_cast<ui::Stub>(viewport.camera.object());
    if (!eye) return 0;
    const auto view = grid->cameraView(*eye);
    if (!view) return 0;
    Camera camera;
    camera.target = view->target;
    camera.pitch = view->tilt;
    camera.yaw = view->direction;
    camera.distance = view->distance;
    camera.fovY = view->fovDegrees * kPi / 180.0f;
    camera.farPlane = std::max(camera.farPlane, view->distance * 2);
    const int w = std::clamp(static_cast<int>(std::lround(viewport.width)), 1, width), h = std::clamp(static_cast<int>(std::lround(viewport.height)), 1, height);
    RenderOptions options = render_;
    options.scale = 1;
    options.samples = 0;
    // Secondary views have no bloom pass here: the light as before it.
    options.hdr = false;
    options.light = plainLight_;
    return renderer_->drawToTexture(camera, width, height, w, h, uiSeconds_, options);
}

namespace {

/// Turns `v` by the rotation `q`.
Vec3 rotate(const ui::Quat& q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

} // namespace

void App::drawSceneShots() {
    if (!ui_) return;
    for (const ui::UiEngine::SceneShot& shot : ui_->takeSceneShots()) {
        if (!shot.texture || shot.texture->width <= 0 || shot.texture->height <= 0) continue;
        std::vector<CityRenderer::Loose> objects;
        for (const auto& m : shot.models) {
            CityRenderer::Loose l;
            l.mesh = m.mesh;
            l.position = m.position;
            l.yaw = m.yaw;
            if (m.color) l.tint = Vec3{static_cast<float>(m.color >> 16 & 255), static_cast<float>(m.color >> 8 & 255), static_cast<float>(m.color & 255)} * (1.0f / 255);
            objects.push_back(std::move(l));
        }
        if (!shotRenderer_) shotRenderer_ = std::make_unique<CityRenderer>(*vfs_, *textures_);
        shotRenderer_->setLoose(objects);
        Camera camera;
        camera.target = shot.target;
        camera.pitch = shot.tilt;
        camera.yaw = shot.direction;
        camera.distance = shot.distance;
        camera.fovY = shot.fovDegrees * kPi / 180.0f;
        camera.farPlane = std::max(shot.farPlane, shot.distance * 2);
        RenderOptions options;
        // objectlist/renderer.script: its sun's colours and magnitude, at 8:30
        // in the morning. The direction, from over the camera, is assumed.
        const Vec3 toEye = normalize(camera.eye() - camera.target);
        options.light.toSun = normalize(toEye + Vec3{0.3f, 1.0f, 0.0f});
        options.light.sunColor = Vec3{1.0f, 0xF8 / 255.0f, 0xDD / 255.0f} * 1.25f;
        options.light.ambient = Vec3{0x22 / 255.0f, 0x22 / 255.0f, 0x22 / 255.0f} * 2.5f;
        options.fogStart = 1e6f; // its sky is hidden
        shot.texture->pixels = shotRenderer_->drawLooseToPixels(camera, shot.texture->width, shot.texture->height, options);
        ++shot.texture->revision;
    }
}

bool App::drawMenuScene(const ui::Viewport& viewport, int x, int y, int width, int height) {
    const auto scene = std::dynamic_pointer_cast<ui::Scene>(viewport.scene.object());
    const auto eye = std::dynamic_pointer_cast<ui::SceneObject>(viewport.camera.object());
    if (!scene || !eye || scene->destroyed) return false;
    // The city's scene is drawn by drawUiScene.
    for (const auto& child : scene->children)
        if (std::dynamic_pointer_cast<ui::Grid>(child)) return false;
    std::vector<CityRenderer::Loose> objects;
    for (const auto& child : scene->children) {
        const auto o = std::dynamic_pointer_cast<ui::SceneObject>(child);
        if (!o || o->destroyed || !o->visible || o->mesh.empty() || !vfs_->exists(o->mesh)) continue;
        CityRenderer::Loose l;
        l.mesh = o->mesh;
        l.position = o->position;
        l.yaw = 2.0f * std::atan2(o->orientation.y, o->orientation.w); // turned about the vertical only
        if (o->color) l.tint = Vec3{static_cast<float>(o->color >> 16 & 255), static_cast<float>(o->color >> 8 & 255), static_cast<float>(o->color & 255)} * (1.0f / 255);
        objects.push_back(std::move(l));
    }
    if (objects.empty()) return false;
    if (!menuRenderer_) menuRenderer_ = std::make_unique<CityRenderer>(*vfs_, *textures_);
    menuRenderer_->setLoose(objects);

    // The engine's camera looks along its -z, turned by its orientation.
    // Here the orbiting camera gives the same view from a point in front.
    const Vec3 forward = normalize(rotate(eye->orientation, {0, 0, -1}));
    Camera camera;
    camera.distance = 100;
    camera.target = eye->position + forward * camera.distance;
    camera.pitch = std::asin(std::clamp(-forward.y, -1.0f, 1.0f));
    camera.yaw = std::atan2(-forward.x, -forward.z);
    camera.fovY = eye->fov * kPi / 180.0f;
    camera.farPlane = eye->maxDistance;
    RenderOptions options;
    // The colours animation.script gives its sun, diffuse and ambient. The
    // direction (from the front left, as the painting is lit) and the
    // strength are assumed: its clock says 6 in the morning, its magnitude 3.
    options.light.toSun = normalize(Vec3{0.5f, 0.6f, -0.6f});
    options.light.sunColor = Vec3{1.0f, 0xE0 / 255.0f, 0xC0 / 255.0f} * 1.2f;
    options.light.ambient = Vec3{0x40 / 255.0f, 0x38 / 255.0f, 0x30 / 255.0f} * 2.0f;
    options.fogStart = 1e6f; // its sky, which has the fog, is hidden
    menuRenderer_->drawOver(camera, x, y, width, height, options);
    return true;
}

void App::stopOriginalUi() {
    if (!ui_) return;
    if (uiCity_ && renderer_) renderer_->clear();
    uiCity_ = 0;
    uiSettingsWrites_ = 0;
    ui_.reset(); // first: its sounds stop through uiSound_
    uiRenderer_.reset();
    menuRenderer_.reset();
    shotRenderer_.reset();
    uiSound_.reset();
    if (window_) {
        SDL_StopTextInput(window_);
        SDL_ShowCursor();
    }
}

float App::uiScaleX() const {
    int w = 0, h = 0;
    SDL_GetWindowSize(window_, &w, &h);
    return ui_ && w > 0 ? static_cast<float>(ui_->width()) / static_cast<float>(w) : 1.0f;
}

float App::uiScaleY() const {
    int w = 0, h = 0;
    SDL_GetWindowSize(window_, &w, &h);
    return ui_ && h > 0 ? static_cast<float>(ui_->height()) / static_cast<float>(h) : 1.0f;
}

void App::uiEvent(const SDL_Event& event) {
    const auto button = [](Uint8 b) { return b == SDL_BUTTON_LEFT ? 0 : b == SDL_BUTTON_MIDDLE ? 1 : b == SDL_BUTTON_RIGHT ? 2 : -1; };
    switch (event.type) {
    case SDL_EVENT_QUIT: running_ = false; break;
    // The interface keeps the size it was laid out for: when the window is
    // another size (F11), it is drawn stretched to the window, and the pointer
    // is brought back to its points. HUD groups move around the camera housing.
    case SDL_EVENT_WINDOW_RESIZED: break;
    case SDL_EVENT_MOUSE_MOTION:
        ui_->mouseMove(event.motion.x * uiScaleX(), event.motion.y * uiScaleY());
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (const int b = button(event.button.button); b >= 0) {
            ui_->mouseMove(event.button.x * uiScaleX(), event.button.y * uiScaleY());
            ui_->mouseButton(b, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
        }
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (event.wheel.y != 0) ui_->mouseWheel(event.wheel.y);
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (event.key.key == SDLK_F11 && event.type == SDL_EVENT_KEY_DOWN) {
            SDL_SetWindowFullscreen(window_, !(SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN));
            break;
        }
        if (const std::string name = keyName(event.key.key); !name.empty()) ui_->key(name, event.type == SDL_EVENT_KEY_DOWN, event.key.repeat);
        break;
    case SDL_EVENT_TEXT_INPUT: ui_->text(event.text.text); break;
    default: break;
    }
}

void App::moveCamera(float seconds) {
    if (!ImGui::GetIO().WantTextInput && city_) {
        const bool* keys = SDL_GetKeyboardState(nullptr);
        const auto axis = [&](SDL_Scancode plus, SDL_Scancode plus2, SDL_Scancode minus, SDL_Scancode minus2) {
            return static_cast<float>(keys[plus] || keys[plus2]) - static_cast<float>(keys[minus] || keys[minus2]);
        };
        const float speed = camera_.distance * seconds;
        camera_.pan(axis(SDL_SCANCODE_D, SDL_SCANCODE_RIGHT, SDL_SCANCODE_A, SDL_SCANCODE_LEFT) * speed,
                    axis(SDL_SCANCODE_W, SDL_SCANCODE_UP, SDL_SCANCODE_S, SDL_SCANCODE_DOWN) * speed);
        camera_.yaw += axis(SDL_SCANCODE_Q, SDL_SCANCODE_Q, SDL_SCANCODE_E, SDL_SCANCODE_E) * seconds * 1.5f;
    }
    clampCamera();
}

void App::chooseFolder() {
    SDL_ShowOpenFolderDialog(
        [](void* self, const char* const* files, int) {
            if (!files || !files[0]) return;
            App* app = static_cast<App*>(self);
            std::lock_guard lock(app->folderMutex_);
            app->chosenFolder_ = files[0];
        },
        this, window_, nullptr, false);
}

void App::useFolder(const std::filesystem::path& folder) {
    const auto install = inspectFolder(folder);
    if (!install) {
        problem_ = "No Cities in Motion files (metro.gs) in this folder: " + displayPath(folder);
        return;
    }
    const ValidationReport report = validate(*install);
    if (!report.ok()) {
        problem_ = "Files are missing in this folder:";
        for (const auto& m : report.missing) problem_ += " " + m;
        problem_ += ". Verify the game files in Steam, then try again.";
        return;
    }
    saveGamePath(folder);
    simulation_.reset();
    city_.reset();
    title_.clear();
    problem_.clear();
    openGame(install);
    if (vfs_ && options_.originalUi) startOriginalUi();
}

void App::drawInstallScreen() {
    const ImGuiViewport* view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({620, 0});
    ImGui::Begin("Where are the Cities in Motion files?", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking);
    ImGui::TextWrapped("OpenCiM needs the files of your own copy of the game. Choose the folder where it is installed. The answer is remembered.");
    ImGui::Spacing();
    if (suggestion_) {
        ImGui::TextUnformatted("Found in Steam:");
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", displayPath(suggestion_->installDir).c_str());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        if (ImGui::Button("Use this folder")) useFolder(std::filesystem::path(suggestion_->installDir));
        ImGui::SameLine();
        if (ImGui::Button("Choose another folder...")) chooseFolder();
    } else {
        if (ImGui::Button("Choose folder...")) chooseFolder();
        ImGui::SameLine();
        if (ImGui::Button("Search in Steam")) {
            suggestion_ = findInSteam();
            problem_ = suggestion_ ? "" : "The game was not found in Steam.";
        }
        ImGui::SameLine();
        if (ImGui::Button("Install from Steam")) SDL_OpenURL("steam://install/73010");
    }
    if (!problem_.empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", problem_.c_str());
    }
    ImGui::End();
}

void App::drawMenu() {
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("City")) {
        const auto items = [&](bool scenarios) {
            for (const MapInfo& m : maps_)
                if (m.scenario == scenarios && ImGui::MenuItem((m.title + "##" + m.path).c_str(), nullptr, city_ && title_ == m.path)) requestMap(m.path);
        };
        items(false);
        if (ImGui::BeginMenu("Scenario maps")) {
            items(true);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Original interface", nullptr, false, vfs_ != nullptr)) startOriginalUi();
        if (ImGui::MenuItem("Change game folder...")) chooseFolder();
        if (ImGui::MenuItem("Quit")) running_ = false;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Windows")) {
        ImGui::MenuItem("Asset explorer", nullptr, &showExplorer_);
        ImGui::MenuItem("View", nullptr, &showView_);
        ImGui::MenuItem("Lines", nullptr, &showLines_);
        ImGui::MenuItem("Company", nullptr, &showCompany_);
        ImGui::MenuItem("Log", nullptr, &showLog_);
        ImGui::EndMenu();
    }
    ImGui::TextDisabled("%s", title_.c_str());
    ImGui::EndMainMenuBar();
}

void App::requestMap(const std::string& path) {
    pendingMap_ = path;
    pendingFrames_ = 2;
}

void App::drawCityChoice() {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::Begin("Choose a city", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBringToFrontOnFocus);
    if (ImGui::BeginTable("maps", 2)) {
        ImGui::TableNextColumn();
        ImGui::TextDisabled("Free play, unlimited money");
        for (const MapInfo& m : maps_)
            if (!m.scenario && ImGui::Button((m.title + "##" + m.path).c_str(), {330, 0})) requestMap(m.path);
        ImGui::TableNextColumn();
        ImGui::TextDisabled("Campaign cities, with their company");
        for (const MapInfo& m : maps_)
            if (m.scenario && ImGui::Button((m.title + "##" + m.path).c_str(), {330, 0})) requestMap(m.path);
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextDisabled("You can build bus lines and run the company. Other vehicles,");
    ImGui::TextDisabled("loans and missions are not possible yet.");
    ImGui::End();
}

void App::drawViewWindow() {
    ImGui::SetNextWindowPos({12, 34}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("View", &showView_, ImGuiWindowFlags_AlwaysAutoResize)) {
        int mode = static_cast<int>(mode_);
        ImGui::RadioButton("Classic camera", &mode, static_cast<int>(Mode::Classic));
        ImGui::SetItemTooltip("Zoom, view distance and fog as set by the original game");
        ImGui::SameLine();
        ImGui::RadioButton("Extended", &mode, static_cast<int>(Mode::Enhanced));
        mode_ = static_cast<Mode>(mode);
        ImGui::Checkbox("Terrain", &render_.terrain);
        ImGui::SameLine();
        ImGui::Checkbox("Water", &render_.water);
        ImGui::SameLine();
        ImGui::Checkbox("Objects", &render_.objects);
        ImGui::SameLine();
        ImGui::Checkbox("Traffic and people", &render_.agents);
        ImGui::Checkbox("Relief and reflections", &render_.surfaceDetail);
        ImGui::SameLine();
        ImGui::Checkbox("Wireframe", &render_.wireframe);
        drawGraphicsSettings();
        if (simulation_) {
            ImGui::Separator();
            ImGui::TextUnformatted(formatDate(simulation_->company().date()).c_str());
            constexpr const char* kSpeeds[] = {"Pause", "1x", "2x", "4x"};
            constexpr int kFactors[] = {0, 1, 2, 4};
            for (int i = 0; i < 4; ++i) {
                ImGui::SameLine();
                if (ImGui::RadioButton(kSpeeds[i], speed_ == kFactors[i])) speed_ = kFactors[i];
            }
            ImGui::BeginDisabled(mode_ == Mode::Classic);
            ImGui::Checkbox("Day and night", &dayAndNight_);
            ImGui::SetItemTooltip("The original keeps the same light at any hour");
            ImGui::EndDisabled();
            if (dayAndNight_ && mode_ == Mode::Enhanced) {
                const int minutes = static_cast<int>(simulation_->hour() * 60);
                ImGui::SameLine();
                ImGui::Text("%02d:%02d", minutes / 60, minutes % 60);
                float hour = simulation_->hour();
                if (ImGui::SliderFloat("Hour", &hour, 0, 23.99f, "%.1f")) simulation_->setHour(hour);
            }
            int drivers = static_cast<int>(simulation_->citizens().drivers());
            if (ImGui::SliderInt("Drivers", &drivers, 0, static_cast<int>(simulation_->citizens().owners())) && drivers >= 0) simulation_->setDrivers(static_cast<std::size_t>(drivers));
            ImGui::Text("%zu citizens, %zu cars on the road, %zu on foot", simulation_->citizens().count(), simulation_->traffic().cars().size(), simulation_->pedestrians().people().size());
            ImGui::Separator();
        }
        if (sound_ && sound_->available()) {
            ImGui::Checkbox("Music", &sound_->music);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90);
            ImGui::SliderFloat("##music", &sound_->musicVolume, 0, 1, "%.2f");
            ImGui::SameLine();
            ImGui::Checkbox("Ambience", &sound_->ambience);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90);
            ImGui::SliderFloat("##ambience", &sound_->ambienceVolume, 0, 1, "%.2f");
            ImGui::Separator();
        }
        ImGui::SliderFloat("Small objects", &render_.detail, 0.25f, 4.0f, "%.2f");
        ImGui::Separator();
        ImGui::Text("%.0f frames/s", static_cast<double>(ImGui::GetIO().Framerate));
        ImGui::Text("%zu objects, %zu draw calls, %.2f M triangles", stats_.instances, stats_.drawCalls, static_cast<double>(stats_.triangles) / 1e6);
        if (city_) ImGui::Text("Position %.0f, %.0f m", static_cast<double>(camera_.target.x), static_cast<double>(camera_.target.z));
        ImGui::TextDisabled("Left drag or WASD: move   Right drag or Q/E: turn   Wheel: zoom");
    }
    ImGui::End();
}

void App::drawInterface() {
    if (!vfs_) {
        drawInstallScreen();
        return;
    }
    drawMenu();
    if (title_.empty() && pendingMap_.empty() && problem_.empty()) drawCityChoice();
    if (showView_ && !title_.empty()) drawViewWindow();
    if (showLines_ && simulation_ && !title_.empty()) {
        lines_.draw(&showLines_, *simulation_, camera_);
        drawOverlay();
    }
    if (showCompany_ && simulation_ && !title_.empty()) company_.draw(&showCompany_, *simulation_);
    if (showExplorer_ && explorer_) {
        const auto request = explorer_->draw(&showExplorer_);
        if (!request.mesh.empty()) openMesh(request.mesh);
        if (!request.map.empty()) requestMap(request.map);
    }
    if (showLog_) {
        ImGui::SetNextWindowSize({700, 260}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Log", &showLog_))
            for (const std::string& line : log::recent()) ImGui::TextUnformatted(line.c_str());
        ImGui::End();
    }
    if (!pendingMap_.empty() || !problem_.empty()) {
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::Begin("##status", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking);
        if (!pendingMap_.empty()) ImGui::Text("Loading %s...", pendingMap_.c_str());
        else {
            ImGui::TextUnformatted(problem_.c_str());
            if (ImGui::Button("Close")) problem_.clear();
        }
        ImGui::End();
    }
}

void App::buildMetro(const std::string& order) {
    std::vector<std::string> parts;
    for (std::size_t at = 0; at <= order.size();) {
        const std::size_t comma = std::min(order.find(',', at), order.size());
        parts.push_back(order.substr(at, comma - at));
        at = comma + 1;
    }
    const auto number = [&](std::size_t i) { return i < parts.size() ? std::strtof(parts[i].c_str(), nullptr) : 0.0f; };
    MetroLayout::Plan plan;
    if (parts[0].starts_with("station ")) {
        plan = simulation_->planStation(parts[0].substr(8), {number(1), 0, number(2)}, static_cast<int>(number(3)));
    } else {
        const auto kind = parts[0] == "ground" ? MetroLayout::Kind::Ground : parts[0] == "elevated" ? MetroLayout::Kind::Elevated : MetroLayout::Kind::Subway;
        plan = simulation_->planMetro({number(1), 0, number(2)}, {number(3), 0, number(4)}, kind);
    }
    if (!simulation_->buildMetro(plan)) log::warning("metro: " + order + ": " + simulation_->refusal());
    else log::info("metro: " + order + ": " + std::to_string(plan.pieces.size()) + " items, " + std::to_string(plan.removed.size()) + " taken away");
}

bool App::saveScreenshot(int w, int h, const std::string& file) {
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    for (std::size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255; // the window ignores alpha, an image file would not
    if (const GLenum e = glGetError()) log::warning("OpenGL error " + std::to_string(e));
    SDL_Surface* surface = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, pixels.data(), w * 4);
    const bool ok = surface && SDL_FlipSurface(surface, SDL_FLIP_VERTICAL) && SDL_SaveBMP(surface, file.c_str());
    SDL_DestroySurface(surface);
    if (!ok) log::error(std::string("cannot save the screenshot: ") + SDL_GetError());
    return ok;
}

int App::takeScreenshot() {
    if (!vfs_) {
        log::error("no usable game installation");
        return 2;
    }
    const int w = options_.width, h = options_.height;
    if (options_.originalUi) {
        // The game's interface alone: run it for a while, doing the actions
        // (one a second, "wait:SEC" waits longer), then draw it.
        startOriginalUi();
        const auto shoot = [&](const std::string& file) {
            const bool scene = drawUiScene(w, h, static_cast<float>(ui_->seconds()));
            drawSceneShots();
            uiRenderer_->draw(*ui_, w, h, w, h, !scene);
            return saveScreenshot(w, h, file);
        };
        std::size_t next = 0;
        double due = 1;
        for (double t = 0; t < options_.uiSeconds && ui_; t += 1.0 / 30) {
            ui_->update(1.0 / 30);
            updateRemastered(1.0 / 30);
            stepParticles(1.0f / 30);
            if (next >= options_.uiActions.size() || t < due) continue;
            const std::string& a = options_.uiActions[next++];
            due = t + 1;
            if (a.starts_with("wait:")) due = t + std::atof(a.c_str() + 5);
            else if (a.starts_with("shot:")) shoot(a.substr(5));
            else if (a.starts_with("pace:")) measurePace(std::atoi(a.c_str() + 5), w, h);
            else if (a.starts_with("frames:")) measureFrames(std::atoi(a.c_str() + 7), w, h);
            else if (!ui_->act(a)) log::warning("interface: cannot do " + a);
        }
        if (!ui_) return 1;
        for (const auto& e : ui_->interpreter().errors()) log::warning("script: " + e);
        return shoot(options_.screenshot) ? 0 : 1;
    }
    clampCamera();
    if (simulation_) {
        for (std::size_t i = 0; i + 3 < options_.rails.size(); i += 2) {
            const Vec3 from{options_.rails[i], 0, options_.rails[i + 1]}, to{options_.rails[i + 2], 0, options_.rails[i + 3]};
            if (!simulation_->layRails(from, to)) log::warning("rails: " + simulation_->refusal());
            else log::info("rails: " + std::to_string(simulation_->railPieces()) + " pieces");
        }
        for (const std::string& order : options_.metro) buildMetro(order);
        for (std::size_t i = 0; i + 3 < options_.stops.size(); i += 4) {
            const std::uint32_t site = simulation_->stopSiteAt({options_.stops[i], 0, options_.stops[i + 1]}, static_cast<int>(options_.stops[i + 2]));
            if (site == Transit::kNone || !simulation_->placeStop(site, static_cast<std::uint8_t>(options_.stops[i + 3]), "Stop")) log::warning("no stop fits there");
        }
        // What was just built may bring models the renderer has not had yet.
        std::vector<CityRenderer::AgentKind> kinds;
        for (const Simulation::Kind& k : simulation_->kinds()) kinds.push_back({k.def, k.walk ? &*k.walk : nullptr, k.fixed, k.motion.get(), k.mesh.get()});
        renderer_->setAgentKinds(kinds);
        for (int i = 0; i < options_.simulate; ++i) simulation_->update(1);
        showAgents();
        if (options_.hour >= 0) {
            simulation_->setHour(options_.hour);
            dayAndNight_ = true;
        }
    }
    updateLight();
    render_.underground = options_.underground;
    stats_ = renderer_->draw(camera_, w, h, options_.renderTime, render_);
    render_.underground = false;
    const bool ok = saveScreenshot(w, h, options_.screenshot);
    log::info(std::to_string(stats_.instances) + " objects, " + std::to_string(stats_.drawCalls) + " draw calls, " + std::to_string(stats_.triangles) + " triangles");
    return ok ? 0 : 1;
}

int App::runBenchmark() {
    if (!city_ || !simulation_) {
        log::error("--benchmark needs a city: --map FILE");
        return 2;
    }
    // Each frame is finished before the next one: the time is all its work,
    // on the processor and on the graphics card.
    constexpr int kFrames = 120;
    std::printf("%s, %d x %d\n%8s %10s %10s %8s %8s %10s %9s\n", title_.c_str(), options_.width, options_.height, "height m", "median ms", "worst ms", "objects", "calls", "M triangles", "shadows");
    const Vec3 start = camera_.target;
    float animationTime = 0;
    for (const float distance : {150.0f, 310.0f, 800.0f, 1500.0f, 3000.0f}) {
        std::vector<double> times;
        int redrawn = 0;
        for (int i = -10; i < kFrames; ++i) { // the first ones load textures
            camera_.target = start + Vec3{distance * 0.005f * static_cast<float>(i), 0, 0};
            camera_.distance = distance;
            clampCamera();
            simulation_->update(1.0f / 60);
            showAgents();
            updateLight();
            glFinish();
            const Uint64 before = SDL_GetTicksNS();
            animationTime += 1.0f / 60;
            stats_ = renderer_->draw(camera_, options_.width, options_.height, animationTime, render_);
            glFinish();
            if (i < 0) continue;
            times.push_back(static_cast<double>(SDL_GetTicksNS() - before) * 1e-6);
            redrawn += stats_.shadowsRedrawn;
        }
        std::sort(times.begin(), times.end());
        std::printf("%8.0f %10.1f %10.1f %8zu %8zu %10.2f %5d/%d\n", static_cast<double>(distance), times[times.size() / 2], times.back(), stats_.instances, stats_.drawCalls, static_cast<double>(stats_.triangles) / 1e6, redrawn, kFrames);
    }
    return 0;
}

int App::run() {
    if (vfs_ && !options_.map.empty()) {
        if (extension(options_.map) == ".object") openMesh(options_.map);
        else openMap(options_.map);
        if (!problem_.empty() && !options_.screenshot.empty()) return 1;
        if (!options_.camera.empty()) applyCameraOption();
    }
    if (options_.benchmark) return runBenchmark();
    if (!options_.screenshot.empty()) return takeScreenshot();
    if (options_.originalUi) startOriginalUi();

    Uint64 last = SDL_GetTicksNS();
    while (running_) {
        SDL_Event event;
        if (ui_) {
            while (SDL_PollEvent(&event)) uiEvent(event);
            auto cutout = macDisplayCutout(window_);
            cutout.left *= uiScaleX();
            cutout.right *= uiScaleX();
            cutout.height *= uiScaleY();
            ui_->setDisplayCutout(cutout);
            const Uint64 now = SDL_GetTicksNS();
            const double frame = static_cast<double>(now - last) * 1e-9;
            last = now;
            const double elapsed = updateUi(frame);
            if (ui_->settingsWrites() != uiSettingsWrites_) { // the graphics menu, perhaps
                uiSettingsWrites_ = ui_->settingsWrites();
                const auto previous = windowSettings_;
                loadGraphics();
                // Unrelated saves must leave a temporary F11 toggle alone.
                if (previous != windowSettings_) applyGameWindow();
            }
            updateRemastered(elapsed);
            stepParticles(static_cast<float>(elapsed));
            if (const auto url = ui_->takeUrl()) SDL_OpenURL(url->c_str());
            if (ui_->quitting()) {
                // Started on its own, the game's interface is the program;
                // opened from the menu, it gives OpenCiM's back.
                if (options_.originalUi) running_ = false;
                stopOriginalUi();
                continue;
            }
            if (ui_->systemCursor()) SDL_ShowCursor();
            else SDL_HideCursor();
            if (sound_) sound_->update(nullptr, nullptr, camera_.target, camera_.yaw, camera_.distance);
            int w = 0, h = 0, pw = 0, ph = 0;
            SDL_GetWindowSize(window_, &w, &h);
            SDL_GetWindowSizeInPixels(window_, &pw, &ph);
            // Fewer pixels do not help a frame that waits for the simulation.
            adjustRenderScale(std::clamp(frame - std::max(0.0, updateSeconds_ - 0.004), 0.0, 0.1), uiCityDrawn_);
            const bool scene = drawUiScene(pw, ph, static_cast<float>(now % 1'000'000'000'000ull) * 1e-9f);
            if (!scene && sound_) sound_->hearVehicles(nullptr, {}, 0, 0, 0, false);
            drawSceneShots();
            uiRenderer_->draw(*ui_, ui_->width(), ui_->height(), pw, ph, !scene);
            SDL_GL_SwapWindow(window_);
            continue;
        }
        while (SDL_PollEvent(&event)) handleEvent(event);

        std::optional<std::string> folder;
        {
            std::lock_guard lock(folderMutex_);
            folder.swap(chosenFolder_);
        }
        if (folder) useFolder(utf8Path(*folder));
        if (!pendingMap_.empty() && --pendingFrames_ < 0) {
            openMap(pendingMap_);
            pendingMap_.clear();
            last = SDL_GetTicksNS();
        }

        const Uint64 now = SDL_GetTicksNS();
        const float elapsed = std::min(static_cast<float>(now - last) * 1e-9f, 0.1f);
        moveCamera(elapsed);
        last = now;
        if (simulation_ && speed_ > 0) {
            simulation_->update(elapsed * static_cast<float>(speed_));
        }
        if (simulation_) showAgents(); // also while paused: the player may build
        updateLight(elapsed);
        if (sound_) {
            sound_->update(city_ ? &*city_ : nullptr, speed_ > 0 ? simulation_.get() : nullptr, camera_.target, camera_.yaw, camera_.distance);
            const bool weather = city_ && remastered_.weather != RemasteredSettings::WeatherOff && !render_.underground;
            sound_->hearVehicles(simulation_.get(), camera_.eye(), camera_.yaw, camera_.distance,
                                 elapsed * static_cast<float>(speed_), render_.underground, Traffic::kNone, speed_ > 0,
                                 camera_.target, weather ? weather_.sky().wetness : 0);
            sound_->weather(weather ? &weather_.sky() : nullptr, weather_.takeStrike(), static_cast<float>(elapsed));
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        drawInterface();
        ImGui::Render();

        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        adjustRenderScale(elapsed, city_.has_value());
        if (renderer_) {
            render_.waterDisturbances = speed_ > 0;
            stats_ = renderer_->draw(camera_, w, h, static_cast<float>(now % 1'000'000'000'000ull) * 1e-9f, render_);
        } else {
            glViewport(0, 0, w, h);
            glClearColor(0.16f, 0.18f, 0.2f, 1);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        }
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window_);
    }
    return 0;
}

} // namespace ocim
