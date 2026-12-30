#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openfruit::engine {

// Result of PitchAnalyzer. Fallback (no clear tone) is C3 at 130.81 Hz.
struct ToneAnalysis {
    double dominantFrequencyHz = 130.81278265;
    std::string noteName = "C3";
    int midiNote = 48;
    int detuneCents = 0;
    float fineDetuneCents = 0.0f;
    double durationSeconds = 0.0;
    int64_t durationSamples = 0;
    float peakAmplitude = 0.0f;
    float rmsAmplitude = 0.0f;
    bool hasClearTone = false;
};

// One octave-decimated copy of the audio used by the resampler for fast playback.
struct MipLevel {
    int decimation = 2;
    std::vector<std::vector<float>> channels;
};

// Time-varying pitch contour extracted at sample load for zero-latency pitch-lock tracking.
struct PitchContour {
    int hopSamples = 256;
    int transientEndFrame = 0;
    double baseFrequencyHz = 0.0;
    float harmonicity = 0.0f;         // 0..1 fraction of body power aligned with k * baseFrequencyHz
    float pitchDriftCents = 0.0f;     // RMS pitch drift (cents) across voiced body frames
    bool isPolyphonic = false;        // True for chords or multi-note melodic loops (Auto uses Transpose)
    int filenameKeyPitchClass = -1;   // 0..11 parsed from explicit loop filename key tags (-1 if none)
    int melodicStartPitchClass = -1;  // 0..11 first sustained note of a multi-note melody loop (-1 if none)
    std::vector<float> frameHz;
    std::vector<float> frameClarity;
    std::vector<int64_t> transientFrames; // Sorted onset positions for transient-locked loop stretching
};

// Immutable once published to the engine (shared as SamplePtr).
struct SampleData {
    std::string name;
    // Full path for browsed files, a basename for session-restored files,
    // "[Factory] <name>" for factory sounds, "" for a missing-file placeholder.
    std::string sourceLabel;
    double sampleRate = 44100.0;
    std::vector<std::vector<float>> channels;
    std::vector<MipLevel> mips;
    ToneAnalysis tone;
    PitchContour pitchContour;
    double detectedBpm = 120.0;
    bool isLoaded = false;

    [[nodiscard]] int64_t numFrames() const noexcept {
        if (channels.empty()) return 0;
        return static_cast<int64_t>(channels.front().size());
    }
    [[nodiscard]] int numChannels() const noexcept { return static_cast<int>(channels.size()); }
    [[nodiscard]] bool isFactory() const noexcept { return sourceLabel.rfind("[Factory]", 0) == 0; }
};

using SamplePtr = std::shared_ptr<const SampleData>;

// Resolves the natural unaltered pitch class (0..11, C..B) for a sample and optional manual root.
// Explicit manual root wins; otherwise a clear tone uses its detected pitch class, with filename
// key tags and beat-1 sustained tonic taking priority on polyphonic/melodic loops; atonal -> C (0).
[[nodiscard]] inline int naturalAnchorPitchClass(const SampleData* sample, int manualRootNote) noexcept {
    if (manualRootNote >= 0) {
        return ((manualRootNote % 12) + 12) % 12;
    }
    if (sample == nullptr || !sample->isLoaded || !sample->tone.hasClearTone) {
        return 0;
    }
    if (sample->pitchContour.isPolyphonic) {
        if (sample->pitchContour.filenameKeyPitchClass >= 0) {
            return sample->pitchContour.filenameKeyPitchClass % 12;
        }
        if (sample->pitchContour.melodicStartPitchClass >= 0) {
            return sample->pitchContour.melodicStartPitchClass % 12;
        }
    }
    return ((sample->tone.midiNote % 12) + 12) % 12;
}

// Builds decimation-2/4/8 levels (stops when a level would be shorter than 8 frames,
// needs at least 16 frames). Implemented in Resampler.cpp.
void buildMipPyramid(SampleData& sample);

// Mono mix used for analysis: channel average, or channel 0 when the mix keeps less than
// 15% of channel 0's energy (anti-phase stereo). Implemented in Sample.cpp.
[[nodiscard]] std::vector<float> analysisMono(const std::vector<std::vector<float>>& channels);

// Browsed files are lowered so their loudest peak sits at this ceiling (-8 dBFS), which matches the
// Citrus kit. Quieter files are left alone.
inline constexpr double kBrowsedPeakCeiling = 0.4;

// Scales every channel by one gain of at most 1 so the peak is no higher than ceiling. Does nothing
// when ceiling <= 0 or the audio is silent. Returns the gain applied. Implemented in Sample.cpp.
float limitPeak(std::vector<std::vector<float>>& channels, double ceiling);

// Finishes a decoded or synthesised buffer: analyses the tone (unless one is supplied),
// estimates loop BPM, builds the mip pyramid and marks it loaded. Implemented in Sample.cpp.
[[nodiscard]] SamplePtr makeSample(std::string name, std::string sourceLabel, double sampleRate,
                                   std::vector<std::vector<float>> channels, const ToneAnalysis* knownTone = nullptr,
                                   double embeddedBpm = 0.0);

// Silent, unloaded stand-in for a session sample whose audio is missing. `label` is the saved
// track label (a basename such as "hat.wav"); the result is named "Missing: hat" and has an
// empty sourceLabel so it is never re-embedded.
[[nodiscard]] SamplePtr makeMissingSample(const std::string& label);

} // namespace openfruit::engine
