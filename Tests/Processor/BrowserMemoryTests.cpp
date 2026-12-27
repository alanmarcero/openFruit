#include <catch2/catch_test_macros.hpp>

#include "Processor/BrowserMemory.h"
#include "Processor/SlotBrowser.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>

using openfruit::BrowserMemory;
using openfruit::SlotBrowser;

namespace {

juce::File makeTempDir(const juce::String& name) {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());
    return dir;
}

void writeTinyWav(const juce::File& file) {
    juce::WavAudioFormat format;
    std::unique_ptr<juce::FileOutputStream> stream(file.createOutputStream());
    REQUIRE(stream != nullptr);
    std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(), 44100.0, 1, 16, {}, 0));
    REQUIRE(writer != nullptr);
    stream.release(); // owned by the writer
    juce::AudioBuffer<float> buffer(1, 2205);
    buffer.clear();
    REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

} // namespace

TEST_CASE("BrowserMemory lists recent folders newest first without duplicates", "[BrowserMemory]") {
    const auto root = makeTempDir("openfruit-memory-recent");
    BrowserMemory memory;
    const auto a = root.getChildFile("a");
    const auto b = root.getChildFile("b");
    REQUIRE(a.createDirectory());
    REQUIRE(b.createDirectory());

    memory.noteVisited(a);
    memory.noteVisited(b);
    memory.noteVisited(a);
    REQUIRE(memory.recent().size() == 2);
    CHECK(memory.recent()[0] == a.getFullPathName());
    CHECK(memory.recent()[1] == b.getFullPathName());

    memory.noteVisited(root.getChildFile("missing")); // not a folder: ignored
    CHECK(memory.recent().size() == 2);

    for (int i = 0; i < BrowserMemory::kMaxRecent + 5; ++i) {
        const auto dir = root.getChildFile("extra" + juce::String(i));
        REQUIRE(dir.createDirectory());
        memory.noteVisited(dir);
    }
    CHECK(static_cast<int>(memory.recent().size()) == BrowserMemory::kMaxRecent);

    memory.clearRecent();
    CHECK(memory.recent().empty());
    root.deleteRecursively();
}

TEST_CASE("BrowserMemory skips folders that are gone when picking the last one", "[BrowserMemory]") {
    const auto root = makeTempDir("openfruit-memory-last");
    BrowserMemory memory;
    const auto kept = root.getChildFile("kept");
    const auto gone = root.getChildFile("gone");
    REQUIRE(kept.createDirectory());
    REQUIRE(gone.createDirectory());
    memory.noteVisited(kept);
    memory.noteVisited(gone);
    CHECK(memory.lastExistingFolder() == gone);
    REQUIRE(gone.deleteRecursively());
    CHECK(memory.lastExistingFolder() == kept);
    root.deleteRecursively();
}

TEST_CASE("BrowserMemory pins folders and keeps its settings in a shared file", "[BrowserMemory]") {
    const auto root = makeTempDir("openfruit-memory-file");
    const auto file = root.getChildFile("browser-memory.txt");
    const auto drums = root.getChildFile("drums");
    const auto bass = root.getChildFile("bass");
    REQUIRE(drums.createDirectory());
    REQUIRE(bass.createDirectory());

    {
        BrowserMemory memory(file);
        memory.setPinned(drums, true);
        memory.noteVisited(bass);
        memory.setSortMode(3);
        memory.setAutoplay(false);
        memory.setLevelMatch(false);
        CHECK(memory.isPinned(drums));
    }
    BrowserMemory reopened(file);
    CHECK(reopened.isPinned(drums));
    CHECK_FALSE(reopened.isPinned(bass));
    REQUIRE(reopened.recent().size() == 1);
    CHECK(reopened.recent()[0] == bass.getFullPathName());
    CHECK(reopened.sortMode() == 3);
    CHECK_FALSE(reopened.autoplay());
    CHECK_FALSE(reopened.levelMatch());

    // Two plugin instances share the file: a change in one is kept when the other changes something.
    BrowserMemory first(file);
    BrowserMemory second(file);
    first.noteVisited(drums);
    second.noteVisited(bass);
    BrowserMemory merged(file);
    REQUIRE(merged.recent().size() == 2);
    CHECK(merged.recent()[0] == bass.getFullPathName());
    CHECK(merged.recent()[1] == drums.getFullPathName());

    reopened.setPinned(drums, false);
    CHECK_FALSE(BrowserMemory(file).isPinned(drums));
    root.deleteRecursively();
}

TEST_CASE("SlotBrowser steps through a slot's filtered list and wraps", "[SlotBrowser]") {
    const auto dir = makeTempDir("openfruit-slot-browser");
    for (const char* name : { "a_kick.wav", "b_snare.wav", "c_kick_long.wav" })
        writeTinyWav(dir.getChildFile(name));
    const auto path = [&](const char* name) { return dir.getChildFile(name).getFullPathName().toStdString(); };

    openfruit::engine::ToneCache cache(dir.getChildFile("tone-cache.tsv").getFullPathName().toStdString());
    const auto cacheTone = [&](const char* name, int midiNote) {
        const auto stamp = openfruit::engine::fileStamp(path(name));
        REQUIRE(stamp.has_value());
        openfruit::engine::ToneAnalysis tone;
        tone.midiNote = midiNote;
        tone.durationSeconds = 0.05;
        cache.put(path(name), *stamp, tone);
    };
    cacheTone("a_kick.wav", 36);       // C
    cacheTone("b_snare.wav", 38);      // D
    cacheTone("c_kick_long.wav", 48);  // C, another octave

    SlotBrowser browser(cache);
    auto& state = browser.state(0);
    state.folder = dir;
    state.sortMode = static_cast<int>(openfruit::SampleSort::Name);
    constexpr int kDefaultSort = 1;

    SECTION("no filters: next, previous and wrap-around") {
        CHECK(browser.neighbour(0, path("a_kick.wav"), 1, kDefaultSort, {}) == dir.getChildFile("b_snare.wav"));
        CHECK(browser.neighbour(0, path("c_kick_long.wav"), 1, kDefaultSort, {}) == dir.getChildFile("a_kick.wav"));
        CHECK(browser.neighbour(0, path("a_kick.wav"), -1, kDefaultSort, {}) == dir.getChildFile("c_kick_long.wav"));
    }

    SECTION("the search filter applies to stepping") {
        state.query = "kick";
        CHECK(browser.neighbour(0, path("a_kick.wav"), 1, kDefaultSort, {}) == dir.getChildFile("c_kick_long.wav"));
        CHECK(browser.listedCount(0) == 2);
    }

    SECTION("the tone filter applies to stepping and ignores the octave") {
        state.pitchClass = 0;
        CHECK(browser.neighbour(0, path("a_kick.wav"), 1, kDefaultSort, {}) == dir.getChildFile("c_kick_long.wav"));
        state.pitchClass = 2;
        CHECK(browser.neighbour(0, path("a_kick.wav"), 1, kDefaultSort, {}) == dir.getChildFile("b_snare.wav"));
        CHECK(browser.neighbour(0, path("a_kick.wav"), -1, kDefaultSort, {}) == dir.getChildFile("b_snare.wav"));
    }

    SECTION("a current sample outside the list enters at the first or last entry") {
        state.query = "snare";
        CHECK(browser.neighbour(0, path("a_kick.wav"), 1, kDefaultSort, {}) == dir.getChildFile("b_snare.wav"));
        state.query = "kick";
        CHECK(browser.neighbour(0, path("b_snare.wav"), -1, kDefaultSort, {}) == dir.getChildFile("c_kick_long.wav"));
        state.query = "nothing like this";
        CHECK_FALSE(browser.neighbour(0, path("a_kick.wav"), 1, kDefaultSort, {}).exists());
    }

    SECTION("slots keep separate folders and filters") {
        state.query = "kick";
        CHECK(browser.state(1).query.isEmpty());
        CHECK(browser.state(1).folder == juce::File());
        // A slot with no folder of its own steps through the folder of its current sample.
        CHECK(browser.neighbour(1, path("a_kick.wav"), 1, static_cast<int>(openfruit::SampleSort::Name), {})
              == dir.getChildFile("b_snare.wav"));
    }

    dir.deleteRecursively();
}
