// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/Soundscape.h"

#include "core/Log.h"

#include <algorithm>
#include <cmath>

namespace ocim {
namespace {

constexpr std::size_t kMusic = 0, kAmbience = 1;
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

void Soundscape::hearVehicles(Simulation* simulation, Vec3 eye, float yaw, float zoom, float simSeconds, bool underground) {
    if (!stream_) return;
    const auto silence = [&] {
        for (auto& [id, h] : heard_)
            if (h.voice) mixer_.stop(h.voice);
        heard_.clear();
    };
    if (!simulation || !vehicles) {
        silence();
        if (simulation) simulation->takeSoundEvents();
        return;
    }
    // FMOD as the engine sets it (set3DSettings 1, 1): full volume within the
    // sound's minDistance, then minDistance / distance; nothing past its
    // maxDistance, where the engine does not start it (faded over the last
    // tenth here, so that it does not stop short).
    const Vec3 right{std::cos(yaw), 0, -std::sin(yaw)};
    struct Gains { float left = 0, right = 0; };
    const auto place = [&](const ObjectDef::Sound& snd, Vec3 at) -> std::optional<Gains> {
        const Vec3 d = at - eye;
        const float dist = length(d);
        if (dist >= snd.maxDistance) return std::nullopt;
        float g = snd.volume * std::min(1.0f, snd.minDistance / std::max(dist, 0.01f));
        g *= std::clamp((snd.maxDistance - dist) / (snd.maxDistance * 0.1f), 0.0f, 1.0f);
        const float flat = std::hypot(d.x, d.z);
        const float side = flat > 0.01f ? std::clamp((d.x * right.x + d.z * right.z) / flat, -1.0f, 1.0f) : 0.0f;
        const float angle = (side + 1) * kPi / 4;
        return Gains{g * std::cos(angle) * 1.41421356f, g * std::sin(angle) * 1.41421356f};
    };
    for (const Simulation::SoundEvent& e : simulation->takeSoundEvents()) {
        const ObjectDef::Sound& snd = e.kind == Simulation::SoundEvent::Kind::DoorOpen ? e.def->doorOpenSound
                                      : e.kind == Simulation::SoundEvent::Kind::DoorClose ? e.def->doorCloseSound
                                                                                           : e.def->bellSound;
        if (!snd.any() || zoom >= snd.maxDistance) continue;
        if (const auto g = place(snd, e.position)) mixer_.play3d(sound(snd.path), false, g->left, g->right, 1);
    }
    for (auto& [id, h] : heard_) h.seen = false;
    // The loops of the nearest vehicles (FUN_1010e3f0): an engine, louder as
    // it accelerates and higher as it goes faster, or the wheels on rails,
    // which only sound when moving; under the ground their tunnel sound.
    struct Wanted { const Simulation::VehicleSound* v; const ObjectDef::Sound* snd; Gains g; float pitch; };
    std::vector<Wanted> wanted;
    for (const Simulation::VehicleSound& v : simulation->vehicleSounds()) {
        if (underground && !v.tunnel) continue; // the underground view hears the tunnels only
        const ObjectDef& def = *v.def;
        const ObjectDef::Sound* snd = nullptr;
        float volume = 0, pitch = 1;
        if (def.engineSound.any()) {
            snd = &def.engineSound;
            volume = std::clamp(v.load, 0.4f, 1.0f);
            pitch = std::clamp(v.speed * 0.2f, 0.4f, 1.0f);
        } else if (def.moveSound.any()) {
            snd = v.tunnel && def.moveTunnelSound.any() ? &def.moveTunnelSound : &def.moveSound;
            volume = std::min(1.0f, v.speed * 0.2f);
            pitch = std::min(1.0f, v.speed * 0.1f + 0.5f);
        }
        // The horn of someone stuck for more than 5 s, once in 50 s or so.
        if (def.hornSound.any() && v.waiting > 5 && zoom < def.hornSound.maxDistance && random(0, 50) < simSeconds)
            if (const auto g = place(def.hornSound, v.position)) mixer_.play3d(sound(def.hornSound.path), false, g->left, g->right, random(0.8f, 1.0f));
        if (!snd || volume <= 0.001f || zoom >= snd->maxDistance) continue;
        if (auto g = place(*snd, v.position)) {
            g->left *= volume;
            g->right *= volume;
            wanted.push_back({&v, snd, *g, pitch});
        }
    }
    constexpr std::size_t kLoops = 32; // the loudest
    if (wanted.size() > kLoops) {
        std::nth_element(wanted.begin(), wanted.begin() + kLoops, wanted.end(),
                         [](const Wanted& a, const Wanted& b) { return a.g.left + a.g.right > b.g.left + b.g.right; });
        wanted.resize(kLoops);
    }
    for (const Wanted& w : wanted) {
        Heard& h = heard_[w.v->id];
        h.seen = true;
        h.fading = false;
        if (h.voice && h.playing != w.snd) {
            mixer_.stop(h.voice);
            h.voice = 0;
        }
        if (!h.voice) {
            h.voice = mixer_.play3d(sound(w.snd->path), true, w.g.left, w.g.right, w.pitch);
            h.playing = w.snd;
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
