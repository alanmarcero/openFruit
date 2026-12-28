#include "Engine.h"
#include "Resampler.h"
#include "Sample.h"
#include "Types.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <numeric>
#include <ranges>
#include <thread>
#include <vector>

using namespace openfruit::engine;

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

std::vector<float> renderSingleBlock(Engine& engine, int numSamples, double bpm, double ppq, bool hostPlaying) {
    std::vector<float> left(static_cast<size_t>(numSamples), 0.0f);
    std::vector<float> right(static_cast<size_t>(numSamples), 0.0f);
    engine.process(left.data(), right.data(), numSamples, { bpm, ppq, hostPlaying });
    return left;
}

// Tracks start in MIDI Input mode; sequencer tests opt into Auto/Sequence.
void useMidiInput(Engine& engine, int track = 0) {
    auto cfg = engine.trackSettings(track);
    cfg.mode = TrackMode::MidiInput;
    engine.setTrackSettings(track, cfg);
}

void useSequence(Engine& engine, int track = 0) {
    auto cfg = engine.trackSettings(track);
    cfg.mode = TrackMode::Sequence;
    engine.setTrackSettings(track, cfg);
}

} // namespace

TEST_CASE("Engine default 4 tracks, MIDI Input mode, track count snapping, and MIDI channel routing", "[Engine]") {
    Engine engine;
    engine.prepare(44100.0, 512);

    REQUIRE(engine.trackCount() == 4);
    REQUIRE(engine.trackSettings(0).mode == TrackMode::MidiInput);
    REQUIRE(engine.trackSettings(3).mode == TrackMode::MidiInput);
    REQUIRE(engine.trackSettings(15).mode == TrackMode::MidiInput);
    engine.setTrackCount(8);
    REQUIRE(engine.trackCount() == 8);
    engine.setTrackCount(4);
    REQUIRE(engine.trackCount() == 4);
    engine.setTrackCount(12);
    REQUIRE(engine.trackCount() == 12);
    engine.setTrackCount(16);
    REQUIRE(engine.trackCount() == 16);
    engine.setTrackCount(5);
    REQUIRE(engine.trackCount() == 4);
    engine.setTrackCount(10);
    REQUIRE(engine.trackCount() == 8);
    engine.setTrackCount(20);
    REQUIRE(engine.trackCount() == 16);

    REQUIRE(engine.trackSettings(0).midiChannel == 1);
    REQUIRE(engine.trackSettings(7).midiChannel == 8);
    REQUIRE(engine.trackSettings(15).midiChannel == 16);

    auto settings = engine.trackSettings(0);
    settings.midiChannel = 10;
    engine.setTrackSettings(0, settings);
    REQUIRE(engine.trackSettings(0).midiChannel == 10);
}

TEST_CASE("Engine pages, step editing, and setStep sanitization", "[Engine]") {
    Engine engine;
    engine.prepare(44100.0, 512);

    REQUIRE(engine.activePage() == Page::A);
    engine.setActivePage(Page::B);
    REQUIRE(engine.activePage() == Page::B);

    StepData dirty;
    dirty.active = true;
    dirty.velocity = std::numeric_limits<float>::quiet_NaN();
    dirty.semitoneOffset = 99;
    dirty.probability = -2.0f;
    dirty.ratchets = 20;
    dirty.timingOffset = -1.5f;
    dirty.sampleStart = 1.5f;
    dirty.sampleEnd = 0.2f;
    dirty.chokeGroup = 9;
    engine.setStep(0, Page::B, 4, dirty);

    const StepData stored = engine.step(0, Page::B, 4);
    REQUIRE(stored.active);
    REQUIRE_THAT(stored.velocity, Catch::Matchers::WithinAbs(0.85f, 1e-5f));
    REQUIRE(stored.semitoneOffset == 24);
    REQUIRE_THAT(stored.probability, Catch::Matchers::WithinAbs(0.0f, 1e-5f));
    REQUIRE(stored.ratchets == 8);
    REQUIRE_THAT(stored.timingOffset, Catch::Matchers::WithinAbs(-0.5f, 1e-5f));
    REQUIRE_THAT(stored.sampleStart, Catch::Matchers::WithinAbs(0.999f, 1e-5f));
    REQUIRE_THAT(stored.sampleEnd, Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    REQUIRE(stored.chokeGroup == 4);
    REQUIRE_FALSE(engine.step(0, Page::A, 4).active);
}

TEST_CASE("Engine schedules ratchet offsets at 0, 1500, 3000, 4500 at 120 BPM 48 kHz", "[Engine][sequencer]") {
    Engine engine;
    engine.prepare(48000.0, 8192);
    useSequence(engine);
    engine.setSample(0, makeConstantSample(48000.0, 1, 1.0f));

    StepData step;
    step.active = true;
    step.probability = 1.0f;
    step.ratchets = 4;
    engine.setStep(0, Page::A, 0, step);
    engine.setPlaying(true);

    const auto left = renderSingleBlock(engine, 6000, 120.0, 0.0, true);
    REQUIRE(left[0] > 0.5f);
    REQUIRE(left[1500] > 0.5f);
    REQUIRE(left[3000] > 0.5f);
    REQUIRE(left[4500] > 0.5f);
    REQUIRE(left[750] == 0.0f);
}

TEST_CASE("Engine applies deterministic step probability and timing offset", "[Engine][sequencer]") {
    const auto renderStep = [](float probability, float offset) {
        Engine engine;
        engine.prepare(48000.0, 8192);
        useSequence(engine);
        engine.setSample(0, makeConstantSample(48000.0, 1, 1.0f));
        StepData step;
        step.active = true;
        step.probability = probability;
        step.timingOffset = offset;
        engine.setStep(0, Page::A, 0, step);
        engine.setPlaying(true);
        return renderSingleBlock(engine, 6000, 120.0, 0.0, true);
    };

    const auto rejected = renderStep(0.0f, 0.0f);
    const auto shifted = renderStep(1.0f, 0.25f);
    REQUIRE(std::ranges::all_of(rejected, [](float sample) { return sample == 0.0f; }));
    REQUIRE(shifted[0] == 0.0f);
    REQUIRE(shifted[1500] > 0.5f);
}

TEST_CASE("Engine host swing delays odd steps from 6000 to 9000", "[Engine][sequencer]") {
    Engine engine;
    engine.prepare(48000.0, 12000);
    useSequence(engine);
    engine.setSample(0, makeConstantSample(48000.0, 1, 1.0f));

    StepData step;
    step.active = true;
    engine.setStep(0, Page::A, 1, step);
    engine.setGroove({ 0.5f, 0.0f, 4, 0.0f });
    engine.setPlaying(true);

    const auto left = renderSingleBlock(engine, 12000, 120.0, 0.0, true);
    REQUIRE(left[6000] == 0.0f);
    REQUIRE(left[8999] == 0.0f);
    REQUIRE(left[9000] > 0.5f);
}

TEST_CASE("Engine applies per-track nudge and odd-step groove offsets", "[Engine][sequencer][groove]") {
    const auto renderImpulse = [](int stepIndex, float nudge, float groove) {
        Engine engine;
        engine.prepare(48000.0, 12000);
        engine.setSample(0, makeConstantSample(48000.0, 1, 1.0f));
        StepData step;
        step.active = true;
        step.velocity = 1.0f;
        engine.setStep(0, Page::A, stepIndex, step);
        auto cfg = engine.trackSettings(0);
        cfg.mode = TrackMode::Sequence;
        cfg.nudge = nudge;
        cfg.groove = groove;
        engine.setTrackSettings(0, cfg);
        engine.setPlaying(true);
        return renderSingleBlock(engine, 12000, 120.0, 0.0, true);
    };

    const auto nudged = renderImpulse(0, 0.25f, 0.0f);
    REQUIRE(nudged[0] == 0.0f);
    REQUIRE(nudged[1499] == 0.0f);
    REQUIRE(nudged[1500] > 0.5f);

    const auto grooved = renderImpulse(1, 0.0f, 0.25f);
    REQUIRE(grooved[6000] == 0.0f);
    REQUIRE(grooved[7499] == 0.0f);
    REQUIRE(grooved[7500] > 0.5f);
}

TEST_CASE("Engine periodic accents raise only matching step velocities", "[Engine][sequencer][accent]") {
    const auto renderAccent = [](bool accented) {
        Engine engine;
        engine.prepare(48000.0, 8192);
        useSequence(engine);
        engine.setSample(0, makeConstantSample(48000.0, 1, 1.0f));
        StepData step;
        step.active = true;
        step.velocity = 0.3f;
        engine.setStep(0, Page::A, 0, step);
        engine.setStep(0, Page::A, 1, step);
        engine.setGroove({ 0.0f, accented ? 1.0f : 0.0f, 4, 0.0f });
        engine.setPlaying(true);
        return renderSingleBlock(engine, 8192, 120.0, 0.0, true);
    };

    const auto plain = renderAccent(false);
    const auto accented = renderAccent(true);
    CHECK(plain[0] > 0.0f);
    CHECK(accented[0] > plain[0] * 1.5f);
    CHECK_THAT(accented[6000], Catch::Matchers::WithinAbs(plain[6000], 0.001f));
}

TEST_CASE("Engine accents add up to 6 dB at any step velocity", "[Engine][sequencer][accent]") {
    // A 0.25 impulse stays below the master clipper, so the first sample shows the voice gain.
    const auto firstSample = [](float velocity, float accent) {
        Engine engine;
        engine.prepare(48000.0, 8192);
        useSequence(engine);
        engine.setSample(0, makeConstantSample(48000.0, 1, 0.25f));
        StepData step;
        step.active = true;
        step.velocity = velocity;
        engine.setStep(0, Page::A, 0, step);
        engine.setGroove({ 0.0f, accent, 4, 0.0f });
        engine.setPlaying(true);
        return renderSingleBlock(engine, 8192, 120.0, 0.0, true)[0];
    };

    for (const float velocity : { 0.85f, 1.0f }) {
        CAPTURE(velocity);
        const float plain = firstSample(velocity, 0.0f);
        REQUIRE(plain > 0.0f);
        CHECK_THAT(firstSample(velocity, 0.5f) / plain, Catch::Matchers::WithinAbs(1.5f, 0.001f));
        CHECK_THAT(firstSample(velocity, 1.0f) / plain, Catch::Matchers::WithinAbs(2.0f, 0.001f));
    }
}

TEST_CASE("Engine choke group stops an earlier voice on another track", "[Engine][sequencer]") {
    Engine engine;
    engine.prepare(48000.0, 8192);
    useSequence(engine, 0);
    useSequence(engine, 1);
    engine.setSample(0, makeConstantSample(48000.0, 24000, 0.6f));
    engine.setSample(1, makeConstantSample(48000.0, 1, 0.0f));

    StepData first;
    first.active = true;
    first.chokeGroup = 1;
    StepData second = first;
    engine.setStep(0, Page::A, 0, first);
    engine.setStep(1, Page::A, 1, second);
    engine.setPlaying(true);

    // Step 1 starts at sample 6000; 3 ms choke tail ends at 6144; by sample 6200 track 0 must be silent.
    const auto left = renderSingleBlock(engine, 6500, 120.0, 0.0, true);
    REQUIRE(left[5999] > 0.35f);
    REQUIRE_THAT(left[6200], Catch::Matchers::WithinAbs(0.0f, 1e-5f));
}

TEST_CASE("Engine chains song sections and routes section fills to page D", "[Engine][song]") {
    const SongSections sections {
        SongSection { Page::A, 1, false },
        SongSection { Page::B, 2, true },
        SongSection { Page::C, 1, false },
        SongSection { Page::D, 1, false }
    };

    REQUIRE(songPositionAt(sections, 0.0).page == Page::A);
    REQUIRE(songPositionAt(sections, 3.9).page == Page::A);
    REQUIRE(songPositionAt(sections, 4.0).page == Page::B);
    REQUIRE(songPositionAt(sections, 7.9).page == Page::B);
    REQUIRE(songPositionAt(sections, 11.9).page == Page::D);
    REQUIRE(songPositionAt(sections, 11.9).section == 1);
    REQUIRE(songPositionAt(sections, 11.9).bar == 1);
    REQUIRE(songPositionAt(sections, 20.0).page == Page::A);

    Engine engine;
    engine.prepare(48000.0, 512);
    useSequence(engine);
    engine.setSample(0, makeConstantSample(48000.0, 64, 0.7f));
    engine.setSongMode(true);
    engine.setSongSection(0, sections[0]);
    engine.setSongSection(1, sections[1]);
    engine.setSongSection(2, sections[2]);
    engine.setSongSection(3, sections[3]);

    StepData stepD;
    stepD.active = true;
    engine.setStep(0, Page::D, 0, stepD);
    engine.setPlaying(true);

    // At ppq 8.0 (second bar of section 1 with fill=true), sequencer must trigger page D's step 0.
    const auto fillBar = renderSingleBlock(engine, 512, 120.0, 8.0, true);
    REQUIRE(fillBar[0] > 0.3f);
    REQUIRE(engine.playingSongPosition().section == 1);
    REQUIRE(engine.playingSongPosition().bar == 1);
    REQUIRE(engine.playingSongPosition().page == Page::D);
}

TEST_CASE("Engine live audition sample overrides track sample and commits cleanly", "[Engine]") {
    Engine engine;
    engine.prepare(44100.0, 512);

    const auto mainSample = makeConstantSample(44100.0, 1000, 0.2f);
    const auto auditionSample = makeConstantSample(44100.0, 1000, 0.8f);

    engine.setSample(0, mainSample);
    REQUIRE(engine.sample(0) == mainSample);
    REQUIRE(engine.auditionSample(0) == nullptr);

    engine.setAuditionSample(0, auditionSample);
    REQUIRE(engine.auditionSample(0) == auditionSample);

    engine.triggerTrack(0, 1.0f, 0);
    const auto auditionOut = renderSingleBlock(engine, 128, 120.0, 0.0, false);
    REQUIRE(auditionOut[0] > 0.45f);

    engine.commitAuditionSample(0);
    REQUIRE(engine.sample(0) == auditionSample);
    REQUIRE(engine.auditionSample(0) == nullptr);
}

TEST_CASE("Engine applies output dB, smooths volume/gain ramps, and stays transparent below -1 dBFS", "[Engine][master][fix12]") {
    const auto renderRms = [](float outputDb) {
        Engine engine;
        engine.prepare(44100.0, 256);
        engine.setOutputDb(outputDb);

        std::vector<float> left(256, 0.0f);
        std::vector<float> right(256, 0.0f);
        for (int block = 0; block < 20; ++block) {
            engine.process(left.data(), right.data(), 256, { 120.0, 0.0, false });
        }

        engine.setSample(0, makeConstantSample(44100.0, 4096, 0.5f));
        useMidiInput(engine);
        engine.noteOn(1, 48, 1.0f);

        std::ranges::fill(left, 0.0f);
        std::ranges::fill(right, 0.0f);
        engine.process(left.data(), right.data(), 256, { 120.0, 0.0, false });
        const float sumSquares = std::accumulate(left.begin(), left.end(), 0.0f,
            [](float sum, float value) { return sum + value * value; });
        return std::sqrt(sumSquares / static_cast<float>(left.size()));
    };

    REQUIRE_THAT(renderRms(-6.0f) / renderRms(0.0f), Catch::Matchers::WithinAbs(0.501187, 0.005));

    // Signals well below -1 dBFS pass through the master limiter and soft clipper completely unaltered.
    Engine cleanEngine;
    cleanEngine.prepare(48000.0, 256);
    std::vector<float> cleanL(256, 0.4f);
    std::vector<float> cleanR(256, 0.4f);
    cleanEngine.process(cleanL.data(), cleanR.data(), 256, { 120.0, 0.0, false });
    REQUIRE_THAT(cleanL[128], Catch::Matchers::WithinAbs(0.4f, 1e-6f));

    // Output dB jumps ramp smoothly over 10 ms without a discontinuity.
    cleanEngine.setOutputDb(12.0f);
    std::vector<float> rampL(256, 0.1f);
    std::vector<float> rampR(256, 0.1f);
    cleanEngine.process(rampL.data(), rampR.data(), 256, { 120.0, 0.0, false });
    REQUIRE(std::abs(rampL.front() - 0.1f) < 0.01f);

    // Master volume jumps ramp smoothly per sample without a step.
    Engine volEngine;
    volEngine.prepare(48000.0, 256);
    std::vector<float> volL(256, 0.25f);
    std::vector<float> volR(256, 0.25f);
    volEngine.process(volL.data(), volR.data(), 256, { 120.0, 0.0, false });
    const float prevSample = volL.back();
    volEngine.setMasterVolume(0.0f);
    std::ranges::fill(volL, 0.25f);
    std::ranges::fill(volR, 0.25f);
    volEngine.process(volL.data(), volR.data(), 256, { 120.0, 0.0, false });
    REQUIRE(std::abs(volL.front() - prevSample) < 0.01f);
    REQUIRE(std::abs(volL.back()) < std::abs(volL.front()) * 0.5f);
}

TEST_CASE("Engine master limits +12 dB 16-track hot sums to <= 1.0 continuously across blocks", "[Engine][master][fix12]") {
    constexpr double sr = 48000.0;
    constexpr int frames = 2048;

    const auto hotSine = makeSineSample(sr, 4096, 60.0, 0.95f);

    Engine engine;
    engine.prepare(sr, frames);
    engine.setTrackCount(16);
    engine.setMasterVolume(1.5f);
    engine.setOutputDb(12.0f);

    // Let output dB ramp reach full +12 dB before triggering the 16 hot tracks.
    std::vector<float> warmL(frames, 0.0f);
    std::vector<float> warmR(frames, 0.0f);
    engine.process(warmL.data(), warmR.data(), frames, { 120.0, 0.0, false });

    StepData hotStep;
    hotStep.active = true;
    hotStep.velocity = 1.0f;
    for (int trackIdx = 0; trackIdx < 16; ++trackIdx) {
        auto cfg = engine.trackSettings(trackIdx);
        cfg.mode = TrackMode::Sequence;
        cfg.volume = 1.5f;
        engine.setTrackSettings(trackIdx, cfg);
        engine.setSample(trackIdx, hotSine);
        engine.setStep(trackIdx, Page::A, 0, hotStep);
    }
    engine.setPlaying(true);

    std::vector<float> block1L(frames, 0.0f);
    std::vector<float> block1R(frames, 0.0f);
    engine.process(block1L.data(), block1R.data(), frames, { 120.0, 0.0, true });

    const float peak1 = std::ranges::max(block1L | std::views::transform([](float s) { return std::abs(s); }));
    REQUIRE(peak1 <= 1.0f);
    REQUIRE(peak1 > 0.7f);

    // Verify limiter envelope continuity across blocks without resetting via panic().
    Engine contEngine;
    contEngine.prepare(sr, 512);
    std::vector<float> loudL(512, 4.0f);
    std::vector<float> loudR(512, 4.0f);
    contEngine.process(loudL.data(), loudR.data(), 512, { 120.0, 0.0, false });
    const float loudEnd = loudL.back();
    REQUIRE(loudEnd <= 1.0f);

    std::vector<float> quietL(64, 0.5f);
    std::vector<float> quietR(64, 0.5f);
    contEngine.process(quietL.data(), quietR.data(), 64, { 120.0, 0.0, false });
    REQUIRE(quietL[0] < 0.25f);
    REQUIRE(quietL[63] > quietL[0]);
}

TEST_CASE("Engine MIDI channel routing, sustain pedal, pitch bend, and panic", "[Engine][midi]") {
    Engine engine;
    engine.prepare(48000.0, 512);
    engine.setSample(0, makeConstantSample(48000.0, 2000, 0.5f));
    engine.setSample(1, makeConstantSample(48000.0, 2000, 0.5f));
    useMidiInput(engine, 0);
    useMidiInput(engine, 1);

    auto ch5Cfg = engine.trackSettings(1);
    ch5Cfg.midiChannel = 5;
    engine.setTrackSettings(1, ch5Cfg);

    engine.setSustain(1, true);
    engine.noteOn(1, 52, 0.75f);
    engine.noteOff(1, 52);

    const auto heldOut = renderSingleBlock(engine, 256, 120.0, 0.0, false);
    REQUIRE(heldOut[0] > 0.2f);
    REQUIRE(heldOut[255] > 0.2f);

    engine.setSustain(1, false);
    const auto releasedOut = renderSingleBlock(engine, 256, 120.0, 0.0, false);
    REQUIRE_THAT(releasedOut[200], Catch::Matchers::WithinAbs(0.0f, 1e-5f));

    engine.noteOn(5, 48, 0.85f);
    const auto ch5Out = renderSingleBlock(engine, 256, 120.0, 0.0, false);
    REQUIRE(ch5Out[0] > 0.2f);

    engine.panic();
    const auto panicOut = renderSingleBlock(engine, 64, 120.0, 0.0, false);
    REQUIRE(std::ranges::all_of(panicOut, [](float s) { return s == 0.0f; }));

    // Pitch bend and master tuning scale playback frequency cleanly.
    const auto measureHz = [](const std::vector<float>& buffer, int startIdx, int endIdx, double sr) {
        double firstCross = -1.0;
        double lastCross = -1.0;
        int cycles = -1;
        for (int idx = startIdx + 1; idx < endIdx; ++idx) {
            const float prev = buffer[static_cast<size_t>(idx - 1)];
            const float curr = buffer[static_cast<size_t>(idx)];
            if (prev <= 0.0f && curr > 0.0f) {
                const double frac = static_cast<double>(-prev) / static_cast<double>(curr - prev);
                const double exactPos = static_cast<double>(idx - 1) + frac;
                if (firstCross < 0.0) {
                    firstCross = exactPos;
                }
                lastCross = exactPos;
                ++cycles;
            }
        }
        return static_cast<double>(cycles) * sr / (lastCross - firstCross);
    };

    engine.setSample(0, makeSineSample(48000.0, 16384, 500.0, 0.5f));
    engine.setPitchBend(1, 12.0f);
    engine.setMasterTuningRatio(1.0);
    engine.noteOn(1, 48, 1.0f);
    const auto bentUpOut = renderSingleBlock(engine, 2048, 120.0, 0.0, false);
    const double bentUpHz = measureHz(bentUpOut, 100, 2000, 48000.0);
    REQUIRE_THAT(bentUpHz, Catch::Matchers::WithinAbs(1000.0, 10.0));

    engine.setMasterTuningRatio(0.5);
    const auto halvedOut = renderSingleBlock(engine, 2048, 120.0, 0.0, false);
    const double halvedHz = measureHz(halvedOut, 100, 2000, 48000.0);
    REQUIRE_THAT(halvedHz, Catch::Matchers::WithinAbs(500.0, 10.0));
}

TEST_CASE("Engine play/pause button and host transport sync rules", "[Engine][transport]") {
    Engine engine;
    engine.prepare(44100.0, 512);
    useSequence(engine);
    engine.setSample(0, makeConstantSample(44100.0, 1000, 0.6f));
    StepData step;
    step.active = true;
    engine.setStep(0, Page::A, 0, step);

    REQUIRE_FALSE(engine.isPlaying());
    const auto hostAlone = renderSingleBlock(engine, 256, 120.0, 0.0, true);
    REQUIRE(hostAlone[0] == 0.0f);

    engine.setPlaying(true);
    REQUIRE(engine.isPlaying());
    REQUIRE(engine.isHostSyncArmed());
    const auto manualPlay = renderSingleBlock(engine, 256, 120.0, 0.0, false);
    REQUIRE(manualPlay[0] > 0.0f);

    renderSingleBlock(engine, 256, 120.0, 0.1, true);
    REQUIRE(engine.isPlaying());
    renderSingleBlock(engine, 256, 120.0, 0.2, false);
    REQUIRE_FALSE(engine.isPlaying());
    REQUIRE(engine.isHostSyncArmed());

    renderSingleBlock(engine, 256, 120.0, 0.0, true);
    REQUIRE(engine.isPlaying());
    engine.setPlaying(false);
    REQUIRE_FALSE(engine.isPlaying());
    REQUIRE_FALSE(engine.isHostSyncArmed());
}

TEST_CASE("Engine fades sounding voices when the transport stops", "[Engine][transport]") {
    constexpr int kFadeBlock = 2048; // longer than the choke fade and the voice's shadow tail
    const auto isSilent = [](const std::vector<float>& block) {
        return std::ranges::all_of(block, [](float s) { return s == 0.0f; });
    };
    const auto startSequencedHit = [](Engine& engine) {
        engine.prepare(44100.0, kFadeBlock);
        useSequence(engine);
        engine.setSample(0, makeConstantSample(44100.0, 44100, 0.6f));
        StepData step;
        step.active = true;
        engine.setStep(0, Page::A, 0, step);
        engine.setPlaying(true);
        const auto started = renderSingleBlock(engine, 256, 120.0, 0.0, true);
        REQUIRE(started[255] > 0.2f);
    };

    SECTION("host stops") {
        Engine engine;
        startSequencedHit(engine);
        const auto stopped = renderSingleBlock(engine, kFadeBlock, 120.0, 0.0, false);
        CHECK(stopped.front() > 0.0f); // a fade, not a cut
        CHECK(stopped.back() == 0.0f);
        CHECK(isSilent(renderSingleBlock(engine, 256, 120.0, 0.0, false)));
    }

    SECTION("Play button pauses") {
        Engine engine;
        startSequencedHit(engine);
        engine.setPlaying(false);
        const auto paused = renderSingleBlock(engine, kFadeBlock, 120.0, 0.1, true);
        CHECK(paused.back() == 0.0f);
    }

    SECTION("MIDI Input voice when the host stops") {
        Engine engine;
        engine.prepare(44100.0, kFadeBlock);
        engine.setSample(0, makeConstantSample(44100.0, 44100, 0.6f));
        useMidiInput(engine);
        renderSingleBlock(engine, 256, 120.0, 0.0, true);
        engine.noteOn(1, 48, 1.0f);
        CHECK(renderSingleBlock(engine, 256, 120.0, 0.1, true)[255] > 0.2f);
        CHECK(renderSingleBlock(engine, kFadeBlock, 120.0, 0.2, false).back() == 0.0f);

        // With the host already stopped, live MIDI notes still play.
        engine.noteOn(1, 48, 1.0f);
        CHECK(renderSingleBlock(engine, 256, 120.0, 0.2, false)[255] > 0.2f);
    }
}

TEST_CASE("Engine following the host plays the pattern only while armed and the host plays", "[Engine][transport]") {
    const auto isSilent = [](const std::vector<float>& block) {
        return std::ranges::all_of(block, [](float s) { return s == 0.0f; });
    };
    Engine engine;
    engine.prepare(44100.0, 512);
    useSequence(engine);
    engine.setFollowHostTransport(true);
    engine.setSample(0, makeConstantSample(44100.0, 1000, 0.6f));
    StepData step;
    step.active = true;
    engine.setStep(0, Page::A, 0, step);

    // The Play button only arms while the host is stopped.
    engine.togglePlaying();
    CHECK(engine.isHostSyncArmed());
    CHECK_FALSE(engine.isPlaying());
    CHECK(isSilent(renderSingleBlock(engine, 256, 120.0, 0.0, false)));
    CHECK_FALSE(engine.isPlaying());

    CHECK(renderSingleBlock(engine, 256, 120.0, 0.0, true)[0] > 0.2f);
    CHECK(engine.isPlaying());

    renderSingleBlock(engine, 256, 120.0, 0.1, false);
    CHECK_FALSE(engine.isPlaying());
    CHECK(engine.isHostSyncArmed());

    // Pressing Play again disarms, and the host transport alone plays nothing.
    engine.togglePlaying();
    CHECK_FALSE(engine.isHostSyncArmed());
    CHECK(isSilent(renderSingleBlock(engine, 256, 120.0, 0.0, true)));
    CHECK_FALSE(engine.isPlaying());
}

TEST_CASE("Engine track modes: MIDI Input is default and ignores steps, Auto/Sequence ignores MIDI notes", "[Engine][mode]") {
    const auto isSilent = [](const std::vector<float>& block) {
        return std::ranges::all_of(block, [](float s) { return s == 0.0f; });
    };
    Engine engine;
    engine.prepare(44100.0, 512);
    engine.setSample(0, makeConstantSample(44100.0, 4000, 0.6f));
    StepData step;
    step.active = true;
    engine.setStep(0, Page::A, 0, step);
    REQUIRE(engine.trackSettings(0).mode == TrackMode::MidiInput);

    engine.setPlaying(true);
    CHECK(isSilent(renderSingleBlock(engine, 256, 120.0, 0.0, true)));

    engine.noteOn(1, 48, 1.0f);
    CHECK(renderSingleBlock(engine, 256, 120.0, 0.1, true)[0] > 0.2f);

    engine.panic();
    engine.setPlaying(false);
    useSequence(engine);
    engine.noteOn(1, 48, 1.0f);
    CHECK(isSilent(renderSingleBlock(engine, 256, 120.0, 0.0, false)));

    engine.setPlaying(true);
    CHECK(renderSingleBlock(engine, 256, 120.0, 0.0, true)[0] > 0.2f);
}

TEST_CASE("Engine clock tracks host bar, continues internal clock across pause, and reports displayBpm", "[Engine][clock]") {
    Engine engine;
    engine.prepare(48000.0, 480);

    renderSingleBlock(engine, 480, 120.0, 8.98, true);
    REQUIRE_THAT(engine.displayBarPhase(), Catch::Matchers::WithinAbs(0.25f, 1e-5f));
    REQUIRE_THAT(engine.displayBpm(), Catch::Matchers::WithinAbs(120.0, 1e-6));

    renderSingleBlock(engine, 480, 60.0, -1.01, true);
    REQUIRE_THAT(engine.displayBarPhase(), Catch::Matchers::WithinAbs(0.75f, 1e-5f));
    REQUIRE_THAT(engine.displayBpm(), Catch::Matchers::WithinAbs(60.0, 1e-6));

    renderSingleBlock(engine, 480, 0.0, 0.0, false);
    REQUIRE_THAT(engine.displayBarPhase(), Catch::Matchers::WithinAbs(0.75f, 1e-5f));
    REQUIRE_THAT(engine.displayBpm(), Catch::Matchers::WithinAbs(120.0, 1e-6));

    engine.setPlaying(true);
    renderSingleBlock(engine, 480, 120.0, 0.0, false);
    REQUIRE_THAT(engine.displayBarPhase(), Catch::Matchers::WithinAbs(0.005f, 1e-5f));

    // Pause and resume internal clock without resetting PPQ.
    engine.setPlaying(false);
    renderSingleBlock(engine, 480, 120.0, 0.0, false);
    engine.setPlaying(true);
    renderSingleBlock(engine, 480, 120.0, 0.0, false);
    REQUIRE_THAT(engine.displayBarPhase(), Catch::Matchers::WithinAbs(0.010f, 1e-5f));
}

TEST_CASE("Engine interpolates sub-sample fractional ratchet triggers without jitter", "[Engine][sequencer]") {
    constexpr double sr = 48000.0;
    constexpr double bpm = 137.0;

    auto tone = std::make_shared<SampleData>();
    tone->sampleRate = sr;
    tone->channels = { std::vector<float>(512, 0.0f) };
    std::vector<int> indices(512);
    std::iota(indices.begin(), indices.end(), 0);
    std::ranges::transform(indices, tone->channels[0].begin(), [sr](int idx) {
        const double window = 0.5 - 0.5 * std::cos(kTwoPi * static_cast<double>(idx) / 511.0);
        return static_cast<float>(0.5 * window * std::sin(kTwoPi * 6000.0 * static_cast<double>(idx) / sr));
    });
    buildMipPyramid(*tone);
    tone->isLoaded = true;

    Engine engine;
    engine.prepare(sr, 8192);
    useSequence(engine);
    engine.setSample(0, tone);

    StepData step;
    step.active = true;
    step.velocity = 1.0f;
    step.ratchets = 4;
    engine.setStep(0, Page::A, 0, step);
    engine.setPlaying(true);

    const auto left = renderSingleBlock(engine, 6000, bpm, 0.0, true);

    constexpr double omega = kTwoPi * 6000.0 / sr;
    const auto measurePhase = [&left, omega](int windowStart) {
        double re = 0.0;
        double im = 0.0;
        for (int idx = 0; idx < 520; ++idx) {
            const double sampleVal = static_cast<double>(left[static_cast<size_t>(windowStart + idx)]);
            const double arg = omega * static_cast<double>(windowStart + idx);
            re += sampleVal * std::cos(arg);
            im -= sampleVal * std::sin(arg);
        }
        return std::atan2(im, re);
    };

    const double phase0 = measurePhase(0);
    const double phase2 = measurePhase(2625);
    const double exactSpacing2 = 2.0 * (sr * 60.0 / bpm) * 0.25 / 4.0;
    double phaseDiff = (phase0 - phase2) - omega * exactSpacing2;
    while (phaseDiff > 3.14159265358979323846) phaseDiff -= kTwoPi;
    while (phaseDiff < -3.14159265358979323846) phaseDiff += kTwoPi;
    const double timingErrorSamples = std::abs(phaseDiff / omega);

    REQUIRE(timingErrorSamples < 0.08);
}

TEST_CASE("Engine humanize applies Gaussian micro-timing and micro-cent pitch jitter", "[Engine][sequencer][humanize]") {
    constexpr double sr = 48000.0;
    const auto sample = makeSineSample(sr, 2048, 1000.0, 0.6f);

    const auto renderSteps = [&](float humanizeAmount) {
        Engine engine;
        engine.prepare(sr, 4096);
        useSequence(engine);
        engine.setSample(0, sample);
        engine.setGroove({ 0.0f, 0.0f, 4, humanizeAmount });
        engine.beginPatternBatch();
        StepData step;
        step.active = true;
        step.velocity = 0.75f;
        for (int stepIdx = 0; stepIdx < 16; ++stepIdx) {
            engine.setStep(0, Page::A, stepIdx, step);
        }
        engine.endPatternBatch();
        engine.setPlaying(true);

        constexpr int totalSamples = 96000;
        std::vector<float> left(totalSamples, 0.0f);
        std::vector<float> right(totalSamples, 0.0f);
        for (int pos = 0; pos < totalSamples; pos += 512) {
            const int chunk = std::min(512, totalSamples - pos);
            const double ppq = static_cast<double>(pos) / (sr * 60.0 / 120.0);
            engine.process(left.data() + pos, right.data() + pos, chunk, { 120.0, ppq, true });
        }
        return left;
    };

    const auto quantized = renderSteps(0.0f);
    const auto humanized = renderSteps(1.0f);

    const auto measureZeroCrossSpan = [](const std::vector<float>& buf, int onset) {
        int firstCross = -1;
        int lastCross = -1;
        int crossings = 0;
        for (int idx = onset + 48; idx < onset + 1800 && crossings < 31; ++idx) {
            const float prev = buf[static_cast<size_t>(idx - 1)];
            const float curr = buf[static_cast<size_t>(idx)];
            if (prev <= 0.0f && curr > 0.0f) {
                const double frac = static_cast<double>(-prev) / static_cast<double>(curr - prev);
                const int scaledPos = static_cast<int>((static_cast<double>(idx - 1) + frac) * 1000.0);
                if (crossings == 0) firstCross = scaledPos;
                if (crossings == 30) lastCross = scaledPos;
                ++crossings;
            }
        }
        return lastCross - firstCross;
    };

    int shiftedTimingCount = 0;
    int maxTimingShiftSamples = 0;
    int pitchShiftedCount = 0;

    for (int stepIdx = 1; stepIdx < 16; ++stepIdx) {
        const int nominalOnset = stepIdx * 6000;
        const auto searchBegin = humanized.begin() + nominalOnset - 200;
        const auto searchEnd = humanized.begin() + nominalOnset + 201;
        const auto onsetIt = std::ranges::find_if(searchBegin, searchEnd, [](float s) { return std::abs(s) > 1e-4f; });
        if (onsetIt != searchEnd) {
            const int actualOnset = static_cast<int>(onsetIt - humanized.begin());
            const int shift = std::abs(actualOnset - nominalOnset);
            maxTimingShiftSamples = std::max(maxTimingShiftSamples, shift);
            if (shift > 1) {
                ++shiftedTimingCount;
            }
            const int qSpan = measureZeroCrossSpan(quantized, nominalOnset);
            const int hSpan = measureZeroCrossSpan(humanized, actualOnset);
            if (std::abs(hSpan - qSpan) >= 150) {
                ++pitchShiftedCount;
            }
        }
    }

    REQUIRE(shiftedTimingCount >= 8);
    REQUIRE(maxTimingShiftSamples <= 146);
    REQUIRE(pitchShiftedCount >= 8);
}

TEST_CASE("Engine muted, solo-silenced, and hidden tracks never trigger or choke, while active voices advance silently", "[Engine][fix4]") {
    constexpr double sr = 48000.0;
    Engine engine;
    engine.prepare(sr, 4096);

    // Track 0 plays step 0 in choke group 1; Track 1 is muted and also has step 0 in choke group 1.
    useSequence(engine, 0);
    useSequence(engine, 1);
    engine.setSample(0, makeConstantSample(sr, 24000, 0.7f));
    engine.setSample(1, makeConstantSample(sr, 24000, 0.7f));

    StepData step;
    step.active = true;
    step.chokeGroup = 1;
    engine.setStep(0, Page::A, 0, step);

    StepData mutedStep;
    mutedStep.active = true;
    mutedStep.chokeGroup = 1;
    engine.setStep(1, Page::A, 1, mutedStep);

    auto mutedCfg = engine.trackSettings(1);
    mutedCfg.mute = true;
    engine.setTrackSettings(1, mutedCfg);

    engine.setPlaying(true);
    const auto out = renderSingleBlock(engine, 7000, 120.0, 0.0, true);

    // Muted track 1 must NOT choke track 0 at sample 6000, and track 1 meter stays 0.
    REQUIRE(out[6500] > 0.4f);
    REQUIRE(engine.trackLevel(1) == 0.0f);

    // Unmuting track 1 at ppq 0.30 (after step 1 at ppq 0.25) must NOT play step 1's missed hit.
    mutedCfg.mute = false;
    engine.setTrackSettings(1, mutedCfg);
    const auto afterUnmute = renderSingleBlock(engine, 512, 120.0, 0.30, true);
    REQUIRE(afterUnmute[0] < 0.65f);

    // Solo-silenced track 1 must not trigger or choke soloed track 0.
    Engine soloEngine;
    soloEngine.prepare(sr, 8192);
    useSequence(soloEngine, 0);
    useSequence(soloEngine, 1);
    soloEngine.setSample(0, makeConstantSample(sr, 24000, 0.7f));
    soloEngine.setSample(1, makeConstantSample(sr, 24000, 0.7f));
    soloEngine.setStep(0, Page::A, 0, step);
    soloEngine.setStep(1, Page::A, 1, mutedStep);
    auto soloCfg0 = soloEngine.trackSettings(0);
    soloCfg0.solo = true;
    soloEngine.setTrackSettings(0, soloCfg0);
    soloEngine.setPlaying(true);
    const auto soloOut = renderSingleBlock(soloEngine, 7000, 120.0, 0.0, true);
    REQUIRE(soloOut[6500] > 0.4f);
    REQUIRE(soloEngine.trackLevel(1) == 0.0f);

    // Hidden track 4 (with trackCount == 4) must not trigger or choke visible track 0.
    Engine hiddenEngine;
    hiddenEngine.prepare(sr, 8192);
    hiddenEngine.setTrackCount(4);
    useSequence(hiddenEngine, 0);
    useSequence(hiddenEngine, 4);
    hiddenEngine.setSample(0, makeConstantSample(sr, 24000, 0.7f));
    hiddenEngine.setSample(4, makeConstantSample(sr, 24000, 0.7f));
    hiddenEngine.setStep(0, Page::A, 0, step);
    hiddenEngine.setStep(4, Page::A, 1, mutedStep);
    hiddenEngine.setPlaying(true);
    const auto hiddenOut = renderSingleBlock(hiddenEngine, 7000, 120.0, 0.0, true);
    REQUIRE(hiddenOut[6500] > 0.4f);
    REQUIRE(hiddenEngine.trackLevel(4) == 0.0f);

    // Voice already playing before mute advances silently through a short sample so unmuting does not resume it.
    Engine advanceEngine;
    advanceEngine.prepare(sr, 2048);
    advanceEngine.setSample(0, makeConstantSample(sr, 1000, 0.5f));
    useMidiInput(advanceEngine);
    advanceEngine.noteOn(1, 48, 1.0f);
    const auto preMute = renderSingleBlock(advanceEngine, 200, 120.0, 0.0, false);
    REQUIRE(preMute[0] > 0.2f);

    auto cfg0 = advanceEngine.trackSettings(0);
    cfg0.mute = true;
    advanceEngine.setTrackSettings(0, cfg0);
    const auto whileMuted = renderSingleBlock(advanceEngine, 1200, 120.0, 0.0, false);
    REQUIRE(std::ranges::all_of(whileMuted, [](float s) { return s == 0.0f; }));

    cfg0.mute = false;
    advanceEngine.setTrackSettings(0, cfg0);
    const auto postMute = renderSingleBlock(advanceEngine, 256, 120.0, 0.0, false);
    REQUIRE(std::ranges::all_of(postMute, [](float s) { return s == 0.0f; }));
}

TEST_CASE("Engine multi-out TrackOutputs renders aux track only into aux buffer and excludes main mix", "[Engine][fix7]") {
    constexpr double sr = 48000.0;
    constexpr int frames = 256;

    Engine engine;
    engine.prepare(sr, frames);
    engine.setSample(0, makeConstantSample(sr, 1024, 0.6f));
    engine.setSample(1, makeConstantSample(sr, 1024, 0.6f));
    useMidiInput(engine, 0);
    useMidiInput(engine, 1);

    engine.noteOn(1, 48, 1.0f);
    engine.noteOn(2, 48, 1.0f);

    std::vector<float> mainL(frames, 0.0f);
    std::vector<float> mainR(frames, 0.0f);
    std::vector<float> aux0L(frames, 0.0f);
    std::vector<float> aux0R(frames, 0.0f);

    TrackOutputs outputs;
    outputs.left[0] = aux0L.data();
    outputs.right[0] = aux0R.data();
    engine.process(mainL.data(), mainR.data(), frames, { 120.0, 0.0, false }, outputs);

    // Track 0 goes exclusively to aux0; Track 1 goes exclusively to main.
    REQUIRE(aux0L[0] > 0.3f);
    REQUIRE(aux0R[0] > 0.3f);
    REQUIRE(mainL[0] > 0.3f);
    // Main would be ~0.85 if track 0 had leaked into main; with track 1 alone it is ~0.424.
    REQUIRE(mainL[0] < 0.55f);
    REQUIRE(engine.trackLevel(0) > 0.3f);
    REQUIRE(engine.trackLevel(1) > 0.3f);
}

TEST_CASE("Engine garbage retirement frees a replaced sample only after the audio thread moved on", "[Engine][fix8]") {
    constexpr double sr = 48000.0;
    Engine engine;
    engine.prepare(sr, 512);

    auto firstSample = makeConstantSample(sr, 2048, 0.5f);
    const std::weak_ptr<const SampleData> weakFirst = firstSample;
    engine.setSample(0, firstSample);
    firstSample.reset();
    renderSingleBlock(engine, 256, 120.0, 0.0, false);

    // Replace sample while no voice is playing it; audio thread has not run since replacement yet.
    engine.setSample(0, makeConstantSample(sr, 512, 0.2f));
    engine.collectGarbage();
    REQUIRE_FALSE(weakFirst.expired());

    // Once process() runs and acknowledges the new generation, collectGarbage frees the replaced sample.
    renderSingleBlock(engine, 256, 120.0, 0.0, false);
    engine.collectGarbage();
    REQUIRE(weakFirst.expired());

    // While a voice is still playing a replaced sample, collectGarbage keeps it alive until playback ends.
    auto playingSample = makeConstantSample(sr, 1024, 0.5f);
    const std::weak_ptr<const SampleData> weakPlaying = playingSample;
    engine.setSample(0, playingSample);
    playingSample.reset();
    useMidiInput(engine);
    engine.noteOn(1, 48, 1.0f);
    renderSingleBlock(engine, 256, 120.0, 0.0, false);

    engine.setSample(0, makeConstantSample(sr, 512, 0.1f));
    renderSingleBlock(engine, 256, 120.0, 0.0, false);
    engine.collectGarbage();
    REQUIRE_FALSE(weakPlaying.expired());

    // Finish the remaining 512 frames of the 1024-frame sample; once done, collectGarbage frees it.
    renderSingleBlock(engine, 600, 120.0, 0.0, false);
    engine.collectGarbage();
    REQUIRE(weakPlaying.expired());
}

TEST_CASE("Engine trackLevel rises on note onset and decays across silent blocks", "[Engine][meters]") {
    Engine engine;
    engine.prepare(48000.0, 512);
    engine.setSample(0, makeConstantSample(48000.0, 256, 0.8f));
    useMidiInput(engine);
    engine.noteOn(1, 48, 1.0f);

    renderSingleBlock(engine, 256, 120.0, 0.0, false);
    const float peak = engine.trackLevel(0);
    REQUIRE(peak > 0.4f);

    renderSingleBlock(engine, 4800, 120.0, 0.0, false);
    const float decayed = engine.trackLevel(0);
    REQUIRE(decayed < peak * 0.7f);
    REQUIRE(decayed > 0.0f);
}

TEST_CASE("Engine concurrent global settings updates from another thread stay finite and apply", "[Engine][threading]") {
    constexpr double sr = 48000.0;
    Engine engine;
    engine.prepare(sr, 256);
    engine.setSample(0, makeConstantSample(sr, 48000, 0.8f));
    useMidiInput(engine);
    engine.noteOn(1, 48, 1.0f);

    std::atomic<bool> startRendering { false };
    std::thread writer([&]() {
        while (!startRendering.load(std::memory_order_acquire)) {
        }
        for (int iter = 0; iter < 500; ++iter) {
            const float db = (iter % 2 == 0) ? -6.0f : 6.0f;
            engine.setOutputDb(db);
            TrackSettings cfg;
            cfg.mode = TrackMode::MidiInput;
            cfg.volume = (iter % 2 == 0) ? 0.5f : 1.0f;
            cfg.lowPassHz = (iter % 2 == 0) ? 2000.0f : 12000.0f;
            engine.setTrackSettings(0, cfg);
        }
        engine.setOutputDb(-12.0f);
        TrackSettings finalCfg;
        finalCfg.mode = TrackMode::MidiInput;
        finalCfg.volume = 0.25f;
        engine.setTrackSettings(0, finalCfg);
    });

    startRendering.store(true, std::memory_order_release);
    bool allBlocksValid = true;
    for (int block = 0; block < 60; ++block) {
        const auto rendered = renderSingleBlock(engine, 256, 120.0, 0.0, false);
        const bool blockOk = std::ranges::all_of(rendered, [](float sample) {
            return std::isfinite(sample) && std::abs(sample) <= 1.0f;
        });
        if (!blockOk) {
            allBlocksValid = false;
        }
    }
    writer.join();
    REQUIRE(allBlocksValid);

    // Let the 10 ms outputDb ramp settle at -12 dB. The sounding voice follows the live track volume (0.25).
    for (int settle = 0; settle < 10; ++settle) {
        renderSingleBlock(engine, 256, 120.0, 0.0, false);
    }
    const auto settledExisting = renderSingleBlock(engine, 256, 120.0, 0.0, false);
    const float expectedExisting = 0.8f * 0.7071068f * 0.25f * std::pow(10.0f, -12.0f / 20.0f);
    REQUIRE_THAT(settledExisting.back(), Catch::Matchers::WithinAbs(expectedExisting, 0.002f));

    // A fresh note triggered after writer joins picks up finalCfg.volume = 0.25 alongside -12 dB outputDb.
    engine.panic();
    engine.noteOn(1, 48, 1.0f);
    const auto settledNewNote = renderSingleBlock(engine, 256, 120.0, 0.0, false);
    const float expectedNewNote = expectedExisting;
    REQUIRE_THAT(settledNewNote.back(), Catch::Matchers::WithinAbs(expectedNewNote, 0.002f));
}

TEST_CASE("Engine tunes to nearest-octave key and tracks MIDI root with override", "[Engine][pitch]") {
    constexpr double sr = 48000.0;
    const auto measureHz = [](const std::vector<float>& buffer, int startIdx, int endIdx) {
        double firstCross = -1.0;
        double lastCross = -1.0;
        int cycles = -1;
        for (int idx = startIdx + 1; idx < endIdx; ++idx) {
            const float prev = buffer[static_cast<size_t>(idx - 1)];
            const float curr = buffer[static_cast<size_t>(idx)];
            if (prev <= 0.0f && curr > 0.0f) {
                const double frac = static_cast<double>(-prev) / static_cast<double>(curr - prev);
                const double exactPos = static_cast<double>(idx - 1) + frac;
                if (firstCross < 0.0) {
                    firstCross = exactPos;
                }
                lastCross = exactPos;
                ++cycles;
            }
        }
        return static_cast<double>(cycles) * sr / (lastCross - firstCross);
    };

    const double d5Plus25Hz = 440.0 * std::pow(2.0, (74.25 - 69.0) / 12.0);
    const double f5Hz = 440.0 * std::pow(2.0, (77.0 - 69.0) / 12.0);
    const double gSharp4Hz = 440.0 * std::pow(2.0, (68.0 - 69.0) / 12.0);
    const double gSharp5Hz = 440.0 * std::pow(2.0, (80.0 - 69.0) / 12.0);

    auto makeTonedSample = [&](double freqHz, int midiNote, float detuneCents, bool clear) {
        auto sample = makeSineSample(sr, 24000, freqHz, 0.5f);
        sample->tone.midiNote = midiNote;
        sample->tone.fineDetuneCents = detuneCents;
        sample->tone.hasClearTone = clear;
        return sample;
    };

    // Nearest-octave key tuning cancels detected detune on triggerTrack and sequencer steps.
    {
        Engine engine;
        engine.prepare(sr, 4096);
        engine.setSample(0, makeTonedSample(d5Plus25Hz, 74, 25.0f, true));
        auto cfg = engine.trackSettings(0);
        cfg.targetKey = 5; // F: D -> F is +3 st
        engine.setTrackSettings(0, cfg);

        engine.triggerTrack(0, 1.0f, 0);
        const auto auditionOut = renderSingleBlock(engine, 2048, 120.0, 0.0, false);
        REQUIRE_THAT(measureHz(auditionOut, 100, 2000), Catch::Matchers::WithinAbs(f5Hz, 1.5));

        engine.panic();
        cfg.targetKey = 8; // G#: tritone tie breaks to -6 st
        engine.setTrackSettings(0, cfg);
        engine.triggerTrack(0, 1.0f, 0);
        const auto tritoneOut = renderSingleBlock(engine, 2048, 120.0, 0.0, false);
        REQUIRE_THAT(measureHz(tritoneOut, 100, 2000), Catch::Matchers::WithinAbs(gSharp4Hz, 1.5));

        // Step semitone offset and track tune stack on top of target key as intervals.
        engine.panic();
        cfg.mode = TrackMode::Sequence;
        cfg.targetKey = 5;
        cfg.tune = 2;
        engine.setTrackSettings(0, cfg);
        StepData step;
        step.active = true;
        step.velocity = 1.0f;
        step.semitoneOffset = 1;
        engine.setStep(0, Page::A, 0, step);
        engine.setPlaying(true);
        const auto stepOut = renderSingleBlock(engine, 2048, 120.0, 0.0, true);
        REQUIRE_THAT(measureHz(stepOut, 100, 2000), Catch::Matchers::WithinAbs(gSharp5Hz, 1.5));
    }

    // Unclear tones stay unshifted in Auto mode; manual root override tunes without canceling detune.
    {
        Engine engine;
        engine.prepare(sr, 4096);
        engine.setSample(0, makeTonedSample(d5Plus25Hz, 48, 25.0f, false));
        useMidiInput(engine);
        auto cfg = engine.trackSettings(0);
        cfg.targetKey = 5;
        engine.setTrackSettings(0, cfg);

        engine.triggerTrack(0, 1.0f, 0);
        const auto unclearKeyOut = renderSingleBlock(engine, 2048, 120.0, 0.0, false);
        REQUIRE_THAT(measureHz(unclearKeyOut, 100, 2000), Catch::Matchers::WithinAbs(d5Plus25Hz, 1.5));

        engine.panic();
        engine.noteOn(1, 48, 1.0f);
        const auto unclearMidiOut = renderSingleBlock(engine, 2048, 120.0, 0.0, false);
        REQUIRE_THAT(measureHz(unclearMidiOut, 100, 2000), Catch::Matchers::WithinAbs(d5Plus25Hz, 1.5));

        engine.panic();
        cfg.rootNote = 74;
        engine.setTrackSettings(0, cfg);
        engine.triggerTrack(0, 1.0f, 0);
        const auto overrideOut = renderSingleBlock(engine, 2048, 120.0, 0.0, false);
        REQUIRE_THAT(measureHz(overrideOut, 100, 2000), Catch::Matchers::WithinAbs(d5Plus25Hz * std::pow(2.0, 3.0 / 12.0), 1.5));
    }

    // MIDI noteOn tracks detected root, ignores targetKey, cancels detune in Auto, and shifts >24 st.
    {
        Engine engine;
        engine.prepare(sr, 4096);
        engine.setSample(0, makeTonedSample(d5Plus25Hz, 74, 25.0f, true));
        useMidiInput(engine);
        auto cfg = engine.trackSettings(0);
        cfg.targetKey = 0; // must not offset MIDI noteOn
        engine.setTrackSettings(0, cfg);

        engine.noteOn(1, 53, 1.0f); // Auto root: D moves into octave 3 (D3 = 50), so +3 st
        const auto midiAutoOut = renderSingleBlock(engine, 2048, 120.0, 0.0, false);
        REQUIRE_THAT(measureHz(midiAutoOut, 100, 2000), Catch::Matchers::WithinAbs(f5Hz, 1.5));

        engine.panic();
        cfg.rootNote = 74; // manual override uses 0 detune cancel
        engine.setTrackSettings(0, cfg);
        engine.noteOn(1, 77, 1.0f);
        const auto midiOverrideOut = renderSingleBlock(engine, 2048, 120.0, 0.0, false);
        REQUIRE_THAT(measureHz(midiOverrideOut, 100, 2000), Catch::Matchers::WithinAbs(d5Plus25Hz * std::pow(2.0, 3.0 / 12.0), 1.5));

        engine.panic();
        engine.setSample(0, makeTonedSample(130.8128, 36, 0.0f, true));
        cfg.rootNote = -1;
        engine.setTrackSettings(0, cfg);
        engine.noteOn(1, 77, 1.0f); // +29 st above the C3 root
        const auto wideShiftOut = renderSingleBlock(engine, 2048, 120.0, 0.0, false);
        REQUIRE_THAT(measureHz(wideShiftOut, 100, 2000), Catch::Matchers::WithinAbs(130.8128 * std::pow(2.0, 29.0 / 12.0), 2.5));
    }
}

TEST_CASE("Engine plays Auto-root samples at their natural pitch in octave 3", "[Engine][pitch][root]") {
    constexpr double sr = 44100.0;
    constexpr double toneHz = 441.0;
    const auto upwardCrossings = [](const std::vector<float>& buffer) {
        int crossings = 0;
        for (size_t i = 1; i < buffer.size(); ++i) {
            if (buffer[i - 1] < 0.0f && buffer[i] >= 0.0f) {
                ++crossings;
            }
        }
        return crossings;
    };
    const auto crossingsAtKey = [&](int detectedNote, bool clear, int key) {
        Engine engine;
        engine.prepare(sr, 4096);
        auto sample = makeSineSample(sr, 20000, toneHz);
        sample->tone.midiNote = detectedNote;
        sample->tone.hasClearTone = clear;
        engine.setSample(0, sample);
        useMidiInput(engine);
        engine.noteOn(1, key, 1.0f);
        return upwardCrossings(renderSingleBlock(engine, 4096, 120.0, 0.0, false));
    };
    const int naturalCrossings = static_cast<int>(toneHz * 4096.0 / sr); // about 40 at speed 1

    // A clear tone keeps its note name but its natural key is in octave 3: D7 -> D3, G1 -> G3.
    CHECK(std::abs(crossingsAtKey(98, true, 50) - naturalCrossings) <= 3);
    CHECK(std::abs(crossingsAtKey(31, true, 55) - naturalCrossings) <= 3);
    // An unclear tone plays naturally on C3.
    CHECK(std::abs(crossingsAtKey(98, false, 48) - naturalCrossings) <= 3);
    // One octave above the natural key doubles the pitch.
    CHECK(std::abs(crossingsAtKey(98, true, 62) - 2 * naturalCrossings) <= 4);
}

TEST_CASE("Engine stopTrack fades out a sounding hit and a later hit still plays", "[Engine][audition]") {
    Engine engine;
    engine.prepare(44100.0, 512);
    engine.setSample(0, makeConstantSample(44100.0, 44100, 0.5f));

    engine.triggerTrack(0, 1.0f, 0);
    REQUIRE(renderSingleBlock(engine, 256, 120.0, 0.0, false).back() > 0.2f);

    engine.stopTrack(0);
    renderSingleBlock(engine, 512, 120.0, 0.0, false); // the 3 ms fade
    const auto silent = renderSingleBlock(engine, 512, 120.0, 0.0, false);
    CHECK(std::ranges::all_of(silent, [](float value) { return std::abs(value) < 1e-6f; }));

    // Stop then trigger in the same block, like stepping to the next sample in the browser.
    engine.triggerTrack(0, 1.0f, 0);
    engine.stopTrack(0);
    engine.triggerTrack(0, 1.0f, 0);
    renderSingleBlock(engine, 512, 120.0, 0.0, false);
    CHECK(renderSingleBlock(engine, 256, 120.0, 0.0, false).back() > 0.2f);
}

TEST_CASE("Engine track level and pan apply to a hit that is already sounding", "[Engine][live]") {
    Engine engine;
    engine.prepare(44100.0, 512);
    engine.setSample(0, makeConstantSample(44100.0, 44100, 0.5f));
    engine.triggerTrack(0, 1.0f, 0);
    renderSingleBlock(engine, 1024, 120.0, 0.0, false);
    const float before = renderSingleBlock(engine, 256, 120.0, 0.0, false).back();
    REQUIRE(before > 0.2f);

    auto cfg = engine.trackSettings(0);
    cfg.volume = 0.5f;
    engine.setTrackSettings(0, cfg);
    renderSingleBlock(engine, 2048, 120.0, 0.0, false);
    const float after = renderSingleBlock(engine, 256, 120.0, 0.0, false).back();
    CHECK_THAT(after / before, Catch::Matchers::WithinAbs(0.5, 0.03));
}
