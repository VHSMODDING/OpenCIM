// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "audio/Mixer.h"
#include "sim/Simulation.h"
#include "vfs/Vfs.h"

#include <SDL3/SDL.h>

#include <optional>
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
};

} // namespace ocim
