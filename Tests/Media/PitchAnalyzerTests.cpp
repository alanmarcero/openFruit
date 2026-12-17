#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "PitchAnalyzer.h"
#include "Sample.h"

#include <cmath>
#include <numbers>
#include <random>
#include <vector>

using namespace openfruit::engine;

namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;

std::vector<float> makeSine(double frequencyHz, double sampleRate, int numFrames, float amplitude = 1.0f) {
    std::vector<float> buffer(static_cast<size_t>(numFrames));
    for (int i = 0; i < numFrames; ++i) {
        buffer[static_cast<size_t>(i)] =
            amplitude * static_cast<float>(std::sin(kTwoPi * frequencyHz * static_cast<double>(i) / sampleRate));
    }
    return buffer;
}

std::vector<float> makeSweptDrum(double startOffsetHz,
                                 double targetHz,
                                 double sweepDecay,
                                 double ampDecay,
                                 double durationSeconds,
                                 double sampleRate) {
    const int numFrames = static_cast<int>(sampleRate * durationSeconds);
    std::vector<float> buffer(static_cast<size_t>(numFrames));
    double phase = 0.0;
    for (int i = 0; i < numFrames; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        const double env = std::exp(-ampDecay * t);
        const double freq = targetHz + startOffsetHz * std::exp(-sweepDecay * t);
        phase += kTwoPi * freq / sampleRate;
        buffer[static_cast<size_t>(i)] = static_cast<float>(std::sin(phase) * env);
    }
    return buffer;
}

} // namespace

TEST_CASE("analyzeTone detects pure sine tones accurately", "[PitchAnalyzer]") {
    constexpr double sampleRate = 44100.0;
    constexpr int numFrames = 44100;

    SECTION("A4 at 440 Hz") {
        const auto buffer = makeSine(440.0, sampleRate, numFrames);

        const auto res = analyzeTone(buffer.data(), numFrames, sampleRate);

        REQUIRE(res.hasClearTone);
        REQUIRE_THAT(res.dominantFrequencyHz, Catch::Matchers::WithinAbs(440.0, 0.5));
        REQUIRE(res.midiNote == 69);
        REQUIRE(res.detuneCents == 0);
        REQUIRE(res.noteName == "A4");
        REQUIRE_THAT(res.durationSeconds, Catch::Matchers::WithinAbs(1.0, 0.001));
    }

    SECTION("C3 at 130.81 Hz") {
        const auto buffer = makeSine(130.8128, sampleRate, numFrames);

        const auto res = analyzeTone(buffer.data(), numFrames, sampleRate);

        REQUIRE(res.hasClearTone);
        REQUIRE_THAT(res.dominantFrequencyHz, Catch::Matchers::WithinAbs(130.8128, 0.5));
        REQUIRE(res.midiNote == 48);
        REQUIRE(res.noteName == "C3");
    }

    SECTION("A1 at 55 Hz") {
        const auto buffer = makeSine(55.0, sampleRate, numFrames);

        const auto res = analyzeTone(buffer.data(), numFrames, sampleRate);

        REQUIRE(res.hasClearTone);
        REQUIRE_THAT(res.dominantFrequencyHz, Catch::Matchers::WithinAbs(55.0, 0.5));
        REQUIRE(res.midiNote == 33);
        REQUIRE(res.noteName == "A1");
    }

    SECTION("Sub-bass C1 at 32.703 Hz and 96 kHz sample rate") {
        constexpr double highSr = 96000.0;
        constexpr int highFrames = 48000;
        const auto buffer = makeSine(32.703, highSr, highFrames);

        const auto res = analyzeTone(buffer.data(), highFrames, highSr);

        REQUIRE(res.hasClearTone);
        REQUIRE_THAT(res.dominantFrequencyHz, Catch::Matchers::WithinAbs(32.703, 0.5));
        REQUIRE(res.midiNote == 24);
        REQUIRE(res.noteName == "C1");
    }
}

TEST_CASE("analyzeTone tracks settled body pitch of pitch-swept drums", "[PitchAnalyzer]") {
    constexpr double sampleRate = 44100.0;

    SECTION("808 kick settling to G1 (49 Hz)") {
        const auto kick = makeSweptDrum(160.0, 48.999, 35.0, 7.0, 0.45, sampleRate);

        const auto res = analyzeTone(kick.data(), static_cast<int64_t>(kick.size()), sampleRate);

        REQUIRE(res.hasClearTone);
        REQUIRE_THAT(res.dominantFrequencyHz, Catch::Matchers::WithinAbs(49.0, 2.0));
        REQUIRE(res.midiNote == 31);
        REQUIRE(res.noteName == "G1");
    }

    SECTION("Electronic tom settling to A2 (110 Hz)") {
        const auto tom = makeSweptDrum(90.0, 110.0, 25.0, 10.0, 0.35, sampleRate);

        const auto res = analyzeTone(tom.data(), static_cast<int64_t>(tom.size()), sampleRate);

        REQUIRE(res.hasClearTone);
        REQUIRE_THAT(res.dominantFrequencyHz, Catch::Matchers::WithinAbs(110.0, 2.5));
        REQUIRE(res.midiNote == 45);
        REQUIRE(res.noteName == "A2");
    }

    SECTION("Short perc chirp settling to E4 (329.63 Hz)") {
        const auto perc = makeSweptDrum(300.0, 329.63, 60.0, 35.0, 0.12, sampleRate);

        const auto res = analyzeTone(perc.data(), static_cast<int64_t>(perc.size()), sampleRate);

        REQUIRE(res.hasClearTone);
        REQUIRE_THAT(res.dominantFrequencyHz, Catch::Matchers::WithinAbs(329.63, 6.0));
        REQUIRE(res.midiNote == 64);
        REQUIRE(res.noteName == "E4");
    }
}

TEST_CASE("analyzeTone resolves missing fundamentals and leading silence", "[PitchAnalyzer]") {
    constexpr double sampleRate = 44100.0;
    constexpr int numFrames = 22050;

    SECTION("Missing fundamental harmonic series (220 + 330 + 440 + 550 Hz -> 110 Hz A2)") {
        std::vector<float> wave(numFrames);
        constexpr double fundamental = 110.0;
        for (int i = 0; i < numFrames; ++i) {
            const double t = static_cast<double>(i) / sampleRate;
            wave[static_cast<size_t>(i)] = static_cast<float>(
                0.50 * std::sin(kTwoPi * (2.0 * fundamental) * t)
                + 0.35 * std::sin(kTwoPi * (3.0 * fundamental) * t)
                + 0.25 * std::sin(kTwoPi * (4.0 * fundamental) * t)
                + 0.15 * std::sin(kTwoPi * (5.0 * fundamental) * t));
        }

        const auto res = analyzeTone(wave.data(), numFrames, sampleRate);

        REQUIRE(res.hasClearTone);
        REQUIRE_THAT(res.dominantFrequencyHz, Catch::Matchers::WithinAbs(110.0, 1.0));
        REQUIRE(res.midiNote == 45);
        REQUIRE(res.noteName == "A2");
    }

    SECTION("100 ms leading silence with DC offset and anti-phase stereo channels") {
        constexpr int silenceFrames = 4410;
        std::vector<float> left(numFrames, 0.25f);
        std::vector<float> right(numFrames, -0.25f);
        for (int i = silenceFrames; i < numFrames; ++i) {
            const float sample =
                static_cast<float>(0.6 * std::sin(kTwoPi * 261.6256 * static_cast<double>(i) / sampleRate));
            left[static_cast<size_t>(i)] += sample;
            right[static_cast<size_t>(i)] -= sample;
        }

        const auto mono = analysisMono({ left, right });
        const auto res = analyzeTone(mono.data(), static_cast<int64_t>(mono.size()), sampleRate);

        REQUIRE(res.hasClearTone);
        REQUIRE_THAT(res.dominantFrequencyHz, Catch::Matchers::WithinAbs(261.6256, 1.0));
        REQUIRE(res.midiNote == 60);
        REQUIRE(res.noteName == "C4");
    }
}

TEST_CASE("PitchAnalyzer note and formatting helpers convert frequencies and durations", "[PitchAnalyzer]") {
    const auto a4 = frequencyToNote(440.0);
    REQUIRE(a4.midiNote == 69);
    REQUIRE(a4.detuneCents == 0);
    REQUIRE(a4.noteName == "A4");

    const auto c4 = frequencyToNote(261.63);
    REQUIRE(c4.midiNote == 60);
    REQUIRE(c4.noteName == "C4");

    const auto invalid = frequencyToNote(0.0);
    REQUIRE(invalid.noteName == "---");

    REQUIRE(midiNoteName(60) == "C4");
    REQUIRE(midiNoteName(61) == "C#4");
    REQUIRE(midiNoteName(62) == "D4");
    REQUIRE(midiNoteName(69) == "A4");
    REQUIRE(midiNoteName(-1) == "---");
    REQUIRE(midiNoteName(128) == "---");

    ToneAnalysis clearTone {};
    clearTone.dominantFrequencyHz = 440.0;
    clearTone.noteName = "A4";
    clearTone.detuneCents = 0;
    clearTone.hasClearTone = true;
    clearTone.durationSeconds = 0.22;
    REQUIRE(formatTone(clearTone) == "A4 (440.0 Hz)");
    REQUIRE(formatDuration(clearTone) == "220 ms");

    ToneAnalysis unclearTone {};
    unclearTone.dominantFrequencyHz = 2303.2;
    unclearTone.noteName = "D7";
    unclearTone.detuneCents = -35;
    unclearTone.hasClearTone = false;
    unclearTone.durationSeconds = 1.25;
    REQUIRE(formatTone(unclearTone) == "~D7 -35c (~2303 Hz)");
    REQUIRE(formatDuration(unclearTone) == "1.25 s");
}

TEST_CASE("analyzeTone yields closest pitch for inharmonic and noise sounds", "[PitchAnalyzer]") {
    constexpr double sampleRate = 44100.0;
    constexpr int numFrames = 22050;

    SECTION("White noise yields an in-band centroid without Unpitched label") {
        std::mt19937 rng(42);
        std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
        std::vector<float> noise(numFrames);
        for (float& sample : noise) {
            sample = dist(rng);
        }

        const auto res = analyzeTone(noise.data(), numFrames, sampleRate);

        REQUIRE(res.dominantFrequencyHz > 100.0);
        REQUIRE(res.dominantFrequencyHz < 5500.0);
        REQUIRE(res.midiNote >= 45);
        REQUIRE(res.midiNote <= 112);
        REQUIRE_FALSE(res.noteName.empty());

        const std::string formatted = formatTone(res);
        REQUIRE(formatted.find("Unpitched") == std::string::npos);
        REQUIRE(formatted.find("Hz") != std::string::npos);
    }

    SECTION("Highpass noise hi-hat yields high estimated pitch") {
        std::mt19937 rng(99);
        std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
        std::vector<float> hat(numFrames);
        float prev = 0.0f;
        for (int i = 0; i < numFrames; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(sampleRate);
            const float env = std::exp(-20.0f * t);
            const float white = dist(rng);
            const float hp = white - prev * 0.8f;
            prev = white;
            hat[static_cast<size_t>(i)] = hp * env;
        }

        const auto res = analyzeTone(hat.data(), numFrames, sampleRate);

        REQUIRE(res.dominantFrequencyHz > 1500.0);
        REQUIRE(res.dominantFrequencyHz < 5500.0);
        REQUIRE(res.midiNote >= 90);
        REQUIRE(formatTone(res).find("Unpitched") == std::string::npos);
    }

    SECTION("Silence returns C3 fallback with hasClearTone false") {
        const std::vector<float> silence(4096, 0.0f);

        const auto res = analyzeTone(silence.data(), 4096, sampleRate);

        REQUIRE(res.dominantFrequencyHz > 10.0);
        REQUIRE(res.noteName == "C3");
        REQUIRE(res.midiNote == 48);
        REQUIRE_FALSE(res.hasClearTone);
    }
}

TEST_CASE("analysisMono averages normal stereo and falls back to channel 0 on anti-phase stereo", "[Sample]") {
    const std::vector<float> left { 0.8f, -0.4f, 0.6f, -0.2f };
    const std::vector<float> inPhaseRight { 0.4f, -0.2f, 0.2f, 0.0f };
    const std::vector<float> antiPhaseRight { -0.8f, 0.4f, -0.6f, 0.2f };

    const auto summed = analysisMono({ left, inPhaseRight });
    REQUIRE(summed.size() == 4);
    REQUIRE_THAT(summed[0], Catch::Matchers::WithinAbs(0.6f, 1e-5f));
    REQUIRE_THAT(summed[1], Catch::Matchers::WithinAbs(-0.3f, 1e-5f));

    const auto fallback = analysisMono({ left, antiPhaseRight });
    REQUIRE(fallback.size() == 4);
    REQUIRE_THAT(fallback[0], Catch::Matchers::WithinAbs(0.8f, 1e-5f));
    REQUIRE_THAT(fallback[1], Catch::Matchers::WithinAbs(-0.4f, 1e-5f));
}

TEST_CASE("makeMissingSample builds an unloaded silent placeholder without path or extension", "[Sample]") {
    const auto fromBasename = makeMissingSample("hat.wav");
    REQUIRE(fromBasename != nullptr);
    REQUIRE(fromBasename->name == "Missing: hat");
    REQUIRE(fromBasename->sourceLabel.empty());
    REQUIRE_FALSE(fromBasename->isLoaded);
    REQUIRE(fromBasename->numFrames() == 0);

    const auto fromWinPath = makeMissingSample(R"(C:\Samples\Drums\kick.aiff)");
    REQUIRE(fromWinPath->name == "Missing: kick");
    REQUIRE(fromWinPath->sourceLabel.empty());
    REQUIRE_FALSE(fromWinPath->isLoaded);

    const auto fromPosixPath = makeMissingSample("/Users/test/snare.flac");
    REQUIRE(fromPosixPath->name == "Missing: snare");
    REQUIRE(fromPosixPath->sourceLabel.empty());
}

TEST_CASE("makeSample respects supplied tone, builds mips, and rejects empty audio", "[Sample]") {
    REQUIRE(makeSample("empty", "empty.wav", 44100.0, {}) == nullptr);

    ToneAnalysis overrideTone {};
    overrideTone.dominantFrequencyHz = 330.0;
    overrideTone.noteName = "E4";
    overrideTone.midiNote = 64;
    overrideTone.hasClearTone = true;

    const auto sine = makeSine(440.0, 44100.0, 2048);
    const auto withKnown = makeSample("kick", "kick.wav", 44100.0, { sine }, &overrideTone);
    REQUIRE(withKnown != nullptr);
    REQUIRE(withKnown->isLoaded);
    REQUIRE(withKnown->name == "kick");
    REQUIRE(withKnown->sourceLabel == "kick.wav");
    REQUIRE(withKnown->tone.noteName == "E4");
    REQUIRE(withKnown->mips.size() == 3);

    const auto analyzed = makeSample("kick", "kick.wav", 44100.0, { sine });
    REQUIRE(analyzed != nullptr);
    REQUIRE(analyzed->tone.noteName == "A4");
}
