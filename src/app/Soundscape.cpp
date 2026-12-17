// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/Soundscape.h"

#include "core/Log.h"

#include <algorithm>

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

} // namespace ocim
