#include "Processor/PatternCodec.h"
#include "Processor/PatternEdits.h"
#include "Processor/PluginProcessor.h"
#include "Processor/SampleCodec.h"

#include "Engine/Sample.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

using namespace openfruit::engine;
using namespace openfruit::plugin;

TEST_CASE("OpenFruit step patterns preserve sequencer performance state", "[processor][state]") {
    Engine source;
    StepData active;
    active.active = true;
    active.velocity = 0.72f;
    active.semitoneOffset = -7;
    active.probability = 0.4f;
    active.ratchets = 5;
    active.timingOffset = 0.25f;
    active.sampleStart = 0.15f;
    active.sampleEnd = 0.82f;
    active.reverse = true;
    active.chokeGroup = 2;
    source.setStep(4, Page::C, 11, active);

    StepData inactive = active;
    inactive.active = false;
    inactive.probability = 0.9f;
    source.setStep(7, Page::B, 3, inactive);

    const auto saved = makePatternState(source);

    Engine restored;
    StepData stale;
    stale.active = true;
    stale.ratchets = 3;
    restored.setStep(0, Page::D, 15, stale);

    restorePatternState(saved, restored);

    REQUIRE(restored.step(4, Page::C, 11) == active);
    REQUIRE(restored.step(7, Page::B, 3) == inactive);
    REQUIRE(restored.step(0, Page::D, 15) == StepData {});
    REQUIRE_FALSE(restored.step(4, Page::A, 11).active);
}

TEST_CASE("OpenFruit empty pattern state clears existing sequencer pages", "[processor][state]") {
    Engine engine;
    StepData existing;
    existing.active = true;
    existing.reverse = true;
    engine.setStep(2, Page::C, 7, existing);

    const juce::ValueTree emptyState { "StepPatterns" };
    restorePatternState(emptyState, engine);

    REQUIRE(engine.step(2, Page::C, 7) == StepData {});
}

TEST_CASE("OpenFruit legacy session without pattern data clears reused pages", "[processor][state]") {
    OpenFruitAudioProcessor processor;
    REQUIRE(processor.engine().step(0, Page::A, 0).active);

    const auto state = processor.apvts().copyState();
    juce::MemoryBlock legacy;
    if (auto xml = state.createXml())
        juce::AudioProcessor::copyXmlToBinary(*xml, legacy);

    processor.setStateInformation(legacy.getData(), static_cast<int>(legacy.getSize()));

    REQUIRE(processor.engine().step(0, Page::A, 0) == StepData {});
}

TEST_CASE("OpenFruit invalid pattern data leaves existing pages intact", "[processor][state]") {
    Engine engine;
    StepData existing;
    existing.active = true;
    engine.setStep(0, Page::B, 4, existing);

    restorePatternState({}, engine);

    REQUIRE(engine.step(0, Page::B, 4) == existing);
}

TEST_CASE("Row commands shift, clear and paste as undoable change sets", "[processor][state]") {
    Engine engine;
    StepData hit;
    hit.active = true;
    engine.setStep(2, Page::B, 15, hit);
    engine.setStep(3, Page::B, 0, hit);

    StepEditAction shift(engine, rowsCommandChanges(engine, Page::B, 2, 1, RowsCommand::ShiftRight, {}));
    shift.perform();
    REQUIRE(engine.step(2, Page::B, 0).active);
    REQUIRE_FALSE(engine.step(2, Page::B, 15).active);

    StepEditAction shiftLeft(engine, rowsCommandChanges(engine, Page::B, 2, 1, RowsCommand::ShiftLeft, {}));
    shiftLeft.perform();
    REQUIRE(engine.step(2, Page::B, 15).active);
    REQUIRE_FALSE(engine.step(2, Page::B, 0).active);

    const auto copied = copyRows(engine, Page::B, 0, kMaxTracks);
    REQUIRE(rowsCommandChanges(engine, Page::C, 0, 1, RowsCommand::Paste, copied).empty());

    StepEditAction clear(engine, rowsCommandChanges(engine, Page::B, 0, kMaxTracks, RowsCommand::Clear, {}));
    clear.perform();
    REQUIRE_FALSE(engine.step(3, Page::B, 0).active);

    StepEditAction paste(engine, rowsCommandChanges(engine, Page::C, 0, kMaxTracks, RowsCommand::Paste, copied));
    paste.perform();
    REQUIRE(engine.step(2, Page::C, 15).active);
    REQUIRE(engine.step(3, Page::C, 0).active);

    clear.undo();
    REQUIRE(engine.step(3, Page::B, 0).active);
}

TEST_CASE("Song position names the section, bar and page that play", "[processor][song]") {
    const SongSections sections {{
        { Page::A, 2, false },
        { Page::B, 3, true },
        { Page::C, 1, false },
        { Page::D, 1, false }
    }};

    const auto start = songPositionAt(sections, 0.5);
    CHECK(start.section == 0);
    CHECK(start.bar == 0);
    CHECK(start.page == Page::A);

    const auto middle = songPositionAt(sections, 4.0 * 3.0 + 1.0);
    CHECK(middle.section == 1);
    CHECK(middle.bar == 1);
    CHECK(middle.page == Page::B);

    CHECK(songPositionAt(sections, 4.0 * 4.0).page == Page::D);
    CHECK(songPositionAt(sections, 4.0 * 7.0).section == 0);
}

TEST_CASE("SampleCodec caches encoded FLAC blobs across repeated captures and prunes expired samples", "[processor][state]") {
    Engine engine;
    SampleEncodeCache cache;

    std::vector<float> audioA(512);
    for (size_t i = 0; i < audioA.size(); ++i)
        audioA[i] = 0.5f * std::sin(0.1f * static_cast<float>(i));
    auto sampleA = makeSample("kick", "kick.wav", 44100.0, { audioA });
    engine.setSample(0, sampleA);

    const auto firstTree = makeSampleFiles(engine, cache);
    REQUIRE(firstTree.getNumChildren() == 2);
    REQUIRE(cache.entries.size() == 1);
    const auto cachedText = cache.entries.front().base64Flac;
    REQUIRE(cachedText.isNotEmpty());

    const auto secondTree = makeSampleFiles(engine, cache);
    REQUIRE(cache.entries.size() == 1);
    CHECK(secondTree.getChildWithName("Blob").getProperty("data").toString() == cachedText);

    std::vector<float> audioB(512, 0.25f);
    auto sampleB = makeSample("snare", "snare.wav", 44100.0, { audioB });
    sampleA.reset();
    engine.setSample(0, sampleB);
    engine.collectGarbage();

    // Audio thread must process one block after retirement before collectGarbage can free sampleA.
    std::vector<float> dummyL(16, 0.0f);
    std::vector<float> dummyR(16, 0.0f);
    engine.process(dummyL.data(), dummyR.data(), 16, {});
    engine.collectGarbage();

    const auto thirdTree = makeSampleFiles(engine, cache);
    REQUIRE(cache.entries.size() == 1);
    CHECK(cache.entries.front().owner.lock() == sampleB);
    CHECK(thirdTree.getChildWithName("Blob").getProperty("data").toString() != cachedText);
}

TEST_CASE("SampleCodec restore populates contentKey in encode cache", "[processor][state]") {
    Engine source;
    SampleEncodeCache cache;
    std::vector<float> audio(256, 0.4f);
    source.setSample(0, makeSample("rim", "rim.wav", 44100.0, { audio }));
    const auto filesTree = makeSampleFiles(source, cache);

    Engine dest;
    SampleEncodeCache restoredCache;
    restoreSampleFiles(filesTree, dest, restoredCache);

    REQUIRE(restoredCache.entries.size() == 1);
    CHECK(restoredCache.entries.front().contentKey.isNotEmpty());
    CHECK(restoredCache.entries.front().base64Flac.isNotEmpty());
}

TEST_CASE("SampleCodec persists embedded loop BPM across FLAC session save and restore", "[processor][state][bpm]") {
    Engine source;
    SampleEncodeCache cache;
    std::vector<float> audio(22050, 0.25f); // 0.5 s at 44.1 kHz (duration alone would infer 120 BPM)
    source.setSample(0, makeSample("acid_break", "acid_break.wav", 44100.0, { audio }, nullptr, 132.5));
    REQUIRE(std::abs(source.sample(0)->detectedBpm - 132.5) < 1e-4);

    const auto filesTree = makeSampleFiles(source, cache);

    Engine dest;
    SampleEncodeCache restoredCache;
    restoreSampleFiles(filesTree, dest, restoredCache);

    REQUIRE(dest.sample(0) != nullptr);
    CHECK(std::abs(dest.sample(0)->detectedBpm - 132.5) < 1e-4);
}
