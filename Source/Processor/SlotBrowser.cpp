#include "SlotBrowser.h"

#include <algorithm>

namespace openfruit {

namespace {

bool validTrack(int track) {
    return track >= 0 && track < engine::kMaxTracks;
}

} // namespace

SlotBrowser::State& SlotBrowser::state(int track) {
    return states_[static_cast<size_t>(std::clamp(track, 0, engine::kMaxTracks - 1))];
}

const SlotBrowser::State& SlotBrowser::state(int track) const {
    return states_[static_cast<size_t>(std::clamp(track, 0, engine::kMaxTracks - 1))];
}

void SlotBrowser::invalidate(int track) {
    if (validTrack(track))
        listings_[static_cast<size_t>(track)].valid = false;
}

int SlotBrowser::listedCount(int track) const {
    if (!validTrack(track))
        return 0;
    return static_cast<int>(listings_[static_cast<size_t>(track)].files.size());
}

juce::File SlotBrowser::neighbour(int track, const std::string& currentPath, int delta, int defaultSort,
                                  const juce::File& fallbackFolder) {
    if (!validTrack(track) || delta == 0)
        return {};

    const auto& wanted = states_[static_cast<size_t>(track)];
    juce::File folder = wanted.folder;
    if (!folder.isDirectory() && !currentPath.empty()) {
        const auto currentText = juce::String::fromUTF8(currentPath.c_str());
        if (juce::File::isAbsolutePath(currentText))
            folder = juce::File(currentText).getParentDirectory();
    }
    if (!folder.isDirectory())
        folder = fallbackFolder;
    if (!folder.isDirectory())
        return {};

    const int sortMode = wanted.sortMode > 0 ? wanted.sortMode : defaultSort;
    auto& listing = listings_[static_cast<size_t>(track)];
    const bool stale = !listing.valid || listing.folder != folder || listing.query != wanted.query
        || listing.pitchClass != wanted.pitchClass || listing.sortMode != sortMode
        || listing.folderModified != folder.getLastModificationTime();
    if (stale) {
        auto scan = scanFolder(folder, cache_);
        sortSamples(scan.files, sortMode);
        listing.files = filterSamples(scan.files, wanted.query, wanted.pitchClass);
        listing.folder = folder;
        listing.query = wanted.query;
        listing.pitchClass = wanted.pitchClass;
        listing.sortMode = sortMode;
        listing.folderModified = folder.getLastModificationTime();
        listing.valid = true;
    }
    if (listing.files.empty())
        return {};

    const int count = static_cast<int>(listing.files.size());
    const auto it = std::ranges::find(listing.files, currentPath, &ListedSample::fullPath);
    int index = 0;
    if (it == listing.files.end())
        index = delta > 0 ? 0 : count - 1;
    else
        index = (((static_cast<int>(it - listing.files.begin()) + delta) % count) + count) % count;
    return juce::File(juce::String::fromUTF8(listing.files[static_cast<size_t>(index)].fullPath.c_str()));
}

} // namespace openfruit
