#include "SampleListing.h"

#include "Engine/AudioDecoder.h"

#include <algorithm>
#include <filesystem>

namespace openfruit {

FolderScan scanFolder(const juce::File& folder, engine::ToneCache& cache) {
    FolderScan scan;
    if (!folder.isDirectory())
        return scan;

    std::vector<juce::File> found;
    std::error_code ec;
    const std::filesystem::path rootPath(folder.getFullPathName().toStdString());
    auto it = std::filesystem::recursive_directory_iterator(
        rootPath, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    while (!ec && it != end && found.size() < kMaxScannedAudioFiles) {
        const auto& entry = *it;
        const auto relPath = std::filesystem::relative(entry.path(), rootPath, ec);
        const bool isHidden = !ec && std::ranges::any_of(relPath, [](const std::filesystem::path& part) {
            const std::string partName = part.filename().string();
            return !partName.empty() && partName[0] == '.';
        });
        if (isHidden) {
            if (entry.is_directory(ec))
                it.disable_recursion_pending();
            it.increment(ec);
            continue;
        }
        if (it.depth() > kMaxScanDirectoryDepth && entry.is_directory(ec))
            it.disable_recursion_pending();
        std::error_code fileEc;
        if (entry.is_regular_file(fileEc)) {
            const std::string fullPath = entry.path().string();
            if (engine::isSupportedAudioFile(fullPath))
                found.emplace_back(juce::String::fromUTF8(fullPath.c_str()));
        }
        it.increment(ec);
        if (ec)
            ec.clear();
    }
    scan.capped = found.size() >= kMaxScannedAudioFiles;

    scan.files.reserve(found.size());
    for (const auto& file : found) {
        ListedSample item;
        item.fullPath = file.getFullPathName().toStdString();
        auto displayRel = file.getRelativePathFrom(folder);
        if (displayRel.isEmpty())
            displayRel = file.getFileName();
        item.fileName = displayRel.toStdString();

        if (const auto stamp = engine::fileStamp(item.fullPath)) {
            item.modTime = stamp->modifiedSeconds;
            item.fileSize = stamp->sizeBytes;
            if (const auto cached = cache.get(item.fullPath, *stamp)) {
                item.tone = *cached;
                item.hasTone = true;
            }
        }
        scan.files.push_back(std::move(item));
    }
    return scan;
}

void sortSamples(std::vector<ListedSample>& files, int sortMode) {
    std::stable_sort(files.begin(), files.end(), [sortMode](const ListedSample& a, const ListedSample& b) {
        if (sortMode == static_cast<int>(SampleSort::Name))
            return a.fileName < b.fileName;
        if (a.hasTone != b.hasTone)
            return a.hasTone;
        if (!a.hasTone)
            return a.fileName < b.fileName;
        if (sortMode == static_cast<int>(SampleSort::LengthAscending)) {
            if (a.tone.durationSeconds < b.tone.durationSeconds) return true;
            if (b.tone.durationSeconds < a.tone.durationSeconds) return false;
            return a.fileName < b.fileName;
        }
        if (sortMode == static_cast<int>(SampleSort::LengthDescending)) {
            if (a.tone.durationSeconds > b.tone.durationSeconds) return true;
            if (b.tone.durationSeconds > a.tone.durationSeconds) return false;
            return a.fileName < b.fileName;
        }
        if (sortMode == static_cast<int>(SampleSort::Tone) && a.tone.midiNote != b.tone.midiNote)
            return a.tone.midiNote < b.tone.midiNote;
        return a.fileName < b.fileName;
    });
}

std::vector<ListedSample> filterSamples(const std::vector<ListedSample>& files, const juce::String& query,
                                        int pitchClass) {
    std::vector<ListedSample> kept;
    for (const auto& item : files) {
        if (query.isNotEmpty() && !juce::String(item.fileName).containsIgnoreCase(query))
            continue;
        if (pitchClass >= 0 && (!item.hasTone || (item.tone.midiNote % 12 + 12) % 12 != pitchClass))
            continue;
        kept.push_back(item);
    }
    return kept;
}

} // namespace openfruit
