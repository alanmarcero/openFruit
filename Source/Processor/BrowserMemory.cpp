#include "BrowserMemory.h"

#include <algorithm>

namespace openfruit {

namespace {

constexpr const char* kHeader = "# openFruit browser memory v1";

void addUnique(std::vector<juce::String>& list, const juce::String& path, size_t limit) {
    if (path.isEmpty() || std::ranges::find(list, path) != list.end() || list.size() >= limit)
        return;
    list.push_back(path);
}

void removePath(std::vector<juce::String>& list, const juce::String& path) {
    std::erase(list, path);
}

} // namespace

BrowserMemory::BrowserMemory(juce::File file) : file_(std::move(file)) {
    load();
}

juce::File BrowserMemory::defaultFile() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("openFruit")
        .getChildFile("browser-memory.txt");
}

void BrowserMemory::load() {
    if (file_ == juce::File() || !file_.existsAsFile())
        return;
    recent_.clear();
    pinned_.clear();
    sortMode_ = 1;
    autoplay_ = true;
    levelMatch_ = true;
    for (const auto& rawLine : juce::StringArray::fromLines(file_.loadFileAsString())) {
        const auto line = rawLine.trim();
        const int eq = line.indexOfChar('=');
        if (line.startsWithChar('#') || eq <= 0)
            continue;
        const auto key = line.substring(0, eq);
        const auto value = line.substring(eq + 1);
        if (key == "recent")
            addUnique(recent_, value, kMaxRecent);
        else if (key == "pin")
            addUnique(pinned_, value, kMaxPinned);
        else if (key == "sort")
            sortMode_ = juce::jlimit(1, 4, value.getIntValue());
        else if (key == "autoplay")
            autoplay_ = value.getIntValue() != 0;
        else if (key == "levelmatch")
            levelMatch_ = value.getIntValue() != 0;
    }
}

void BrowserMemory::reloadIfShared() {
    load();
}

void BrowserMemory::save() const {
    if (file_ == juce::File())
        return;
    juce::String text;
    text << kHeader << "\n";
    text << "sort=" << sortMode_ << "\n";
    text << "autoplay=" << (autoplay_ ? 1 : 0) << "\n";
    text << "levelmatch=" << (levelMatch_ ? 1 : 0) << "\n";
    for (const auto& path : pinned_)
        text << "pin=" << path << "\n";
    for (const auto& path : recent_)
        text << "recent=" << path << "\n";
    file_.getParentDirectory().createDirectory();
    file_.replaceWithText(text);
}

void BrowserMemory::noteVisited(const juce::File& folder) {
    if (!folder.isDirectory())
        return;
    reloadIfShared();
    const auto path = folder.getFullPathName();
    removePath(recent_, path);
    recent_.insert(recent_.begin(), path);
    if (recent_.size() > static_cast<size_t>(kMaxRecent))
        recent_.resize(static_cast<size_t>(kMaxRecent));
    save();
}

void BrowserMemory::clearRecent() {
    reloadIfShared();
    recent_.clear();
    save();
}

bool BrowserMemory::isPinned(const juce::File& folder) const {
    return std::ranges::find(pinned_, folder.getFullPathName()) != pinned_.end();
}

void BrowserMemory::setPinned(const juce::File& folder, bool pinned) {
    reloadIfShared();
    const auto path = folder.getFullPathName();
    removePath(pinned_, path);
    if (pinned && pinned_.size() < static_cast<size_t>(kMaxPinned))
        pinned_.push_back(path);
    save();
}

juce::File BrowserMemory::lastExistingFolder() const {
    for (const auto& path : recent_) {
        const juce::File folder(path);
        if (folder.isDirectory())
            return folder;
    }
    return {};
}

void BrowserMemory::setSortMode(int mode) {
    reloadIfShared();
    sortMode_ = juce::jlimit(1, 4, mode);
    save();
}

void BrowserMemory::setAutoplay(bool on) {
    reloadIfShared();
    autoplay_ = on;
    save();
}

void BrowserMemory::setLevelMatch(bool on) {
    reloadIfShared();
    levelMatch_ = on;
    save();
}

} // namespace openfruit
