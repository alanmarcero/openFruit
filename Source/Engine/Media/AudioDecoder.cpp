#include "AudioDecoder.h"
#include "PitchAnalyzer.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string_view>
#include <utility>

namespace openfruit::engine {

namespace {

constexpr std::array<std::string_view, 20> kSupportedExtensions {
    "wav", "bwf", "aif", "aiff", "aifc",
    "mp3", "flac", "ogg", "oga", "m4a",
    "aac", "mp4", "m4r", "caf", "alac",
    "wma", "opus", "au", "snd", "wv"
};

std::optional<DecodedAudio> readFromJuceReader(std::unique_ptr<juce::AudioFormatReader> reader, int64_t maxFrames) {
    if (reader == nullptr || reader->numChannels == 0 || reader->lengthInSamples <= 0) {
        return std::nullopt;
    }
    if (reader->sampleRate <= 0.0 || !std::isfinite(reader->sampleRate)) {
        return std::nullopt;
    }

    const int channels = static_cast<int>(reader->numChannels);
    const int64_t totalFrames = reader->lengthInSamples;
    int64_t framesToDecode = totalFrames;
    if (maxFrames > 0) {
        framesToDecode = std::min(totalFrames, maxFrames);
    }
    if (framesToDecode <= 0) {
        return std::nullopt;
    }

    DecodedAudio result;
    result.sampleRate = reader->sampleRate;
    result.totalFrames = totalFrames;
    const auto acidOneShotRaw = reader->metadataValues.getValue("acid_oneShot", {}).trim();
    const bool isAcidOneShot = acidOneShotRaw.equalsIgnoreCase("1") || acidOneShotRaw.equalsIgnoreCase("true");
    for (const char* key : { "acid_tempo", "BPM", "TBPM", "TEMPO", "Meta_BPM", "bpm", "tempo" }) {
        if (isAcidOneShot && std::strcmp(key, "acid_tempo") == 0) {
            continue;
        }
        const auto raw = reader->metadataValues.getValue(key, {});
        if (raw.isEmpty()) {
            continue;
        }
        const double parsed = raw.trim().getDoubleValue();
        if (std::isfinite(parsed) && parsed >= 40.0 && parsed <= 240.0) {
            result.embeddedBpm = parsed;
            break;
        }
    }
    result.channels.assign(static_cast<size_t>(channels),
                           std::vector<float>(static_cast<size_t>(framesToDecode), 0.0f));

    constexpr int64_t kChunkFrames = 65536;
    const int scratchCapacity = static_cast<int>(std::min<int64_t>(framesToDecode, kChunkFrames));
    juce::AudioBuffer<float> scratch(channels, scratchCapacity);

    for (int64_t frameOffset = 0; frameOffset < framesToDecode; frameOffset += kChunkFrames) {
        const int count = static_cast<int>(std::min<int64_t>(kChunkFrames, framesToDecode - frameOffset));
        scratch.clear();
        if (!reader->read(&scratch, 0, count, frameOffset, true, true)) {
            return std::nullopt;
        }
        for (int channel = 0; channel < channels; ++channel) {
            const float* src = scratch.getReadPointer(channel);
            auto dst = result.channels[static_cast<size_t>(channel)].begin() + static_cast<ptrdiff_t>(frameOffset);
            std::transform(src, src + count, dst, [](float sample) {
                if (!std::isfinite(sample)) return 0.0f;
                return sample;
            });
        }
    }

    return result;
}

std::optional<DecodedAudio> parseWaveOrAiffMemory(const uint8_t* data, size_t sizeBytes, int64_t maxFrames) {
    if (sizeBytes < 44 || data == nullptr) {
        return std::nullopt;
    }

    const bool isFormAiff = std::memcmp(data, "FORM", 4) == 0
                         && (std::memcmp(data + 8, "AIFF", 4) == 0 || std::memcmp(data + 8, "AIFC", 4) == 0);
    const bool isRiffWave = (std::memcmp(data, "RIFF", 4) == 0
                             || std::memcmp(data, "RF64", 4) == 0
                             || std::memcmp(data, "BW64", 4) == 0)
                         && std::memcmp(data + 8, "WAVE", 4) == 0;
    if (!isFormAiff && !isRiffWave) {
        return std::nullopt;
    }

    const uint8_t* pcmData = nullptr;
    size_t availablePcmBytes = 0;
    int64_t totalHeaderFrames = 0;
    int channels = 0;
    int sampleRate = 0;
    int bitsPerSample = 0;
    int audioFormat = 1;
    bool isBigEndian = isFormAiff;

    double embeddedBpm = 0.0;
    uint32_t acidBeats = 0;

    if (isFormAiff) {
        if (sizeBytes < 46) {
            return std::nullopt;
        }

        const bool isAifc = std::memcmp(data + 8, "AIFC", 4) == 0;
        size_t offset = 12;
        while (offset + 8 <= sizeBytes) {
            const uint32_t chunkSize = juce::ByteOrder::bigEndianInt(data + offset + 4);
            const size_t chunkDataOffset = offset + 8;
            const size_t safeChunkSize = std::min<size_t>(chunkSize, sizeBytes - chunkDataOffset);

            if (std::memcmp(data + offset, "COMM", 4) == 0 && safeChunkSize >= 18) {
                channels = static_cast<int>(juce::ByteOrder::bigEndianShort(data + chunkDataOffset));
                totalHeaderFrames = static_cast<int64_t>(juce::ByteOrder::bigEndianInt(data + chunkDataOffset + 2));
                bitsPerSample = static_cast<int>(juce::ByteOrder::bigEndianShort(data + chunkDataOffset + 6));

                const uint8_t* rateBytes = data + chunkDataOffset + 8;
                const bool negativeRate = (rateBytes[0] & 0x80) != 0;
                const int exponent = ((rateBytes[0] & 0x7F) << 8) | rateBytes[1];
                const uint32_t hiMantissa = juce::ByteOrder::bigEndianInt(rateBytes + 2);
                const uint32_t loMantissa = juce::ByteOrder::bigEndianInt(rateBytes + 6);
                if (!negativeRate && (exponent != 0 || hiMantissa != 0 || loMantissa != 0)) {
                    const double rate = std::ldexp(static_cast<double>(hiMantissa), exponent - 16383 - 31)
                                      + std::ldexp(static_cast<double>(loMantissa), exponent - 16383 - 63);
                    if (std::isfinite(rate) && rate > 0.0) {
                        sampleRate = static_cast<int>(std::round(rate));
                    }
                }

                if (isAifc && safeChunkSize >= 22) {
                    const uint8_t* comp = data + chunkDataOffset + 18;
                    audioFormat = 0;
                    if (std::memcmp(comp, "NONE", 4) == 0) {
                        audioFormat = 1;
                        isBigEndian = true;
                    }
                    if (std::memcmp(comp, "sowt", 4) == 0) {
                        audioFormat = 1;
                        isBigEndian = false;
                    }
                    if (std::memcmp(comp, "fl32", 4) == 0 || std::memcmp(comp, "FL32", 4) == 0) {
                        audioFormat = 3;
                        bitsPerSample = 32;
                        isBigEndian = true;
                    }
                    if (std::memcmp(comp, "fl64", 4) == 0 || std::memcmp(comp, "FL64", 4) == 0) {
                        audioFormat = 3;
                        bitsPerSample = 64;
                        isBigEndian = true;
                    }
                }
            }

            if (std::memcmp(data + offset, "SSND", 4) == 0 && safeChunkSize >= 8) {
                const uint32_t ssndOffset = juce::ByteOrder::bigEndianInt(data + chunkDataOffset);
                if (ssndOffset <= safeChunkSize - 8) {
                    const size_t audioStart = chunkDataOffset + 8 + static_cast<size_t>(ssndOffset);
                    pcmData = data + audioStart;
                    availablePcmBytes = safeChunkSize - 8 - static_cast<size_t>(ssndOffset);
                }
            }

            if (chunkSize > sizeBytes - chunkDataOffset) {
                break;
            }
            offset = chunkDataOffset + static_cast<size_t>(chunkSize) + (chunkSize & 1u);
        }
    }

    if (isRiffWave) {
        size_t offset = 12;
        uint64_t dataChunkBytes = 0;
        uint64_t ds64DataBytes = 0;

        while (offset + 8 <= sizeBytes) {
            const uint32_t chunkSize = juce::ByteOrder::littleEndianInt(data + offset + 4);
            const size_t chunkDataOffset = offset + 8;
            const size_t safeChunkSize = std::min<size_t>(chunkSize, sizeBytes - chunkDataOffset);

            if (std::memcmp(data + offset, "ds64", 4) == 0 && safeChunkSize >= 16) {
                ds64DataBytes = juce::ByteOrder::littleEndianInt64(data + chunkDataOffset + 8);
            }

            if (std::memcmp(data + offset, "fmt ", 4) == 0 && safeChunkSize >= 16) {
                audioFormat = static_cast<int>(juce::ByteOrder::littleEndianShort(data + chunkDataOffset));
                channels = static_cast<int>(juce::ByteOrder::littleEndianShort(data + chunkDataOffset + 2));
                sampleRate = static_cast<int>(juce::ByteOrder::littleEndianInt(data + chunkDataOffset + 4));
                bitsPerSample = static_cast<int>(juce::ByteOrder::littleEndianShort(data + chunkDataOffset + 14));
                if (audioFormat == 0xFFFE && safeChunkSize >= 40) {
                    audioFormat = static_cast<int>(juce::ByteOrder::littleEndianShort(data + chunkDataOffset + 24));
                }
            }

            if (std::memcmp(data + offset, "acid", 4) == 0 && safeChunkSize >= 24) {
                const uint32_t acidFlags = juce::ByteOrder::littleEndianInt(data + chunkDataOffset);
                const bool isOneShot = (acidFlags & 0x01u) != 0;
                const uint32_t numBeats = juce::ByteOrder::littleEndianInt(data + chunkDataOffset + 12);
                const uint32_t tempoBits = juce::ByteOrder::littleEndianInt(data + chunkDataOffset + 20);
                float acidTempo = 0.0f;
                std::memcpy(&acidTempo, &tempoBits, sizeof(float));
                if (!isOneShot && std::isfinite(acidTempo) && acidTempo >= 40.0f && acidTempo <= 240.0f) {
                    embeddedBpm = static_cast<double>(acidTempo);
                }
                if (!isOneShot && embeddedBpm <= 0.0 && numBeats >= 1 && numBeats <= 256) {
                    acidBeats = numBeats;
                }
            }

            if (std::memcmp(data + offset, "data", 4) == 0) {
                pcmData = data + chunkDataOffset;
                const bool useDs64 = chunkSize == 0xFFFFFFFFu && ds64DataBytes > 0;
                dataChunkBytes = useDs64 ? ds64DataBytes : static_cast<uint64_t>(chunkSize);
                availablePcmBytes = safeChunkSize;
                if (useDs64) {
                    availablePcmBytes = static_cast<size_t>(
                        std::min<uint64_t>(sizeBytes - chunkDataOffset, ds64DataBytes));
                }
            }

            if (chunkSize > sizeBytes - chunkDataOffset) {
                break;
            }
            offset = chunkDataOffset + static_cast<size_t>(chunkSize) + (chunkSize & 1u);
        }

        const uint64_t frameBytes = static_cast<uint64_t>((bitsPerSample + 7) / 8) * static_cast<uint64_t>(channels);
        totalHeaderFrames = (frameBytes > 0) ? static_cast<int64_t>(dataChunkBytes / frameBytes) : 0;
    }

    const int bytesPerSample = (bitsPerSample + 7) / 8;
    if (bytesPerSample <= 0 || channels <= 0 || sampleRate <= 0 || pcmData == nullptr) {
        return std::nullopt;
    }

    const bool validPcm = audioFormat == 1
        && (bitsPerSample == 8 || bitsPerSample == 16 || bitsPerSample == 24 || bitsPerSample == 32);
    const bool validFloat = audioFormat == 3 && (bitsPerSample == 32 || bitsPerSample == 64);
    if (!validPcm && !validFloat) {
        return std::nullopt;
    }

    const size_t frameBytes = static_cast<size_t>(bytesPerSample) * static_cast<size_t>(channels);
    const int64_t availableFrames = static_cast<int64_t>(availablePcmBytes / frameBytes);
    if (availableFrames <= 0) {
        return std::nullopt;
    }

    const int64_t totalFrames = std::max(availableFrames, totalHeaderFrames);
    int64_t framesToDecode = availableFrames;
    if (maxFrames > 0) {
        framesToDecode = std::min(availableFrames, maxFrames);
    }

    if (embeddedBpm <= 0.0 && acidBeats > 0 && totalFrames > 0 && sampleRate > 1000) {
        const double inferred = 60.0 * static_cast<double>(acidBeats)
            / (static_cast<double>(totalFrames) / static_cast<double>(sampleRate));
        if (std::isfinite(inferred) && inferred >= 40.0 && inferred <= 240.0) {
            embeddedBpm = inferred;
        }
    }

    DecodedAudio result;
    result.sampleRate = static_cast<double>(sampleRate);
    result.totalFrames = totalFrames;
    result.embeddedBpm = embeddedBpm;
    result.channels.assign(static_cast<size_t>(channels),
                           std::vector<float>(static_cast<size_t>(framesToDecode), 0.0f));

    for (int64_t frame = 0; frame < framesToDecode; ++frame) {
        const uint8_t* framePtr = pcmData + static_cast<size_t>(frame) * frameBytes;
        for (int channel = 0; channel < channels; ++channel) {
            const uint8_t* ptr = framePtr + static_cast<size_t>(channel) * static_cast<size_t>(bytesPerSample);
            float sample = 0.0f;

            if (audioFormat == 1 && bitsPerSample == 8) {
                sample = isBigEndian
                    ? static_cast<float>(static_cast<int8_t>(ptr[0])) / 128.0f
                    : static_cast<float>(static_cast<int>(ptr[0]) - 128) / 128.0f;
            }
            if (audioFormat == 1 && bitsPerSample == 16) {
                uint16_t raw = juce::ByteOrder::littleEndianShort(ptr);
                if (isBigEndian) raw = juce::ByteOrder::bigEndianShort(ptr);
                sample = static_cast<float>(static_cast<int16_t>(raw)) / 32768.0f;
            }
            if (audioFormat == 1 && bitsPerSample == 24) {
                int raw = juce::ByteOrder::littleEndian24Bit(ptr);
                if (isBigEndian) raw = juce::ByteOrder::bigEndian24Bit(ptr);
                sample = static_cast<float>(raw) / 8388608.0f;
            }
            if (audioFormat == 1 && bitsPerSample == 32) {
                uint32_t raw = juce::ByteOrder::littleEndianInt(ptr);
                if (isBigEndian) raw = juce::ByteOrder::bigEndianInt(ptr);
                sample = static_cast<float>(static_cast<double>(static_cast<int32_t>(raw)) / 2147483648.0);
            }
            if (audioFormat == 3 && bitsPerSample == 32) {
                uint32_t bits = juce::ByteOrder::littleEndianInt(ptr);
                if (isBigEndian) bits = juce::ByteOrder::bigEndianInt(ptr);
                float decoded = 0.0f;
                std::memcpy(&decoded, &bits, sizeof(float));
                if (std::isfinite(decoded)) sample = decoded;
            }
            if (audioFormat == 3 && bitsPerSample == 64) {
                uint64_t bits = juce::ByteOrder::littleEndianInt64(ptr);
                if (isBigEndian) bits = juce::ByteOrder::bigEndianInt64(ptr);
                double decoded = 0.0;
                std::memcpy(&decoded, &bits, sizeof(double));
                if (std::isfinite(decoded)) sample = static_cast<float>(decoded);
            }

            result.channels[static_cast<size_t>(channel)][static_cast<size_t>(frame)] = sample;
        }
    }

    return result;
}

} // namespace

bool isSupportedAudioFile(const std::string& path) {
    const auto slashPos = path.find_last_of("/\\");
    const auto dotPos = path.find_last_of('.');
    if (dotPos == std::string::npos || dotPos + 1 >= path.size()) {
        return false;
    }
    if (slashPos != std::string::npos && dotPos < slashPos) {
        return false;
    }

    std::string ext = path.substr(dotPos + 1);
    std::ranges::transform(ext, ext.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });

    return std::ranges::any_of(kSupportedExtensions, [&ext](std::string_view supported) {
        return ext == supported;
    });
}

std::optional<DecodedAudio> decodeAudioMemory(const void* data, size_t size, int64_t maxFrames) {
    if (data == nullptr || size == 0 || maxFrames == 0) {
        return std::nullopt;
    }

    const auto* bytes = static_cast<const uint8_t*>(data);
    const bool isRiffOrForm = size >= 12
        && (((std::memcmp(bytes, "RIFF", 4) == 0 || std::memcmp(bytes, "RF64", 4) == 0
              || std::memcmp(bytes, "BW64", 4) == 0) && std::memcmp(bytes + 8, "WAVE", 4) == 0)
            || (std::memcmp(bytes, "FORM", 4) == 0
                && (std::memcmp(bytes + 8, "AIFF", 4) == 0 || std::memcmp(bytes + 8, "AIFC", 4) == 0)));

    if (isRiffOrForm) {
        if (auto parsed = parseWaveOrAiffMemory(bytes, size, maxFrames)) {
            return parsed;
        }
        // Only probe JUCE WAVE/AIFF for compressed variants; skip MP3AudioFormat so raw PCM
        // inside a RIFF/FORM container is never misidentified as MPEG frame syncs.
        juce::AudioFormatManager containerFormats;
        containerFormats.registerFormat(new juce::WavAudioFormat(), true);
        containerFormats.registerFormat(new juce::AiffAudioFormat(), false);
        std::unique_ptr<juce::AudioFormatReader> reader(
            containerFormats.createReaderFor(std::make_unique<juce::MemoryInputStream>(data, size, false)));
        return readFromJuceReader(std::move(reader), maxFrames);
    }

    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(
        formatManager.createReaderFor(std::make_unique<juce::MemoryInputStream>(data, size, false)));
    return readFromJuceReader(std::move(reader), maxFrames);
}

std::optional<DecodedAudio> decodeAudioFile(const std::string& path, int64_t maxFrames) {
    if (path.empty() || maxFrames == 0) {
        return std::nullopt;
    }

    const juce::File file(juce::String::fromUTF8(path.c_str()));
    if (!file.existsAsFile()) {
        return std::nullopt;
    }

    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(file));
    if (auto juceDecoded = readFromJuceReader(std::move(reader), maxFrames)) {
        // Check WAV acid metadata when JUCE's reader did not already supply a BPM tag.
        if (juceDecoded->embeddedBpm <= 0.0 && file.hasFileExtension("wav;bwf")) {
            juce::FileInputStream waveIn(file);
            if (waveIn.openedOk()) {
                std::array<uint8_t, 12> hdr {};
                if (waveIn.read(hdr.data(), 12) == 12
                    && (std::memcmp(hdr.data(), "RIFF", 4) == 0 || std::memcmp(hdr.data(), "RF64", 4) == 0
                        || std::memcmp(hdr.data(), "BW64", 4) == 0)
                    && std::memcmp(hdr.data() + 8, "WAVE", 4) == 0) {
                    const int64_t totalBytes = waveIn.getTotalLength();
                    while (waveIn.getPosition() + 8 <= totalBytes) {
                        std::array<uint8_t, 8> ch {};
                        if (waveIn.read(ch.data(), 8) != 8) {
                            break;
                        }
                        const uint32_t chunkSize = juce::ByteOrder::littleEndianInt(ch.data() + 4);
                        const int64_t nextPos = waveIn.getPosition() + static_cast<int64_t>(chunkSize)
                            + static_cast<int64_t>(chunkSize & 1u);
                        if (std::memcmp(ch.data(), "acid", 4) == 0 && chunkSize >= 24) {
                            std::array<uint8_t, 24> acid {};
                            if (waveIn.read(acid.data(), 24) == 24) {
                                const uint32_t acidFlags = juce::ByteOrder::littleEndianInt(acid.data());
                                const uint32_t numBeats = juce::ByteOrder::littleEndianInt(acid.data() + 12);
                                const uint32_t tempoBits = juce::ByteOrder::littleEndianInt(acid.data() + 20);
                                float acidTempo = 0.0f;
                                std::memcpy(&acidTempo, &tempoBits, sizeof(float));
                                if ((acidFlags & 0x01u) == 0 && std::isfinite(acidTempo)
                                    && acidTempo >= 40.0f && acidTempo <= 240.0f) {
                                    juceDecoded->embeddedBpm = static_cast<double>(acidTempo);
                                }
                                if ((acidFlags & 0x01u) == 0 && juceDecoded->embeddedBpm <= 0.0
                                    && numBeats >= 1 && numBeats <= 256
                                    && juceDecoded->totalFrames > 0 && juceDecoded->sampleRate > 1000.0) {
                                    const double inferred = 60.0 * static_cast<double>(numBeats)
                                        / (static_cast<double>(juceDecoded->totalFrames) / juceDecoded->sampleRate);
                                    if (std::isfinite(inferred) && inferred >= 40.0 && inferred <= 240.0) {
                                        juceDecoded->embeddedBpm = inferred;
                                    }
                                }
                            }
                            break;
                        }
                        if (nextPos <= waveIn.getPosition() || nextPos > totalBytes) {
                            break;
                        }
                        waveIn.setPosition(nextPos);
                    }
                }
            }
        }
        return juceDecoded;
    }

    const std::filesystem::path fsPath(
        std::u8string_view(reinterpret_cast<const char8_t*>(path.data()), path.size()));
    std::ifstream stream(fsPath, std::ios::binary | std::ios::ate);
    if (!stream.is_open()) {
        return std::nullopt;
    }

    const std::streamsize fullSize = stream.tellg();
    if (fullSize < 44) {
        return std::nullopt;
    }

    // For analysis-only prefix reads, inspect the first 768 KB before falling back to the full file
    // if metadata chunks pushed the audio data past that window.
    constexpr std::streamsize kInitialReadBytes = 768 * 1024;
    std::streamsize initialBytes = fullSize;
    if (maxFrames > 0) {
        initialBytes = std::min(fullSize, kInitialReadBytes);
    }

    stream.seekg(0, std::ios::beg);
    std::vector<uint8_t> buffer(static_cast<size_t>(initialBytes));
    if (!stream.read(reinterpret_cast<char*>(buffer.data()), initialBytes)) {
        return std::nullopt;
    }

    auto decoded = parseWaveOrAiffMemory(buffer.data(), buffer.size(), maxFrames);
    if (initialBytes == fullSize) {
        return decoded;
    }

    if (decoded.has_value() && !decoded->channels.empty()) {
        const int64_t decodedFrames = static_cast<int64_t>(decoded->channels.front().size());
        const int64_t neededFrames = std::min(maxFrames, decoded->totalFrames);
        if (decodedFrames >= neededFrames) {
            return decoded;
        }
    }

    stream.seekg(0, std::ios::beg);
    buffer.resize(static_cast<size_t>(fullSize));
    if (!stream.read(reinterpret_cast<char*>(buffer.data()), fullSize)) {
        return std::nullopt;
    }

    return parseWaveOrAiffMemory(buffer.data(), buffer.size(), maxFrames);
}

SamplePtr loadSampleFile(const std::string& path, const ToneAnalysis* knownTone, double peakCeiling) {
    auto decoded = decodeAudioFile(path, -1);
    if (!decoded.has_value() || decoded->channels.empty()) {
        return {};
    }

    const std::string name = juce::File(juce::String::fromUTF8(path.c_str()))
                                 .getFileNameWithoutExtension()
                                 .toStdString();
    ToneAnalysis analysed;
    if (peakCeiling > 0.0 && knownTone == nullptr) {
        const auto mono = analysisMono(decoded->channels);
        const double rate = decoded->sampleRate > 0.0 ? decoded->sampleRate : 44100.0;
        analysed = analyzeTone(mono.data(), static_cast<int64_t>(mono.size()), rate);
        knownTone = &analysed;
    }
    limitPeak(decoded->channels, peakCeiling);
    return makeSample(name, path, decoded->sampleRate, std::move(decoded->channels), knownTone,
                      decoded->embeddedBpm);
}

} // namespace openfruit::engine
