// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/Sirens.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ocim {
namespace {

enum class Pattern { TwoTone, ThreeTone, Sweep };

struct Tone {
    Pattern pattern;
    float low, high, period, harmonics;
};

// Frequency and repetition references: Federal Signal LM500-DP tone table,
// HELLA RTK regional examples, and the Tokyo Fire Department's ambulance
// research. US/UK/Nordic sweep choices and the Russian profile are representative.
Tone tone(std::string_view region, Visit duty) {
    const bool police = duty == Visit::Police, fire = duty == Visit::Fire;
    if (region == "france") {
        if (police) return {Pattern::TwoTone, 435, 580, 60.0f / 55, 0.38f};
        if (fire) return {Pattern::TwoTone, 435, 488, 60.0f / 27, 0.60f};
        return {Pattern::ThreeTone, 420, 516, 3, 0.34f};
    }
    if (region == "germany" || region == "germany2" || region == "ulm")
        return {Pattern::TwoTone, 432, 576, 1.5f, fire ? 0.64f : 0.38f};
    if (region == "austria") {
        if (police) return {Pattern::TwoTone, 430, 575, 2.4f, 0.38f};
        if (fire) return {Pattern::TwoTone, 432, 576, 1.5f, 0.62f};
        return {Pattern::TwoTone, 400, 530, 1.5f, 0.38f};
    }
    if (region == "netherlands")
        return {Pattern::TwoTone, 375, 500, 60.0f / 66, fire ? 0.58f : 0.35f};
    if (region == "japan") {
        if (fire) return {Pattern::Sweep, 320, 780, 4, 0.56f};
        if (police) return {Pattern::Sweep, 440, 870, 4, 0.32f};
        return {Pattern::TwoTone, 770, 960, 1.3f, 0.16f};
    }
    if (region == "newyork" || region == "california" || region == "usa") {
        if (fire) return {Pattern::Sweep, 390, 1150, 6, 0.65f};
        if (police) return {Pattern::Sweep, 650, 1500, 0.42f, 0.45f};
        return {Pattern::Sweep, 600, 1250, 4, 0.40f};
    }
    if (region == "england" || region == "london") {
        if (fire) return {Pattern::TwoTone, 600, 900, 1, 0.42f};
        return {Pattern::Sweep, 600, 1200, police ? 1.0f / 3 : 5.0f, 0.40f};
    }
    if (region == "finland") {
        if (fire) return {Pattern::TwoTone, 530, 700, 2, 0.48f};
        return {Pattern::Sweep, 600, 1200, police ? 0.55f : 4.5f, 0.32f};
    }
    if (region == "russia") {
        if (fire) return {Pattern::Sweep, 400, 1000, 4.5f, 0.55f};
        return {Pattern::Sweep, 500, 1350, police ? 0.65f : 3.5f, 0.42f};
    }
    return {Pattern::TwoTone, 450, 600, 1.8f, fire ? 0.55f : 0.35f};
}

} // namespace

std::string sirenLoopPath(std::string_view region, Visit duty) {
    if (region == "germany2" || region == "ulm") region = "germany";
    if (region == "newyork" || region == "california") region = "usa";
    if (region == "london") region = "england";
    if (region != "france" && region != "germany" && region != "austria" && region != "netherlands" &&
        region != "japan" && region != "usa" && region != "england" && region != "finland" && region != "russia") return {};
    const char* file = duty == Visit::Police ? "police.wav" : duty == Visit::Fire ? "fire.wav" :
                       duty == Visit::Injury ? "ambulance.wav" : nullptr;
    if (!file) return {};
    return "addons/opencim/sirens/" + std::string(region) + "/" + file;
}

std::shared_ptr<const Mixer::Pcm> emergencySiren(std::string_view region, Visit duty) {
    if (duty != Visit::Police && duty != Visit::Injury && duty != Visit::Fire) return nullptr;
    const Tone t = tone(region, duty);
    const int cycles = std::max(1, static_cast<int>(std::ceil(4 / t.period)));
    const auto frames = static_cast<std::size_t>(std::lround(t.period * cycles * Mixer::kRate));
    const bool pneumatic = t.pattern == Pattern::TwoTone && duty == Visit::Fire;
    const bool rotary = t.pattern == Pattern::Sweep && duty == Visit::Fire;
    constexpr double tau = 2 * std::numbers::pi;
    std::vector<float> dry(frames);
    // Air horns have a strong second harmonic. The electronic drivers have
    // more odd harmonics, especially on the sharper police tone.
    const auto driver = [&](double phase) {
        const double second = pneumatic ? t.harmonics : t.harmonics * 0.45;
        const double third = rotary ? 0.52 : duty == Visit::Injury ? 0.26 : 0.42;
        const double fifth = rotary ? 0.30 : duty == Visit::Injury ? 0.10 : 0.19;
        return static_cast<float>(std::tanh(std::sin(phase) + second * std::sin(2 * phase) +
            third * std::sin(3 * phase) + fifth * std::sin(5 * phase) + 0.08 * std::sin(7 * phase)));
    };
    if (t.pattern != Pattern::Sweep) {
        // Each horn starts independently while the previous one rings out.
        // Air pressure takes longer to build than an electronic attack.
        const double attack = pneumatic ? 0.017 : 0.004;
        const double release = pneumatic ? 0.032 : 0.009;
        const int notes = t.pattern == Pattern::ThreeTone ? 3 : 2;
        const double hold = notes == 3 ? 0.5 : t.period * 0.5;
        for (int cycle = 0; cycle < cycles; ++cycle) {
            for (int note = 0; note < notes; ++note) {
                const auto start = static_cast<std::size_t>(std::lround((cycle * t.period + note * hold) * Mixer::kRate));
                const double hz = note == 1 ? t.high : t.low;
                double phase = 0;
                for (std::size_t i = 0; i < (hold + 10 * release) * Mixer::kRate; ++i) {
                    const double time = static_cast<double>(i) / Mixer::kRate;
                    const double rise = std::exp(-time / attack);
                    const double tail = std::exp(-std::max(0.0, time - hold) / release);
                    const double pressure = 1 - (pneumatic ? 0.035 : 0.005) * rise;
                    phase += tau * hz * pressure / Mixer::kRate;
                    const float level = static_cast<float>((1 - rise) * tail);
                    dry[(start + i) % frames] += level * driver(phase);
                }
            }
        }
    } else {
        // Rotor inertia rounds the crest and lets the pitch coast down.
        // The electronic yelp reverses much more abruptly.
        std::vector<double> phaseTurns(frames);
        double turns = 0;
        for (std::size_t i = 0; i < frames; ++i) {
            const double cycle = std::fmod(static_cast<double>(i) * cycles / frames, 1.0);
            const double ramp = cycle < 0.42 ? cycle / 0.42 : (1 - cycle) / 0.58;
            const double sweep = rotary ? ramp * (2 - ramp) : ramp;
            phaseTurns[i] = turns;
            turns += (t.low + (t.high - t.low) * sweep) / Mixer::kRate;
        }
        // Close on a whole turn so there is no break between sweeps.
        const double scale = tau * (rotary ? 2 * std::round(turns / 2) : std::round(turns)) / turns;
        for (std::size_t i = 0; i < frames; ++i) {
            const double phase = phaseTurns[i] * scale;
            const double pulse = rotary ? 0.90 + 0.10 * std::cos(phase / 2) : 1;
            dry[i] = static_cast<float>(pulse) * driver(phase);
        }
    }

    // Short, progressively darker reflections keep the old note audible
    // behind the next attack. Wrap the delays through the previous period.
    auto pcm = std::make_shared<Mixer::Pcm>();
    pcm->frames = frames + 1; // interpolation guard for Mixer
    pcm->samples.resize(pcm->frames * Mixer::kChannels);
    float peak = 0;
    for (std::size_t i = 0; i < frames; ++i) {
        const auto delayed = [&](std::size_t delay) { return dry[(i + frames - delay) % frames]; };
        const float early = 0.5f * (delayed(741) + delayed(746));
        const float late = 0.25f * (delayed(2087) + delayed(2091) + delayed(2095) + delayed(2099));
        const float sample = dry[i] + 0.14f * early + 0.09f * late;
        pcm->samples[i * 2] = pcm->samples[i * 2 + 1] = sample;
        peak = std::max(peak, std::abs(sample));
    }
    // Give each service the same peak level, retaining headroom for traffic
    // and ambience.
    if (peak > 0)
        for (float& sample : pcm->samples) sample *= 0.72f / peak;
    pcm->samples[frames * 2] = pcm->samples[frames * 2 + 1] = pcm->samples[0];
    return pcm;
}

} // namespace ocim
