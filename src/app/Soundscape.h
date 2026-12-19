// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "audio/Mixer.h"
#include "sim/Simulation.h"
#include "vfs/Vfs.h"

#include <SDL3/SDL.h>

#include <optional>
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
    /// they happen. `simulation` null (paused) silences them. `zoom` is the
    /// camera's distance to the point it looks at, `simSeconds` the time
    /// simulated since the last call.
    void hearVehicles(Simulation* simulation, Vec3 eye, float yaw, float zoom, float simSeconds, bool underground);
    bool vehicles = true;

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
        const ObjectDef::Sound* playing = nullptr;
        bool seen = false, fading = false;
    };
    std::unordered_map<std::uint32_t, Heard> heard_;
    std::uint32_t random_ = 12345;
    float random(float a, float b);
};

} // namespace ocim
