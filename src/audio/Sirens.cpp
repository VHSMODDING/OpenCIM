// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/Sirens.h"

#include <algorithm>
#include <cmath>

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
        return {Pattern::ThreeTone, 420, 516, 2, 0.34f};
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

std::shared_ptr<const Mixer::Pcm> emergencySiren(std::string_view region, Visit duty) {
    if (duty != Visit::Police && duty != Visit::Injury && duty != Visit::Fire) return nullptr;
    const Tone t = tone(region, duty);
    const int cycles = std::max(1, static_cast<int>(std::ceil(4 / t.period)));
    auto pcm = std::make_shared<Mixer::Pcm>();
    pcm->frames = static_cast<std::size_t>(std::lround(t.period * cycles * Mixer::kRate));
    pcm->samples.resize(pcm->frames * Mixer::kChannels);
    double phase = 0;
    float frequency = t.high;
    float level = 0;
    for (std::size_t i = 0; i < pcm->frames; ++i) {
        const float time = static_cast<float>(i) / Mixer::kRate;
        const float cycle = std::fmod(time, t.period) / t.period;
        float target = t.high, amplitude = 1;
        if (t.pattern == Pattern::TwoTone) {
            target = cycle < 0.5f ? t.high : t.low;
        } else if (t.pattern == Pattern::ThreeTone) {
            target = cycle < 0.25f || cycle >= 0.5f ? t.low : t.high;
            if (cycle > 0.75f) amplitude = 0;
        } else {
            // A continuous rising and falling electronic or rotary siren.
            const float sweep = cycle < 0.42f ? cycle / 0.42f : (1 - cycle) / 0.58f;
            target = t.low + (t.high - t.low) * sweep;
        }
        // Smooth the tone changes and add the harmonics of a horn/speaker.
        frequency += (target - frequency) * 0.015f;
        level += (amplitude - level) * 0.015f;
        phase += 2.0 * kPi * frequency / Mixer::kRate;
        const float envelope = std::min({1.0f, time * 120, static_cast<float>(pcm->frames - i - 1) / Mixer::kRate * 120});
        const float wave = static_cast<float>(std::sin(phase) + t.harmonics * std::sin(phase * 2) +
            0.22f * std::sin(phase * 3) + 0.08f * std::sin(phase * 5));
        const float sample = level * envelope * wave * 0.44f / (1.30f + t.harmonics);
        pcm->samples[i * 2] = pcm->samples[i * 2 + 1] = sample;
    }
    return pcm;
}

} // namespace ocim
