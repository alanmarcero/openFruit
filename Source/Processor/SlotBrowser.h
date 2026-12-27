#pragma once

#include "Engine/Types.h"
#include "SampleListing.h"

#include <juce_core/juce_core.h>

#include <array>
#include <string>
#include <vector>

namespace openfruit {

// Each track slot has its own sample browser: a folder plus the search, tone and sort filters. The
// browser window edits it, and scrolling over a slot in the rack steps through the same filtered list.
// Message thread only.
class SlotBrowser {
public:
    struct State {
        juce::File folder;
        juce::String query;
        int pitchClass = -1; // -1 = all tones, 0..11 = C..B in any octave
        int sortMode = 0;    // 0 = use the default sort
    };

    explicit SlotBrowser(engine::ToneCache& cache) : cache_(cache) {}

    [[nodiscard]] State& state(int track);
    [[nodiscard]] const State& state(int track) const;

    // The file `delta` places from currentPath in the track's filtered, sorted list, wrapping around the
    // ends. When currentPath is not in the list, a forward step gives the first file and a backward step
    // the last. fallbackFolder is scanned when the slot has no folder and currentPath has no parent
    // folder. Returns a non-existent File when nothing matches.
    [[nodiscard]] juce::File neighbour(int track, const std::string& currentPath, int delta, int defaultSort,
                                       const juce::File& fallbackFolder);

    // Drops the cached list so the next step re-reads the folder and the tone cache (the browser window
    // analyses files in the background, which changes the tone filter and the length sort).
    void invalidate(int track);

    // Number of files the slot's filters keep, from the last listing (0 before any).
    [[nodiscard]] int listedCount(int track) const;

private:
    struct Listing {
        juce::File folder;
        juce::String query;
        int pitchClass = -1;
        int sortMode = 0;
        juce::Time folderModified;
        bool valid = false;
        std::vector<ListedSample> files;
    };

    engine::ToneCache& cache_;
    std::array<State, engine::kMaxTracks> states_ {};
    std::array<Listing, engine::kMaxTracks> listings_ {};
};

} // namespace openfruit
