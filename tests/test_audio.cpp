// SPDX-License-Identifier: GPL-3.0-or-later
#include "Synthetic.h"
#include "audio/Mixer.h"
#include "audio/Sirens.h"
#include "audio/SpatialSound.h"
#include "core/Paths.h"
#include "vfs/Vfs.h"

#include <doctest/doctest.h>

#include <cmath>

using namespace ocim;
using synthetic::Writer;

namespace {

/// A mono 16-bit WAV file that always holds the same value.
Bytes constantWav(float value, float seconds) {
    const auto samples = static_cast<std::uint32_t>(seconds * Mixer::kRate);
    Writer w;
    w.text("RIFF").u32(36 + samples * 2).text("WAVEfmt ").u32(16).u16(1).u16(1).u32(Mixer::kRate).u32(Mixer::kRate * 2).u16(2).u16(16);
    w.text("data").u32(samples * 2);
    for (std::uint32_t i = 0; i < samples; ++i) w.i16(static_cast<int>(std::lround(value * 32767)));
    return w.data;
}

/// Last sample after rendering for a while in small blocks.
float after(Mixer& m, float seconds) {
    std::vector<float> out(512 * Mixer::kChannels);
    for (int i = 0; i < static_cast<int>(seconds * Mixer::kRate / 512); ++i) m.render(out.data(), 512);
    return out.back();
}

} // namespace

TEST_SUITE("audio") {

TEST_CASE("script loops continue at exact buffer boundaries and report seconds") {
    Mixer mixer;
    const auto sound = std::make_shared<const Bytes>(constantWav(0.25f, 1));
    CHECK(Mixer::duration(sound) == 1.0);
    const auto id = mixer.start(sound, 1, true);
    REQUIRE(id != 0);
    std::vector<float> out(Mixer::kRate * Mixer::kChannels);
    mixer.render(out.data(), Mixer::kRate);
    CHECK(mixer.position(id) == 0);
    mixer.render(out.data(), Mixer::kRate / 4);
    CHECK(mixer.playing(id));
    CHECK(out.front() == doctest::Approx(0.25f).epsilon(0.01));
    CHECK(mixer.position(id) == doctest::Approx(0.25));
    mixer.stop(id);
    CHECK(mixer.position(id) == 0);
}

TEST_CASE("sounds fade in, follow the volume and loop") {
    Mixer m;
    REQUIRE(m.play(0, constantWav(0.5f, 1), 0.1f));
    CHECK(after(m, 0.05f) < 0.4f);
    CHECK(after(m, 0.2f) == doctest::Approx(0.5f).epsilon(0.01));
    m.setVolume(0, 0.5f);
    CHECK(after(m, 0.05f) == doctest::Approx(0.25f).epsilon(0.01));
    // Equal levels add up to the same level during the cross-fade.
    for (int i = 0; i < 30; ++i) CHECK(after(m, 0.1f) == doctest::Approx(0.25f).epsilon(0.05));
}

TEST_CASE("channels are mixed, replaced and silenced") {
    Mixer m;
    REQUIRE(m.play(0, constantWav(0.25f, 2), 0.01f));
    REQUIRE(m.play(1, constantWav(0.5f, 2), 0.01f));
    CHECK(after(m, 0.1f) == doctest::Approx(0.75f).epsilon(0.01));
    REQUIRE(m.play(1, constantWav(-0.25f, 2), 0.01f));
    CHECK(after(m, 0.1f) == doctest::Approx(0).epsilon(0.01));
    REQUIRE(m.play(1, {}, 0.01f));
    CHECK(after(m, 0.1f) == doctest::Approx(0.25f).epsilon(0.01));
    CHECK_FALSE(m.play(0, Bytes{1, 2, 3, 4}, 0.01f));
    CHECK(after(m, 0.1f) == 0);
}

TEST_CASE("ticket cues are spatial and a followed vehicle is heard once at any distance") {
    const ObjectDef::Sound fare{"ticket.wav", 0.6f, 50, 300};
    CHECK_FALSE(spatialGains(fare, {1000, 0, 0}, {}, 0));
    CHECK_FALSE(spatialGains(fare, {0, 300, 0}, {}, 0));
    const auto near = spatialGains(fare, {0, 0, 30}, {}, 0);
    REQUIRE(near);
    CHECK(near->left == doctest::Approx(0.6f));
    CHECK(near->right == doctest::Approx(0.6f));
    const auto right = spatialGains(fare, {150, 0, 0}, {}, 0);
    REQUIRE(right);
    CHECK(right->right > right->left);
    CHECK(right->right < near->right);
    const auto followed = spatialGains(fare, {1000, 0, 0}, {}, 0, true);
    REQUIRE(followed);
    CHECK(followed->left == doctest::Approx(0.6f));
    CHECK(followed->right == doctest::Approx(0.6f));
    const ObjectDef::Sound distant{"engine.wav", 1, 45, 1000};
    CHECK(spatialGains(distant, {0, 299, 0}, {}, 0));
    CHECK_FALSE(spatialGains(distant, {0, 300, 0}, {}, 0));
    CHECK(spatialGains(distant, {0, 1000, 0}, {}, 0, true));
    const ObjectDef::Sound close{"doors.wav", 1, 10, 60};
    CHECK(spatialGains(close, {0, 59, 0}, {}, 0));
    CHECK_FALSE(spatialGains(close, {0, 60, 0}, {}, 0));
}

TEST_CASE("a passing siren drops in pitch, with no shift for a passenger") {
    const Vec3 velocity{18, 0, 0};
    CHECK(sirenPitch(velocity, {80, 0, 0}, false) == doctest::Approx(1.05538).epsilon(0.001));
    CHECK(sirenPitch(velocity, {0, 10, 0}, false) == 1);
    CHECK(sirenPitch(velocity, {-80, 0, 0}, false) < 0.96f);
    CHECK(sirenPitch(velocity, {80, 0, 0}, true) == 1);
}

TEST_CASE("each regional service has a playable loop with a loop guard") {
    Vfs vfs;
    vfs.mountDirectory(contentDir() / "opencim" / "sirens", "addons/opencim/sirens/");
    CHECK(sirenLoopPath("custom", Visit::Police).empty());
    CHECK(sirenLoopPath("france", Visit::None).empty());
    for (const char* region : {"france", "england", "london", "newyork", "california", "usa",
                               "germany", "germany2", "ulm", "netherlands", "austria", "finland", "russia", "japan"}) {
        for (const Visit duty : {Visit::Police, Visit::Injury, Visit::Fire}) {
            const auto path = sirenLoopPath(region, duty);
            CAPTURE(path);
            REQUIRE(vfs.exists(path));
            const auto pcm = Mixer::decode(vfs.read(path));
            REQUIRE(pcm);
            REQUIRE(pcm->frames > Mixer::kRate / 2);
            CHECK(pcm->samples.front() == pcm->samples.back());
            double energy = 0;
            float peak = 0;
            for (float sample : pcm->samples) {
                peak = std::max(peak, std::abs(sample));
                energy += sample * sample;
            }
            CHECK(peak <= 0.73f);
            CHECK(std::sqrt(energy / pcm->samples.size()) > 0.18);
        }
    }
}

TEST_CASE("fallback emergency sirens produce distinct seamless stereo loops") {
    CHECK_FALSE(emergencySiren("france", Visit::None));
    const auto french = emergencySiren("france", Visit::Police);
    REQUIRE(french);
    for (const char* region : {"france", "england", "london", "newyork", "california",
                               "germany", "germany2", "ulm", "netherlands", "austria",
                               "finland", "russia", "japan", "custom"}) {
        for (const Visit duty : {Visit::Police, Visit::Injury, Visit::Fire}) {
            const auto pcm = emergencySiren(region, duty);
            REQUIRE(pcm);
            CHECK(pcm->frames >= 4 * Mixer::kRate);
            CHECK(pcm->samples.size() == pcm->frames * Mixer::kChannels);
            CHECK(pcm->samples.front() == pcm->samples.back());
            // A ringing horn can be anywhere on its waveform at the wrap.
            // Its slope must not jump more than it does inside the loop.
            const float before = pcm->samples.back() - pcm->samples[pcm->samples.size() - 3];
            const float afterWrap = pcm->samples[2] - pcm->samples[0];
            float curvature = 0;
            for (std::size_t i = 2; i + 2 < pcm->samples.size(); i += 2)
                curvature = std::max(curvature, std::abs(pcm->samples[i - 2] - 2 * pcm->samples[i] + pcm->samples[i + 2]));
            CHECK(std::abs(before - afterWrap) <= curvature + 0.001f);
            float peak = 0;
            for (float sample : pcm->samples) peak = std::max(peak, std::abs(sample));
            CHECK(peak == doctest::Approx(0.72f));
            double energy = 0;
            bool finite = true, mono = true;
            for (std::size_t i = 0; i < pcm->frames; ++i) {
                finite &= std::isfinite(pcm->samples[i * 2]);
                mono &= pcm->samples[i * 2] == pcm->samples[i * 2 + 1];
                energy += pcm->samples[i * 2] * pcm->samples[i * 2];
            }
            CHECK(finite);
            CHECK(mono);
            CHECK(std::sqrt(energy / static_cast<double>(pcm->frames)) > 0.25);
        }
        CHECK(emergencySiren(region, Visit::Police)->samples != emergencySiren(region, Visit::Injury)->samples);
        CHECK(emergencySiren(region, Visit::Injury)->samples != emergencySiren(region, Visit::Fire)->samples);
    }
    CHECK(french->samples != emergencySiren("france", Visit::Fire)->samples);
    CHECK(french->samples != emergencySiren("newyork", Visit::Police)->samples);
    CHECK(french->samples != emergencySiren("japan", Visit::Police)->samples);
    Mixer mixer;
    const auto voice = mixer.play3d(french, true, 0.5f, 0.5f, 1);
    REQUIRE(voice);
    after(mixer, 8);
    CHECK(mixer.playing(voice));
    mixer.stop(voice);
    CHECK_FALSE(mixer.playing(voice));
}

TEST_CASE("French fallback tones keep their notes, cadence and ambulance pause") {
    // Measure the fundamental in the rendered waveform, independently of the
    // synthesizer's harmonic recipe and phase at the start of the buffer.
    const auto power = [](const Mixer::Pcm& pcm, float start, float seconds, float hz) {
        double real = 0, imaginary = 0;
        const auto first = static_cast<std::size_t>(start * Mixer::kRate);
        const auto count = static_cast<std::size_t>(seconds * Mixer::kRate);
        for (std::size_t i = 0; i < count; ++i) {
            const double phase = 2.0 * kPi * hz * static_cast<double>(i) / Mixer::kRate;
            const float sample = pcm.samples[(first + i) * 2];
            real += sample * std::cos(phase);
            imaginary += sample * std::sin(phase);
        }
        return (real * real + imaginary * imaginary) / static_cast<double>(count * count);
    };
    for (const Visit duty : {Visit::Police, Visit::Fire}) {
        const auto pcm = emergencySiren("france", duty);
        const float high = duty == Visit::Police ? 580.0f : 488.0f;
        const float halfPeriod = duty == Visit::Police ? 30.0f / 55 : 30.0f / 27;
        CHECK(power(*pcm, 0.12f, 0.25f, 435) > 0.02);
        CHECK(power(*pcm, 0.12f, 0.25f, high) < 0.001);
        CHECK(power(*pcm, halfPeriod + 0.12f, 0.25f, high) > 0.02);
        CHECK(power(*pcm, halfPeriod + 0.12f, 0.25f, 435) < 0.001);
    }
    const auto ambulance = emergencySiren("france", Visit::Injury);
    CHECK(power(*ambulance, 0.1f, 0.25f, 420) > 0.02);
    CHECK(power(*ambulance, 0.6f, 0.25f, 516) > 0.02);
    CHECK(power(*ambulance, 1.1f, 0.25f, 420) > 0.02);
    // Quiet for the latter half of each three-second phrase, then restarts.
    for (std::size_t i = 2 * Mixer::kRate; i < 3 * Mixer::kRate; ++i)
        REQUIRE(std::abs(ambulance->samples[i * 2]) < 0.0001f);
    CHECK(power(*ambulance, 3.1f, 0.25f, 420) > 0.02);
}

}

TEST_CASE("wet tyres follow moving traffic close to the camera target") {
    const Vec3 at{6,0,0};
    CHECK_FALSE(wetTyreGains(at, {}, 0, 40, 0, 1));
    CHECK_FALSE(wetTyreGains(at, {}, 0, 40, 3, 1));
    CHECK_FALSE(wetTyreGains(at, {}, 0, 40, 11, 0.2f));
    CHECK_FALSE(wetTyreGains(at, {}, 0, 110, 11, 1));
    CHECK_FALSE(wetTyreGains(at, {50,0,0}, 0, 40, 11, 1));
    const auto near = wetTyreGains(at, {}, 0, 40, 11, 1);
    const auto left = wetTyreGains(at, {12,0,0}, 0, 40, 11, 1);
    const auto far = wetTyreGains(at, {-20,0,0}, 0, 40, 11, 1);
    REQUIRE(near);
    REQUIRE(left);
    REQUIRE(far);
    CHECK(near->right > near->left);
    CHECK(left->left > left->right);
    CHECK(far->right < near->right);
    Vfs vfs;
    vfs.mountDirectory(contentDir() / "opencim" / "weather", "addons/opencim/weather/");
    const auto pcm = Mixer::decode(vfs.read("addons/opencim/weather/sounds/cars-rainy-street.mp3"));
    REQUIRE(pcm);
    Mixer mixer;
    const auto voice = mixer.play3d(pcm, true, near->left, near->right, 1);
    REQUIRE(voice);
    mixer.set3d(voice, left->left, left->right, 1);
    after(mixer, 1);
    CHECK(mixer.playing(voice));
    mixer.stop(voice);
    CHECK_FALSE(mixer.playing(voice));
}
