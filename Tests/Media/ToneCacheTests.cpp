#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "ToneCache.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

using namespace openfruit::engine;

namespace {

ToneAnalysis makeTone(double freqHz, const std::string& noteName, int midiNote, double durationSec, bool clear) {
    ToneAnalysis tone {};
    tone.dominantFrequencyHz = freqHz;
    tone.noteName = noteName;
    tone.midiNote = midiNote;
    tone.durationSeconds = durationSec;
    tone.durationSamples = static_cast<int64_t>(durationSec * 44100.0);
    tone.peakAmplitude = 0.95f;
    tone.rmsAmplitude = 0.65f;
    tone.hasClearTone = clear;
    return tone;
}

} // namespace

TEST_CASE("ToneCache inserts, retrieves, misses on changed stamp, and clears", "[ToneCache]") {
    const auto tempFile = std::filesystem::temp_directory_path() / "openfruit_test_basic_cache.tsv";
    std::filesystem::remove(tempFile);

    ToneCache cache(tempFile);
    REQUIRE(cache.size() == 0);

    const auto tone = makeTone(440.0, "A4", 69, 1.25, true);
    const FileStamp stamp { 1700000000, 102400 };
    cache.put("/samples/kick01.wav", stamp, tone);
    REQUIRE(cache.size() == 1);

    const auto hit = cache.get("/samples/kick01.wav", stamp);
    REQUIRE(hit.has_value());
    REQUIRE(hit->noteName == "A4");
    REQUIRE(hit->midiNote == 69);
    REQUIRE_THAT(hit->durationSeconds, Catch::Matchers::WithinAbs(1.25, 0.001));

    REQUIRE_FALSE(cache.get("/samples/kick01.wav", { 1700000050, 102400 }).has_value());
    REQUIRE_FALSE(cache.get("/samples/kick01.wav", { 1700000000, 102401 }).has_value());

    cache.clear();
    REQUIRE(cache.size() == 0);
    REQUIRE_FALSE(cache.get("/samples/kick01.wav", stamp).has_value());
}

TEST_CASE("ToneCache serializes to TSV v2 and reloads", "[ToneCache]") {
    const auto tempFile = std::filesystem::temp_directory_path() / "openfruit_test_disk_cache.tsv";
    std::filesystem::remove(tempFile);

    ToneCache writer(tempFile);
    const FileStamp stamp { 1600000000, 44100 };
    writer.put("/samples/bass.wav", stamp, makeTone(130.8, "C3", 48, 0.5, true));
    REQUIRE(writer.save());

    ToneCache reader(tempFile);
    REQUIRE(reader.load());
    REQUIRE(reader.size() == 1);

    const auto loaded = reader.get("/samples/bass.wav", stamp);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->dominantFrequencyHz == 130.8);
    REQUIRE(loaded->durationSeconds == 0.5);
    REQUIRE(loaded->peakAmplitude == 0.95f);
    REQUIRE(loaded->rmsAmplitude == 0.65f);
    REQUIRE(loaded->noteName == "C3");
    REQUIRE(loaded->midiNote == 48);
    REQUIRE(loaded->hasClearTone);

    std::filesystem::remove(tempFile);
}

TEST_CASE("ToneCache preserves Windows backslash paths across repeated save and load cycles", "[ToneCache]") {
    const auto tempFile = std::filesystem::temp_directory_path() / "openfruit_test_winpath_cache.tsv";
    std::filesystem::remove(tempFile);

    const std::string winPath = R"(C:\Samples\Drums\Kick_01.wav)";
    const FileStamp stamp { 1700000001, 12345 };

    ToneCache initial(tempFile);
    initial.put(winPath, stamp, makeTone(55.0, "A1", 33, 0.4, true));
    REQUIRE(initial.save());
    const auto firstSize = std::filesystem::file_size(tempFile);

    for (int cycle = 0; cycle < 6; ++cycle) {
        INFO("Cycle " << cycle);
        ToneCache reloaded(tempFile);
        REQUIRE(reloaded.load());
        REQUIRE(reloaded.size() == 1);
        const auto found = reloaded.get(winPath, stamp);
        REQUIRE(found.has_value());
        REQUIRE(found->noteName == "A1");
        REQUIRE(reloaded.save());
        REQUIRE(std::filesystem::file_size(tempFile) == firstSize);
    }

    std::filesystem::remove(tempFile);
}

TEST_CASE("ToneCache merge-on-save keeps other instances entries while clear-then-save wipes disk", "[ToneCache]") {
    const auto tempFile = std::filesystem::temp_directory_path() / "openfruit_test_merge_cache.tsv";
    std::filesystem::remove(tempFile);

    const FileStamp stampA { 1700000010, 2000 };
    const FileStamp stampB { 1700000020, 3000 };

    ToneCache instanceA(tempFile);
    instanceA.put("kick.wav", stampA, makeTone(55.0, "A1", 33, 0.3, true));
    REQUIRE(instanceA.save());

    ToneCache instanceB(tempFile);
    instanceB.put("snare.wav", stampB, makeTone(220.0, "A3", 57, 0.2, true));
    REQUIRE(instanceB.save());

    ToneCache verifier(tempFile);
    REQUIRE(verifier.load());
    REQUIRE(verifier.size() == 2);
    REQUIRE(verifier.get("kick.wav", stampA).has_value());
    REQUIRE(verifier.get("snare.wav", stampB).has_value());

    verifier.clear();
    REQUIRE(verifier.save());

    ToneCache afterClear(tempFile);
    REQUIRE(afterClear.load());
    REQUIRE(afterClear.size() == 0);

    std::filesystem::remove(tempFile);

    const auto defaultPath = ToneCache::defaultFile();
    REQUIRE(defaultPath.filename() == "tone-cache.tsv");
    REQUIRE(defaultPath.parent_path().filename() == "openFruit");
}

TEST_CASE("ToneCache sanitizes NaN and Inf fields and splits rows strictly on tabs", "[ToneCache]") {
    const auto tempFile = std::filesystem::temp_directory_path() / "openfruit_test_nan_cache.tsv";
    std::filesystem::remove(tempFile);

    ToneAnalysis corruptTone {};
    corruptTone.dominantFrequencyHz = std::numeric_limits<double>::quiet_NaN();
    corruptTone.noteName = "C 4";
    corruptTone.midiNote = 60;
    corruptTone.detuneCents = -12;
    corruptTone.durationSeconds = std::numeric_limits<double>::infinity();
    corruptTone.durationSamples = 1024;
    corruptTone.peakAmplitude = -std::numeric_limits<float>::infinity();
    corruptTone.rmsAmplitude = std::numeric_limits<float>::quiet_NaN();
    corruptTone.hasClearTone = true;

    const FileStamp stamp { 1700000100, 4096 };
    ToneCache writer(tempFile);
    writer.put(R"(C:\My Samples\Kick 01.wav)", stamp, corruptTone);
    REQUIRE(writer.save());

    std::string rawText;
    {
        std::ifstream rawInput(tempFile, std::ios::binary);
        std::ostringstream rawStream;
        rawStream << rawInput.rdbuf();
        rawText = rawStream.str();
    }
    std::ranges::transform(rawText, rawText.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    REQUIRE(rawText.find("nan") == std::string::npos);
    REQUIRE(rawText.find("inf") == std::string::npos);

    ToneCache reader(tempFile);
    REQUIRE(reader.load());
    REQUIRE(reader.size() == 1);

    const auto loaded = reader.get(R"(C:\My Samples\Kick 01.wav)", stamp);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->dominantFrequencyHz == 0.0);
    REQUIRE(loaded->durationSeconds == 0.0);
    REQUIRE(loaded->peakAmplitude == 0.0f);
    REQUIRE(loaded->rmsAmplitude == 0.0f);
    REQUIRE(loaded->noteName == "C 4");
    REQUIRE(loaded->midiNote == 60);
    REQUIRE(loaded->detuneCents == -12);
    REQUIRE(loaded->durationSamples == 1024);
    REQUIRE(loaded->hasClearTone);

    std::filesystem::remove(tempFile);
}
