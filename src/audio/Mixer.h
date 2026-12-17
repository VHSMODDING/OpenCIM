// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace ocim {

/// Plays a few looping sounds at once, with fades. Produces samples; sending
/// them to a device is up to the caller. Not thread-safe.
class Mixer {
public:
    static constexpr int kRate = 44100, kChannels = 2;

    Mixer();
    ~Mixer();
    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;

    /// Replaces what a channel plays; the change takes `fade` seconds. Empty
    /// data means silence. Returns false if the data is not a known format
    /// (MP3 or WAV). Near its end a sound starts over with the same cross-fade.
    bool play(std::size_t channel, Bytes sound, float fade);
    void setVolume(std::size_t channel, float volume);

    /// A sound of its own, outside the channels: plays once or loops. Returns
    /// its id, 0 when the data is not a known format.
    std::uint32_t start(std::shared_ptr<const Bytes> sound, float volume, bool loop);
    void stop(std::uint32_t id);
    void setVoiceVolume(std::uint32_t id, float volume);
    bool playing(std::uint32_t id) const;
    /// Volume of the voices started with start().
    float voicesVolume = 1;

    /// Adds nothing to `out`, overwrites it: `frames` pairs of samples in -1..1.
    void render(float* out, std::size_t frames);

private:
    struct Voice;
    struct Channel {
        std::shared_ptr<const Bytes> sound;
        std::vector<std::unique_ptr<Voice>> voices; ///< the last one is current
        float volume = 1, fade = 1;
    };
    static std::unique_ptr<Voice> start(std::shared_ptr<const Bytes> sound, float gain);

    std::vector<Channel> channels_;
    struct Free {
        std::uint32_t id;
        std::shared_ptr<const Bytes> sound;
        std::unique_ptr<Voice> voice;
        float volume;
        bool loop;
    };
    std::vector<Free> free_;
    std::uint32_t nextId_ = 1;
    std::vector<float> scratch_;
};

} // namespace ocim
