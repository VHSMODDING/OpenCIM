// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/UiEngine.h"

#include "core/ByteReader.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "core/Text.h"
#include "game/Weather.h"
#include "game/VehicleAvailability.h"
#include "script/Library.h"
#include "script/StateMachine.h"
#include "ui/Clock.h"
#include "ui/Constants.h"
#include "ui/CameraFollow.h"
#include "ui/VehicleWear.h"
#include "ui/Economy.h"
#include "ui/FreeCamera.h"
#include "ui/MainMenu.h"
#include "ui/UpdateCheck.h"
#include "ui/Remastered.h"
#include "ui/GraphicsMenu.h"
#include "ui/SandboxMenu.h"
#include "ui/Grid.h"
#include "ui/Scene.h"
#include "ui/Sound.h"
#include "vfs/GsWriter.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>
#include <sstream>

namespace ocim::ui {

namespace fs = std::filesystem;
using script::Interpreter;
using script::ScriptError;
using Args = std::vector<Value>;

namespace {

const Value& arg(const Args& a, std::size_t i) {
    static const Value none;
    return i < a.size() ? a[i] : none;
}

Value object(const std::shared_ptr<script::Object>& o) { return Value(o); }

std::string clean(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    while (!path.empty() && path.front() == '/') path.erase(0, 1);
    return path;
}

bool under(const std::string& path, const char* dir) { return toLower(path).starts_with(dir); }

/// MAIN: the engine itself as scripts see it.
class Main : public Bag {
public:
    explicit Main(UiEngine& engine) : Bag("Main"), engine_(engine) {}
    bool call(Interpreter&, const std::string& name, const Args&, Value& result) override {
        result = Value();
        return name == "update" || name == "forceFramerate" || name == "captureScreen" || name == "test" || name == "move";
    }
    Value get(Interpreter& in, const std::string& name) override {
        if (const auto it = props.find(name); it != props.end()) return it->second;
        if (name == "waitMessages") return Value(false);
        if (name == "fpsLimit") return Value(0.0);
        if (name == "parameter") return Value(std::string());
        if (name == "allocated_memory" || name == "reserved_memory") return Value(std::int64_t{0});
        (void)engine_;
        return Bag::get(in, name);
    }

private:
    UiEngine& engine_;
};

} // namespace

const char* mouseButtonName(int button) {
    switch (button) {
    case 0: return "MouseLeft";
    case 1: return "MouseMiddle";
    default: return "MouseRight";
    }
}

UiEngine::UiEngine(Vfs& vfs, fs::path userDir) : vfs_(vfs), userDir_(std::move(userDir)) {
    TextureRef::writer = [this](const std::string& path, const std::string& data) { return writeFile(path, data, false); };
}

UiEngine::~UiEngine() {
    TextureRef::writer = nullptr;
    // Handlers and threads hold controls that hold the engine: drop them
    // while it still exists.
    window_.reset();
    main_.reset();
}

fs::path UiEngine::diskPath(const std::string& userPath) const {
    const std::string p = clean(userPath);
    return userDir_ / utf8Path(p.substr(std::min<std::size_t>(p.size(), 9))); // after "userdata/"
}

std::optional<std::string> UiEngine::packed(const std::string& path, bool read) const {
    // userdata/saves/a/map.grid: userdata/saves/a.gs, then userdata/saves.gs...
    for (std::size_t slash = path.rfind('/'); slash != std::string::npos && slash > 9; slash = path.rfind('/', slash - 1)) {
        const fs::path archive = diskPath(path.substr(0, slash) + ".gs");
        std::error_code ec;
        if (!fs::is_regular_file(archive, ec)) continue;
        try {
            const GsArchive gs(archive);
            const std::string rest = toLower(path.substr(slash + 1));
            for (const GsArchive::Entry& e : gs.entries())
                if (toLower(e.name) == rest) {
                    if (!read) return std::string();
                    const Bytes b = gs.read(e);
                    return std::string(b.begin(), b.end());
                }
        } catch (const std::exception& e) {
            log::warning(archive.string() + ": " + e.what());
        }
        return std::nullopt;
    }
    return std::nullopt;
}

bool UiEngine::mountUserFolder(const std::string& dirIn) {
    std::string dir = clean(dirIn);
    while (!dir.empty() && dir.back() == '/') dir.pop_back();
    if (!under(dir + "/", "userdata/") || dir.size() <= 9) return false;
    std::error_code ec;
    try {
        if (fs::is_directory(diskPath(dir), ec)) vfs_.mountDirectory(diskPath(dir), dir + "/");
        else if (fs::is_regular_file(diskPath(dir + ".gs"), ec)) vfs_.mountArchive(diskPath(dir + ".gs"), dir + "/");
        else return false;
    } catch (const std::exception& e) {
        log::error("cannot open " + dir + ": " + e.what());
        return false;
    }
    return true;
}

bool UiEngine::writePackage(const std::string& pathIn, const std::vector<std::string>& files) {
    const std::string path = clean(pathIn);
    if (!under(path, "userdata/")) return false;
    std::vector<std::pair<std::string, Bytes>> content;
    const std::string folder = path.substr(0, path.size() - fs::path(path).extension().string().size()) + "/";
    for (const std::string& f : files) {
        const auto text = readFile(f);
        if (!text) {
            log::warning("writePackage: no file " + f);
            continue;
        }
        const std::string name = clean(f).substr(clean(f).rfind('/') + 1);
        content.emplace_back(name, Bytes(text->begin(), text->end()));
        in_.forgetFile(folder + name); // scripts read again from the new archive
    }
    try {
        const Bytes archive = writeGsArchive(content);
        const fs::path disk = diskPath(path);
        std::error_code ec;
        fs::create_directories(disk.parent_path(), ec);
        std::ofstream out(disk, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(archive.data()), static_cast<std::streamsize>(archive.size()));
        out.close();
        if (!out) throw std::runtime_error("cannot write " + disk.string());
    } catch (const std::exception& e) {
        log::error(std::string("writePackage: ") + e.what());
        return false;
    }
    return true;
}

std::optional<std::string> UiEngine::readFile(const std::string& pathIn) const {
    const std::string path = clean(pathIn);
    if (under(path, "userdata/")) {
        std::ifstream f(diskPath(path), std::ios::binary);
        if (!f) return packed(path, true);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }
    if (under(path, "memory/")) {
        const auto it = memory_.find(toLower(path));
        if (it == memory_.end()) return std::nullopt;
        return it->second;
    }
    if (toLower(path) == "metro/ui/menus/general.script") return generalMenu();
    // The initial traffic warm-up is only needed for maps without a saved
    // population schedule. A complete citizen snapshot resumes at its time.
    if (!vfs_.exists(path)) return std::nullopt;
    const auto streetMenu = [&](std::string script) {
        const auto at = script.find("$toolbar.addButton(\"traffic\"");
        if (at != std::string::npos && vfs_.exists("addons/opencim/scripts/streets.script"))
            script.insert(at, vfs_.readText("addons/opencim/scripts/streets.script") + "\n");
        return script;
    };
    if (toLower(path) == "metro/scripts/presimulate.script")
        return std::string("if (MAIN.$grid.hasSavedSchedules) { $loadingPos = 1.0; return; }\n") + vfs_.readText(path);

    if (toLower(path) == "addons/buildmod/scripts/game.script") {
        RemasteredSettings settings;
        settings.read(readFile("userdata/settings.script").value_or(""));
        if (!settings.buildMod) return std::string("// Build Mod disabled in General settings.\n");
    }
    if (toLower(path) == "addons/linestatisticsplus/scripts/game.script") {
        RemasteredSettings settings;
        settings.read(readFile("userdata/settings.script").value_or(""));
        if (!settings.lineStatisticsPlus)
            return std::string("// Line Statistics Plus disabled in General settings.\nfunction updateERA($year) {}\n");
    }
    if (toLower(path).ends_with("metro/ui/menus/mainmenu.script")) return extendMainMenuScript(vfs_.readText(path));
    if (toLower(path).ends_with("metro/ui/menus/audio.script")) {
        // SDL already follows the system default, the only device and speaker
        // option exposed by Sound.cpp, even with old FMOD values on disk.
        auto script = vfs_.readText(path);
        if (const auto save = script.find("$settings.exportVariables("); save != std::string::npos)
            script.insert(save, "if ($device == \"Default\" && $speakers == \"Default\") $requireRestart = false;\n  ");
        return script;
    }
    if (toLower(path).ends_with("ui/menus/graphics.script")) return extendGraphicsMenu(vfs_.readText(path));
    if (toLower(path).ends_with("metro/ui/menus/sandbox.script")) return extendSandboxMenu(vfs_.readText(path));
    if (toLower(path).ends_with("metro/scripts/main.script")) return extendMainMenuActions(extendMainScript(vfs_.readText(path)));
    if (toLower(path).ends_with("metro/scripts/editor.script")) return extendWaterEditor(streetMenu(vfs_.readText(path)));
    if (toLower(path).ends_with("metro/scripts/controls.script")) return extendCameraControls(vfs_.readText(path));
    if (toLower(path).ends_with("metro/ui/ui.script")) {
        // A choice with only a selected texture (e.g. the pause flag)
        // must release it on deselection. A zero background alone leaves
        // the previous image visible with the default white tint.
        auto script = vfs_.readText(path);
        constexpr std::string_view fallback = "else $button.background = 0;";
        if (const auto at = script.find(fallback); at != std::string::npos)
            script.replace(at, fallback.size(), "else { $button.setImage(null); $button.background = 0; }");
        return script;
    }
    if (toLower(path).ends_with("metro/scripts/ui.script")) return addCameraFollow(extendGameUi(vfs_.readText(path)));
    if (const auto lower = toLower(path); lower == "metro/ui/secondaryview/secondaryview.script" ||
        lower == "metro/ui/vehiclepanel/linevehicles.script" || lower == "metro/ui/hqpanel/policy.script") {
        auto script = vfs_.readText(path);
        if (lower.ends_with("/secondaryview.script")) script = extendSecondaryView(std::move(script));
        RemasteredSettings settings;
        settings.read(readFile("userdata/settings.script").value_or(""));
        if (settings.realisticEconomy) script = extendEconomyPanel(lower, std::move(script));
        return script;
    }
    if (toLower(path).ends_with("/scenariopanel.script")) {
        std::string script = vfs_.readText(path);
        // On reload the display rows may not yet exist. Index the list of
        // objective identifiers using its own size.
        constexpr std::string_view index = "$objectiveIDs[#$objectives-1]";
        if (const auto at = script.find(index); at != std::string::npos)
            script.replace(at, index.size(), "$objectiveIDs[#$objectiveIDs-1]");
        // The pulsing objective locations were decorative in the original.
        // Keep both the city marker and minimap marker useful after closing
        // the objective panel: clicking either reopens its objective.
        constexpr std::string_view pin = "$pin.visibility = 0.0;";
        constexpr std::string_view bind = "\n    opencim_bindObjectivePin($pin);\n";
        for (auto at = script.find(pin); at != std::string::npos; at = script.find(pin, at + pin.size() + bind.size()))
            script.insert(at + pin.size(), bind);
        script += R"gs(
function opencim_bindObjectivePin($pin) {
  $pin.clickThrough = false;
  $pin.$objectiveID = $expanded;
  MAIN.$ui.setTooltip($pin, MAIN.$scenario.$scenario.$objectives[$expanded]["title"], 0, -1);
  event $pin.mouseDown::["MouseLeft"]() {
    MAIN.$scenariopanel.showObjective(.$objectiveID);
  }
}
)gs";
        return script;
    }
    if (const std::string lower = toLower(path);
        lower.ends_with("metro/scripts/player.script") || lower.ends_with("/linepanel.script")) {
        std::string script = vfs_.readText(path);
        if (lower.ends_with("player.script")) {
            script = extendTimeScripts(lower, correctVehicleAvailability(lower, std::move(script)));
            // Keep the unlimited balance while still reporting the full operating cost.
            constexpr std::string_view monthly = "$scenarioData.$money += $data.$monthlyExpenses";
            if (const auto at = script.find(monthly); at != std::string::npos)
                script.insert(at, "if ($scenarioData.$money != 2000000000) ");
        }
        if (lower.ends_with("/linepanel.script")) {
            constexpr std::string_view repair = "MAIN.$scenario.$scenario.$money -= $price;";
            if (const auto at = script.find(repair); at != std::string::npos)
                script.insert(at, "if (MAIN.$scenario.$scenario.$money != 2000000000) ");
            // A resumed line can already have a vehicle in the city when
            // initLines calls addBus. Pass that vehicle explicitly instead of
            // relying on the caller's implicit current object.
            constexpr std::string_view spawned = "if ($bus.isSpawned()) spawnBus(current);";
            if (const auto at = script.find(spawned); at != std::string::npos)
                script.replace(at, spawned.size(), "if ($bus.isSpawned()) spawnBus($bus);");
            // List rows use 64px textures with 24px transparent padding on
            // either side of a 16px row. That padding must not take clicks.
            constexpr std::string_view margins = ".setMargins(29, 24, 0, 24);";
            for (std::size_t at = script.find(margins); at != std::string::npos; at = script.find(margins, at)) {
                at += margins.size();
                script.insert(at, "\n        .$hitContentY = true;");
            }
        }
        RemasteredSettings settings;
        settings.read(readFile("userdata/settings.script").value_or(""));
        if (settings.realisticWear) script = extendWearScripts(lower, std::move(script));
        if (settings.realisticEconomy && lower.ends_with("player.script")) script = extendEconomyScript(std::move(script));
        return script;
    }
    if (const std::string lower = toLower(path); lower.ends_with("metro/ui/annualreport/annualreport.script") || lower.ends_with("metro/ui/minimap/minimap.script"))
        return extendTimeScripts(lower, vfs_.readText(path));
    if (toLower(path) == "metro/ui/petitionbar/petitionbar.script") {
        std::string script = vfs_.readText(path);
        constexpr std::string_view ticker = "with ($ticker = new_control($bg)) {";
        if (const auto at = script.find(ticker); at != std::string::npos)
            script.insert(at + ticker.size(), "\n  .$clipChildren = true;");
        return script;
    }
    if (toLower(path) == "metro/objects/foliage/street-tree.script") {
        std::string script = vfs_.readText(path);
        // The street tree's script uses a different key from the shipped translations.
        constexpr std::string_view missing = "MAIN.$strings.$foliage_streetTree";
        if (const auto at = script.find(missing); at != std::string::npos)
            script.replace(at, missing.size(), "MAIN.$strings.$foliage_tree7");
        return script;
    }
    if ((toLower(path).starts_with("addons/metro-mainline/") || toLower(path).starts_with("addons/terminalcovers/")) && toLower(path).ends_with(".script")) {
        // The CiMx models hard-code their labels in English. Use the optional
        // translation pack while retaining those labels as a fallback.
        std::string script = vfs_.readText(path);
        static constexpr std::pair<std::string_view, std::string_view> names[] = {
            {"Metro Mainline City Station", "city_station"}, {"Metro-mainline 6 Track", "six_track"},
            {"Metro-mainline3t with canopies", "three_track"}, {"Metro-mainline Trad 2 track ", "traditional"},
            {"Metro-mainlineT1", "terminal"}, {"Metro-Branchline station", "branch"}, {"Metro-single Branchline", "single_branch"},
            {"Metro-single terminal", "single_terminal"}, {"stackable metro station", "stackable"},
            {"Station building1", "station_building"}, {"terminalroofa", "roof_a"}, {"terminalroofb", "roof_b"},
            {"terminalroof c", "roof_c"}, {"Terminal roof d", "roof_d"},
            {"small-ftbridge-1", "small_bridge"}, {"large-ftbridge1", "large_bridge"},
            {"avenuefootbridge1", "avenue_bridge"}, {"express-ftbridge1", "express_bridge"},
            {"smallArch", "small_arch"}, {"medArch", "medium_arch"}, {"largeArch", "large_arch"},
            {"lid ultra small", "roof_tiny"}, {"lid ultra small B", "roof_tiny_b"},
            {"universal short roof", "roof_short"}, {"universal short roof B", "roof_short_b"},
            {"platformroof1med", "roof_medium"}, {"platformroof med B", "roof_medium_b"},
            {"platformroof2long", "roof_long"}, {"platformroof3short", "roof_short"},
            {"platform footbridge 1 track", "steps_one"}, {"footbridge 1track shallow", "steps_shallow"},
            {"6TrackBridge", "bridge_six"},
        };
        for (const auto& [original, key] : names) {
            const std::string from = "this.displayName = \"" + std::string(original) + "\"";
            if (const auto at = script.find(from); at != std::string::npos)
                script.replace(at, from.size(), "this.displayName = (MAIN.$strings.$cimx_" + std::string(key) + " : \"" + std::string(original) + "\")");
        }
        return script;
    }
    return correctVehicleAvailability(path, vfs_.readText(path));
}

bool UiEngine::writeFile(const std::string& pathIn, const std::string& text, bool append) {
    const std::string path = clean(pathIn);
    in_.forgetFile(path);
    if (under(path, "memory/")) {
        std::string& m = memory_[toLower(path)];
        m = append ? m + text : text;
        return true;
    }
    if (!under(path, "userdata/")) return false; // the game's files stay as they are
    const fs::path disk = diskPath(path);
    std::error_code ec;
    fs::create_directories(disk.parent_path(), ec);
    std::ofstream f(disk, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    f << text;
    f.close();
    if (toLower(path) == "userdata/settings.script") {
        ++settingsWrites_;
        // The next city must compile the scripts with the new simulation options.
        for (const auto* file : {"metro/scripts/player.script", "metro/ui/hqpanel/policy.script",
                                 "metro/ui/vehiclepanel/linevehicles.script", "metro/ui/secondaryview/secondaryview.script",
                                 "metro/ui/linepanel/linepanel.script", "addons/lineStatisticsPlus/scripts/linepanel.script"})
            in_.forgetFile(file);
        in_.forgetFile("addons/buildmod/scripts/game.script");
        in_.forgetFile("addons/lineStatisticsPlus/scripts/game.script");
    }
    return static_cast<bool>(f);
}

bool UiEngine::fileExists(const std::string& pathIn) const {
    const std::string path = clean(pathIn);
    if (under(path, "userdata/")) {
        std::error_code ec;
        return fs::is_regular_file(diskPath(path), ec) || packed(path, false).has_value();
    }
    if (under(path, "memory/")) return memory_.contains(toLower(path));
    return vfs_.exists(path);
}

std::vector<std::string> UiEngine::listFiles(const std::string& dirIn, const std::string& ext) const {
    std::string dir = clean(dirIn);
    while (!dir.empty() && dir.back() == '/') dir.pop_back();
    std::vector<std::string> out;
    const std::string e = toLower(ext);
    if (under(dir + "/", "userdata/")) {
        std::error_code ec;
        for (fs::directory_iterator it(diskPath(dir), ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::string name = it->path().filename().generic_string();
            if (e.empty() || toLower(name).ends_with(e)) out.push_back(name);
        }
    } else {
        const std::string prefix = Vfs::normalise(dir) + "/";
        for (auto it = vfs_.files().lower_bound(prefix); it != vfs_.files().end() && it->first.starts_with(prefix); ++it) {
            const std::string rest = it->first.substr(prefix.size());
            if (rest.find('/') != std::string::npos) continue;
            if (e.empty() || rest.ends_with(e)) {
                const std::string& original = it->second.path;
                out.push_back(original.substr(original.size() - rest.size()));
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::shared_ptr<const Font> UiEngine::font(const std::string& dir, const std::string& language) {
    try {
        return Font::load(vfs_, dir, language);
    } catch (const std::exception& e) {
        in_.fail(std::string("font ") + dir + ": " + e.what());
        return nullptr;
    }
}

std::pair<int, int> UiEngine::textureSize(const std::string& pathIn) {
    const std::string path = Vfs::normalise(clean(pathIn));
    if (const auto it = textureSizes_.find(path); it != textureSizes_.end()) return it->second;
    std::pair<int, int> size{0, 0};
    try {
        if (vfs_.exists(path)) {
            const Bytes b = vfs_.read(path);
            ByteReader r(b);
            if (extension(path) == ".dds") {
                r.skip(12);
                size.second = static_cast<int>(r.u32());
                size.first = static_cast<int>(r.u32());
            } else if (extension(path) == ".bmp") {
                r.skip(18);
                size.first = static_cast<int>(r.u32());
                size.second = std::abs(static_cast<int>(r.u32()));
            }
        }
    } catch (const std::exception&) {
    }
    return textureSizes_[path] = size;
}

std::shared_ptr<const Bytes> UiEngine::soundData(const std::string& pathIn) {
    const std::string path = Vfs::normalise(clean(pathIn));
    if (const auto it = sounds.find(path); it != sounds.end()) return it->second;
    std::shared_ptr<const Bytes> data;
    try {
        if (vfs_.exists(path)) data = std::make_shared<const Bytes>(vfs_.read(path));
    } catch (const std::exception& e) {
        log::warning("sound " + path + ": " + e.what());
    }
    return sounds[path] = data;
}

void UiEngine::enableSounds(bool on) { sounds_ = on; }

void UiEngine::setMasterVolume(float volume) {
    master_ = std::clamp(volume, 0.0f, 1.0f);
    if (output_) output_->setMasterVolume(master_ * listener_);
}

void UiEngine::setListenerVolume(float volume) {
    listener_ = std::clamp(volume, 0.0f, 1.0f);
    if (output_) output_->setMasterVolume(master_ * listener_);
}

bool UiEngine::systemCursor() const {
    if (!window_) return true;
    const auto it = window_->props.find("systemCursor");
    return it != window_->props.end() && it->second.truthy();
}

std::optional<std::string> UiEngine::takeUrl() { return std::exchange(url_, std::nullopt); }

void UiEngine::forget(const Module* m) {
    if (hovered_.lock().get() == m) hovered_.reset();
    if (pressed_.lock().get() == m) pressed_.reset();
    if (active_.lock().get() == m) active_.reset();
}

void UiEngine::setActive(const std::shared_ptr<Control>& control) {
    const auto old = active_.lock();
    if (old == control) return;
    active_ = control;
    if (old && !old->destroyed) in_.fire(old, "onDeactivate");
    if (control) in_.fire(control, "onActivate");
}

void UiEngine::resetMouseDown() {
    pressed_.reset();
    pressedButton_ = -1;
}

void UiEngine::install() {
    script::installLibrary(in_);
    Interpreter& in = in_;
    in.reader = [this](const std::string& path) { return readFile(path); };
    in.writer = [this](const std::string& path, const std::string& text, bool append) { return writeFile(path, text, append); };
    in.machineExtender = [](const std::string& path, script::MachineDef& def) {
        if (toLower(path).ends_with("metro/scripts/main.states")) extendMainStates(def);
    };

    main_ = std::make_shared<Main>(*this);
    in.constant("MAIN", object(main_));
    in.constant("PLATFORM", Value("windows")); // the scripts know Windows and the rest; OpenCiM acts as the PC version
    in.constant("OPENGL", Value(std::int64_t{1}));
    installConstants(in);
    in.constant("WHITE", Value(std::int64_t{0xFFFFFFFF}));
    in.constant("BLACK", Value(std::int64_t{0xFF000000}));
    in.constant("GRAY", Value(std::int64_t{0xFF808080}));
    in.constant("RED", Value(std::int64_t{0xFFFF0000}));
    in.constant("GREEN", Value(std::int64_t{0xFF00FF00}));
    in.constant("BLUE", Value(std::int64_t{0xFF0000FF}));
    in.constant("YELLOW", Value(std::int64_t{0xFFFFFF00}));
    in.constant("PI", Value(3.14159265358979323846));
    in.constant("GSCRIPT_VERSION", Value("4.0.1"));

    // The window, its viewports and their controls.
    in.define("new_window", [this](Interpreter&, const Args&) {
        if (!window_) window_ = std::make_shared<Window>(*this);
        return object(window_);
    });
    // new_viewport(video): a view of the window; new_viewport(control): a
    // view drawn inside a control (the main menu's animation).
    in.define("new_viewport", [this](Interpreter&, const Args& a) {
        auto v = std::make_shared<Viewport>(*this);
        v->visible = true;
        v->setRect(0, 0, width_, height_);
        if (const auto parent = std::dynamic_pointer_cast<Module>(arg(a, 0).object())) v->attach(parent);
        else if (window_) window_->video->viewports.push_back(v);
        return object(v);
    });
    const auto parentOf = [](const Value& v) { return std::dynamic_pointer_cast<Module>(v.object()); };
    in.define("new_desktop", [this, parentOf](Interpreter&, const Args& a) {
        auto d = std::make_shared<Desktop>(*this);
        d->visible = true;
        d->setRect(0, 0, width_, height_);
        d->attach(parentOf(arg(a, 0)));
        return object(d);
    });
    const auto control = [this, parentOf](const char* name, auto make) {
        in_.define(name, [parentOf, make](Interpreter&, const Args& a) {
            std::shared_ptr<Control> c = make();
            c->attach(parentOf(arg(a, 0)));
            return object(c);
        });
    };
    control("new_control", [this] { return std::make_shared<Control>(*this); });
    control("new_editControl", [this] {
        auto e = std::make_shared<EditControl>(*this);
        e->visible = true;
        return e;
    });
    control("new_tracerControl", [this] { return std::make_shared<TracerControl>(*this, "tracerControl"); });
    control("new_pinControl", [this] { return std::make_shared<TracerControl>(*this, "pinControl"); });
    control("new_mapControl", [this] { return std::make_shared<MapControl>(*this, "mapControl"); });
    control("new_mapItem", [this] { return std::make_shared<MapItem>(*this, "mapItem"); });
    control("new_mapViewport", [this] { return std::make_shared<MapViewport>(*this); });
    control("new_mapRoute", [this] { return std::make_shared<MapRoute>(*this); });
    for (const char* kind : {"new_textControl", "new_gaugeControl", "new_pointerControl", "new_tracerOrganizer"})
        control(kind, [this, kind] { return std::make_shared<Control>(*this, std::string(kind).substr(4)); });

    control("new_graphControl", [this] { return std::make_shared<GraphControl>(*this); });

    // Sounds and clocks.
    installSounds(*this);
    installClocks(*this);
    installScene(*this);
    installGrid(*this);

    // Screen modes, members as GSystem.dll names them (width, height, bits,
    // freq). OpenCiM's window stays the size the player gives it.
    const auto mode = [](const DisplayMode& d) {
        auto m = std::make_shared<Bag>("DisplayMode");
        m->props["width"] = Value(static_cast<std::int64_t>(d.width));
        m->props["height"] = Value(static_cast<std::int64_t>(d.height));
        m->props["bits"] = Value(std::int64_t{32});
        m->props["freq"] = Value(static_cast<std::int64_t>(d.freq));
        return m;
    };
    in.define("display_modes", [this, mode](Interpreter&, const Args&) {
        auto l = std::make_shared<script::List>();
        if (displayModes.empty()) l->items.emplace_back(std::static_pointer_cast<script::Object>(mode({width_, height_, 60})));
        for (const DisplayMode& d : displayModes) l->items.emplace_back(std::static_pointer_cast<script::Object>(mode(d)));
        return Value(l);
    });
    in.define("current_display_mode", [this, mode](Interpreter&, const Args&) {
        return object(mode(desktopMode.width ? desktopMode : DisplayMode{width_, height_, 60}));
    });

    // Files.
    in.define("file_exists", [this](Interpreter&, const Args& a) { return Value(fileExists(arg(a, 0).toString())); });
    in.define("read_file", [this](Interpreter&, const Args& a) { return Value(readFile(arg(a, 0).toString()).value_or("")); });
    in.define("read_lines", [this](Interpreter&, const Args& a) {
        auto l = std::make_shared<script::List>();
        std::istringstream s(readFile(arg(a, 0).toString()).value_or(""));
        for (std::string line; std::getline(s, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            l->items.emplace_back(line);
        }
        return Value(l);
    });
    in.define("write_file", [this](Interpreter&, const Args& a) { return Value(writeFile(arg(a, 0).toString(), arg(a, 1).toString(), false)); });
    in.define("copy_file", [this](Interpreter&, const Args& a) {
        const auto text = readFile(arg(a, 0).toString());
        return Value(text && writeFile(arg(a, 1).toString(), *text, false));
    });
    in.define("delete_file", [this](Interpreter&, const Args& a) {
        const std::string p = clean(arg(a, 0).toString());
        if (under(p, "memory/")) return Value(memory_.erase(toLower(p)) > 0);
        if (!under(p, "userdata/")) return Value(false);
        std::error_code ec;
        return Value(fs::remove(diskPath(p), ec));
    });
    in.define("mkdir", [this](Interpreter&, const Args& a) {
        const std::string p = clean(arg(a, 0).toString());
        if (!under(p + "/", "userdata/")) return Value(false);
        std::error_code ec;
        fs::create_directories(diskPath(p), ec);
        return Value(!ec);
    });
    in.define("rmdir", [this](Interpreter&, const Args& a) {
        const std::string p = clean(arg(a, 0).toString());
        if (!under(p + "/", "userdata/") || p.size() <= 9) return Value(false);
        std::error_code ec;
        fs::remove_all(diskPath(p), ec);
        return Value(!ec);
    });
    in.define("list_files", [this](Interpreter&, const Args& a) {
        auto l = std::make_shared<script::List>();
        for (const auto& f : listFiles(arg(a, 0).toString(), a.size() > 1 ? a[1].toString() : "")) l->items.emplace_back(f);
        return Value(l);
    });
    in.define("list_dirs", [this](Interpreter&, const Args& a) {
        auto l = std::make_shared<script::List>();
        std::string dir = clean(arg(a, 0).toString());
        while (!dir.empty() && dir.back() == '/') dir.pop_back();
        std::vector<std::string> names;
        if (under(dir + "/", "userdata/")) {
            std::error_code ec;
            for (fs::directory_iterator it(diskPath(dir), ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code entry;
                if (it->is_directory(entry)) names.push_back(it->path().filename().generic_string());
                // An archive stands for a folder of its name: the saved games.
                else if (toLower(it->path().extension().string()) == ".gs") names.push_back(it->path().stem().generic_string());
            }
        } else {
            const std::string prefix = Vfs::normalise(dir) + "/";
            for (auto it = vfs_.files().lower_bound(prefix); it != vfs_.files().end() && it->first.starts_with(prefix); ++it) {
                const std::string rest = it->first.substr(prefix.size());
                const auto slash = rest.find('/');
                if (slash == std::string::npos) continue;
                const std::string original = it->second.path.substr(it->second.path.size() - rest.size(), slash);
                if (names.empty() || toLower(names.back()) != toLower(original)) names.push_back(original);
            }
        }
        std::sort(names.begin(), names.end());
        names.erase(std::unique(names.begin(), names.end()), names.end());
        for (const auto& n : names) l->items.emplace_back(n);
        return Value(l);
    });
    in.define("writePackage", [this](Interpreter&, const Args& a) {
        std::vector<std::string> files;
        if (const auto list = arg(a, 1).list())
            for (const Value& v : list->items) files.push_back(v.toString());
        return Value(writePackage(arg(a, 0).toString(), files));
    });
    in.define("init_userdata", [this](Interpreter&, const Args&) {
        std::error_code ec;
        fs::create_directories(userDir_, ec);
        return Value();
    });
    in.define("getMyDocumentsFolder", [this](Interpreter&, const Args&) { return Value(userDir_.parent_path().generic_string()); });
    in.define("updateFileSystem", [](Interpreter&, const Args&) { return Value(); });
    in.define("changeFileExt", [](Interpreter&, const Args& a) {
        const std::string f = arg(a, 0).toString();
        return Value(stripExtension(f) + arg(a, 1).toString());
    });
    in.define("extractFileName", [](Interpreter&, const Args& a) {
        std::string f = arg(a, 0).toString();
        std::replace(f.begin(), f.end(), '\\', '/');
        const auto slash = f.rfind('/');
        return Value(slash == std::string::npos ? f : f.substr(slash + 1));
    });
    in.define("extractFileDir", [](Interpreter&, const Args& a) {
        // The folder, without the last separator: mods climb from their script with it.
        std::string f = arg(a, 0).toString();
        std::replace(f.begin(), f.end(), '\\', '/');
        const auto slash = f.rfind('/');
        return Value(slash == std::string::npos ? std::string() : f.substr(0, slash));
    });
    in.define("extractFileExt", [](Interpreter&, const Args& a) {
        const std::string f = arg(a, 0).toString();
        return Value(f.substr(stripExtension(f).size()));
    });

    // Text.
    // A macro given as a value is read when the text is made (the
    // achievements list passes "macro :: MAIN.$score.$totalTransported").
    const auto patternArgs = [](Interpreter& in, const Args& a) {
        Args values;
        for (std::size_t i = 1; i < a.size(); ++i) values.push_back(a[i].callable() ? in.call(a[i]) : a[i]);
        return values;
    };
    in.define("expandPattern", [patternArgs](Interpreter& in, const Args& a) {
        return Value(expandPattern(arg(a, 0).toString(), patternArgs(in, a)));
    });
    in.define("escapePattern", [](Interpreter&, const Args& a) { return Value(escapePattern(arg(a, 0).toString())); });
    in.define("formatText", [](Interpreter&, const Args& a) {
        std::vector<std::uint32_t> colours;
        if (const auto l = arg(a, 1).list())
            for (const Value& v : l->items) colours.push_back(static_cast<std::uint32_t>(v.toInt()));
        return Value(colourFormats(arg(a, 0).toString(), colours));
    });

    // Colours: color(gray), color(rgb, alpha), color(r, g, b[, alpha]).
    in.define("color", [](Interpreter&, const Args& a) {
        if (a.size() >= 3) {
            const auto c = [&](std::size_t i) { return static_cast<std::uint32_t>(std::clamp<std::int64_t>(a[i].toInt(), 0, 255)); };
            const std::uint32_t alpha = a.size() > 3 ? c(3) : 255;
            return Value(static_cast<std::int64_t>(alpha << 24 | c(0) << 16 | c(1) << 8 | c(2)));
        }
        const std::int64_t v = arg(a, 0).toInt();
        if (a.size() == 1 && v >= 0 && v <= 255) {
            const auto g = static_cast<std::uint32_t>(v);
            return Value(static_cast<std::int64_t>(0xFF000000u | g << 16 | g << 8 | g));
        }
        const auto alpha = static_cast<std::uint32_t>(std::clamp<std::int64_t>(a.size() > 1 ? a[1].toInt() : 255, 0, 255));
        return Value(static_cast<std::int64_t>(alpha << 24 | (static_cast<std::uint32_t>(v) & 0xFFFFFF)));
    });

    // The rest of the engine.
    in.define("quit", [this](Interpreter&, const Args&) {
        quit_ = true;
        return Value();
    });
    in.define("openURL", [this](Interpreter&, const Args& a) {
        url_ = arg(a, 0).toString();
        return Value();
    });
    // The main menu's update bar: its text follows the check started at launch.
    in.define("opencim_installed_version", [](Interpreter&, const Args& a) {
        return Value(update::installedText(arg(a, 0).toString()));
    });
    in.define("opencim_update_button_text", [](Interpreter&, const Args& a) {
        return Value(update::downloadText(arg(a, 0).toString()));
    });
    in.define("opencim_download_update", [this](Interpreter&, const Args&) {
        url_ = update::downloadUrl();
        return Value();
    });
    in.define("opencim_update_label", [this](Interpreter&, const Args& a) {
        const auto control = std::dynamic_pointer_cast<Control>(arg(a, 0).object());
        if (!control) return Value();
        const std::string language = arg(a, 1).toString();
        std::weak_ptr<Control> weak = control;
        std::weak_ptr<Control> button = std::dynamic_pointer_cast<Control>(arg(a, 2).object());
        std::weak_ptr<Control> credit = std::dynamic_pointer_cast<Control>(arg(a, 3).object());
        const auto refresh = [weak, button, credit, language](double) {
            const auto c = weak.lock();
            if (!c) return;
            c->text = update::text(language);
            if (const auto b = button.lock()) {
                const bool available = update::state() == update::State::Available;
                b->visible = available;
                b->enabled = available;
                if (const auto row = credit.lock()) row->top = available ? 54 : 24;
                if (const auto bar = std::dynamic_pointer_cast<Control>(c->parent())) {
                    const double height = available ? 78 : 48;
                    bar->setRect(bar->left, bar->top + bar->height - height, bar->width, height);
                }
            }
        };
        refresh(0);
        every(control, refresh);
        return Value();
    });
    in.define("new_kofi_icon", [](Interpreter&, const Args&) {
        return object(supportIcon());
    });
    in.define("new_open_logo", [](Interpreter&, const Args&) {
        return object(openLogo());
    });
    in.define("loadStateMachine", [](Interpreter& in, const Args& a) {
        const auto m = script::loadStateMachine(in, arg(a, 0).toString(), arg(a, 1).object());
        return m ? object(m) : Value();
    });
    in.define("start_precise_timer", [](Interpreter&, const Args&) { return Value(); });
    in.define("reset_precise_timer", [](Interpreter&, const Args&) { return Value(0.0); });

    if (extend) extend(*this);
}

void UiEngine::start(int width, int height, const std::string& parameter) {
    width_ = width;
    height_ = height;
    install();
    std::static_pointer_cast<Bag>(main_)->props["parameter"] = Value(parameter);
    in_.load("/metro/scripts/init.script", main_);
}

void UiEngine::resize(int width, int height) {
    width_ = width;
    height_ = height;
}

void UiEngine::every(std::weak_ptr<script::Object> owner, std::function<void(double)> fn) {
    tickers_.emplace_back(std::move(owner), std::move(fn));
}

void UiEngine::update(double seconds) {
    ++frame_;
    seconds_ += seconds;
    for (std::size_t i = 0; i < tickers_.size();) {
        const auto owner = tickers_[i].first.lock();
        if (!owner || owner->destroyed) {
            tickers_.erase(tickers_.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        const auto fn = tickers_[i].second; // may add tickers
        fn(seconds);
        ++i;
    }
    in_.update(seconds);
    if (!window_) return;
    cutoutLayout_.apply(main_, width_, displayCutout_);
    // Blends, and the pointer's control where the pointer is.
    std::vector<std::shared_ptr<Module>> stack(window_->video->viewports.begin(), window_->video->viewports.end());
    while (!stack.empty()) {
        const auto m = stack.back();
        stack.pop_back();
        if (const auto c = std::dynamic_pointer_cast<Control>(m)) {
            c->tick(seconds);
            c->follow();
        }
        if (const auto d = std::dynamic_pointer_cast<Desktop>(m); d && d->mouse && !d->mouse->destroyed) {
            const auto p = std::dynamic_pointer_cast<Control>(d->mouse->parent());
            const double x = mouseX_ - (p ? p->screenLeft() : 0), y = mouseY_ - (p ? p->screenTop() : 0);
            if (d->mouse->left != x || d->mouse->top != y) d->mouse->setRect(x, y, d->mouse->width, d->mouse->height);
        }
        stack.insert(stack.end(), m->children.begin(), m->children.end());
    }
}

std::shared_ptr<Desktop> UiEngine::inputDesktop() const {
    if (!window_) return nullptr;
    for (auto it = window_->inputTargets.rbegin(); it != window_->inputTargets.rend(); ++it)
        if (const auto d = it->lock(); d && !d->destroyed && d->visible) return d;
    return nullptr;
}

std::shared_ptr<Control> UiEngine::hit(float x, float y) const {
    if (!window_) return nullptr;
    // The topmost visible control under the point, in the desktops that take
    // input (the last added first).
    const auto visit = [&](auto&& self, const std::shared_ptr<Control>& c, double ox, double oy) -> std::shared_ptr<Control> {
        if (!c->visible || c->clickThrough || c->destroyed) return nullptr;
        const double l = ox + c->left, t = oy + c->top;
        // Match the renderer's scroll clipping: offscreen children cannot
        // intercept clicks in neighbouring lists or on the map.
        if ((c->variables.contains("scrollBar") || c->variables.contains("clipChildren")) &&
            (x < l || y < t || x >= l + c->width || y >= t + c->height)) return nullptr;
        for (auto it = c->children.rbegin(); it != c->children.rend(); ++it)
            if (const auto child = std::dynamic_pointer_cast<Control>(*it))
                if (auto found = self(self, child, l, t)) return found;
        double hitTop = t, hitBottom = t + c->height;
        if (const auto flag = c->variables.find("hitContentY"); flag != c->variables.end() && flag->second.truthy()) {
            hitTop += c->marginTop;
            hitBottom -= c->marginBottom;
        }
        if (!c->clickThroughSelf && x >= l && y >= hitTop && x < l + c->width && y < hitBottom) return c;
        return nullptr;
    };
    std::vector<std::shared_ptr<Desktop>> seen;
    for (auto it = window_->inputTargets.rbegin(); it != window_->inputTargets.rend(); ++it) {
        const auto d = it->lock();
        if (!d || d->destroyed || !d->visible || std::find(seen.begin(), seen.end(), d) != seen.end()) continue;
        seen.push_back(d);
        const auto p = std::dynamic_pointer_cast<Control>(d->parent());
        const double ox = p ? p->screenLeft() : 0, oy = p ? p->screenTop() : 0;
        // The desktop itself does not stop the pointer for those below it.
        const double l = ox + d->left, t = oy + d->top;
        for (auto c = d->children.rbegin(); c != d->children.rend(); ++c)
            if (const auto child = std::dynamic_pointer_cast<Control>(*c))
                if (auto found = visit(visit, child, l, t)) return found;
    }
    for (const auto& d : seen)
        if (x >= d->screenLeft() && y >= d->screenTop() && x < d->screenLeft() + d->width && y < d->screenTop() + d->height) return d;
    return nullptr;
}

void UiEngine::mouseMove(float x, float y) {
    const float dx = x - mouseX_, dy = y - mouseY_;
    mouseX_ = x;
    mouseY_ = y;
    if (const auto p = pressed_.lock(); p && !p->destroyed && pressedButton_ >= 0) {
        const Args args{Value(static_cast<double>(x) - p->screenLeft()), Value(static_cast<double>(y) - p->screenTop()),
                        Value(static_cast<double>(dx)), Value(static_cast<double>(dy))};
        in_.fire(p, "onMouseDrag", Value(), args);
        if (const auto target = std::dynamic_pointer_cast<Control>(p->dragTarget.object()))
            target->setRect(target->left + dx, target->top + dy, target->width, target->height);
    }
    const auto now = hit(x, y);
    const auto before = hovered_.lock();
    if (now != before) {
        hovered_ = now;
        if (before && !before->destroyed) {
            in_.fire(before, "onMouseOut");
            before->pointerLeft();
        }
        if (now && now->enabled) in_.fire(now, "onMouseOver");
    }
    if (now && now->enabled)
        in_.fire(now, "onMouseMove", Value(), {Value(static_cast<double>(x) - now->screenLeft()), Value(static_cast<double>(y) - now->screenTop())});
    if (now && now->enabled && !now->destroyed) now->pointerMoved();
}

void UiEngine::mouseButton(int button, bool down) {
    const std::string name = mouseButtonName(button);
    if (down) {
        const auto c = hit(mouseX_, mouseY_);
        if (std::getenv("OPENCIM_TRACE_STATES"))
            std::fprintf(stderr, "press on %s \"%s\" enabled %d handlers %zu\n", c ? c->className().c_str() : "-", c ? c->text.c_str() : "", c ? c->enabled : 0,
                         c ? c->handlers.size() : 0);
        if (!c || !c->enabled) {
            sendKey("keyDown", name);
            return;
        }
        pressed_ = c;
        pressedButton_ = button;
        pressX_ = mouseX_;
        pressY_ = mouseY_;
        if (c->canActivate) setActive(c);
        if (const auto tracer = std::dynamic_pointer_cast<TracerControl>(c)) tracer->pointerMoved();
        if (c->destroyed) return;
        in_.fire(c, "mouseDown", Value(name));
        if (!c->destroyed) c->pressed(button);
        sendKey("keyDown", name); // mouse buttons are keys too (controls.keys: "MouseMiddle")
    } else {
        sendKey("keyUp", name);
        const auto p = pressed_.lock();
        if (button == pressedButton_) {
            pressed_.reset();
            pressedButton_ = -1;
        }
        if (p && !p->destroyed) in_.fire(p, "mouseUp", Value(name));
        if (p && !p->destroyed) p->released(button);
    }
}

void UiEngine::mouseWheel(float steps) {
    // The wheel is a key for the game (controls.keys: "MouseWheelUp").
    const std::string name = steps > 0 ? "MouseWheelUp" : "MouseWheelDown";
    if (const auto c = hit(mouseX_, mouseY_); c && c->enabled) in_.fire(c, "mouseDown", Value(name));
    sendKey("keyDown", name);
    sendKey("keyUp", name);
}

void UiEngine::sendKey(const std::string& event, const std::string& name) {
    // A handler set while the key is handled does not get it too: Esc in the
    // game opens the pause menu, whose own Esc would close it at once.
    const std::uint64_t before = in_.handlerSerial();
    if (window_) in_.fire(window_, event, Value(name), {}, before);
    const auto desktop = inputDesktop();
    if (!desktop) return;
    // The active control and the controls holding it, up to its desktop.
    std::vector<std::shared_ptr<Module>> chain;
    if (const auto a = active_.lock(); a && !a->destroyed) {
        for (std::shared_ptr<Module> m = a; m; m = m->parent()) {
            chain.push_back(m);
            if (m == desktop) break;
        }
        if (chain.back() != desktop) chain.clear(); // active elsewhere: the desktop alone
    }
    if (chain.empty()) chain.push_back(desktop);
    for (const auto& m : chain)
        if (!m->destroyed) in_.fire(m, event, Value(name), {}, before);
}

void UiEngine::key(const std::string& name, bool down, bool repeat) {
    if (down) {
        if (const auto e = std::dynamic_pointer_cast<EditControl>(active_.lock()); e && !e->destroyed && inputDesktop())
            if (e->key(in_, name)) return;
        sendKey(repeat ? "keyRepeat" : "keyDown", name);
        if (name == "Semicolon" || name == "Colon")
            if (const auto p = player_.lock(); p && !p->destroyed) p->turnPlaced(name == "Semicolon" ? -1 : 1);
        if (!repeat)
            if (const auto a = active_.lock(); a && !a->destroyed) in_.fire(a, "onKeyDown", Value(), {Value(name)});
    } else {
        sendKey("keyUp", name);
        if (const auto a = active_.lock(); a && !a->destroyed) in_.fire(a, "onKeyUp", Value(), {Value(name)});
    }
}

void UiEngine::text(const std::string& utf8) {
    const auto e = std::dynamic_pointer_cast<EditControl>(active_.lock());
    if (!e || e->destroyed || !inputDesktop()) return;
    for (std::size_t i = 0; i < utf8.size();) e->type(in_, nextChar(utf8, i));
}

void UiEngine::addSceneShot(SceneShot shot) {
    // A picture asked for again before it was drawn: only the last asking counts.
    for (SceneShot& s : sceneShots_)
        if (s.texture == shot.texture) {
            s = std::move(shot);
            return;
        }
    // Without an embedding to draw them (tests, the command line), only the latest are kept.
    if (sceneShots_.size() >= 256) sceneShots_.erase(sceneShots_.begin());
    sceneShots_.push_back(std::move(shot));
}

bool UiEngine::clickText(const std::string& text) {
    // "@X,Y" clicks there; "#PART" the control whose picture's path has
    // PART (buttons without text); otherwise the control showing the text.
    if (text.starts_with("@")) {
        const auto comma = text.find(',');
        if (comma == std::string::npos) return false;
        mouseMove(std::stof(text.substr(1, comma - 1)), std::stof(text.substr(comma + 1)));
        mouseButton(0, true);
        mouseButton(0, false);
        return true;
    }
    const bool byImage = text.starts_with("#");
    const std::string want = toLower(byImage ? text.substr(1) : text);
    std::shared_ptr<Control> found;
    const auto look = [&](auto&& self, const std::shared_ptr<Module>& m) -> void {
        if (!m->visible) return;
        if (const auto c = std::dynamic_pointer_cast<Control>(m);
            c && (byImage ? toLower(c->image).find(want) != std::string::npos : toLower(c->text) == want))
            found = c;
        for (const auto& child : m->children) self(self, child);
    };
    for (const auto& v : window_->video->viewports) look(look, v);
    if (!found) return false;
    const float x = static_cast<float>(found->screenLeft() + found->width / 2), y = static_cast<float>(found->screenTop() + found->height / 2);
    if (const auto h = hit(x, y); h != found)
        log::info("click on \"" + text + "\" lands on " + (h ? h->className() + " " + std::to_string(static_cast<int>(h->screenLeft())) + "," +
                                                                 std::to_string(static_cast<int>(h->screenTop())) + " " + std::to_string(static_cast<int>(h->width)) + "x" +
                                                                 std::to_string(static_cast<int>(h->height)) + " " + h->image
                                                           : std::string("nothing")));
    mouseMove(x, y);
    mouseButton(0, true);
    mouseButton(0, false);
    return true;
}

bool UiEngine::act(const std::string& action) {
    if (action.starts_with("key:")) {
        key(action.substr(4), true, false);
        key(action.substr(4), false, false);
        return true;
    }
    if (action.starts_with("click:")) return clickText(action.substr(6));
    if (action.starts_with("move:")) {
        const auto comma = action.find(',');
        if (comma == std::string::npos) return false;
        mouseMove(std::stof(action.substr(5, comma - 5)), std::stof(action.substr(comma + 1)));
        return true;
    }
    for (const bool down : {true, false}) { // down:X,Y,BUTTON (0 left, 2 right)
        const std::string what = down ? "down:" : "up:";
        if (!action.starts_with(what)) continue;
        float x = 0, y = 0;
        int button = 0;
        if (std::sscanf(action.c_str() + what.size(), "%f,%f,%d", &x, &y, &button) < 2) return false;
        mouseMove(x, y);
        mouseButton(button, down);
        return true;
    }
    if (action.starts_with("run:")) { // statements of the game's language
        in_.evaluate(action.substr(4) + ";", action, nullptr);
        return true;
    }
    return false;
}

} // namespace ocim::ui
