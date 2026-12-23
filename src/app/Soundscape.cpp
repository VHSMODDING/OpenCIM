// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/Soundscape.h"
#include "audio/Sirens.h"
#include "audio/SpatialSound.h"

#include "core/Log.h"

#include <algorithm>
#include <cmath>

namespace ocim {
namespace {

constexpr std::size_t kMusic = 0, kAmbience = 1;
constexpr std::size_t kRain = 2; ///< and the next two channels: light, steady, heavy rain
constexpr const char* kRainSounds[] = {"addons/opencim/weather/sounds/light-rain.mp3", "addons/opencim/weather/sounds/slowly-raining-loop.mp3",
                                       "addons/opencim/weather/sounds/heavy-rain-roof.mp3"};
constexpr float kQueued = 0.25f; // seconds kept ahead of the sound card

std::string ambiencePath(Surroundings s) {
    switch (s) {
    case Surroundings::Suburb: return "metro/sounds/6. Suburban ambience1 (close ).mp3";
    case Surroundings::Countryside: return "metro/sounds/6. Countryside ambience1.mp3";
    case Surroundings::Water: return "metro/sounds/6. Water ambience4 (echo).mp3";
    case Surroundings::Industry: return "metro/sounds/6. Industrial ambience1.mp3";
    case Surroundings::Harbour: return "metro/sounds/6. Harbour ambience1.mp3";
    case Surroundings::DistantSuburb: return "metro/sounds/6. Suburban ambience1 (distant ).mp3";
    }
    return {};
}

std::string musicPath(const City& city) {
    const int era = eraOfYear(city.location.year);
    // The USA add-on replaces the music on maps that have one of its sights.
    if (city.catalog.find("statue-of-liberty") || city.catalog.find("lombard-street")) return era % 2 ? "addons/usa/music/era3.mp3" : "addons/usa/music/era4.mp3";
    return "metro/music/Cim-music-Era" + std::to_string(era) + ".mp3";
}

} // namespace

Soundscape::Soundscape(const Vfs& vfs) : vfs_(vfs) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        log::warning(std::string("no sound: ") + SDL_GetError());
        return;
    }
    const SDL_AudioSpec spec{SDL_AUDIO_F32, Mixer::kChannels, Mixer::kRate};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (stream_) SDL_ResumeAudioStreamDevice(stream_);
    else log::warning(std::string("no sound: ") + SDL_GetError());
}

Soundscape::~Soundscape() {
    if (stream_) SDL_DestroyAudioStream(stream_);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void Soundscape::play(std::size_t channel, const std::string& path, std::string& current) {
    if (path == current) return;
    current = path; // also after a failure, so that it is reported once
    Bytes data;
    try {
        if (!path.empty()) data = vfs_.read(path);
    } catch (const std::exception& e) {
        log::warning("sound " + path + ": " + e.what());
    }
    if (!mixer_.play(channel, std::move(data), channel == kMusic ? 0.5f : 1.0f)) log::warning("sound " + path + " cannot be decoded");
}

void Soundscape::update(const City* city, const Simulation* simulation, Vec3 target, float yaw, float distance) {
    if (!stream_) return;
    const bool live = city && simulation;
    play(kMusic, live && music ? musicPath(*city) : "", musicPath_);
    if (live && SDL_GetTicks() >= nextCheck_) {
        nextCheck_ = SDL_GetTicks() + 1030;
        const Vec3 ahead{target.x - std::sin(yaw) * 30, 0, target.z - std::cos(yaw) * 30};
        Surroundings s = simulation->surroundings(ahead, distance * 0.05f + 100);
        if (s == Surroundings::Suburb && distance > 200) s = Surroundings::DistantSuburb;
        wantedAmbience_ = ambiencePath(s);
    }
    play(kAmbience, live && ambience ? wantedAmbience_ : "", ambiencePath_);
    mixer_.setVolume(kMusic, musicVolume);
    mixer_.setVolume(kAmbience, ambienceVolume);

    constexpr int kFrameBytes = static_cast<int>(sizeof(float)) * Mixer::kChannels;
    const int missing = static_cast<int>(kQueued * Mixer::kRate) - SDL_GetAudioStreamQueued(stream_) / kFrameBytes;
    if (missing <= 0) return;
    buffer_.resize(static_cast<std::size_t>(missing) * Mixer::kChannels);
    mixer_.render(buffer_.data(), static_cast<std::size_t>(missing));
    SDL_PutAudioStreamData(stream_, buffer_.data(), missing * kFrameBytes);
}

float Soundscape::random(float a, float b) {
    random_ = random_ * 1664525u + 1013904223u;
    return a + (b - a) * static_cast<float>(random_ >> 8) / 16777216.0f;
}

void Soundscape::weather(const Sky* sky, float strike, float seconds) {
    if (!stream_) return;
    // weather.script, updateSound: the levels of each loop.
    std::array<float, 3> volume{};
    if (sky && ambience) {
        const float w = sky->rain, h = sky->heavy;
        const float level = std::min(1.0f, w * 1.3f);
        volume[0] = 0.55f * level * (1 - h) * (1 - w);
        volume[1] = 0.55f * level * (1 - h) * w;
        volume[2] = 0.7f * level * h;
    }
    // With the game's ambience volume, the mod's levels at its default.
    const float gain = std::min(1.0f, ambienceVolume / 0.2f);
    for (std::size_t i = 0; i < volume.size(); ++i) {
        const float v = volume[i] * gain;
        // Started above a whisper, stopped at silence.
        if (v > 0.005f && rainPaths_[i].empty()) play(kRain + i, kRainSounds[i], rainPaths_[i]);
        else if (v <= 0.005f && !rainPaths_[i].empty()) play(kRain + i, "", rainPaths_[i]);
        mixer_.setVolume(kRain + i, v);
    }
    // weather.script, strike: the sound comes 0.5 to 6 s after the flash (340 m/s).
    if (strike >= 0 && sky) thunders_.push_back({0.5f + 5.5f * (1 - strike), strike});
    for (std::size_t i = 0; i < thunders_.size();) {
        Thunder& t = thunders_[i];
        t.wait -= seconds;
        if (t.wait > 0) {
            ++i;
            continue;
        }
        // Near: the sharp blast; middle: a clap that rolls on; far: a low rumble.
        const char* file = t.close > 0.65f ? "thunder-blast-close.mp3" : t.close > 0.3f ? "thunder-clap.mp3" : "thunder-distant.mp3";
        if (const auto pcm = sound(std::string("addons/opencim/weather/sounds/") + file); pcm && ambience) {
            const float v = (0.25f + 0.65f * t.close) * gain, pitch = 0.85f + random(0.0f, 0.2f) + 0.1f * t.close;
            mixer_.play3d(pcm, false, v, v, pitch);
        }
        thunders_.erase(thunders_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

std::shared_ptr<const Mixer::Pcm> Soundscape::sound(const std::string& path) {
    const auto [it, added] = sounds_.try_emplace(path);
    if (added) {
        try {
            it->second = Mixer::decode(vfs_.read(path));
        } catch (const std::exception& e) {
            log::warning("sound " + path + ": " + e.what());
        }
        if (!it->second) log::warning("sound " + path + " cannot be played");
    }
    return it->second;
}

void Soundscape::hearVehicles(Simulation* simulation, Vec3 eye, float yaw, float zoom, float simSeconds, bool underground,
                              std::uint32_t focused, bool running, Vec3 target, float wetness) {
    const auto silence = [&] {
        for (auto& [id, h] : heard_)
            if (h.voice) mixer_.stop(h.voice);
        heard_.clear();
        for (const ScriptVoice& voice : scriptVoices_) mixer_.stop(voice.voice);
        scriptVoices_.clear();
    };
    if (!stream_ || !simulation || (!vehicles && !ambience) || !running) {
        silence();
        if (simulation) {
            simulation->takeSoundEvents();
            simulation->takeScriptSounds();
        }
        return;
    }
    // FMOD as the engine sets it (set3DSettings 1, 1): full volume within the
    // sound's minDistance, then minDistance / distance; nothing past its
    // maxDistance, capped at 300 m (faded over the last tenth here, so
    // that it does not stop short).
    const auto place = [&](const ObjectDef::Sound& snd, Vec3 at, bool follow = false) {
        return spatialGains(snd, at, eye, yaw, follow);
    };
    const auto followed = [&](std::uint32_t id) { return id != Traffic::kNone && id == focused; };
    const auto scriptPlace = [&](const Simulation::ScriptSound& event) {
        const bool follow = followed(event.source) || (event.source == Traffic::kNone && event.focused);
        return place(event.sound, event.position, follow);
    };
    // One payment cue per vehicle at a time, including at fast game speeds.
    // Keep the most audible requests if many vehicles board simultaneously.
    std::erase_if(scriptVoices_, [&](const ScriptVoice& voice) {
        if (!vehicles) {
            mixer_.stop(voice.voice);
            return true;
        }
        if (!mixer_.playing(voice.voice)) return true;
        if (const auto g = scriptPlace(voice.event)) {
            mixer_.set3d(voice.voice, g->left, g->right, voice.event.pitch);
            return false;
        }
        mixer_.stop(voice.voice);
        return true;
    });
    auto events = simulation->takeScriptSounds();
    if (!vehicles) events.clear();
    std::erase_if(events, [&](const auto& event) { return !scriptPlace(event); });
    std::sort(events.begin(), events.end(), [&](const auto& a, const auto& b) {
        if (followed(a.source) != followed(b.source)) return followed(a.source);
        return length(a.position - eye) < length(b.position - eye);
    });
    constexpr std::size_t kScriptVoices = 8;
    for (const auto& event : events) {
        if (std::any_of(scriptVoices_.begin(), scriptVoices_.end(), [&](const ScriptVoice& voice) {
            return event.source != Traffic::kNone && voice.event.source == event.source && voice.event.sound.path == event.sound.path;
        })) continue;
        if (scriptVoices_.size() >= kScriptVoices) {
            if (!followed(event.source)) continue;
            const auto other = std::find_if(scriptVoices_.begin(), scriptVoices_.end(), [&](const auto& voice) {
                return !followed(voice.event.source);
            });
            if (other == scriptVoices_.end()) continue;
            mixer_.stop(other->voice);
            scriptVoices_.erase(other);
        }
        if (const auto g = scriptPlace(event)) {
            const auto voice = mixer_.play3d(sound(event.sound.path), false, g->left, g->right, event.pitch);
            if (voice) scriptVoices_.push_back({voice, event});
        }
    }
    for (const Simulation::SoundEvent& e : simulation->takeSoundEvents()) {
        if (!vehicles) break;
        const ObjectDef::Sound& snd = e.kind == Simulation::SoundEvent::Kind::DoorOpen ? e.def->doorOpenSound
                                      : e.kind == Simulation::SoundEvent::Kind::DoorClose ? e.def->doorCloseSound
                                                                                           : e.def->bellSound;
        const bool follow = followed(e.source);
        if (!snd.any() || (!follow && zoom >= snd.maxDistance)) continue;
        if (const auto g = place(snd, e.position, follow)) mixer_.play3d(sound(snd.path), false, g->left, g->right, 1);
    }
    for (auto& [id, h] : heard_) h.seen = false;
    // The loops of the nearest vehicles (FUN_1010e3f0): an engine, louder as
    // it accelerates and higher as it goes faster, or the wheels on rails,
    // which only sound when moving; under the ground their tunnel sound.
    struct Wanted {
        std::uint64_t key;
        const ObjectDef::Sound* snd;
        SpatialGains g;
        float pitch;
        Visit siren = Visit::None;
    };
    std::vector<Wanted> wanted;
    // Keep the richer siren timbres in balance with traffic and ambience,
    // with normal distance falloff beyond the immediate surroundings.
    static const ObjectDef::Sound sirenSound{"", 0.50f, 45, kWorldSoundDistance};
    // Reserve a separate key range for buildings, including timeline additions.
    constexpr auto buildingKey = std::uint64_t{1} << 33;
    if (ambience && ambienceVolume > 0 && !underground) {
        for (const auto& source : simulation->buildingSounds()) {
            if (const auto g = place(*source.sound, source.position)) {
                wanted.push_back({buildingKey | source.item, source.sound,
                                  {g->left * ambienceVolume, g->right * ambienceVolume}, 1});
            }
        }
    }
    // The recording contains several passing cars. Keep a single voice,
    // panned to the loudest nearby road vehicle, even in heavy traffic.
    if (vehicles && ambience && !underground && wetness > 0.2f && zoom < 110 && ambienceVolume > 0) {
        static const ObjectDef::Sound tyres{"addons/opencim/weather/sounds/cars-rainy-street.mp3", 1, 9, 36};
        SpatialGains best{};
        float peak = 0;
        for (const auto& car : simulation->vehicleSounds()) {
            if (!car.roadTyres || car.tunnel) continue;
            const auto g = wetTyreGains(car.position, target, yaw, zoom, car.speed, wetness);
            if (!g) continue;
            const float power = g->left*g->left + g->right*g->right;
            if (power > peak) { peak = power; best = *g; }
        }
        const float gain = std::min(1.f, ambienceVolume / 0.2f);
        if (peak > 0) wanted.push_back({std::uint64_t{1} << 34, &tyres, {best.left*gain, best.right*gain}, 1});
    }
    for (const Simulation::VehicleSound& v : simulation->vehicleSounds()) {
        if (!vehicles) break;
        const bool follow = followed(v.id);
        if (underground && !v.tunnel && !follow) continue; // the underground view hears the tunnels only
        const ObjectDef& def = *v.def;
        const std::uint64_t key = static_cast<std::uint64_t>(v.id) * 2;
        if (v.siren != Visit::None)
            if (const auto g = place(sirenSound, v.position, follow))
                wanted.push_back({key + 1, &sirenSound, *g, sirenPitch(v.velocity, eye - v.position, follow), v.siren});
        const ObjectDef::Sound* snd = nullptr;
        float volume = 0, pitch = 1;
        if (v.steady) {
            snd = def.engineSound.any() ? &def.engineSound : &def.moveSound; // a fire's loop, a crossing's bell, as recorded
            volume = 1;
        } else if (def.engineSound.any()) {
            snd = &def.engineSound;
            volume = std::clamp(v.load, 0.4f, 1.0f);
            pitch = std::clamp(v.speed * 0.2f, 0.4f, 1.0f);
        } else if (def.moveSound.any()) {
            snd = v.tunnel && def.moveTunnelSound.any() ? &def.moveTunnelSound : &def.moveSound;
            volume = std::min(1.0f, v.speed * 0.2f);
            pitch = std::min(1.0f, v.speed * 0.1f + 0.5f);
        }
        // The horn of someone stuck for more than 5 s, once in 50 s or so.
        if (def.hornSound.any() && v.waiting > 5 && (follow || zoom < def.hornSound.maxDistance) && random(0, 50) < simSeconds)
            if (const auto g = place(def.hornSound, v.position, follow)) mixer_.play3d(sound(def.hornSound.path), false, g->left, g->right, random(0.8f, 1.0f));
        if (!snd || volume <= 0.001f || (!follow && zoom >= snd->maxDistance)) continue;
        if (auto g = place(*snd, v.position, follow)) {
            g->left *= volume;
            g->right *= volume;
            wanted.push_back({key, snd, *g, pitch});
        }
    }
    constexpr std::size_t kLoops = 32; // the loudest
    if (wanted.size() > kLoops) {
        std::nth_element(wanted.begin(), wanted.begin() + kLoops, wanted.end(),
                         [&](const Wanted& a, const Wanted& b) {
                             const bool aFollowed = a.key < buildingKey && followed(static_cast<std::uint32_t>(a.key / 2));
                             const bool bFollowed = b.key < buildingKey && followed(static_cast<std::uint32_t>(b.key / 2));
                             if (aFollowed != bFollowed) return aFollowed;
                             return a.g.left + a.g.right > b.g.left + b.g.right;
                         });
        wanted.resize(kLoops);
    }
    for (const Wanted& w : wanted) {
        std::shared_ptr<const Mixer::Pcm> pcm;
        if (w.siren != Visit::None) {
            const auto [it, added] = sirens_.try_emplace(std::make_pair(simulation->region(), w.siren));
            if (added) {
                const auto path = sirenLoopPath(simulation->region(), w.siren);
                if (!path.empty() && vfs_.exists(path)) it->second = sound(path);
                if (!it->second) it->second = emergencySiren(simulation->region(), w.siren);
            }
            pcm = it->second;
        } else pcm = sound(w.snd->path);
        Heard& h = heard_[w.key];
        h.seen = true;
        h.fading = false;
        if (h.voice && h.playing != pcm) {
            mixer_.stop(h.voice);
            h.voice = 0;
        }
        if (!h.voice) {
            h.voice = mixer_.play3d(pcm, true, w.g.left, w.g.right, w.pitch);
            h.playing = pcm;
        } else {
            mixer_.set3d(h.voice, w.g.left, w.g.right, w.pitch);
        }
    }
    for (auto it = heard_.begin(); it != heard_.end();) {
        if (it->second.seen) {
            ++it;
            continue;
        }
        // Out of hearing: down to nothing first, so that it does not click.
        if (it->second.voice && !it->second.fading) {
            mixer_.set3d(it->second.voice, 0, 0, 1);
            it->second.fading = true;
            ++it;
            continue;
        }
        if (it->second.voice) mixer_.stop(it->second.voice);
        it = heard_.erase(it);
    }
}

} // namespace ocim
