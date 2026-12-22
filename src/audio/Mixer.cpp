// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/Mixer.h"

#include <algorithm>

// Only the decoders are used: SDL talks to the sound card.
#define MA_NO_DEVICE_IO
#define MA_NO_THREADING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MA_NO_FLAC
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

namespace ocim {

struct Mixer::Voice {
    std::shared_ptr<const Bytes> sound; // read by the decoder while it lives
    ma_decoder decoder{};
    ma_uint64 length = 0, position = 0; // frames; a length of 0 is unknown
    float gain = 0;
    bool ready = false, ended = false;
    ~Voice() {
        if (ready) ma_decoder_uninit(&decoder);
    }
};

Mixer::Mixer() = default;
Mixer::~Mixer() = default;

std::unique_ptr<Mixer::Voice> Mixer::start(std::shared_ptr<const Bytes> sound, float gain) {
    auto v = std::make_unique<Voice>();
    v->sound = std::move(sound);
    v->gain = gain;
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, kChannels, kRate);
    if (ma_decoder_init_memory(v->sound->data(), v->sound->size(), &config, &v->decoder) != MA_SUCCESS) return nullptr;
    v->ready = true;
    ma_decoder_get_length_in_pcm_frames(&v->decoder, &v->length);
    return v;
}

bool Mixer::play(std::size_t channel, Bytes sound, float fade) {
    if (channels_.size() <= channel) channels_.resize(channel + 1);
    Channel& c = channels_[channel];
    c.fade = std::max(fade, 0.005f);
    c.sound.reset();
    if (sound.empty()) return true;
    auto data = std::make_shared<const Bytes>(std::move(sound));
    auto voice = start(data, 0);
    if (!voice) return false;
    c.sound = std::move(data);
    c.voices.push_back(std::move(voice));
    return true;
}

std::uint32_t Mixer::start(std::shared_ptr<const Bytes> sound, float volume, bool loop) {
    if (!sound || sound->empty()) return 0;
    auto voice = start(sound, 1.0f);
    if (!voice) return 0;
    const std::uint32_t id = nextId_++;
    free_.push_back({id, std::move(sound), std::move(voice), std::clamp(volume, 0.0f, 1.0f), loop});
    return id;
}

double Mixer::duration(std::shared_ptr<const Bytes> sound) {
    if (!sound || sound->empty()) return 0;
    const auto voice = start(std::move(sound), 0);
    return voice ? static_cast<double>(voice->length) / kRate : 0;
}

double Mixer::position(std::uint32_t id) const {
    for (const Free& f : free_) {
        if (f.id != id) continue;
        const auto& v = *f.voice;
        return static_cast<double>(f.loop && v.length ? v.position % v.length : v.position) / kRate;
    }
    return 0;
}

void Mixer::stop(std::uint32_t id) {
    free_.erase(std::remove_if(free_.begin(), free_.end(), [id](const Free& f) { return f.id == id; }), free_.end());
    placed_.erase(std::remove_if(placed_.begin(), placed_.end(), [id](const Placed& p) { return p.id == id; }), placed_.end());
}

void Mixer::setVoiceVolume(std::uint32_t id, float volume) {
    for (Free& f : free_)
        if (f.id == id) f.volume = std::clamp(volume, 0.0f, 1.0f);
}

bool Mixer::playing(std::uint32_t id) const {
    return std::any_of(free_.begin(), free_.end(), [id](const Free& f) { return f.id == id; }) ||
           std::any_of(placed_.begin(), placed_.end(), [id](const Placed& p) { return p.id == id; });
}

std::shared_ptr<const Mixer::Pcm> Mixer::decode(const Bytes& sound) {
    if (sound.empty()) return nullptr;
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, kChannels, kRate);
    ma_decoder decoder;
    if (ma_decoder_init_memory(sound.data(), sound.size(), &config, &decoder) != MA_SUCCESS) return nullptr;
    auto pcm = std::make_shared<Pcm>();
    std::vector<float> chunk(4096 * kChannels);
    for (;;) {
        ma_uint64 read = 0;
        ma_decoder_read_pcm_frames(&decoder, chunk.data(), 4096, &read);
        pcm->samples.insert(pcm->samples.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(read * kChannels));
        if (read < 4096) break;
    }
    ma_decoder_uninit(&decoder);
    pcm->frames = pcm->samples.size() / kChannels;
    if (pcm->frames < 2) return nullptr;
    return pcm;
}

std::uint32_t Mixer::play3d(std::shared_ptr<const Pcm> sound, bool loop, float left, float right, float pitch) {
    if (!sound || sound->frames < 2) return 0;
    const std::uint32_t id = nextId_++;
    Placed p;
    p.id = id;
    p.sound = std::move(sound);
    p.loop = loop;
    p.left = left;
    p.right = right;
    p.pitch = pitch;
    placed_.push_back(std::move(p));
    return id;
}

void Mixer::set3d(std::uint32_t id, float left, float right, float pitch) {
    for (Placed& p : placed_)
        if (p.id == id) {
            p.left = left;
            p.right = right;
            p.pitch = pitch;
        }
}

void Mixer::setVolume(std::size_t channel, float volume) {
    if (channels_.size() <= channel) channels_.resize(channel + 1);
    channels_[channel].volume = std::clamp(volume, 0.0f, 1.0f);
}

void Mixer::render(float* out, std::size_t frames) {
    std::fill(out, out + frames * kChannels, 0.0f);
    scratch_.resize(frames * kChannels);
    for (Channel& c : channels_) {
        // Start over in time for the cross-fade.
        if (c.sound && !c.voices.empty()) {
            const Voice& v = *c.voices.back();
            const auto margin = static_cast<ma_uint64>(c.fade * 2 * kRate);
            if (v.ended || (v.length > 2 * margin && v.position + margin >= v.length))
                if (auto next = start(c.sound, v.ended ? 1.0f : 0.0f)) c.voices.push_back(std::move(next));
        }
        for (std::size_t i = 0; i < c.voices.size(); ++i) {
            Voice& v = *c.voices[i];
            const bool current = c.sound && i + 1 == c.voices.size();
            const float step = (current ? 1.0f : -1.0f) / (c.fade * kRate);
            ma_uint64 read = 0;
            ma_decoder_read_pcm_frames(&v.decoder, scratch_.data(), frames, &read);
            for (std::size_t f = 0; f < read; ++f) {
                v.gain = std::clamp(v.gain + step, 0.0f, 1.0f);
                for (std::size_t k = 0; k < kChannels; ++k) out[f * kChannels + k] += scratch_[f * kChannels + k] * v.gain * c.volume;
            }
            v.position += read;
            v.ended = read < frames;
        }
        for (std::size_t i = 0; i < c.voices.size();) {
            const Voice& v = *c.voices[i];
            const bool current = c.sound && i + 1 == c.voices.size();
            if (!current && (v.gain <= 0 || v.ended)) c.voices.erase(c.voices.begin() + static_cast<std::ptrdiff_t>(i));
            else ++i;
        }
    }
    for (std::size_t i = 0; i < free_.size();) {
        Free& f = free_[i];
        std::size_t done = 0;
        while (done < frames) {
            ma_uint64 read = 0;
            ma_decoder_read_pcm_frames(&f.voice->decoder, scratch_.data(), frames - done, &read);
            const float gain = f.volume * voicesVolume;
            for (std::size_t k = 0; k < read * kChannels; ++k) out[done * kChannels + k] += scratch_[k] * gain;
            done += read;
            f.voice->position += read;
            if (done < frames) {
                // EOF can be the first read of a new buffer. Guard against empty streams instead.
                if (!f.loop || !f.voice->position || ma_decoder_seek_to_pcm_frame(&f.voice->decoder, 0) != MA_SUCCESS) break;
                f.voice->position = 0;
            }
        }
        if (done < frames) free_.erase(free_.begin() + static_cast<std::ptrdiff_t>(i));
        else ++i;
    }
    // Voices in the world: gains and speed glide over the buffer, so that
    // nothing clicks when they change from one frame to the next.
    for (std::size_t i = 0; i < placed_.size();) {
        Placed& p = placed_[i];
        if (p.nowLeft < 0) {
            p.nowLeft = p.left;
            p.nowRight = p.right;
            p.nowPitch = p.pitch;
        }
        const float n = static_cast<float>(std::max<std::size_t>(frames, 1));
        const float dl = (p.left - p.nowLeft) / n, dr = (p.right - p.nowRight) / n, dp = (p.pitch - p.nowPitch) / n;
        const float* data = p.sound->samples.data();
        const double length = static_cast<double>(p.sound->frames);
        bool ended = false;
        for (std::size_t f = 0; f < frames; ++f) {
            if (p.position >= length - 1) {
                if (!p.loop) {
                    ended = true;
                    break;
                }
                p.position -= length - 1;
            }
            const auto k = static_cast<std::size_t>(p.position);
            const float t = static_cast<float>(p.position - static_cast<double>(k));
            const float l = data[k * 2] + (data[k * 2 + 2] - data[k * 2]) * t;
            const float r = data[k * 2 + 1] + (data[k * 2 + 3] - data[k * 2 + 1]) * t;
            const float mono = (l + r) * 0.5f; // placed by its gains, as one point
            out[f * 2] += mono * p.nowLeft * voicesVolume;
            out[f * 2 + 1] += mono * p.nowRight * voicesVolume;
            p.nowLeft += dl;
            p.nowRight += dr;
            p.nowPitch += dp;
            p.position += static_cast<double>(std::max(0.05f, p.nowPitch));
        }
        p.nowLeft = p.left;
        p.nowRight = p.right;
        p.nowPitch = p.pitch;
        if (ended) placed_.erase(placed_.begin() + static_cast<std::ptrdiff_t>(i));
        else ++i;
    }
    for (std::size_t i = 0; i < frames * kChannels; ++i) out[i] = std::clamp(out[i], -1.0f, 1.0f);
}

} // namespace ocim
