#pragma once

#include "Engine/Sample.h"
#include "Engine/ToneCache.h"

#include <juce_core/juce_core.h>

#include <cstdint>
#include <string>
#include <vector>

namespace openfruit {

// One audio file found under a browsed folder, with the pitch and length analysis when it is cached.
struct ListedSample {
    std::string fullPath;
    std::string fileName; // path relative to the scanned folder
    int64_t fileSize = 0;
    int64_t modTime = 0;
    engine::ToneAnalysis tone;
    bool hasTone = false;
};

inline constexpr size_t kMaxScannedAudioFiles = 2500;
inline constexpr int kMaxScanDirectoryDepth = 6;

enum class SampleSort { LengthAscending = 1, LengthDescending = 2, Name = 3, Tone = 4 };

struct FolderScan {
    std::vector<ListedSample> files;
    bool capped = false; // the folder holds more than kMaxScannedAudioFiles audio files
};

// Recursively lists the audio files under folder (hidden entries skipped) and fills in the analysis
// that the tone cache already holds. Files without a cached analysis have hasTone == false.
[[nodiscard]] FolderScan scanFolder(const juce::File& folder, engine::ToneCache& cache);

// sortMode is a SampleSort value. Files with no analysis sort last, by name, except for SampleSort::Name.
void sortSamples(std::vector<ListedSample>& files, int sortMode);

// Keeps files whose name contains query (ignoring case) and, when pitchClass is 0..11, whose analysed root
// note has that pitch class in any octave. pitchClass < 0 keeps every tone.
[[nodiscard]] std::vector<ListedSample> filterSamples(const std::vector<ListedSample>& files,
                                                      const juce::String& query, int pitchClass);

} // namespace openfruit
