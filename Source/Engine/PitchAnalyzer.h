#pragma once

#include "Sample.h"

#include <cstdint>
#include <string>

namespace openfruit::engine {

struct NoteEstimate {
    int midiNote = 60;
    int detuneCents = 0;
    std::string noteName = "C4";
};

// Estimates the dominant pitch of a one-shot from its first 1.5 s (MPM/YIN lobes with a
// harmonic-spectrum and centroid fallback, several frames voted). Always returns the closest
// note; hasClearTone says whether the estimate is trustworthy.
[[nodiscard]] ToneAnalysis analyzeTone(const float* mono, int64_t numFrames, double sampleRate);

// Tracks frame-by-frame instantaneous pitch and onset transient bounds for pitch-lock playback.
[[nodiscard]] PitchContour analyzePitchContour(const float* mono, int64_t numFrames,
                                               double sampleRate, const ToneAnalysis& tone);

// Estimates a loop's tempo in BPM: filename BPM tag first, then embedded WAV acid BPM, then
// exact bar-aligned power-of-two beat duration disambiguated by onset-envelope periodicity.
[[nodiscard]] double estimateLoopBpm(const std::string& nameOrPath,
                                     const float* mono,
                                     int64_t numFrames,
                                     double sampleRate,
                                     double embeddedBpm = 0.0);

// Parses an explicit musical key pitch class (0=C..11=B, or -1 if absent) from loop filenames
// such as "Synth_Gm_128bpm.wav", "G_scale_loop.wav", "Pad_F#min.wav", or "Key_C_arp.wav".
[[nodiscard]] int estimateKeyFromFilename(const std::string& nameOrPath);

[[nodiscard]] NoteEstimate frequencyToNote(double frequencyHz);
[[nodiscard]] std::string midiNoteName(int midiNote); // 60 -> "C4", 61 -> "C#4"

// "A4 (440.0 Hz)", "~D7 -35c (~2303 Hz)" when unclear.
[[nodiscard]] std::string formatTone(const ToneAnalysis& tone);
// "220 ms" below one second, else "1.25 s".
[[nodiscard]] std::string formatDuration(const ToneAnalysis& tone);

} // namespace openfruit::engine
