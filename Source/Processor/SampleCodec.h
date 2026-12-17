#pragma once

#include "Engine/Engine.h"
#include "Engine/Sample.h"

#include <juce_data_structures/juce_data_structures.h>

#include <mutex>
#include <vector>

namespace openfruit::plugin {

// Caches FLAC/Base64 blobs per immutable SampleData so autosave does not re-encode unchanged samples.
struct SampleEncodeCache {
    struct Entry {
        std::weak_ptr<const engine::SampleData> owner;
        juce::String contentKey;
        juce::String base64Flac;
    };

    std::mutex mutex;
    std::vector<Entry> entries;
};

[[nodiscard]] juce::ValueTree makeSampleFiles(const engine::Engine& engine, SampleEncodeCache& cache);
void restoreSampleFiles(const juce::ValueTree& files, engine::Engine& engine, SampleEncodeCache& cache);

} // namespace openfruit::plugin
