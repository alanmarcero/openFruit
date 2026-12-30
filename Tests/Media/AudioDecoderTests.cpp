#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "AudioDecoder.h"
#include "PitchAnalyzer.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

using namespace openfruit::engine;

namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;

void writeU16LE(uint8_t* dst, uint16_t value) {
    dst[0] = static_cast<uint8_t>(value & 0xffu);
    dst[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
}

void writeU32LE(uint8_t* dst, uint32_t value) {
    dst[0] = static_cast<uint8_t>(value & 0xffu);
    dst[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
    dst[2] = static_cast<uint8_t>((value >> 16) & 0xffu);
    dst[3] = static_cast<uint8_t>((value >> 24) & 0xffu);
}

void writeU16BE(uint8_t* dst, uint16_t value) {
    dst[0] = static_cast<uint8_t>((value >> 8) & 0xffu);
    dst[1] = static_cast<uint8_t>(value & 0xffu);
}

void writeU32BE(uint8_t* dst, uint32_t value) {
    dst[0] = static_cast<uint8_t>((value >> 24) & 0xffu);
    dst[1] = static_cast<uint8_t>((value >> 16) & 0xffu);
    dst[2] = static_cast<uint8_t>((value >> 8) & 0xffu);
    dst[3] = static_cast<uint8_t>(value & 0xffu);
}

std::string writeJuceTestAudio(const juce::File& directory,
                               juce::AudioFormat& format,
                               const juce::String& fileName,
                               const juce::AudioBuffer<float>& source,
                               int sampleRate) {
    const juce::File target = directory.getChildFile(fileName);
    target.deleteFile();
    std::unique_ptr<juce::OutputStream> stream(target.createOutputStream());
    REQUIRE(stream != nullptr);

    const auto options = juce::AudioFormatWriterOptions {}
                             .withSampleRate(sampleRate)
                             .withNumChannels(source.getNumChannels())
                             .withBitsPerSample(16);
    std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream, options));
    REQUIRE(writer != nullptr);
    REQUIRE(writer->writeFromAudioSampleBuffer(source, 0, source.getNumSamples()));
    writer.reset();
    return target.getFullPathName().toStdString();
}

} // namespace

TEST_CASE("isSupportedAudioFile checks the 20 supported extensions case-insensitively", "[AudioDecoder]") {
    REQUIRE(isSupportedAudioFile("kick.wav"));
    REQUIRE(isSupportedAudioFile("kick.WAV"));
    REQUIRE(isSupportedAudioFile("loop.bwf"));
    REQUIRE(isSupportedAudioFile("lead.aif"));
    REQUIRE(isSupportedAudioFile("loop.AIFF"));
    REQUIRE(isSupportedAudioFile("compressed.aifc"));
    REQUIRE(isSupportedAudioFile("bass.mp3"));
    REQUIRE(isSupportedAudioFile("chord.flac"));
    REQUIRE(isSupportedAudioFile("pad.ogg"));
    REQUIRE(isSupportedAudioFile("pad.oga"));
    REQUIRE(isSupportedAudioFile("vocal.m4a"));
    REQUIRE(isSupportedAudioFile("perc.aac"));
    REQUIRE(isSupportedAudioFile("clip.mp4"));
    REQUIRE(isSupportedAudioFile("ring.m4r"));
    REQUIRE(isSupportedAudioFile("apple_loop.caf"));
    REQUIRE(isSupportedAudioFile("lossless.alac"));
    REQUIRE(isSupportedAudioFile("synth.wma"));
    REQUIRE(isSupportedAudioFile("fx.opus"));
    REQUIRE(isSupportedAudioFile("sun.au"));
    REQUIRE(isSupportedAudioFile("next.snd"));
    REQUIRE(isSupportedAudioFile("pack.wv"));

    REQUIRE_FALSE(isSupportedAudioFile("readme.txt"));
    REQUIRE_FALSE(isSupportedAudioFile("no_extension"));
    REQUIRE_FALSE(isSupportedAudioFile("/folder.wav/readme"));
    REQUIRE_FALSE(isSupportedAudioFile(""));
}

TEST_CASE("decodeAudioMemory decodes WAVE_FORMAT_EXTENSIBLE with partial frame cap", "[AudioDecoder]") {
    constexpr int sampleRate = 44100;
    constexpr int numFrames = 8192;
    constexpr uint32_t dataBytes = numFrames * 2;
    constexpr uint32_t fmtBytes = 40;
    std::vector<uint8_t> wavExt(12 + 8 + fmtBytes + 8 + dataBytes, 0);

    std::memcpy(wavExt.data(), "RIFF", 4);
    writeU32LE(wavExt.data() + 4, static_cast<uint32_t>(wavExt.size() - 8));
    std::memcpy(wavExt.data() + 8, "WAVEfmt ", 8);
    writeU32LE(wavExt.data() + 16, fmtBytes);

    writeU16LE(wavExt.data() + 20, 0xFFFE);
    writeU16LE(wavExt.data() + 22, 1);
    writeU32LE(wavExt.data() + 24, sampleRate);
    writeU32LE(wavExt.data() + 28, sampleRate * 2);
    writeU16LE(wavExt.data() + 32, 2);
    writeU16LE(wavExt.data() + 34, 16);
    writeU16LE(wavExt.data() + 36, 22);
    writeU16LE(wavExt.data() + 38, 16);
    writeU16LE(wavExt.data() + 44, 1);

    std::memcpy(wavExt.data() + 60, "data", 4);
    writeU32LE(wavExt.data() + 64, dataBytes);

    for (int i = 0; i < numFrames; ++i) {
        const double sine = std::sin(kTwoPi * 440.0 * static_cast<double>(i) / sampleRate);
        const auto pcm = static_cast<uint16_t>(static_cast<int16_t>(sine * 30000.0));
        writeU16LE(wavExt.data() + 68 + static_cast<size_t>(i) * 2, pcm);
    }

    const auto decoded = decodeAudioMemory(wavExt.data(), wavExt.size(), 4096);

    REQUIRE(decoded.has_value());
    REQUIRE(decoded->totalFrames == numFrames);
    REQUIRE(decoded->channels.size() == 1);
    REQUIRE(decoded->channels[0].size() == 4096);

    const auto tone = analyzeTone(decoded->channels[0].data(),
                                  static_cast<int64_t>(decoded->channels[0].size()),
                                  decoded->sampleRate);
    REQUIRE(tone.hasClearTone);
    REQUIRE(tone.noteName == "A4");
}

TEST_CASE("decodeAudioMemory decodes AIFC fl32 and sanitizes non-finite samples", "[AudioDecoder]") {
    constexpr uint32_t commSize = 22;
    constexpr uint32_t ssndPayloadBytes = 8 + 2 * 4;
    std::vector<uint8_t> aifc(12 + 8 + commSize + 8 + ssndPayloadBytes, 0);

    std::memcpy(aifc.data(), "FORM", 4);
    writeU32BE(aifc.data() + 4, static_cast<uint32_t>(aifc.size() - 8));
    std::memcpy(aifc.data() + 8, "AIFC", 4);

    std::memcpy(aifc.data() + 12, "COMM", 4);
    writeU32BE(aifc.data() + 16, commSize);
    writeU16BE(aifc.data() + 20, 1);
    writeU32BE(aifc.data() + 22, 2);
    writeU16BE(aifc.data() + 26, 32);
    // 44100 Hz as 80-bit IEEE 754 extended: exp = 16383 + 15 = 0x400E, mantissa = 44100 << 16 = 0xAC440000.
    constexpr std::array<uint8_t, 10> kRate44100 { 0x40, 0x0E, 0xAC, 0x44, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    std::memcpy(aifc.data() + 28, kRate44100.data(), kRate44100.size());
    std::memcpy(aifc.data() + 38, "fl32", 4);

    std::memcpy(aifc.data() + 42, "SSND", 4);
    writeU32BE(aifc.data() + 46, ssndPayloadBytes);

    const float validSample = 0.5f;
    const float nanSample = std::numeric_limits<float>::quiet_NaN();
    uint32_t bits0 = 0;
    uint32_t bits1 = 0;
    std::memcpy(&bits0, &validSample, sizeof(float));
    std::memcpy(&bits1, &nanSample, sizeof(float));
    writeU32BE(aifc.data() + 58, bits0);
    writeU32BE(aifc.data() + 62, bits1);

    const auto decoded = decodeAudioMemory(aifc.data(), aifc.size());

    REQUIRE(decoded.has_value());
    REQUIRE(decoded->sampleRate == 44100.0);
    REQUIRE(decoded->totalFrames == 2);
    REQUIRE(decoded->channels.size() == 1);
    REQUIRE_THAT(decoded->channels[0][0], Catch::Matchers::WithinAbs(0.5f, 1e-6f));
    REQUIRE(decoded->channels[0][1] == 0.0f);
}

TEST_CASE("decodeAudioMemory decodes RF64 ds64 WAVE and AIFC sowt buffers", "[AudioDecoder]") {
    SECTION("RF64 ds64 16-bit PCM") {
        constexpr uint32_t ds64Size = 28;
        constexpr uint32_t fmtSize = 16;
        constexpr uint32_t dataBytes = 4;
        std::vector<uint8_t> rf64(12 + 8 + ds64Size + 8 + fmtSize + 8 + dataBytes, 0);

        std::memcpy(rf64.data(), "RF64", 4);
        writeU32LE(rf64.data() + 4, 0xFFFFFFFFu);
        std::memcpy(rf64.data() + 8, "WAVE", 4);

        std::memcpy(rf64.data() + 12, "ds64", 4);
        writeU32LE(rf64.data() + 16, ds64Size);
        writeU32LE(rf64.data() + 28, dataBytes);

        const size_t fmtOffset = 12 + 8 + ds64Size;
        std::memcpy(rf64.data() + fmtOffset, "fmt ", 4);
        writeU32LE(rf64.data() + fmtOffset + 4, fmtSize);
        writeU16LE(rf64.data() + fmtOffset + 8, 1);
        writeU16LE(rf64.data() + fmtOffset + 10, 1);
        writeU32LE(rf64.data() + fmtOffset + 12, 48000);
        writeU32LE(rf64.data() + fmtOffset + 16, 96000);
        writeU16LE(rf64.data() + fmtOffset + 20, 2);
        writeU16LE(rf64.data() + fmtOffset + 22, 16);

        const size_t dataOffset = fmtOffset + 8 + fmtSize;
        std::memcpy(rf64.data() + dataOffset, "data", 4);
        writeU32LE(rf64.data() + dataOffset + 4, 0xFFFFFFFFu);
        writeU16LE(rf64.data() + dataOffset + 8, 16384);
        writeU16LE(rf64.data() + dataOffset + 10, static_cast<uint16_t>(static_cast<int16_t>(-16384)));

        const auto decoded = decodeAudioMemory(rf64.data(), rf64.size());
        REQUIRE(decoded.has_value());
        REQUIRE(decoded->sampleRate == 48000.0);
        REQUIRE(decoded->totalFrames == 2);
        REQUIRE_THAT(decoded->channels[0][0], Catch::Matchers::WithinAbs(0.5f, 1e-4f));
        REQUIRE_THAT(decoded->channels[0][1], Catch::Matchers::WithinAbs(-0.5f, 1e-4f));
    }

    SECTION("AIFC sowt little-endian 16-bit PCM") {
        constexpr uint32_t commSize = 22;
        constexpr uint32_t ssndPayload = 8 + 4;
        std::vector<uint8_t> sowt(12 + 8 + commSize + 8 + ssndPayload, 0);

        std::memcpy(sowt.data(), "FORM", 4);
        writeU32BE(sowt.data() + 4, static_cast<uint32_t>(sowt.size() - 8));
        std::memcpy(sowt.data() + 8, "AIFC", 4);

        std::memcpy(sowt.data() + 12, "COMM", 4);
        writeU32BE(sowt.data() + 16, commSize);
        writeU16BE(sowt.data() + 20, 1);
        writeU32BE(sowt.data() + 22, 2);
        writeU16BE(sowt.data() + 26, 16);
        constexpr std::array<uint8_t, 10> kRate44100 { 0x40, 0x0E, 0xAC, 0x44, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
        std::memcpy(sowt.data() + 28, kRate44100.data(), kRate44100.size());
        std::memcpy(sowt.data() + 38, "sowt", 4);

        std::memcpy(sowt.data() + 42, "SSND", 4);
        writeU32BE(sowt.data() + 46, ssndPayload);
        writeU16LE(sowt.data() + 58, 16384);
        writeU16LE(sowt.data() + 60, static_cast<uint16_t>(static_cast<int16_t>(-16384)));

        const auto decoded = decodeAudioMemory(sowt.data(), sowt.size());
        REQUIRE(decoded.has_value());
        REQUIRE(decoded->sampleRate == 44100.0);
        REQUIRE(decoded->totalFrames == 2);
        REQUIRE_THAT(decoded->channels[0][0], Catch::Matchers::WithinAbs(0.5f, 1e-4f));
        REQUIRE_THAT(decoded->channels[0][1], Catch::Matchers::WithinAbs(-0.5f, 1e-4f));
    }
}

TEST_CASE("decodeAudioFile and loadSampleFile handle FLAC, OGG, AIFF, and WAV files", "[AudioDecoder]") {
    const juce::File tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("openfruit_media_decoder_tests");
    tempDir.deleteRecursively();
    REQUIRE(tempDir.createDirectory());

    constexpr int sampleRate = 44100;
    constexpr int numFrames = 4096;
    juce::AudioBuffer<float> source(1, numFrames);
    for (int i = 0; i < numFrames; ++i) {
        source.setSample(0, i, 0.5f * static_cast<float>(std::sin(kTwoPi * 220.0 * i / sampleRate)));
    }

    juce::FlacAudioFormat flacFmt;
    juce::OggVorbisAudioFormat oggFmt;
    juce::AiffAudioFormat aiffFmt;
    juce::WavAudioFormat wavFmt;

    const std::string flacPath = writeJuceTestAudio(tempDir, flacFmt, "test_sample.flac", source, sampleRate);
    const std::string oggPath = writeJuceTestAudio(tempDir, oggFmt, "test_sample.ogg", source, sampleRate);
    const std::string aiffPath = writeJuceTestAudio(tempDir, aiffFmt, "test_sample.aiff", source, sampleRate);
    const std::string wavPath = writeJuceTestAudio(tempDir, wavFmt, "test_sample.wav", source, sampleRate);

    SECTION("FLAC full and partial decode") {
        const auto full = decodeAudioFile(flacPath);
        const auto partial = decodeAudioFile(flacPath, 2048);
        REQUIRE(full.has_value());
        REQUIRE(full->channels.size() == 1);
        REQUIRE(full->sampleRate == sampleRate);
        REQUIRE(full->totalFrames == numFrames);
        REQUIRE(partial.has_value());
        REQUIRE(partial->channels[0].size() == 2048);
        REQUIRE(partial->totalFrames == numFrames);
    }

    SECTION("OGG full and partial decode") {
        const auto full = decodeAudioFile(oggPath);
        const auto partial = decodeAudioFile(oggPath, 2048);
        REQUIRE(full.has_value());
        REQUIRE(full->channels.size() == 1);
        REQUIRE(full->sampleRate == sampleRate);
        REQUIRE(full->totalFrames > 1000);
        REQUIRE(partial.has_value());
        REQUIRE(partial->channels[0].size() == 2048);
    }

    SECTION("AIFF full and partial decode") {
        const auto full = decodeAudioFile(aiffPath);
        const auto partial = decodeAudioFile(aiffPath, 2048);
        REQUIRE(full.has_value());
        REQUIRE(full->channels.size() == 1);
        REQUIRE(full->sampleRate == sampleRate);
        REQUIRE(full->totalFrames == numFrames);
        REQUIRE(partial.has_value());
        REQUIRE(partial->channels[0].size() == 2048);
        REQUIRE(partial->totalFrames == numFrames);
    }

    SECTION("WAV full decode and loadSampleFile metadata") {
        const auto full = decodeAudioFile(wavPath);
        REQUIRE(full.has_value());
        REQUIRE(full->totalFrames == numFrames);

        const auto loaded = loadSampleFile(wavPath);
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->isLoaded);
        REQUIRE(loaded->name == "test_sample");
        REQUIRE(loaded->sourceLabel == wavPath);
        REQUIRE(loaded->numFrames() == numFrames);
        REQUIRE(loaded->tone.hasClearTone);
        REQUIRE_THAT(loaded->tone.dominantFrequencyHz, Catch::Matchers::WithinAbs(220.0, 2.0));
    }

    SECTION("Missing or invalid files fail cleanly") {
        const juce::File corrupt = tempDir.getChildFile("corrupt.wav");
        REQUIRE(corrupt.replaceWithText("not audio data"));
        REQUIRE_FALSE(decodeAudioFile(corrupt.getFullPathName().toStdString()).has_value());
        REQUIRE_FALSE(decodeAudioFile(tempDir.getChildFile("absent.wav").getFullPathName().toStdString()).has_value());
        REQUIRE(loadSampleFile(corrupt.getFullPathName().toStdString()) == nullptr);
    }

    tempDir.deleteRecursively();
}

TEST_CASE("limitPeak lowers only audio above the ceiling", "[Sample][level]") {
    std::vector<std::vector<float>> loud { { 0.8f, -0.4f }, { 0.2f, 0.1f } };
    const float gain = limitPeak(loud, 0.4);
    CHECK_THAT(gain, Catch::Matchers::WithinAbs(0.5, 1e-6));
    CHECK_THAT(loud[0][0], Catch::Matchers::WithinAbs(0.4, 1e-6));
    CHECK_THAT(loud[0][1], Catch::Matchers::WithinAbs(-0.2, 1e-6));
    CHECK_THAT(loud[1][0], Catch::Matchers::WithinAbs(0.1, 1e-6));

    std::vector<std::vector<float>> quiet { { 0.3f, -0.2f } };
    CHECK(limitPeak(quiet, 0.4) == 1.0f);
    CHECK_THAT(quiet[0][0], Catch::Matchers::WithinAbs(0.3, 1e-6));

    std::vector<std::vector<float>> untouched { { 0.9f } };
    CHECK(limitPeak(untouched, 0.0) == 1.0f);
    CHECK_THAT(untouched[0][0], Catch::Matchers::WithinAbs(0.9, 1e-6));

    std::vector<std::vector<float>> silent { { 0.0f, 0.0f } };
    CHECK(limitPeak(silent, 0.4) == 1.0f);
}

TEST_CASE("loadSampleFile lowers a loud file to the peak ceiling and keeps its detected tone", "[AudioDecoder][level]") {
    const juce::File tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("openfruit_media_level_tests");
    tempDir.deleteRecursively();
    REQUIRE(tempDir.createDirectory());

    constexpr int sampleRate = 44100;
    constexpr int numFrames = 22050;
    juce::AudioBuffer<float> source(1, numFrames);
    for (int i = 0; i < numFrames; ++i) {
        source.setSample(0, i, 0.9f * static_cast<float>(std::sin(kTwoPi * 220.0 * i / sampleRate)));
    }
    juce::WavAudioFormat wavFmt;
    const std::string path = writeJuceTestAudio(tempDir, wavFmt, "loud.wav", source, sampleRate);

    const auto peakOf = [](const SamplePtr& sample) {
        float peak = 0.0f;
        for (const auto& channel : sample->channels) {
            for (const float value : channel)
                peak = std::max(peak, std::abs(value));
        }
        return peak;
    };
    const auto plain = loadSampleFile(path);
    const auto leveled = loadSampleFile(path, nullptr, kBrowsedPeakCeiling);
    REQUIRE(plain != nullptr);
    REQUIRE(leveled != nullptr);
    CHECK_THAT(peakOf(plain), Catch::Matchers::WithinAbs(0.9, 0.01));
    CHECK_THAT(peakOf(leveled), Catch::Matchers::WithinAbs(kBrowsedPeakCeiling, 0.01));
    CHECK(leveled->tone.midiNote == plain->tone.midiNote);
    CHECK(leveled->tone.hasClearTone == plain->tone.hasClearTone);

    tempDir.deleteRecursively();
}

TEST_CASE("WAV acid chunk extracts loop tempo, infers from numBeats fallback, and ignores one-shots", "[AudioDecoder][bpm]") {
    const auto buildAcidWav = [](uint32_t acidFlags, uint32_t numBeats, float acidTempo, uint32_t numFrames) {
        constexpr uint32_t fmtSize = 16;
        constexpr uint32_t acidSize = 24;
        const uint32_t dataBytes = numFrames * 2;
        std::vector<uint8_t> wav(12 + 8 + fmtSize + 8 + acidSize + 8 + dataBytes, 0);

        std::memcpy(wav.data(), "RIFF", 4);
        writeU32LE(wav.data() + 4, static_cast<uint32_t>(wav.size() - 8));
        std::memcpy(wav.data() + 8, "WAVE", 4);

        size_t off = 12;
        std::memcpy(wav.data() + off, "fmt ", 4);
        writeU32LE(wav.data() + off + 4, fmtSize);
        writeU16LE(wav.data() + off + 8, 1);
        writeU16LE(wav.data() + off + 10, 1);
        writeU32LE(wav.data() + off + 12, 4000);
        writeU32LE(wav.data() + off + 16, 8000);
        writeU16LE(wav.data() + off + 20, 2);
        writeU16LE(wav.data() + off + 22, 16);
        off += 8 + fmtSize;

        std::memcpy(wav.data() + off, "acid", 4);
        writeU32LE(wav.data() + off + 4, acidSize);
        writeU32LE(wav.data() + off + 8, acidFlags);
        writeU32LE(wav.data() + off + 20, numBeats);
        uint32_t tempoBits = 0;
        std::memcpy(&tempoBits, &acidTempo, sizeof(float));
        writeU32LE(wav.data() + off + 28, tempoBits);
        off += 8 + acidSize;

        std::memcpy(wav.data() + off, "data", 4);
        writeU32LE(wav.data() + off + 4, dataBytes);
        return wav;
    };

    const juce::File tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("openfruit_acid_bpm_tests");
    tempDir.deleteRecursively();
    REQUIRE(tempDir.createDirectory());

    // 1. Explicit acid float tempo (132.5 BPM) on a loop WAV.
    {
        const auto wav = buildAcidWav(0u, 4u, 132.5f, 4000u);
        const auto mem = decodeAudioMemory(wav.data(), wav.size());
        REQUIRE(mem.has_value());
        CHECK_THAT(mem->embeddedBpm, Catch::Matchers::WithinAbs(132.5, 1e-4));

        const juce::File file = tempDir.getChildFile("loop_acid_tempo.wav");
        REQUIRE(file.replaceWithData(wav.data(), wav.size()));
        const auto disk = decodeAudioFile(file.getFullPathName().toStdString());
        REQUIRE(disk.has_value());
        CHECK_THAT(disk->embeddedBpm, Catch::Matchers::WithinAbs(132.5, 1e-4));
    }

    // 2. Zero acid tempo falls back to numBeats / duration (8 beats in 3.75 s = 128.0 BPM).
    {
        const auto wav = buildAcidWav(0u, 8u, 0.0f, 15000u); // 15000 / 4000 Hz = 3.75 s
        const auto mem = decodeAudioMemory(wav.data(), wav.size());
        REQUIRE(mem.has_value());
        CHECK_THAT(mem->embeddedBpm, Catch::Matchers::WithinAbs(128.0, 1e-3));

        const juce::File file = tempDir.getChildFile("loop_acid_beats.wav");
        REQUIRE(file.replaceWithData(wav.data(), wav.size()));
        const auto disk = decodeAudioFile(file.getFullPathName().toStdString());
        REQUIRE(disk.has_value());
        CHECK_THAT(disk->embeddedBpm, Catch::Matchers::WithinAbs(128.0, 1e-3));
    }

    // 3. One-shot acid flag (bit 0 = 1) must be ignored even if a placeholder tempo is present.
    {
        const auto wav = buildAcidWav(1u, 4u, 120.0f, 4000u);
        const auto mem = decodeAudioMemory(wav.data(), wav.size());
        REQUIRE(mem.has_value());
        CHECK(mem->embeddedBpm == 0.0);

        const juce::File file = tempDir.getChildFile("oneshot_acid.wav");
        REQUIRE(file.replaceWithData(wav.data(), wav.size()));
        const auto disk = decodeAudioFile(file.getFullPathName().toStdString());
        REQUIRE(disk.has_value());
        CHECK(disk->embeddedBpm == 0.0);
    }

    tempDir.deleteRecursively();
}
