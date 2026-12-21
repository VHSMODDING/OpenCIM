// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "audio/Mixer.h"
#include "game/Weather.h"
#include "sim/Simulation.h"
#include "vfs/Vfs.h"

#include <SDL3/SDL.h>

#include <array>
#include <map>
#include <optional>
#include <vector>
#include <unordered_map>
#include <string>

namespace ocim {

/// Music of the era and background noise of the place looked at, chosen the
/// way the game's ambience.script does.
class Soundscape {
public:
    explicit Soundscape(const Vfs& vfs);
    ~Soundscape();
    Soundscape(const Soundscape&) = delete;
    Soundscape& operator=(const Soundscape&) = delete;

    /// Keeps the sound card fed; call once per frame.
    void update(const City* city, const Simulation* simulation, Vec3 target, float yaw, float distance);

    /// The sounds of the vehicles near the camera, as their scripts give them:
    /// engines and wheels on rails all the time, doors, bells and horns when
    /// they happen. A null simulation or paused game silences them. `zoom` is the
    /// camera's distance to the point it looks at, `simSeconds` the time
    /// simulated since the last call.
    void hearVehicles(Simulation* simulation, Vec3 eye, float yaw, float zoom, float simSeconds, bool underground,
                      std::uint32_t focused = Traffic::kNone, bool running = true);
    bool vehicles = true;

    /// The sounds of the weather (Remastered), after Pfahli's OpenCiM weather
    /// mod and with its recordings (CC0, content/opencim/weather/sounds):
    /// light, steady and heavy rain loops cross-faded by the rain, wet traffic
    /// while the streets are wet, and thunder after each lightning, later and
    /// lower the further it struck. `sky` null: silence. `strike`: the
    /// closeness of a lightning just struck, negative for none. `seconds`:
    /// real time since the last call.
    void weather(const Sky* sky, float strike, float seconds);

    bool available() const { return stream_ != nullptr; }
    /// The mixer, for other sounds (the game's interface).
    Mixer& mixer() { return mixer_; }
    bool music = true, ambience = true;
    float musicVolume = 0.3f, ambienceVolume = 0.2f; ///< the game's defaults

private:
    void play(std::size_t channel, const std::string& path, std::string& current);

    const Vfs& vfs_;
    Mixer mixer_;
    SDL_AudioStream* stream_ = nullptr;
    std::string musicPath_, ambiencePath_;
    Uint64 nextCheck_ = 0;
    std::string wantedAmbience_;
    std::vector<float> buffer_;

    std::shared_ptr<const Mixer::Pcm> sound(const std::string& path);
    std::unordered_map<std::string, std::shared_ptr<const Mixer::Pcm>> sounds_;
    struct Heard {
        std::uint32_t voice = 0;
        std::shared_ptr<const Mixer::Pcm> playing;
        bool seen = false, fading = false;
    };
    std::unordered_map<std::uint64_t, Heard> heard_; ///< separate engine and siren per vehicle
    std::map<std::pair<std::string, Visit>, std::shared_ptr<const Mixer::Pcm>> sirens_;
    struct ScriptVoice {
        std::uint32_t voice;
        Simulation::ScriptSound event;
    };
    std::vector<ScriptVoice> scriptVoices_;
    std::array<std::string, 4> rainPaths_; ///< what the rain's channels play
    struct Thunder {
        float wait, close;
    };
    std::vector<Thunder> thunders_;
    std::uint32_t random_ = 12345;
    float random(float a, float b);
};

} // namespace ocim
