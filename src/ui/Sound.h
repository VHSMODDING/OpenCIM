// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/ByteReader.h"

#include <cstdint>
#include <memory>

namespace ocim::ui {

/// Where the interface's sounds go: the embedding plays them (OpenCiM's
/// mixer). Ids are never 0.
class SoundOutput {
public:
    virtual ~SoundOutput() = default;
    virtual std::uint32_t start(std::shared_ptr<const Bytes> sound, float volume, bool loop) = 0;
    virtual double duration(std::shared_ptr<const Bytes> sound) const = 0;
    virtual double position(std::uint32_t id) const = 0;
    virtual void stop(std::uint32_t id) = 0;
    virtual void setVolume(std::uint32_t id, float volume) = 0;
    virtual bool playing(std::uint32_t id) const = 0;
    /// Volume of all the interface's sounds.
    virtual void setMasterVolume(float volume) = 0;
};

class UiEngine;

/// new_sound, new_music, new_listener and the audio functions
/// (enable_sounds, set_audio_volume...). Sounds play through the mixer the
/// embedding gives (UiEngine::setSoundOutput); without one they stay silent but
/// keep their state.
void installSounds(UiEngine& engine);

} // namespace ocim::ui
