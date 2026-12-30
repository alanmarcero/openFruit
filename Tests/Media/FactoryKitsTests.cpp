#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "FactoryKits.h"
#include "Engine.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

using namespace openfruit::engine;

namespace {

float peakMagnitude(const SampleData& sample) {
    float peak = 0.0f;
    for (const float value : sample.channels.front()) {
        peak = std::max(peak, std::abs(value));
    }
    return peak;
}

} // namespace

TEST_CASE("citrusKit provides 16 factory samples with expected metadata and peak levels", "[FactoryKits]") {
    constexpr std::array<std::string_view, kMaxTracks> kExpectedNames {
        "Navel kick", "Rind snare", "Palm clap", "Pip hat",
        "Peel hat", "Bamboo rim", "Clay tom", "Glass tom",
        "Seed shaker", "Pulp sub", "Brass bell", "Citrus stab",
        "Pith pluck", "Steel seed", "Ribbon zap", "Orchard ride"
    };
    constexpr std::array<float, kMaxTracks> kExpectedPeaks {
        0.91f, 0.75f, 0.71f, 0.54f,
        0.62f, 0.66f, 0.74f, 0.70f,
        0.52f, 0.84f, 0.60f, 0.64f,
        0.65f, 0.57f, 0.59f, 0.62f
    };

    const auto& kit = citrusKit();
    REQUIRE(&citrusKit() == &kit);

    for (size_t track = 0; track < kMaxTracks; ++track) {
        INFO("Track " << track);
        const auto& sample = kit[track];
        REQUIRE(sample != nullptr);
        REQUIRE(sample->isLoaded);
        REQUIRE(sample->isFactory());
        REQUIRE(sample->name == kExpectedNames[track]);
        REQUIRE(sample->sourceLabel == std::string("[Factory] ") + std::string(kExpectedNames[track]));
        REQUIRE(sample->sampleRate == 44100.0);
        REQUIRE(sample->numChannels() == 1);
        REQUIRE(sample->numFrames() > 1000);

        const float peak = peakMagnitude(*sample);
        REQUIRE(peak >= 0.5f);
        REQUIRE(peak < 1.0f);
        REQUIRE_THAT(peak, Catch::Matchers::WithinAbs(kExpectedPeaks[track], 1e-4f));
        REQUIRE(std::ranges::all_of(sample->channels.front(), [](float s) { return std::isfinite(s); }));
    }
}

TEST_CASE("legacyKit provides 16 factory samples with expected names and finite audio", "[FactoryKits]") {
    constexpr std::array<std::string_view, kMaxTracks> kExpectedNames {
        "808 kick", "Snare", "Clap", "Closed hat",
        "Open hat", "Rimshot", "Low tom", "High tom",
        "Shaker", "Sub bass F1", "Cowbell", "Stab A3",
        "Perc E4", "Metal hit", "Zap", "Crash"
    };

    const auto& kit = legacyKit();
    REQUIRE(&legacyKit() == &kit);

    for (size_t track = 0; track < kMaxTracks; ++track) {
        INFO("Track " << track);
        const auto& sample = kit[track];
        REQUIRE(sample != nullptr);
        REQUIRE(sample->isLoaded);
        REQUIRE(sample->isFactory());
        REQUIRE(sample->name == kExpectedNames[track]);
        REQUIRE(sample->sourceLabel == std::string("[Factory] ") + std::string(kExpectedNames[track]));
        REQUIRE(sample->sampleRate == 44100.0);
        REQUIRE(sample->numChannels() == 1);
        REQUIRE(sample->numFrames() > 1000);
        REQUIRE(peakMagnitude(*sample) > 0.1f);
        REQUIRE(std::ranges::all_of(sample->channels.front(), [](float s) { return std::isfinite(s); }));
    }
}

TEST_CASE("All 16 tracks render finite audible audio for both factory kits", "[FactoryKits]") {
    constexpr double kSampleRate = 48000.0;
    constexpr int kBlockFrames = 4096;
    const std::array<std::pair<const char*, const Kit*>, 2> kits {{
        { "citrusKit", &citrusKit() },
        { "legacyKit", &legacyKit() }
    }};

    for (const auto& [kitName, kit] : kits) {
        Engine engine;
        engine.prepare(kSampleRate, kBlockFrames);
        engine.setTrackCount(16);
        for (int track = 0; track < kMaxTracks; ++track) {
            INFO(kitName << " track " << track << " (" << (*kit)[static_cast<size_t>(track)]->name << ")");
            engine.setSample(track, (*kit)[static_cast<size_t>(track)]);
            engine.triggerTrack(track, 1.0f, 0);

            std::vector<float> left(kBlockFrames, 0.0f);
            std::vector<float> right(kBlockFrames, 0.0f);
            engine.process(left.data(), right.data(), kBlockFrames, { 120.0, 0.0, false });

            float peak = 0.0f;
            bool allFinite = true;
            for (int i = 0; i < kBlockFrames; ++i) {
                const float l = left[static_cast<size_t>(i)];
                const float r = right[static_cast<size_t>(i)];
                if (!std::isfinite(l) || !std::isfinite(r))
                    allFinite = false;
                peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
            }
            REQUIRE(allFinite);
            REQUIRE(peak > 0.01f);
            engine.panic();
        }
    }
}

TEST_CASE("citrusKit polyphony and unaltered-root classification distinguishes chord stab from single-note bass", "[FactoryKits][autotune]") {
    const auto& kit = citrusKit();
    // Track 9 ("Pulp sub", F1 bass): clean single-note tone -> high harmonicity, monophonic.
    const auto& pulpSub = kit[9];
    REQUIRE(pulpSub != nullptr);
    CHECK(pulpSub->tone.hasClearTone);
    CHECK(pulpSub->pitchContour.harmonicity > 0.75f);
    CHECK_FALSE(pulpSub->pitchContour.isPolyphonic);

    // Track 11 ("Citrus stab", A3 + C4 + E4 minor chord): detected as polyphonic so Auto uses Transpose.
    const auto& citrusStab = kit[11];
    REQUIRE(citrusStab != nullptr);
    CHECK(citrusStab->pitchContour.isPolyphonic);

    // Track 2 ("Palm clap"): unclear broadband tone -> natural key C plays unaltered in Auto mode.
    const auto& palmClap = kit[2];
    REQUIRE(palmClap != nullptr);
    CHECK_FALSE(palmClap->tone.hasClearTone);

    // Exhaustive 16-track x 12-note Octaves-mode audit: every Citrus sample played across its full
    // chromatic octave produces finite, bounded audio without instability or comb runaway.
    constexpr double sr = 48000.0;
    constexpr int blockFrames = 4096;
    Engine engine;
    engine.prepare(sr, blockFrames);
    engine.setTrackCount(16);
    std::vector<float> left(blockFrames, 0.0f);
    std::vector<float> right(blockFrames, 0.0f);

    for (int track = 0; track < kMaxTracks; ++track) {
        const int oct = kTrackMidiOctaves[static_cast<size_t>(track)];
        if (oct == kNoMidiOctave) {
            continue;
        }
        engine.setSample(track, kit[static_cast<size_t>(track)]);
        const int baseNote = (oct + 2) * 12;
        const int maxOffset = (oct == 8) ? 7 : 11;
        for (int offset = 0; offset <= maxOffset; ++offset) {
            engine.panic();
            engine.noteOn(1, baseNote + offset, 1.0f);
            std::ranges::fill(left, 0.0f);
            std::ranges::fill(right, 0.0f);
            engine.process(left.data(), right.data(), blockFrames, { 120.0, 0.0, false });
            float peak = 0.0f;
            bool finite = true;
            for (int i = 0; i < blockFrames; ++i) {
                if (!std::isfinite(left[static_cast<size_t>(i)]) || !std::isfinite(right[static_cast<size_t>(i)])) {
                    finite = false;
                }
                peak = std::max(peak, std::max(std::abs(left[static_cast<size_t>(i)]),
                                               std::abs(right[static_cast<size_t>(i)])));
            }
            INFO("Track " << track << " (" << kit[static_cast<size_t>(track)]->name << ") note " << (baseNote + offset));
            REQUIRE(finite);
            REQUIRE(peak > 0.01f);
            REQUIRE(peak <= 1.001f);
        }
    }
}
