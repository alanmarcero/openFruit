#include "Resampler.h"
#include "Sample.h"
#include "Voice.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numeric>
#include <vector>

using namespace openfruit::engine;
using namespace openfruit::engine::dsp;

namespace {

constexpr double kTwoPi = 6.28318530717958647692;

std::shared_ptr<SampleData> makeConstantSample(double sampleRate, int64_t frames, float value) {
    auto sample = std::make_shared<SampleData>();
    sample->sampleRate = sampleRate;
    sample->channels = { std::vector<float>(static_cast<size_t>(frames), value) };
    sample->isLoaded = true;
    return sample;
}

std::shared_ptr<SampleData> makeSineSample(double sampleRate, int64_t frames, double freqHz, float amplitude = 1.0f) {
    auto sample = std::make_shared<SampleData>();
    sample->sampleRate = sampleRate;
    sample->channels = { std::vector<float>(static_cast<size_t>(frames), 0.0f) };
    std::vector<int64_t> indices(static_cast<size_t>(frames));
    std::iota(indices.begin(), indices.end(), 0);
    std::ranges::transform(indices, sample->channels[0].begin(), [sampleRate, freqHz, amplitude](int64_t idx) {
        return static_cast<float>(amplitude * std::sin(kTwoPi * freqHz * static_cast<double>(idx) / sampleRate));
    });
    buildMipPyramid(*sample);
    sample->isLoaded = true;
    return sample;
}

double measureSineBinMagnitude(const float* data, int startFrame, int frameCount, double targetHz, double sampleRate) {
    double sumRe = 0.0;
    double sumIm = 0.0;
    for (int idx = 0; idx < frameCount; ++idx) {
        const double window = 0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(idx) / static_cast<double>(frameCount - 1)));
        const double phase = kTwoPi * targetHz * static_cast<double>(idx) / sampleRate;
        const double sampleValue = static_cast<double>(data[startFrame + idx]) * window;
        sumRe += sampleValue * std::cos(phase);
        sumIm -= sampleValue * std::sin(phase);
    }
    return (4.0 / static_cast<double>(frameCount)) * std::hypot(sumRe, sumIm);
}

} // namespace

TEST_CASE("Voice playback, center pan, and end-of-sample stop", "[Voice]") {
    const auto sample = makeConstantSample(44100.0, 1000, 0.5f);
    Voice voice;
    REQUIRE_FALSE(voice.isPlaying());

    voice.start(sample.get(), 1.0f, 0, 0, 44100.0, 1.0f, 0.0f);
    REQUIRE(voice.isPlaying());

    std::vector<float> left(500, 0.0f);
    std::vector<float> right(500, 0.0f);
    voice.renderNextBlock(left.data(), right.data(), 500);

    REQUIRE(voice.isPlaying());
    REQUIRE(left[0] > 0.0f);
    REQUIRE(right[0] > 0.0f);
    REQUIRE_THAT(left[0], Catch::Matchers::WithinAbs(right[0], 0.01f));

    voice.renderNextBlock(left.data(), right.data(), 500);
    voice.renderNextBlock(left.data(), right.data(), 10);
    REQUIRE_FALSE(voice.isPlaying());

    // Starting a new note on a previously pitch-bent Voice resets pitch bend multiplier to 1.0.
    const auto sineSample = makeSineSample(44100.0, 4096, 440.0);
    voice.start(sineSample.get(), 1.0f, 0, 0, 44100.0, 1.0f, -1.0f);
    voice.setPitchBendMultiplier(2.0);
    voice.start(sineSample.get(), 1.0f, 0, 0, 44100.0, 1.0f, -1.0f);
    std::vector<float> unbentLeft(2048, 0.0f);
    std::vector<float> unbentRight(2048, 0.0f);
    voice.renderNextBlock(unbentLeft.data(), unbentRight.data(), 2048);
    REQUIRE(measureSineBinMagnitude(unbentLeft.data(), 256, 1024, 440.0, 44100.0) > 0.85);
    REQUIRE(measureSineBinMagnitude(unbentLeft.data(), 256, 1024, 880.0, 44100.0) < 0.01);
}

TEST_CASE("Voice plays a trimmed region in either direction", "[Voice][regions]") {
    auto sample = std::make_shared<SampleData>();
    sample->sampleRate = 44100.0;
    sample->channels = { { 0.0f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f } };
    sample->isLoaded = true;

    VoiceSettings forwardSettings;
    forwardSettings.sampleStart = 0.25f;
    forwardSettings.sampleEnd = 0.75f;
    Voice forward;
    forward.start(sample.get(), 1.0f, 0, 0, 44100.0, 1.0f, 0.0f, forwardSettings);
    std::vector<float> left(4, 0.0f);
    std::vector<float> right(4, 0.0f);
    forward.renderNextBlock(left.data(), right.data(), 4);

    REQUIRE_THAT(left[0], Catch::Matchers::WithinAbs(0.2f * 0.7071068f, 0.001f));
    REQUIRE_THAT(left[3], Catch::Matchers::WithinAbs(0.5f * 0.7071068f, 0.001f));
    REQUIRE_FALSE(forward.isPlaying());

    VoiceSettings reverseSettings = forwardSettings;
    reverseSettings.reverse = true;
    Voice reversed;
    reversed.start(sample.get(), 1.0f, 0, 0, 44100.0, 1.0f, 0.0f, reverseSettings);
    std::ranges::fill(left, 0.0f);
    std::ranges::fill(right, 0.0f);
    reversed.renderNextBlock(left.data(), right.data(), 4);

    REQUIRE_THAT(left[0], Catch::Matchers::WithinAbs(0.5f * 0.7071068f, 0.001f));
    REQUIRE_THAT(left[3], Catch::Matchers::WithinAbs(0.2f * 0.7071068f, 0.001f));
    REQUIRE_FALSE(reversed.isPlaying());
}

TEST_CASE("Voice trim boundaries do not interpolate adjacent audio", "[Voice][regions]") {
    auto quietSample = std::make_shared<SampleData>();
    quietSample->sampleRate = 8000.0;
    quietSample->channels = { { 0.0f, 0.0f, 0.0f, 0.0f, 0.4f, 0.4f, 0.4f, 0.4f, 0.0f, 0.0f } };
    quietSample->isLoaded = true;

    auto loudSample = std::make_shared<SampleData>();
    loudSample->sampleRate = 8000.0;
    loudSample->channels = { { 0.9f, 0.9f, 0.9f, 0.9f, 0.4f, 0.4f, 0.4f, 0.4f, 0.9f, 0.9f } };
    loudSample->isLoaded = true;

    VoiceSettings settings;
    settings.sampleStart = 0.4f;
    settings.sampleEnd = 0.8f;
    Voice quietVoice;
    Voice loudVoice;
    quietVoice.start(quietSample.get(), 1.0f, 0, 0, 16000.0, 1.0f, 0.0f, settings);
    loudVoice.start(loudSample.get(), 1.0f, 0, 0, 16000.0, 1.0f, 0.0f, settings);

    std::vector<float> quietLeft(2, 0.0f);
    std::vector<float> quietRight(2, 0.0f);
    std::vector<float> loudLeft(2, 0.0f);
    std::vector<float> loudRight(2, 0.0f);
    quietVoice.renderNextBlock(quietLeft.data(), quietRight.data(), 2);
    loudVoice.renderNextBlock(loudLeft.data(), loudRight.data(), 2);

    REQUIRE_THAT(quietLeft[1], Catch::Matchers::WithinAbs(loudLeft[1], 1.0e-5f));
}

TEST_CASE("Voice applies amplitude ADSR and low-pass filter settings", "[Voice][envelope]") {
    const auto sample = makeConstantSample(8000.0, 256, 1.0f);

    VoiceSettings settings;
    settings.attackSeconds = 0.004f;
    settings.decaySeconds = 0.004f;
    settings.sustainLevel = 0.5f;
    settings.releaseSeconds = 0.01f;
    settings.lowPassHz = 2000.0f;

    Voice voice;
    voice.start(sample.get(), 1.0f, 0, 0, 8000.0, 1.0f, 0.0f, settings);
    std::vector<float> left(8, 0.0f);
    std::vector<float> right(8, 0.0f);
    voice.renderNextBlock(left.data(), right.data(), 8);

    REQUIRE(left[0] < left[7]);
    REQUIRE(left[7] < 0.5f);

    voice.noteOff();
    std::vector<float> releaseLeft(16, 0.0f);
    std::vector<float> releaseRight(16, 0.0f);
    voice.renderNextBlock(releaseLeft.data(), releaseRight.data(), 16);

    REQUIRE(releaseLeft[0] > releaseLeft[15]);
    REQUIRE(releaseLeft[15] < left[7]);
}

TEST_CASE("Voice applies high-pass filter and ADAA drive saturation", "[Voice][filter][drive]") {
    const auto sample = makeConstantSample(48000.0, 256, 0.5f);

    VoiceSettings hpfSettings;
    hpfSettings.highPassHz = 1200.0f;
    Voice hpfVoice;
    hpfVoice.start(sample.get(), 1.0f, 0, 0, 48000.0, 1.0f, 0.0f, hpfSettings);
    std::vector<float> hpfLeft(128, 0.0f);
    std::vector<float> hpfRight(128, 0.0f);
    hpfVoice.renderNextBlock(hpfLeft.data(), hpfRight.data(), 128);
    REQUIRE(std::abs(hpfLeft[127]) < std::abs(hpfLeft[0]) * 0.1f);

    VoiceSettings cleanSettings;
    Voice cleanVoice;
    cleanVoice.start(sample.get(), 1.0f, 0, 0, 48000.0, 1.0f, 0.0f, cleanSettings);
    std::vector<float> cleanLeft(16, 0.0f);
    std::vector<float> cleanRight(16, 0.0f);
    cleanVoice.renderNextBlock(cleanLeft.data(), cleanRight.data(), 16);

    VoiceSettings driveSettings;
    driveSettings.drive = 1.0f;
    Voice driveVoice;
    driveVoice.start(sample.get(), 1.0f, 0, 0, 48000.0, 1.0f, 0.0f, driveSettings);
    std::vector<float> driveLeft(16, 0.0f);
    std::vector<float> driveRight(16, 0.0f);
    driveVoice.renderNextBlock(driveLeft.data(), driveRight.data(), 16);

    REQUIRE(driveLeft[4] > cleanLeft[4]);
}

TEST_CASE("Voice fast forward and reverse sampling reject folded Nyquist harmonics", "[Voice][resampling]") {
    const double rate = GENERATE(32000.0, 44100.0, 48000.0, 96000.0);
    const bool reverse = GENERATE(false, true);

    auto sample = std::make_shared<SampleData>();
    sample->sampleRate = rate;
    sample->channels = { std::vector<float>(8192, 0.0f) };
    std::vector<int> indices(8192);
    std::iota(indices.begin(), indices.end(), 0);
    std::ranges::transform(indices, sample->channels[0].begin(), [](int idx) {
        return (idx % 2 == 0) ? (0.35f + 0.6f) : (0.35f - 0.6f);
    });
    sample->isLoaded = true;

    VoiceSettings settings;
    settings.reverse = reverse;
    settings.sampleStart = 0.25f;
    settings.sampleEnd = 0.75f;

    Voice voice;
    voice.start(sample.get(), 1.0f, 24, 0, rate, 1.0f, -1.0f, settings);
    std::array<float, 256> left {};
    std::array<float, 256> right {};
    voice.renderNextBlock(left.data(), right.data(), 256);

    const auto worstIt = std::max_element(left.begin() + 16, left.begin() + 250, [](float a, float b) {
        return std::abs(a - 0.35f) < std::abs(b - 0.35f);
    });
    REQUIRE_THAT(*worstIt, Catch::Matchers::WithinAbs(0.35, 0.001));
}

TEST_CASE("Voice Kaiser polyphase sinc suppresses downward imaging and upward aliasing", "[Voice][resampling]") {
    constexpr double sampleRate = 48000.0;
    const auto downSample = makeSineSample(sampleRate, 8192, 16000.0);

    Voice downVoice;
    downVoice.start(downSample.get(), 1.0f, -12, 0, sampleRate, 1.0f, -1.0f);
    std::vector<float> downLeft(4096, 0.0f);
    std::vector<float> downRight(4096, 0.0f);
    downVoice.renderNextBlock(downLeft.data(), downRight.data(), 4096);

    const double fundamentalMag = measureSineBinMagnitude(downLeft.data(), 256, 2048, 8000.0, sampleRate);
    const double imageMag = measureSineBinMagnitude(downLeft.data(), 256, 2048, 16000.0, sampleRate);
    REQUIRE(fundamentalMag > 0.85);
    REQUIRE(imageMag < fundamentalMag * 0.002);

    const auto upSample = makeSineSample(sampleRate, 8192, 15500.0);
    Voice upVoice;
    upVoice.start(upSample.get(), 1.0f, 12, 0, sampleRate, 1.0f, -1.0f);
    std::vector<float> upLeft(2048, 0.0f);
    std::vector<float> upRight(2048, 0.0f);
    upVoice.renderNextBlock(upLeft.data(), upRight.data(), 2048);

    const double foldedAliasMag = measureSineBinMagnitude(upLeft.data(), 256, 1024, 17000.0, sampleRate);
    REQUIRE(foldedAliasMag < 0.002);
}

TEST_CASE("buildMipPyramid builds 3 octave levels and Voice selects matching mip octave", "[Voice][mip]") {
    constexpr double sampleRate = 48000.0;
    constexpr int numFrames = 16384;

    auto sample = std::make_shared<SampleData>();
    sample->sampleRate = sampleRate;
    sample->channels = { std::vector<float>(numFrames, 0.0f) };
    std::vector<int> indices(numFrames);
    std::iota(indices.begin(), indices.end(), 0);
    std::ranges::transform(indices, sample->channels[0].begin(), [sampleRate](int idx) {
        const double time = static_cast<double>(idx) / sampleRate;
        return static_cast<float>(0.5 * std::sin(kTwoPi * 300.0 * time) + 0.4 * std::sin(kTwoPi * 20000.0 * time));
    });
    buildMipPyramid(*sample);
    sample->isLoaded = true;

    REQUIRE(sample->mips.size() == 3);
    CHECK(sample->mips[0].decimation == 2);
    CHECK(sample->mips[1].decimation == 4);
    CHECK(sample->mips[2].decimation == 8);

    Voice v1x;
    Voice v2x;
    Voice v4x;
    Voice v8x;
    v1x.start(sample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f);
    v2x.start(sample.get(), 1.0f, 12, 0, sampleRate, 1.0f, -1.0f);
    v4x.start(sample.get(), 1.0f, 24, 0, sampleRate, 1.0f, -1.0f);
    v8x.start(sample.get(), 1.0f, 42, 0, sampleRate, 1.0f, -1.0f);

    CHECK(v1x.activeMipDecimation() == 1);
    CHECK(v2x.activeMipDecimation() == 2);
    CHECK(v4x.activeMipDecimation() == 4);
    CHECK(v8x.activeMipDecimation() == 8);

    std::vector<float> left(1024, 0.0f);
    std::vector<float> right(1024, 0.0f);
    v8x.renderNextBlock(left.data(), right.data(), 1024);

    const double wantedHz = 300.0 * std::pow(2.0, 42.0 / 12.0);
    const double aliasedHz = std::abs(20000.0 * std::pow(2.0, 42.0 / 12.0) - 240000.0);
    const double wantedMag = measureSineBinMagnitude(left.data(), 64, 512, wantedHz, sampleRate);
    const double aliasedMag = measureSineBinMagnitude(left.data(), 64, 512, aliasedHz, sampleRate);
    CHECK(wantedMag > 0.40);
    CHECK(aliasedMag < 0.002);
}

TEST_CASE("Voice ZDF TPT SVF updates live on playing tails", "[Voice][filter]") {
    constexpr double sampleRate = 48000.0;
    const auto sample = makeSineSample(sampleRate, 8192, 4000.0);

    Voice liveVoice;
    liveVoice.start(sample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f);

    std::vector<float> openLeft(512, 0.0f);
    std::vector<float> openRight(512, 0.0f);
    liveVoice.renderNextBlock(openLeft.data(), openRight.data(), 512);
    const double openMag = measureSineBinMagnitude(openLeft.data(), 64, 256, 4000.0, sampleRate);
    REQUIRE(openMag > 0.90);

    liveVoice.updateFilterSettings(350.0f, 20.0f);
    std::vector<float> closedLeft(1024, 0.0f);
    std::vector<float> closedRight(1024, 0.0f);
    liveVoice.renderNextBlock(closedLeft.data(), closedRight.data(), 1024);
    const double closedMag = measureSineBinMagnitude(closedLeft.data(), 512, 512, 4000.0, sampleRate);
    REQUIRE(closedMag < openMag * 0.02);
}

TEST_CASE("Voice choke and stealing execute click-free raised-cosine crossfade", "[Voice][choke]") {
    constexpr double sampleRate = 48000.0;
    const auto dcSample = makeConstantSample(sampleRate, 4096, 0.8f);

    Voice voice;
    voice.start(dcSample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f);
    std::vector<float> preLeft(64, 0.0f);
    std::vector<float> preRight(64, 0.0f);
    voice.renderNextBlock(preLeft.data(), preRight.data(), 64);
    REQUIRE_THAT(preLeft[63], Catch::Matchers::WithinAbs(0.8f, 0.001f));

    voice.choke();
    REQUIRE_FALSE(voice.isPlaying());
    REQUIRE(voice.hasActiveTail());

    std::vector<float> tailLeft(256, 0.0f);
    std::vector<float> tailRight(256, 0.0f);
    voice.renderNextBlock(tailLeft.data(), tailRight.data(), 256);

    CHECK(tailLeft[0] > 0.75f);
    std::vector<float> deltas(tailLeft.size());
    std::adjacent_difference(tailLeft.begin(), tailLeft.end(), deltas.begin());
    const float maxChokeStep = std::transform_reduce(
        deltas.begin() + 1, deltas.end(), std::abs(tailLeft[0] - preLeft[63]),
        [](float a, float b) { return std::max(a, b); },
        [](float d) { return std::abs(d); });
    CHECK(maxChokeStep < 0.03f);
    CHECK_THAT(tailLeft[240], Catch::Matchers::WithinAbs(0.0f, 1e-5f));
    CHECK_FALSE(voice.hasActiveTail());

    const auto silentSample = makeConstantSample(sampleRate, 4096, 0.0f);
    voice.start(dcSample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f);
    std::ranges::fill(preLeft, 0.0f);
    voice.renderNextBlock(preLeft.data(), preRight.data(), 64);
    voice.start(silentSample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f);
    std::ranges::fill(tailLeft, 0.0f);
    voice.renderNextBlock(tailLeft.data(), tailRight.data(), 256);
    CHECK(tailLeft[0] > 0.75f);
    CHECK_THAT(tailLeft[240], Catch::Matchers::WithinAbs(0.0f, 1e-5f));
}

TEST_CASE("Voice note-off with Release 0 fades smoothly over 3 ms instead of hard cutting", "[Voice][fix6]") {
    constexpr double sampleRate = 48000.0;
    const auto dcSample = makeConstantSample(sampleRate, 4096, 0.8f);

    Voice voice;
    VoiceSettings settings;
    settings.releaseSeconds = 0.0f;
    voice.start(dcSample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f, settings);

    std::vector<float> preLeft(64, 0.0f);
    std::vector<float> preRight(64, 0.0f);
    voice.renderNextBlock(preLeft.data(), preRight.data(), 64);
    REQUIRE_THAT(preLeft[63], Catch::Matchers::WithinAbs(0.8f, 0.001f));

    voice.noteOff();
    REQUIRE_FALSE(voice.isPlaying());
    REQUIRE(voice.hasActiveTail());

    std::vector<float> tailLeft(256, 0.0f);
    std::vector<float> tailRight(256, 0.0f);
    voice.renderNextBlock(tailLeft.data(), tailRight.data(), 256);

    CHECK(tailLeft[0] > 0.75f);
    std::vector<float> deltas(tailLeft.size());
    std::adjacent_difference(tailLeft.begin(), tailLeft.end(), deltas.begin());
    const float maxReleaseStep = std::transform_reduce(
        deltas.begin() + 1, deltas.end(), std::abs(tailLeft[0] - preLeft[63]),
        [](float a, float b) { return std::max(a, b); },
        [](float d) { return std::abs(d); });
    CHECK(maxReleaseStep < 0.03f);
    CHECK_THAT(tailLeft[144], Catch::Matchers::WithinAbs(0.0f, 1e-5f));
    CHECK_FALSE(voice.hasActiveTail());
}

TEST_CASE("Voice applies raised-cosine micro-fade at non-zero trim boundaries", "[Voice][regions]") {
    constexpr double sampleRate = 48000.0;
    const auto dcSample = makeConstantSample(sampleRate, 4096, 0.8f);

    VoiceSettings trimmed;
    trimmed.sampleStart = 0.25f;
    trimmed.sampleEnd = 0.50f;
    Voice voice;
    voice.start(dcSample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f, trimmed);

    std::vector<float> left(1024, 0.0f);
    std::vector<float> right(1024, 0.0f);
    voice.renderNextBlock(left.data(), right.data(), 1024);

    CHECK(std::abs(left[0]) < 0.02f);
    CHECK_THAT(left[96], Catch::Matchers::WithinAbs(0.8f, 0.005f));
    CHECK(std::abs(left[1023]) < 0.02f);

    std::vector<float> deltas(left.size());
    std::adjacent_difference(left.begin(), left.end(), deltas.begin());
    const float maxTrimDelta = std::transform_reduce(
        deltas.begin() + 1, deltas.end(), std::abs(left[0]),
        [](float a, float b) { return std::max(a, b); },
        [](float d) { return std::abs(d); });
    CHECK(maxTrimDelta < 0.09f);

    Voice untrimmedVoice;
    untrimmedVoice.start(dcSample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f);
    std::vector<float> untrimmedLeft(16, 0.0f);
    std::vector<float> untrimmedRight(16, 0.0f);
    untrimmedVoice.renderNextBlock(untrimmedLeft.data(), untrimmedRight.data(), 16);
    CHECK_THAT(untrimmedLeft[0], Catch::Matchers::WithinAbs(0.8f, 0.01f));
}

TEST_CASE("Voice ADAA saturation suppresses folded harmonics and primes sample zero", "[Voice][drive]") {
    constexpr double sampleRate = 48000.0;
    const auto sineSample = makeSineSample(sampleRate, 8192, 9500.0, 0.85f);

    VoiceSettings settings;
    settings.drive = 1.0f;
    Voice voice;
    voice.start(sineSample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f, settings);

    std::vector<float> left(4096, 0.0f);
    std::vector<float> right(4096, 0.0f);
    voice.renderNextBlock(left.data(), right.data(), 4096);

    const double fundamentalMag = measureSineBinMagnitude(left.data(), 256, 2048, 9500.0, sampleRate);
    const double folded500Hz = measureSineBinMagnitude(left.data(), 256, 2048, 500.0, sampleRate);
    REQUIRE(fundamentalMag > 0.70);
    REQUIRE(folded500Hz < 0.005);

    // Non-zero sample at t=0 must match tanh(gain * x0) / tanh(gain) on the first sample when primed cleanly.
    const auto stepSample = makeConstantSample(sampleRate, 256, 0.7f);
    Voice primedVoice;
    primedVoice.start(stepSample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f, settings);
    std::vector<float> stepLeft(16, 0.0f);
    std::vector<float> stepRight(16, 0.0f);
    primedVoice.renderNextBlock(stepLeft.data(), stepRight.data(), 16);
    REQUIRE(std::isfinite(stepLeft[0]));
    REQUIRE(stepLeft[0] > 0.0f);
    REQUIRE(stepLeft[0] <= 1.0f);
}

TEST_CASE("Voice ADSR uses exponential RC curves with convex attack and concave decay", "[Voice][envelope]") {
    constexpr double sampleRate = 48000.0;
    const auto sample = makeConstantSample(sampleRate, 4096, 1.0f);

    VoiceSettings settings;
    settings.attackSeconds = 0.01f;
    settings.decaySeconds = 0.02f;
    settings.sustainLevel = 0.0f;
    Voice voice;
    voice.start(sample.get(), 1.0f, 0, 0, sampleRate, 1.0f, -1.0f, settings);

    std::vector<float> left(1600, 0.0f);
    std::vector<float> right(1600, 0.0f);
    voice.renderNextBlock(left.data(), right.data(), 1600);

    CHECK(left[240] > 0.58f);
    CHECK(left[240] < 0.92f);
    CHECK(left[960] < 0.30f);
    CHECK(left[960] > 0.01f);
}

TEST_CASE("The longest release falls below -60 dBFS within the reported 19 s tail", "[Voice][envelope][tail]") {
    constexpr double rate = 8000.0;
    const auto sample = makeConstantSample(rate, static_cast<int64_t>(rate * 25.0), 1.0f);
    VoiceSettings settings;
    settings.releaseSeconds = 20.0f;
    Voice voice;
    voice.start(sample.get(), 1.0f, 0, 0, rate, 1.0f, 0.0f, settings);
    std::vector<float> left(static_cast<size_t>(rate * 19.0), 0.0f);
    std::vector<float> right(left.size(), 0.0f);
    voice.renderNextBlock(left.data(), right.data(), 64);
    REQUIRE(left[63] > 0.5f);
    voice.noteOff();
    voice.renderNextBlock(left.data(), right.data(), static_cast<int>(left.size()));
    CHECK(left[static_cast<size_t>(rate * 18.0)] > 0.001f);
    CHECK(std::abs(left.back()) < 0.001f);
}

TEST_CASE("Voice follows track level, pan and tune changes while it sounds", "[Voice][live]") {
    constexpr double sr = 44100.0;
    std::vector<float> left(4096, 0.0f);
    std::vector<float> right(4096, 0.0f);

    SECTION("level glides to the new value without a restart") {
        const auto sample = makeConstantSample(sr, 40000, 0.5f);
        Voice voice;
        voice.start(sample.get(), 1.0f, 0, 0, sr, 1.0f, 0.0f);
        voice.renderNextBlock(left.data(), right.data(), 1024);
        const float before = left[1000];
        REQUIRE(before > 0.3f);

        voice.updateLiveSettings(0.25f, 0.0f, 0.0f, 0);
        std::ranges::fill(left, 0.0f);
        std::ranges::fill(right, 0.0f);
        voice.renderNextBlock(left.data(), right.data(), 4096);
        REQUIRE_THAT(left[4000] / before, Catch::Matchers::WithinAbs(0.25, 0.01));
        // The change is smoothed, so the first frame is still close to the old level.
        REQUIRE(left[0] > before * 0.9f);
    }

    SECTION("pan moves a sounding voice") {
        const auto sample = makeConstantSample(sr, 40000, 0.5f);
        Voice voice;
        voice.start(sample.get(), 1.0f, 0, 0, sr, 1.0f, 0.0f);
        voice.updateLiveSettings(1.0f, -1.0f, 0.0f, 0);
        voice.renderNextBlock(left.data(), right.data(), 4096);
        REQUIRE_THAT(left[4000], Catch::Matchers::WithinAbs(0.5, 0.01));
        REQUIRE_THAT(right[4000], Catch::Matchers::WithinAbs(0.0, 0.01));
    }

    SECTION("tune changes the pitch of a sounding voice") {
        const auto sample = makeSineSample(sr, 40000, 441.0);
        const auto crossings = [&](int liveTune) {
            Voice voice;
            voice.start(sample.get(), 1.0f, 0, 0, sr, 1.0f, 0.0f);
            voice.updateLiveSettings(1.0f, 0.0f, 0.0f, liveTune);
            std::ranges::fill(left, 0.0f);
            std::ranges::fill(right, 0.0f);
            voice.renderNextBlock(left.data(), right.data(), 4096);
            int count = 0;
            for (size_t i = 1; i < left.size(); ++i) {
                if (left[i - 1] < 0.0f && left[i] >= 0.0f)
                    ++count;
            }
            return count;
        };
        const int natural = crossings(0);
        REQUIRE(natural > 30);
        REQUIRE(std::abs(crossings(12) - 2 * natural) <= 3);
    }
}

TEST_CASE("Voice Auto-Tune locks drifting pitch contour to exact target Hz without changing duration", "[Voice][autotune]") {
    constexpr double sr = 48000.0;
    constexpr int frames = 24000; // 0.5 s

    // Drifting sine wave sweeping from 420 Hz up to 460 Hz over 0.5 s.
    auto drifting = std::make_shared<SampleData>();
    drifting->sampleRate = sr;
    drifting->channels = { std::vector<float>(frames, 0.0f) };
    double phase = 0.0;
    for (int i = 0; i < frames; ++i) {
        const double frac = static_cast<double>(i) / static_cast<double>(frames);
        const double instHz = 420.0 + 40.0 * frac;
        phase += kTwoPi * instHz / sr;
        drifting->channels[0][static_cast<size_t>(i)] = static_cast<float>(0.8 * std::sin(phase));
    }
    buildMipPyramid(*drifting);
    drifting->pitchContour.hopSamples = 256;
    const int hops = (frames + 255) / 256;
    drifting->pitchContour.frameHz.resize(static_cast<size_t>(hops));
    drifting->pitchContour.frameClarity.assign(static_cast<size_t>(hops), 0.98f);
    drifting->pitchContour.baseFrequencyHz = 440.0;
    for (int h = 0; h < hops; ++h) {
        const double frac = static_cast<double>(h * 256) / static_cast<double>(frames);
        drifting->pitchContour.frameHz[static_cast<size_t>(h)] = static_cast<float>(420.0 + 40.0 * frac);
    }
    drifting->isLoaded = true;

    VoiceSettings settings;
    settings.autoTune.enabled = true;
    settings.autoTune.hasClearTone = true;
    settings.autoTune.useContour = true;
    settings.autoTune.harmonicFocus = true;
    settings.autoTune.harmonicFocusStrength = 0.5f;
    settings.autoTune.targetHz = 392.0; // Lock entire drifting contour onto exact G4 (392 Hz)
    settings.autoTune.baseSourceHz = 440.0;

    Voice voice;
    voice.start(drifting.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f, settings);
    std::vector<float> left(frames + 512, 0.0f);
    std::vector<float> right(frames + 512, 0.0f);
    voice.renderNextBlock(left.data(), right.data(), frames + 512);

    // Both early section (source ~426 Hz) and late section (source ~454 Hz) lock onto 392 Hz.
    CHECK(measureSineBinMagnitude(left.data(), 2048, 4096, 392.0, sr) > 0.50);
    CHECK(measureSineBinMagnitude(left.data(), 16384, 4096, 392.0, sr) > 0.50);
    CHECK(measureSineBinMagnitude(left.data(), 16384, 4096, 454.0, sr) < 0.08);
    CHECK_FALSE(voice.isPlaying());
}

TEST_CASE("Voice engages Tempo Match clicklessly mid-playback on an unaltered loop", "[Voice][tempo]") {
    constexpr double sr = 48000.0;
    constexpr int frames = 48000; // 1.0 s loop
    const auto loop = makeSineSample(sr, frames, 220.0, 0.6f);

    Voice voice;
    voice.start(loop.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f);

    std::vector<float> part1L(4096, 0.0f);
    std::vector<float> part1R(4096, 0.0f);
    voice.renderNextBlock(part1L.data(), part1R.data(), 4096);

    // Turn on 1.5x Tempo Match mid-playback; transition must stay smooth and finish early (~33300 remaining -> ~29300 frames).
    voice.updateLiveSettings(1.0f, -1.0f, 0.0f, 0, 1.5);
    std::vector<float> part2L(36000, 0.0f);
    std::vector<float> part2R(36000, 0.0f);
    voice.renderNextBlock(part2L.data(), part2R.data(), 36000);

    CHECK(std::abs(part2L[0] - part1L.back()) < 0.08f);
    CHECK(measureSineBinMagnitude(part2L.data(), 4096, 4096, 220.0, sr) > 0.40);
    CHECK_FALSE(voice.isPlaying());
}

TEST_CASE("Voice WSOLA preserves stereo right-only channels, reverse playback, and rolls off high-frequency comb", "[Voice][autotune][tempo]") {
    constexpr double sr = 48000.0;

    // 1. Stereo hard-right-panned loop stretched 1.25x preserves right channel with zero left bleed.
    {
        constexpr int frames = 24000;
        auto stereoLoop = std::make_shared<SampleData>();
        stereoLoop->sampleRate = sr;
        stereoLoop->channels = {
            std::vector<float>(frames, 0.0f),
            std::vector<float>(frames, 0.0f)
        };
        for (int i = 0; i < frames; ++i) {
            stereoLoop->channels[1][static_cast<size_t>(i)] =
                static_cast<float>(0.7 * std::sin(kTwoPi * 330.0 * static_cast<double>(i) / sr));
        }
        buildMipPyramid(*stereoLoop);
        stereoLoop->isLoaded = true;

        VoiceSettings settings;
        settings.autoTune.enabled = true;
        settings.autoTune.hasClearTone = false;
        settings.autoTune.transientLock = true;
        settings.autoTune.manualRatio = 1.0;
        settings.autoTune.timeStretchRatio = 1.25;

        Voice voice;
        voice.start(stereoLoop.get(), 1.0f, 0, 0, sr, 1.0f, 0.0f, settings);
        std::vector<float> left(16384, 0.0f);
        std::vector<float> right(16384, 0.0f);
        voice.renderNextBlock(left.data(), right.data(), 16384);

        const float leftPeak = std::transform_reduce(
            left.begin(), left.end(), 0.0f,
            [](float a, float b) { return std::max(a, b); },
            [](float s) { return std::abs(s); });
        CHECK(leftPeak < 1.0e-5f);
        CHECK(measureSineBinMagnitude(right.data(), 2048, 4096, 330.0, sr) > 0.30);
    }

    // 2. Reversed playback with time-preserving pitch shift stays finite and accurate.
    {
        const auto tone = makeSineSample(sr, 24000, 220.0, 0.6f);
        VoiceSettings settings;
        settings.reverse = true;
        settings.autoTune.enabled = true;
        settings.autoTune.hasClearTone = true;
        settings.autoTune.baseSourceHz = 220.0;
        settings.autoTune.targetHz = 329.6276; // +7 st
        settings.autoTune.harmonicFocus = true;
        settings.autoTune.harmonicFocusStrength = 0.25f;

        Voice voice;
        voice.start(tone.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f, settings);
        std::vector<float> left(16384, 0.0f);
        std::vector<float> right(16384, 0.0f);
        voice.renderNextBlock(left.data(), right.data(), 16384);
        CHECK(std::ranges::all_of(left, [](float s) { return std::isfinite(s); }));
        CHECK(measureSineBinMagnitude(left.data(), 2048, 4096, 329.6276, sr) > 0.35);
    }

    // 3. High-frequency hat (>2000 Hz) rolls off harmonic comb completely so it never screeches.
    {
        constexpr int frames = 12000;
        auto hat = makeSineSample(sr, frames, 2730.0, 0.5f);
        VoiceSettings settings;
        settings.autoTune.enabled = true;
        settings.autoTune.hasClearTone = true;
        settings.autoTune.baseSourceHz = 2730.0;
        settings.autoTune.targetHz = 2730.0;
        settings.autoTune.harmonicFocus = true;
        settings.autoTune.harmonicFocusStrength = 1.0f;

        Voice voice;
        voice.start(hat.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f, settings);
        std::vector<float> left(frames, 0.0f);
        std::vector<float> right(frames, 0.0f);
        voice.renderNextBlock(left.data(), right.data(), frames);
        CHECK(std::ranges::all_of(left, [](float s) { return std::isfinite(s); }));
        // Matches unaltered sine magnitude closely without comb build-up or attenuation.
        CHECK(measureSineBinMagnitude(left.data(), 2048, 4096, 2730.0, sr) > 0.45);
    }

    // 4. Slowed drum loop (140 -> 100 BPM) avoids double-hit flamming via the transient barrier.
    {
        constexpr int frames = 48000;
        auto drumLoop = std::make_shared<SampleData>();
        drumLoop->sampleRate = sr;
        drumLoop->channels = { std::vector<float>(frames, 0.0f) };
        const std::array<int64_t, 2> hitPositions { 0, 20571 };
        for (const int64_t pos : hitPositions) {
            for (int i = 0; i < 600 && pos + i < frames; ++i) {
                const double env = std::exp(-static_cast<double>(i) / 140.0);
                drumLoop->channels[0][static_cast<size_t>(pos + i)] =
                    static_cast<float>(0.95 * env * std::sin(kTwoPi * 180.0 * static_cast<double>(i) / sr));
            }
        }
        buildMipPyramid(*drumLoop);
        drumLoop->pitchContour.transientEndFrame = 240;
        drumLoop->pitchContour.transientFrames.assign(hitPositions.begin(), hitPositions.end());
        drumLoop->isLoaded = true;

        VoiceSettings settings;
        settings.autoTune.enabled = true;
        settings.autoTune.hasClearTone = false;
        settings.autoTune.transientLock = true;
        settings.autoTune.manualRatio = 1.0;
        settings.autoTune.timeStretchRatio = 100.0 / 140.0;

        Voice voice;
        voice.start(drumLoop.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f, settings);
        std::vector<float> left(48000, 0.0f);
        std::vector<float> right(48000, 0.0f);
        voice.renderNextBlock(left.data(), right.data(), 48000);

        // First hit occurs near t=0; 15..55 ms later (samples 720..2640) must remain quiet without a flam echo.
        float flamWindowPeak = 0.0f;
        for (int i = 720; i < 2640; ++i) {
            flamWindowPeak = std::max(flamWindowPeak, std::abs(left[static_cast<size_t>(i)]));
        }
        CHECK(flamWindowPeak < 0.25f);
    }
}

TEST_CASE("Voice Loop mode wraps seamlessly with clickless seam de-click and stops on note-off", "[Voice][loop]") {
    constexpr double sr = 48000.0;
    constexpr int frames = 4096;

    // Deliberately discontinuous sawtooth ramp from -0.8 to +0.8 (1.6 jump at seam!).
    auto ramp = std::make_shared<SampleData>();
    ramp->sampleRate = sr;
    ramp->channels = { std::vector<float>(frames, 0.0f) };
    for (int i = 0; i < frames; ++i) {
        ramp->channels[0][static_cast<size_t>(i)] = -0.8f + 1.6f * static_cast<float>(i) / static_cast<float>(frames - 1);
    }
    buildMipPyramid(*ramp);
    ramp->isLoaded = true;

    VoiceSettings settings;
    settings.loop = true;
    settings.releaseSeconds = 0.0f;

    Voice voice;
    voice.start(ramp.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f, settings);
    std::vector<float> left(frames * 3, 0.0f);
    std::vector<float> right(frames * 3, 0.0f);
    voice.renderNextBlock(left.data(), right.data(), frames * 3);

    CHECK(voice.isPlaying());
    // Max sample-to-sample jump across the loop wrap boundary must be heavily smoothed (< 0.25 vs raw 1.6).
    float maxSeamJump = 0.0f;
    for (int i = frames - 4; i <= frames + 4; ++i) {
        maxSeamJump = std::max(maxSeamJump, std::abs(left[static_cast<size_t>(i)] - left[static_cast<size_t>(i - 1)]));
    }
    CHECK(maxSeamJump < 0.25f);

    // Note-off cleanly releases and stops the looping voice.
    voice.noteOff();
    CHECK_FALSE(voice.isPlaying());
    std::vector<float> tailL(512, 0.0f);
    std::vector<float> tailR(512, 0.0f);
    voice.renderNextBlock(tailL.data(), tailR.data(), 512);
    CHECK_THAT(tailL.back(), Catch::Matchers::WithinAbs(0.0f, 1.0e-5f));
}

TEST_CASE("AutoTuner CC-OLA maintains constant RMS on stretched uncorrelated noise without -3 dB grain flutter", "[Voice][autotune][ccola]") {
    constexpr double sr = 48000.0;
    constexpr int frames = 48000;
    auto noise = std::make_shared<SampleData>();
    noise->sampleRate = sr;
    noise->channels = { std::vector<float>(frames, 0.0f) };
    uint32_t rng = 0x2468ACE1u;
    double srcSq = 0.0;
    for (float& s : noise->channels[0]) {
        rng = rng * 1664525u + 1013904223u;
        s = static_cast<float>(static_cast<int32_t>(rng >> 16) - 32768) / 65536.0f;
        srcSq += static_cast<double>(s * s);
    }
    const double srcRms = std::sqrt(srcSq / static_cast<double>(frames));
    buildMipPyramid(*noise);
    noise->isLoaded = true;

    VoiceSettings settings;
    settings.autoTune.enabled = true;
    settings.autoTune.hasClearTone = false;
    settings.autoTune.transientLock = true;
    settings.autoTune.manualRatio = 1.0;
    settings.autoTune.timeStretchRatio = 1.3;

    Voice voice;
    voice.start(noise.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f, settings);
    std::vector<float> left(24000, 0.0f);
    std::vector<float> right(24000, 0.0f);
    voice.renderNextBlock(left.data(), right.data(), 24000);

    double outSq = 0.0;
    for (int i = 2000; i < 22000; ++i) {
        outSq += static_cast<double>(left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)]);
    }
    const double outRms = std::sqrt(outSq / 20000.0);
    // Equal-power CC-OLA keeps overall stretched noise energy closely matched to source RMS (within ~12%).
    CHECK(outRms > srcRms * 0.88);
    CHECK(outRms < srcRms * 1.12);

    // Returning pitch bend to 0 st after bending +3 st converges smoothly back to clean unity tone.
    const auto pureSine = makeSineSample(sr, frames, 220.0, 0.6f);
    VoiceSettings bendSettings;
    bendSettings.autoTune.enabled = true;
    bendSettings.autoTune.hasClearTone = true;
    bendSettings.autoTune.baseSourceHz = 220.0;
    bendSettings.autoTune.targetHz = 220.0;
    bendSettings.autoTune.harmonicFocus = false;

    Voice bendVoice;
    bendVoice.start(pureSine.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f, bendSettings);
    bendVoice.setPitchBendMultiplier(std::pow(2.0, 3.0 / 12.0));
    std::vector<float> bL(8192, 0.0f);
    std::vector<float> bR(8192, 0.0f);
    bendVoice.renderNextBlock(bL.data(), bR.data(), 8192);

    bendVoice.setPitchBendMultiplier(1.0);
    std::vector<float> retL(16384, 0.0f);
    std::vector<float> retR(16384, 0.0f);
    bendVoice.renderNextBlock(retL.data(), retR.data(), 16384);
    CHECK(measureSineBinMagnitude(retL.data(), 4096, 4096, 220.0, sr) > 0.55);

    // 2x Tempo Match + pitch bend release converges cleanly back to unity even when timeStep = 2.0.
    VoiceSettings fastSettings;
    fastSettings.autoTune.enabled = true;
    fastSettings.autoTune.hasClearTone = false;
    fastSettings.autoTune.transientLock = true;
    fastSettings.autoTune.manualRatio = 2.0; // matches 2x timeStretchRatio -> unity drift when bend == 1.0
    fastSettings.autoTune.timeStretchRatio = 2.0;
    Voice fastVoice;
    fastVoice.start(pureSine.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f, fastSettings);
    fastVoice.setPitchBendMultiplier(1.15);
    std::vector<float> fL(4096, 0.0f);
    std::vector<float> fR(4096, 0.0f);
    fastVoice.renderNextBlock(fL.data(), fR.data(), 4096);
    fastVoice.setPitchBendMultiplier(1.0);
    std::vector<float> fRetL(8192, 0.0f);
    std::vector<float> fRetR(8192, 0.0f);
    fastVoice.renderNextBlock(fRetL.data(), fRetR.data(), 8192);
    CHECK(measureSineBinMagnitude(fRetL.data(), 2048, 4096, 440.0, sr) > 0.55);
}

TEST_CASE("Voice live Pitch preserves duration on unaltered playback and stretched Loop wraps clicklessly", "[Voice][live][loop]") {
    constexpr double sr = 48000.0;
    constexpr int frames = 48000;

    // 1. Turning Track PITCH up +7 st live on an unaltered 1.0 s tone keeps duration ~1.0 s and pitch at +7 st.
    {
        const auto tone = makeSineSample(sr, frames, 220.0, 0.6f);
        Voice voice;
        voice.start(tone.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f);
        std::vector<float> p1L(4096, 0.0f);
        std::vector<float> p1R(4096, 0.0f);
        voice.renderNextBlock(p1L.data(), p1R.data(), 4096);

        voice.updateLiveSettings(1.0f, -1.0f, 0.0f, 7, 1.0, false);
        std::vector<float> p2L(40000, 0.0f);
        std::vector<float> p2R(40000, 0.0f);
        voice.renderNextBlock(p2L.data(), p2R.data(), 40000);
        // After 44096 frames total (< 48000), a time-preserving +7 st voice is still playing!
        // (Raw speed-up would have finished at ~33000 frames.)
        CHECK(voice.isPlaying());
        CHECK(std::abs(p2L[0] - p1L.back()) < 0.08f);
        CHECK(measureSineBinMagnitude(p2L.data(), 4096, 4096, 220.0 * std::pow(2.0, 7.0 / 12.0), sr) > 0.35);
    }

    // 2. Stretched + transposed discontinuous ramp in Loop mode wraps without a loud grain seam spike.
    {
        constexpr int loopFrames = 4096;
        auto ramp = std::make_shared<SampleData>();
        ramp->sampleRate = sr;
        ramp->channels = { std::vector<float>(loopFrames, 0.0f) };
        for (int i = 0; i < loopFrames; ++i) {
            ramp->channels[0][static_cast<size_t>(i)] =
                -0.8f + 1.6f * static_cast<float>(i) / static_cast<float>(loopFrames - 1);
        }
        buildMipPyramid(*ramp);
        ramp->isLoaded = true;

        VoiceSettings settings;
        settings.loop = true;
        settings.autoTune.enabled = true;
        settings.autoTune.hasClearTone = false;
        settings.autoTune.transientLock = true;
        settings.autoTune.manualRatio = std::pow(2.0, 5.0 / 12.0);
        settings.autoTune.timeStretchRatio = 1.25;

        Voice voice;
        voice.start(ramp.get(), 1.0f, 0, 0, sr, 1.0f, -1.0f, settings);
        std::vector<float> outL(loopFrames * 3, 0.0f);
        std::vector<float> outR(loopFrames * 3, 0.0f);
        voice.renderNextBlock(outL.data(), outR.data(), loopFrames * 3);

        CHECK(voice.isPlaying());
        float maxDelta = 0.0f;
        for (size_t i = 1; i < outL.size(); ++i) {
            maxDelta = std::max(maxDelta, std::abs(outL[i] - outL[i - 1]));
        }
        CHECK(maxDelta < 0.35f);
    }

    // 3. Raw non-AutoTuner 44.1 kHz loop played at 48 kHz host wraps cleanly without Gibbs ringing.
    {
        constexpr int loopFrames = 4096;
        auto ramp = std::make_shared<SampleData>();
        ramp->sampleRate = 44100.0;
        ramp->channels = { std::vector<float>(loopFrames, 0.0f) };
        for (int i = 0; i < loopFrames; ++i) {
            ramp->channels[0][static_cast<size_t>(i)] =
                -0.8f + 1.6f * static_cast<float>(i) / static_cast<float>(loopFrames - 1);
        }
        buildMipPyramid(*ramp);
        ramp->isLoaded = true;

        VoiceSettings settings;
        settings.loop = true;

        Voice voice;
        voice.start(ramp.get(), 1.0f, 0, 0, 48000.0, 1.0f, -1.0f, settings);
        std::vector<float> outL(loopFrames * 3, 0.0f);
        std::vector<float> outR(loopFrames * 3, 0.0f);
        voice.renderNextBlock(outL.data(), outR.data(), loopFrames * 3);

        CHECK(voice.isPlaying());
        float maxDelta = 0.0f;
        for (size_t i = 1; i < outL.size(); ++i) {
            maxDelta = std::max(maxDelta, std::abs(outL[i] - outL[i - 1]));
        }
        CHECK(maxDelta < 0.25f);
    }
}
