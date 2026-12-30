#pragma once

#include "Sample.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace openfruit::engine {

struct DecodedAudio {
    double sampleRate = 44100.0;
    std::vector<std::vector<float>> channels;
    int64_t totalFrames = 0; // full file length, even when only maxFrames were decoded
    double embeddedBpm = 0.0; // BPM read from WAV acid chunk when present, else 0
};

// Case-insensitive extension whitelist: wav bwf aif aiff aifc mp3 flac ogg oga m4a aac mp4 m4r
// caf alac wma opus au snd wv.
[[nodiscard]] bool isSupportedAudioFile(const std::string& path);

// Decodes with JUCE's basic formats first, then a built-in RIFF/RF64/BW64 WAVE and AIFF/AIFC
// parser. maxFrames < 0 decodes everything. Non-finite samples become 0.
[[nodiscard]] std::optional<DecodedAudio> decodeAudioFile(const std::string& path, int64_t maxFrames = -1);
[[nodiscard]] std::optional<DecodedAudio> decodeAudioMemory(const void* data, size_t size, int64_t maxFrames = -1);

// Full decode into a ready-to-play sample named after the file (no extension), with
// sourceLabel = full path. Reuses knownTone when given. peakCeiling > 0 lowers a louder file to that
// peak (see limitPeak); the tone is still analysed on the original audio. Returns nullptr when unreadable.
[[nodiscard]] SamplePtr loadSampleFile(const std::string& path, const ToneAnalysis* knownTone = nullptr,
                                       double peakCeiling = 0.0);

} // namespace openfruit::engine
