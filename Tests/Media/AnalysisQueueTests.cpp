#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "AnalysisQueue.h"
#include "ToneCache.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <numbers>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace openfruit::engine;

namespace {

std::string writeSineWav(const juce::File& file, double freqHz, int numFrames) {
    constexpr int sampleRate = 44100;
    juce::AudioBuffer<float> buffer(1, numFrames);
    for (int i = 0; i < numFrames; ++i) {
        const double phase = 2.0 * std::numbers::pi * freqHz * static_cast<double>(i) / sampleRate;
        buffer.setSample(0, i, 0.5f * static_cast<float>(std::sin(phase)));
    }

    file.deleteFile();
    std::unique_ptr<juce::OutputStream> stream(file.createOutputStream());
    REQUIRE(stream != nullptr);

    juce::WavAudioFormat wav;
    const auto options = juce::AudioFormatWriterOptions {}
                             .withSampleRate(sampleRate)
                             .withNumChannels(1)
                             .withBitsPerSample(16);
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream, options));
    REQUIRE(writer != nullptr);
    REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, numFrames));
    writer.reset();
    return file.getFullPathName().toStdString();
}

bool waitUntilIdle(const AnalysisQueue& queue, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!queue.isIdle() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return queue.isIdle();
}

} // namespace

TEST_CASE("AnalysisQueue serves cached entries and analyzes fresh files without caching unreadable ones",
          "[AnalysisQueue]") {
    const juce::File tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("openfruit_analysis_queue_tests");
    tempDir.deleteRecursively();
    REQUIRE(tempDir.createDirectory());

    const std::string freshWav = writeSineWav(tempDir.getChildFile("a4.wav"), 440.0, 22050);
    const std::string cachedWav = writeSineWav(tempDir.getChildFile("cached_c4.wav"), 261.63, 11025);
    const juce::File badFile = tempDir.getChildFile("corrupt.wav");
    REQUIRE(badFile.replaceWithText("not a wav"));
    const std::string badPath = badFile.getFullPathName().toStdString();

    ToneCache cache(tempDir.getChildFile("cache.tsv").getFullPathName().toStdString());
    const auto cachedStamp = fileStamp(cachedWav);
    REQUIRE(cachedStamp.has_value());

    ToneAnalysis preCached {};
    preCached.dominantFrequencyHz = 777.0;
    preCached.noteName = "G5";
    preCached.midiNote = 79;
    preCached.hasClearTone = true;
    cache.put(cachedWav, *cachedStamp, preCached);

    std::mutex resultsMutex;
    std::condition_variable resultsCv;
    std::unordered_map<std::string, ToneAnalysis> results;

    {
        AnalysisQueue queue(cache);
        queue.queue({ cachedWav, freshWav, badPath }, [&](const std::string& path, const ToneAnalysis& tone) {
            {
                const std::lock_guard<std::mutex> lock(resultsMutex);
                results[path] = tone;
            }
            resultsCv.notify_all();
        });

        std::unique_lock<std::mutex> lock(resultsMutex);
        const bool completed = resultsCv.wait_for(lock, std::chrono::seconds(5), [&] {
            return results.size() == 3;
        });
        REQUIRE(completed);
        REQUIRE(waitUntilIdle(queue, std::chrono::seconds(1)));
    }

    REQUIRE(results.at(cachedWav).noteName == "G5");
    REQUIRE_THAT(results.at(cachedWav).dominantFrequencyHz, Catch::Matchers::WithinAbs(777.0, 0.01));

    REQUIRE(results.at(freshWav).hasClearTone);
    REQUIRE(results.at(freshWav).noteName == "A4");
    REQUIRE(results.at(freshWav).durationSamples == 22050);

    const auto freshStamp = fileStamp(freshWav);
    REQUIRE(freshStamp.has_value());
    REQUIRE(cache.get(freshWav, *freshStamp).has_value());

    REQUIRE_FALSE(results.at(badPath).hasClearTone);
    REQUIRE(results.at(badPath).noteName == "C3");
    const auto badStamp = fileStamp(badPath);
    REQUIRE(badStamp.has_value());
    REQUIRE_FALSE(cache.get(badPath, *badStamp).has_value());

    tempDir.deleteRecursively();
}

TEST_CASE("AnalysisQueue queue replaces pending work cleanly", "[AnalysisQueue]") {
    const juce::File tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("openfruit_analysis_queue_replace");
    tempDir.deleteRecursively();
    REQUIRE(tempDir.createDirectory());

    std::vector<std::string> firstBatch;
    for (int i = 0; i < 12; ++i) {
        firstBatch.push_back(writeSineWav(tempDir.getChildFile("first_" + juce::String(i) + ".wav"), 220.0, 22050));
    }
    const std::string replacementWav = writeSineWav(tempDir.getChildFile("replacement.wav"), 440.0, 22050);

    ToneCache cache(tempDir.getChildFile("cache.tsv").getFullPathName().toStdString());

    std::mutex resultsMutex;
    std::condition_variable resultsCv;
    bool firstEntered = false;
    bool allowProceed = false;
    int firstCount = 0;
    std::vector<std::string> replacementResults;

    {
        AnalysisQueue queue(cache);
        queue.queue(firstBatch, [&](const std::string&, const ToneAnalysis&) {
            std::unique_lock<std::mutex> lock(resultsMutex);
            ++firstCount;
            if (!firstEntered) {
                firstEntered = true;
                resultsCv.notify_all();
                resultsCv.wait_for(lock, std::chrono::seconds(5), [&] { return allowProceed; });
            }
            resultsCv.notify_all();
        });

        {
            std::unique_lock<std::mutex> lock(resultsMutex);
            REQUIRE(resultsCv.wait_for(lock, std::chrono::seconds(5), [&] {
                return firstEntered;
            }));
        }

        queue.queue({ replacementWav }, [&](const std::string& path, const ToneAnalysis&) {
            {
                const std::lock_guard<std::mutex> lock(resultsMutex);
                replacementResults.push_back(path);
            }
            resultsCv.notify_all();
        });

        {
            const std::lock_guard<std::mutex> lock(resultsMutex);
            allowProceed = true;
        }
        resultsCv.notify_all();

        std::unique_lock<std::mutex> lock(resultsMutex);
        const bool finished = resultsCv.wait_for(lock, std::chrono::seconds(5), [&] {
            return !replacementResults.empty();
        });
        REQUIRE(finished);
        REQUIRE(waitUntilIdle(queue, std::chrono::seconds(1)));
        REQUIRE(firstCount == 1);
    }

    REQUIRE(replacementResults.size() == 1);
    REQUIRE(replacementResults[0] == replacementWav);

    tempDir.deleteRecursively();
}

TEST_CASE("AnalysisQueue does not invoke superseded callbacks after clear", "[AnalysisQueue]") {
    const juce::File tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("openfruit_analysis_queue_clear");
    tempDir.deleteRecursively();
    REQUIRE(tempDir.createDirectory());

    std::vector<std::string> batch;
    for (int i = 0; i < 5; ++i) {
        batch.push_back(writeSineWav(tempDir.getChildFile("item_" + juce::String(i) + ".wav"), 330.0, 11025));
    }

    ToneCache cache(tempDir.getChildFile("cache.tsv").getFullPathName().toStdString());
    std::mutex mutex;
    std::condition_variable cv;
    bool firstEntered = false;
    bool allowProceed = false;
    int callbackCount = 0;

    {
        AnalysisQueue queue(cache);
        queue.queue(batch, [&](const std::string&, const ToneAnalysis&) {
            std::unique_lock<std::mutex> lock(mutex);
            ++callbackCount;
            if (!firstEntered) {
                firstEntered = true;
                cv.notify_all();
                cv.wait_for(lock, std::chrono::seconds(5), [&] { return allowProceed; });
            }
            cv.notify_all();
        });

        {
            std::unique_lock<std::mutex> lock(mutex);
            REQUIRE(cv.wait_for(lock, std::chrono::seconds(5), [&] { return firstEntered; }));
        }

        queue.clear();

        {
            const std::lock_guard<std::mutex> lock(mutex);
            allowProceed = true;
        }
        cv.notify_all();

        REQUIRE(waitUntilIdle(queue, std::chrono::seconds(1)));
    }

    REQUIRE(callbackCount == 1);
    tempDir.deleteRecursively();
}
