#pragma once

#include <juce_core/juce_core.h>

#include <vector>

namespace openfruit {

// What the sample browser remembers between openings, windows and sessions: recent and pinned
// folders, the sort order and Autoplay. Message thread only. Several plugin instances share one
// text file (<userApplicationData>/openFruit/browser-memory.txt), so every change re-reads the
// file first. An empty file path keeps everything in memory (tests, unknown wrapper types).
class BrowserMemory {
public:
    static constexpr int kMaxRecent = 12;
    static constexpr int kMaxPinned = 24;

    explicit BrowserMemory(juce::File file = {});

    [[nodiscard]] static juce::File defaultFile();

    void load();

    // Newest first. Folders that no longer exist stay listed until they are forgotten.
    [[nodiscard]] const std::vector<juce::String>& recent() const noexcept { return recent_; }
    [[nodiscard]] const std::vector<juce::String>& pinned() const noexcept { return pinned_; }

    void noteVisited(const juce::File& folder);
    void clearRecent();
    [[nodiscard]] bool isPinned(const juce::File& folder) const;
    void setPinned(const juce::File& folder, bool pinned);
    // The newest recent folder that still exists, or a non-existent file.
    [[nodiscard]] juce::File lastExistingFolder() const;

    [[nodiscard]] int sortMode() const noexcept { return sortMode_; }
    void setSortMode(int mode);
    [[nodiscard]] bool autoplay() const noexcept { return autoplay_; }
    void setAutoplay(bool on);
    // Lower loud samples to engine::kBrowsedPeakCeiling when they load.
    [[nodiscard]] bool levelMatch() const noexcept { return levelMatch_; }
    void setLevelMatch(bool on);

private:
    void reloadIfShared();
    void save() const;

    juce::File file_;
    std::vector<juce::String> recent_;
    std::vector<juce::String> pinned_;
    int sortMode_ = 1; // 1=Length asc, 2=Length desc, 3=Name, 4=Tone
    bool autoplay_ = true;
    bool levelMatch_ = true;
};

} // namespace openfruit
