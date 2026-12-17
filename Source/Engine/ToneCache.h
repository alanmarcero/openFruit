#pragma once

#include "Sample.h"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace openfruit::engine {

struct FileStamp {
    int64_t modifiedSeconds = 0;
    int64_t sizeBytes = 0;
};

[[nodiscard]] std::optional<FileStamp> fileStamp(const std::string& path);

// Thread-safe pitch-analysis cache keyed by path + modification time + size, persisted as TSV
// ("# openFruit Tone Cache TSV Format v2"). save() merges with what is on disk so several
// instances do not overwrite each other's entries.
class ToneCache {
public:
    explicit ToneCache(std::filesystem::path file);

    // <userApplicationData>/openFruit/tone-cache.tsv
    [[nodiscard]] static std::filesystem::path defaultFile();

    [[nodiscard]] std::optional<ToneAnalysis> get(const std::string& path, const FileStamp& stamp) const;
    void put(const std::string& path, const FileStamp& stamp, const ToneAnalysis& tone);
    void clear();
    [[nodiscard]] size_t size() const;

    bool load();
    bool save();
    [[nodiscard]] const std::filesystem::path& file() const noexcept { return file_; }

private:
    std::filesystem::path file_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, ToneAnalysis> entries_;
    // Set by clear() so the next save() replaces the file instead of merging with it.
    bool cleared_ = false;
};

} // namespace openfruit::engine
