#include "ToneCache.h"

#include <juce_core/juce_core.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <concepts>
#include <cstring>
#if defined(__APPLE__)
#include <xlocale.h>
#endif
#include <fstream>
#include <limits>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

namespace openfruit::engine {

namespace {

constexpr const char* kCacheHeaderV2 = "# openFruit Tone Cache TSV Format v2";
constexpr uintmax_t kMaxCacheFileBytes = 64u * 1024u * 1024u;
constexpr size_t kMaxLineLength = 65536;

template <std::integral Number>
bool parseNumber(std::string_view text, Number& out) noexcept {
    if (text.empty()) {
        return false;
    }
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, out);
    return ec == std::errc{} && ptr == end;
}

#if defined(__APPLE__)
locale_t cNumericLocale() noexcept {
    static const locale_t locale = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    return locale;
}
#endif

template <std::floating_point Number>
bool parseNumber(std::string_view text, Number& out) noexcept {
    if (text.empty()) {
        return false;
    }
#if defined(__APPLE__)
    if (text.size() >= 64
        || std::isspace(static_cast<unsigned char>(text.front()))
        || text.front() == '+') {
        return false;
    }
    std::array<char, 64> buf {};
    std::memcpy(buf.data(), text.data(), text.size());
    char* endPtr = nullptr;
    errno = 0;
    const double parsed = strtod_l(buf.data(), &endPtr, cNumericLocale());
    if (errno == ERANGE || endPtr != buf.data() + text.size()) {
        return false;
    }
    out = std::isfinite(parsed) ? static_cast<Number>(parsed) : Number { 0 };
    return true;
#else
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, out);
    if (ec != std::errc{} || ptr != end) {
        return false;
    }
    if (!std::isfinite(out)) {
        out = Number { 0 };
    }
    return true;
#endif
}

template <std::integral Number>
void appendNumber(std::string& out, Number value) {
    std::array<char, 64> buffer {};
    const auto [ptr, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    if (ec != std::errc{}) {
        out += '0';
        return;
    }
    out.append(buffer.data(), ptr);
}

template <std::floating_point Number>
void appendNumber(std::string& out, Number value) {
    const Number finiteValue = std::isfinite(value) ? value : Number { 0 };
    std::array<char, 64> buffer {};
#if defined(__APPLE__)
    const int written = snprintf_l(buffer.data(),
                                   buffer.size(),
                                   cNumericLocale(),
                                   "%.*g",
                                   std::numeric_limits<Number>::max_digits10,
                                   static_cast<double>(finiteValue));
    if (written <= 0 || static_cast<size_t>(written) >= buffer.size()) {
        out += '0';
        return;
    }
    out.append(buffer.data(), static_cast<size_t>(written));
#else
    const auto [ptr, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), finiteValue);
    if (ec != std::errc{}) {
        out += '0';
        return;
    }
    out.append(buffer.data(), ptr);
#endif
}

bool readTsvEntries(const std::filesystem::path& file,
                    std::unordered_map<std::string, ToneAnalysis>& outEntries) {
    std::error_code ec;
    const auto fileSizeBytes = std::filesystem::file_size(file, ec);
    if (ec || fileSizeBytes > kMaxCacheFileBytes) {
        return false;
    }

    std::ifstream input(file, std::ios::binary);
    if (!input.is_open()) {
        return false;
    }

    std::string firstLine;
    if (!std::getline(input, firstLine)) {
        return false;
    }
    if (!firstLine.empty() && firstLine.back() == '\r') {
        firstLine.pop_back();
    }
    if (firstLine != kCacheHeaderV2) {
        return false;
    }

    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line[0] == '#' || line.size() > kMaxLineLength) {
            continue;
        }

        std::array<std::string_view, 12> fields {};
        size_t fieldCount = 0;
        size_t cursor = 0;
        bool extraTabs = false;
        while (cursor <= line.size()) {
            if (fieldCount >= fields.size()) {
                extraTabs = true;
                break;
            }
            const size_t tab = line.find('\t', cursor);
            if (tab == std::string::npos) {
                fields[fieldCount++] = std::string_view(line.data() + cursor, line.size() - cursor);
                break;
            }
            fields[fieldCount++] = std::string_view(line.data() + cursor, tab - cursor);
            cursor = tab + 1;
        }

        if (extraTabs || fieldCount != fields.size() || fields[4].empty()) {
            continue;
        }

        int64_t modTime = 0;
        int64_t fileSize = 0;
        double freq = 0.0;
        int midiNote = 60;
        int cents = 0;
        double durSec = 0.0;
        int64_t durSamples = 0;
        float peak = 0.0f;
        float rms = 0.0f;
        int hasToneInt = 0;

        const bool parsed = parseNumber(fields[1], modTime)
            && parseNumber(fields[2], fileSize)
            && parseNumber(fields[3], freq)
            && parseNumber(fields[5], midiNote)
            && parseNumber(fields[6], cents)
            && parseNumber(fields[7], durSec)
            && parseNumber(fields[8], durSamples)
            && parseNumber(fields[9], peak)
            && parseNumber(fields[10], rms)
            && parseNumber(fields[11], hasToneInt);
        if (!parsed) {
            continue;
        }

        const std::string_view escapedPath = fields[0];
        std::string rawPath;
        rawPath.reserve(escapedPath.size());
        for (size_t idx = 0; idx < escapedPath.size(); ++idx) {
            if (escapedPath[idx] == '\\' && idx + 1 < escapedPath.size()) {
                const char next = escapedPath[++idx];
                if (next == '\\') { rawPath += '\\'; continue; }
                if (next == '"') { rawPath += '"'; continue; }
                if (next == 'n') { rawPath += '\n'; continue; }
                if (next == 'r') { rawPath += '\r'; continue; }
                if (next == 't') { rawPath += '\t'; continue; }
                rawPath += '\\';
                rawPath += next;
                continue;
            }
            rawPath += escapedPath[idx];
        }

        ToneAnalysis tone {};
        tone.dominantFrequencyHz = freq;
        tone.noteName = std::string(fields[4]);
        tone.midiNote = midiNote;
        tone.detuneCents = cents;
        tone.durationSeconds = durSec;
        tone.durationSamples = durSamples;
        tone.peakAmplitude = peak;
        tone.rmsAmplitude = rms;
        tone.hasClearTone = hasToneInt != 0;

        const std::string key = rawPath + "|" + std::to_string(modTime) + "|" + std::to_string(fileSize);
        outEntries[key] = std::move(tone);
    }

    return true;
}

} // namespace

std::optional<FileStamp> fileStamp(const std::string& path) {
    if (path.empty()) {
        return std::nullopt;
    }
    std::error_code ec;
    const auto* utf8 = reinterpret_cast<const char8_t*>(path.data());
    const std::filesystem::path fsPath(std::u8string_view(utf8, path.size()));
    const auto ftime = std::filesystem::last_write_time(fsPath, ec);
    if (ec) {
        return std::nullopt;
    }
    const auto fsize = std::filesystem::file_size(fsPath, ec);
    if (ec) {
        return std::nullopt;
    }

    return FileStamp {
        std::chrono::duration_cast<std::chrono::seconds>(ftime.time_since_epoch()).count(),
        static_cast<int64_t>(fsize)
    };
}

ToneCache::ToneCache(std::filesystem::path file) : file_(std::move(file)) {}

std::filesystem::path ToneCache::defaultFile() {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                               .getChildFile("openFruit");
    dir.createDirectory();
    const juce::File target = dir.getChildFile("tone-cache.tsv");
    const char* utf8 = target.getFullPathName().toRawUTF8();
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(utf8), std::strlen(utf8)));
}

std::optional<ToneAnalysis> ToneCache::get(const std::string& path, const FileStamp& stamp) const {
    const std::lock_guard<std::mutex> lock(mutex_);
    const std::string key = path + "|" + std::to_string(stamp.modifiedSeconds) + "|" + std::to_string(stamp.sizeBytes);
    const auto it = entries_.find(key);
    if (it == entries_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void ToneCache::put(const std::string& path, const FileStamp& stamp, const ToneAnalysis& tone) {
    const std::lock_guard<std::mutex> lock(mutex_);
    const std::string key = path + "|" + std::to_string(stamp.modifiedSeconds) + "|" + std::to_string(stamp.sizeBytes);
    entries_[key] = tone;
}

void ToneCache::clear() {
    const std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    cleared_ = true;
}

size_t ToneCache::size() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

bool ToneCache::load() {
    if (file_.empty()) {
        return false;
    }

    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(file_, ec);
    std::u8string u8;
    if (ec) u8 = file_.u8string();
    if (!ec) u8 = canonical.u8string();
    uint64_t hash = 1469598103934665603ull;
    for (const char8_t ch : u8) {
        hash ^= static_cast<unsigned char>(ch);
        hash *= 1099511628211ull;
    }
    juce::InterProcessLock fileLock("OpenAM_ToneCache_" + juce::String::toHexString(static_cast<juce::int64>(hash)));
    if (!fileLock.enter(2000)) {
        return false;
    }

    std::unordered_map<std::string, ToneAnalysis> loaded;
    const bool ok = readTsvEntries(file_, loaded);

    const std::lock_guard<std::mutex> lock(mutex_);
    cleared_ = false;
    if (!ok) {
        entries_.clear();
        return false;
    }
    entries_ = std::move(loaded);
    return true;
}

bool ToneCache::save() {
    if (file_.empty()) {
        return false;
    }

    std::error_code ec;
    const auto parent = file_.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return false;
        }
    }

    const auto canonical = std::filesystem::weakly_canonical(file_, ec);
    std::u8string u8;
    if (ec) u8 = file_.u8string();
    if (!ec) u8 = canonical.u8string();
    uint64_t hash = 1469598103934665603ull;
    for (const char8_t ch : u8) {
        hash ^= static_cast<unsigned char>(ch);
        hash *= 1099511628211ull;
    }
    juce::InterProcessLock fileLock("OpenAM_ToneCache_" + juce::String::toHexString(static_cast<juce::int64>(hash)));
    if (!fileLock.enter(2000)) {
        return false;
    }

    std::unordered_map<std::string, ToneAnalysis> merged;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!cleared_) {
            readTsvEntries(file_, merged);
        }
        for (const auto& [key, tone] : entries_) {
            merged[key] = tone;
        }
        entries_ = merged;
        cleared_ = false;
    }

    std::string payload;
    payload.reserve(merged.size() * 96 + 64);
    payload += kCacheHeaderV2;
    payload += '\n';

    for (const auto& [key, tone] : merged) {
        const auto lastBar = key.rfind('|');
        if (lastBar == std::string::npos || lastBar == 0) {
            continue;
        }
        const auto firstBar = key.rfind('|', lastBar - 1);
        if (firstBar == std::string::npos) {
            continue;
        }

        const std::string_view rawPath(key.data(), firstBar);
        for (const char ch : rawPath) {
            if (ch == '\\') { payload += "\\\\"; continue; }
            if (ch == '"') { payload += "\\\""; continue; }
            if (ch == '\n') { payload += "\\n"; continue; }
            if (ch == '\r') { payload += "\\r"; continue; }
            if (ch == '\t') { payload += "\\t"; continue; }
            payload += ch;
        }

        payload += '\t';
        payload.append(key.data() + firstBar + 1, lastBar - firstBar - 1);
        payload += '\t';
        payload.append(key.data() + lastBar + 1, key.size() - lastBar - 1);
        payload += '\t';
        appendNumber(payload, tone.dominantFrequencyHz);
        payload += '\t';
        const bool missingNote = tone.noteName.empty();
        payload += missingNote ? "---" : tone.noteName;
        payload += '\t';
        appendNumber(payload, tone.midiNote);
        payload += '\t';
        appendNumber(payload, tone.detuneCents);
        payload += '\t';
        appendNumber(payload, tone.durationSeconds);
        payload += '\t';
        appendNumber(payload, tone.durationSamples);
        payload += '\t';
        appendNumber(payload, tone.peakAmplitude);
        payload += '\t';
        appendNumber(payload, tone.rmsAmplitude);
        payload += '\t';
        payload += tone.hasClearTone ? '1' : '0';
        payload += '\n';
    }

    static std::atomic<uint64_t> tempCounter { 0 };
    const std::string uniqueSuffix = ".tmp." + std::to_string(tempCounter.fetch_add(1, std::memory_order_relaxed))
                                   + "." + std::to_string(juce::Time::getHighResolutionTicks());
    std::filesystem::path tempFile = file_;
    tempFile += uniqueSuffix;

    {
        std::ofstream output(tempFile, std::ios::binary | std::ios::trunc);
        if (!output.is_open()) {
            return false;
        }
        output.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        output.flush();
        if (!output.good()) {
            output.close();
            std::filesystem::remove(tempFile, ec);
            return false;
        }
    }

    std::filesystem::rename(tempFile, file_, ec);
    if (ec) {
        std::filesystem::remove(tempFile, ec);
        return false;
    }

    return true;
}

} // namespace openfruit::engine
