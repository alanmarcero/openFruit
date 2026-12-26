#include "SampleBrowserModal.h"
#include "Engine/AudioDecoder.h"
#include "Engine/PitchAnalyzer.h"
#include "Engine/ToneCache.h"
#include "FruitLookAndFeel.h"

#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <sstream>

namespace openfruit::editor {

namespace {

constexpr size_t kMaxScannedAudioFiles = 2500;
constexpr int kMaxScanDirectoryDepth = 6;

} // namespace

SampleBrowserModal::SampleBrowserModal(int targetTrackIdx, OpenFruitAudioProcessor& processor,
                                       const juce::File& initialFolder)
    : targetTrackIdx_(targetTrackIdx),
      processor_(processor),
      palette_(getPalette(engine::Theme::CyberpunkNeon)) {

    const auto currentSample = processor_.engine().sample(targetTrackIdx_);
    juce::String trackSampleName = "Track " + juce::String(targetTrackIdx_ + 1);
    if (currentSample != nullptr && !currentSample->name.empty())
        trackSampleName = currentSample->name;

    titleLabel_.setText("Samples for Track " + juce::String(targetTrackIdx_ + 1).paddedLeft('0', 2)
                            + " | " + trackSampleName,
                        juce::dontSendNotification);
    titleLabel_.setFont(fonts_->title(19.0f));
    addAndMakeVisible(titleLabel_);

    folderChip_.setText("Folder: (none)", juce::dontSendNotification);
    folderChip_.setFont(fonts_->mono(11.5f));
    addAndMakeVisible(folderChip_);

    browseFolderBtn_.setTitle("Browse folder");
    browseFolderBtn_.setTooltip("Choose a folder or audio file");
    browseFolderBtn_.getProperties().set(prop::kSmallButton, true);
    browseFolderBtn_.onClick = [this] {
        auto startDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
        if (currentFolder_.isDirectory())
            startDir = currentFolder_;
        fileChooser_ = std::make_unique<juce::FileChooser>("Select sample folder or audio file", startDir, "*");
        juce::Component::SafePointer<SampleBrowserModal> safeThis(this);
        fileChooser_->launchAsync(
            juce::FileBrowserComponent::openMode
                | juce::FileBrowserComponent::canSelectDirectories
                | juce::FileBrowserComponent::canSelectFiles,
            [safeThis](const juce::FileChooser& chooser) {
                if (safeThis == nullptr)
                    return;
                const auto results = chooser.getResults();
                auto chosen = chooser.getResult();
                if (!results.isEmpty())
                    chosen = results.getFirst();
                if (chosen.isDirectory()) {
                    safeThis->setFolder(chosen);
                    return;
                }
                if (chosen.existsAsFile() && engine::isSupportedAudioFile(chosen.getFullPathName().toStdString()))
                    safeThis->revealChosenFile(chosen);
            });
    };
    addAndMakeVisible(browseFolderBtn_);

    clearCacheBtn_.setTitle("Clear cache");
    clearCacheBtn_.setTooltip("Clear cached pitch analysis and rescan this folder");
    clearCacheBtn_.getProperties().set(prop::kSmallButton, true);
    clearCacheBtn_.onClick = [this] {
        processor_.toneCache().clear();
        processor_.toneCache().save();
        refreshFileList();
    };
    addAndMakeVisible(clearCacheBtn_);

    searchBox_.setFont(fonts_->body(13.0f));
    searchBox_.setJustification(juce::Justification::centredLeft);
    searchBox_.setBorder(juce::BorderSize<int>(1, 8, 1, 6));
    searchBox_.setTextToShowWhenEmpty("Search samples...", palette_.textDim);
    searchBox_.setTitle("Search samples");
    searchBox_.setTooltip("Filter samples by name");
    searchBox_.onTextChange = [this] { applyFilter(); };
    searchBox_.onReturnKey = [this] {
        if (table_.getSelectedRow() >= 0)
            commitSelection();
    };
    searchBox_.onEscapeKey = [this] {
        if (clearSearchIfNotEmpty())
            return;
        processor_.engine().clearAuditionSample(targetTrackIdx_);
        if (onClose)
            onClose();
    };
    addAndMakeVisible(searchBox_);
    setWantsKeyboardFocus(true);

    sortBox_.addItem("Sort by length (shortest first)", 1);
    sortBox_.addItem("Sort by length (longest first)", 2);
    sortBox_.addItem("Sort by name", 3);
    sortBox_.addItem("Sort by tone", 4);
    sortBox_.setSelectedId(1, juce::dontSendNotification);
    sortBox_.setTitle("Sort");
    sortBox_.setTooltip("Change sample order");
    sortBox_.onChange = [this] {
        sortMode_ = sortBox_.getSelectedId();
        syncHeaderToSortMode();
        sortItems();
    };
    addAndMakeVisible(sortBox_);

    toneBox_.addItem("All tones", 1);
    for (int pitchClass = 0; pitchClass < 12; ++pitchClass) {
        const auto name = engine::midiNoteName(pitchClass + 12); // octave 0: "C0", "C#0", ...
        toneBox_.addItem(juce::String(name.substr(0, name.size() - 1)), pitchClass + 2);
    }
    toneBox_.setSelectedId(1, juce::dontSendNotification);
    toneBox_.setTitle("Tone filter");
    toneBox_.setTooltip("Show only samples with this root tone, in any octave");
    toneBox_.onChange = [this] { applyFilter(); };
    addAndMakeVisible(toneBox_);

    table_.setRowHeight(32);
    table_.setModel(this);
    table_.getHeader().addColumn("File", 1, 240, 120, 900);
    table_.getHeader().addColumn("Tone", 2, 220, 130, 600);
    table_.getHeader().addColumn("Length", 3, 96, 72, 400);
    table_.getHeader().setStretchToFitActive(true);
    syncHeaderToSortMode();
    table_.setMultipleSelectionEnabled(false);
    addAndMakeVisible(table_);

    autoPlayToggle_.setTitle("Autoplay");
    autoPlayToggle_.setTooltip("Audition each sample as you select it");
    autoPlayToggle_.setToggleState(true, juce::dontSendNotification);
    addAndMakeVisible(autoPlayToggle_);

    playBtn_.setTitle("Preview");
    playBtn_.setTooltip("Hear the selected sample in this track");
    playBtn_.getProperties().set(prop::kSmallButton, true);
    playBtn_.onClick = [this] { previewSelectedItem(); };
    addAndMakeVisible(playBtn_);

    const int midiCh = juce::jlimit(
        1, 16,
        juce::roundToInt(processor_.midiCc().valueFor(params::trackId(params::TrackParam::MidiChannel, targetTrackIdx_))));
    midiHintLabel_.setText("MIDI channel " + juce::String(midiCh) + " plays the selected sample in the mix.",
                           juce::dontSendNotification);
    midiHintLabel_.setFont(fonts_->body(12.0f));
    addAndMakeVisible(midiHintLabel_);

    cancelBtn_.setTitle("Cancel");
    cancelBtn_.setTooltip("Return to the pattern with the current sample");
    cancelBtn_.getProperties().set(prop::kSmallButton, true);
    cancelBtn_.onClick = [this] {
        processor_.engine().clearAuditionSample(targetTrackIdx_);
        if (onClose)
            onClose();
    };
    addAndMakeVisible(cancelBtn_);

    commitBtn_.setTitle("Load sample");
    commitBtn_.setTooltip("Assign the selected sample and return to the pattern");
    commitBtn_.getProperties().set(prop::kSmallButton, true);
    commitBtn_.onClick = [this] { commitSelection(); };
    addAndMakeVisible(commitBtn_);

    selectedRowsChanged(-1);
    setPalette(palette_);

    auto startDir = juce::File::getSpecialLocation(juce::File::userMusicDirectory);
    if (initialFolder.isDirectory())
        startDir = initialFolder;
    if (startDir.isDirectory())
        setFolder(startDir);
}

SampleBrowserModal::~SampleBrowserModal() {
    processor_.engine().clearAuditionSample(targetTrackIdx_);
    processor_.analysisQueue().clear();
}

void SampleBrowserModal::setPalette(const Palette& palette) {
    palette_ = palette;
    titleLabel_.setColour(juce::Label::textColourId, palette.text);
    folderChip_.setColour(juce::Label::textColourId, palette.textDim);
    midiHintLabel_.setColour(juce::Label::textColourId, palette.textDim);
    table_.setColour(juce::ListBox::backgroundColourId, palette.surfaceWell);
    searchBox_.setColour(juce::TextEditor::backgroundColourId, palette.surfaceWell);
    searchBox_.setColour(juce::TextEditor::textColourId, palette.text);
    searchBox_.setColour(juce::TextEditor::outlineColourId, palette.panelEdge);
    searchBox_.setColour(juce::TextEditor::focusedOutlineColourId, palette.accentPrimary);
    searchBox_.setTextToShowWhenEmpty("Search samples...", palette.textDim);
    commitBtn_.setColour(juce::TextButton::buttonColourId, palette.accentPrimary);
    commitBtn_.setColour(juce::TextButton::textColourOffId, palette.background);
    repaint();
    table_.repaint();
}

void SampleBrowserModal::setFolder(const juce::File& folder) {
    if (!folder.isDirectory())
        return;
    currentFolder_ = folder;
    folderChip_.setTooltip(currentFolder_.getFullPathName());
    folderChip_.setText("Folder / " + currentFolder_.getFileName(), juce::dontSendNotification);
    if (onFolderChanged)
        onFolderChanged(currentFolder_);
    refreshFileList();
}

void SampleBrowserModal::refreshFileList() {
    table_.deselectAllRows();
    processor_.engine().clearAuditionSample(targetTrackIdx_);
    allFiles_.clear();
    files_.clear();
    processor_.analysisQueue().clear();

    if (!currentFolder_.isDirectory()) {
        table_.updateContent();
        return;
    }

    std::vector<juce::File> found;
    std::error_code ec;
    const std::filesystem::path rootPath(currentFolder_.getFullPathName().toStdString());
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

    auto& cache = processor_.toneCache();
    std::vector<std::string> pendingPaths;
    pendingPaths.reserve(found.size());

    for (const auto& file : found) {
        BrowserFileItem item;
        item.fullPath = file.getFullPathName().toStdString();
        auto displayRel = file.getRelativePathFrom(currentFolder_);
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
        if (!item.hasTone)
            pendingPaths.push_back(item.fullPath);

        allFiles_.push_back(std::move(item));
    }

    sortItems();

    if (!pendingPaths.empty()) {
        juce::Component::SafePointer<SampleBrowserModal> safeThis(this);
        processor_.analysisQueue().queue(std::move(pendingPaths),
            [safeThis](const std::string& path, const engine::ToneAnalysis& tone) {
                juce::MessageManager::callAsync([safeThis, path, tone] {
                    if (safeThis == nullptr)
                        return;
                    for (auto& item : safeThis->allFiles_) {
                        if (item.fullPath == path) {
                            item.tone = tone;
                            item.hasTone = true;
                            break;
                        }
                    }
                    if (safeThis->toneBox_.getSelectedId() > 1) {
                        // A tone filter hides unanalysed files, so a newly analysed match must be added.
                        safeThis->applyFilter();
                        return;
                    }
                    for (auto& item : safeThis->files_) {
                        if (item.fullPath == path) {
                            item.tone = tone;
                            item.hasTone = true;
                            break;
                        }
                    }
                    // Keep row order fixed so entries do not jump under the pointer.
                    safeThis->table_.repaint();
                });
            });
    }
}

void SampleBrowserModal::sortItems() {
    std::stable_sort(allFiles_.begin(), allFiles_.end(), [mode = sortMode_](const BrowserFileItem& a, const BrowserFileItem& b) {
        if (mode == 3)
            return a.fileName < b.fileName;
        if (a.hasTone != b.hasTone)
            return a.hasTone;
        if (!a.hasTone)
            return a.fileName < b.fileName;
        if (mode == 1) {
            if (a.tone.durationSeconds < b.tone.durationSeconds) return true;
            if (b.tone.durationSeconds < a.tone.durationSeconds) return false;
            return a.fileName < b.fileName;
        }
        if (mode == 2) {
            if (a.tone.durationSeconds > b.tone.durationSeconds) return true;
            if (b.tone.durationSeconds > a.tone.durationSeconds) return false;
            return a.fileName < b.fileName;
        }
        if (mode == 4 && a.tone.midiNote != b.tone.midiNote)
            return a.tone.midiNote < b.tone.midiNote;
        return a.fileName < b.fileName;
    });
    applyFilter();
}

void SampleBrowserModal::applyFilter() {
    const int row = table_.getSelectedRow();
    std::string selected;
    if (row >= 0 && row < static_cast<int>(files_.size()))
        selected = files_[static_cast<size_t>(row)].fullPath;
    const juce::String query = searchBox_.getText().trim();
    const int pitchClass = toneBox_.getSelectedId() - 2; // -1: all tones

    files_.clear();
    for (const auto& item : allFiles_) {
        if (query.isNotEmpty() && !juce::String(item.fileName).containsIgnoreCase(query))
            continue;
        if (pitchClass >= 0 && (!item.hasTone || (item.tone.midiNote % 12 + 12) % 12 != pitchClass))
            continue;
        files_.push_back(item);
    }

    table_.updateContent();
    if (!selected.empty()) {
        const juce::ScopedValueSetter<bool> preserve(restoringSelection_, true);
        selectFileByPath(selected);
    }
    if (table_.getSelectedRow() < 0)
        selectedRowsChanged(-1);
    table_.repaint();
}

int SampleBrowserModal::getNumRows() {
    return static_cast<int>(files_.size());
}

void SampleBrowserModal::paintRowBackground(juce::Graphics& g, int rowNumber, int, int, bool rowIsSelected) {
    if (rowIsSelected) {
        g.setColour(palette_.accentPrimary.withAlpha(0.22f));
        g.fillAll();
        return;
    }
    if (rowNumber % 2 != 0) {
        g.setColour(palette_.panel.withAlpha(0.35f));
        g.fillAll();
    }
}

void SampleBrowserModal::paintCell(juce::Graphics& g, int rowNumber, int columnId, int width, int height,
                                   bool rowIsSelected) {
    if (rowNumber < 0 || rowNumber >= static_cast<int>(files_.size()))
        return;

    const auto& item = files_[static_cast<size_t>(rowNumber)];
    const auto area = juce::Rectangle<float>(8.0f, 2.0f, static_cast<float>(width - 16), static_cast<float>(height - 4));

    if (columnId == 1) {
        g.setColour(rowIsSelected ? palette_.accentPrimary : palette_.text);
        g.setFont(fonts_->label(12.5f));
        g.drawText(item.fileName, area.toNearestInt(), juce::Justification::centredLeft, true);
        return;
    }

    if (columnId == 2) {
        if (!item.hasTone) {
            g.setColour(palette_.textDim);
            g.setFont(fonts_->body(11.5f));
            g.drawText("Analyzing...", area.toNearestInt(), juce::Justification::centredLeft, true);
            return;
        }

        juce::String noteStr = item.tone.noteName;
        if (!item.tone.hasClearTone)
            noteStr = "~" + noteStr;
        const float badgeW = 48.0f;
        const auto badgeRect = juce::Rectangle<float>(area.getX(), area.getY() + 2.0f, badgeW, area.getHeight() - 4.0f);
        g.setColour(palette_.surfaceDark);
        g.fillRoundedRectangle(badgeRect, 4.0f);
        g.setColour(palette_.accentSecondary.withAlpha(0.75f));
        g.drawRoundedRectangle(badgeRect, 4.0f, 1.0f);
        g.setColour(palette_.accentSecondary);
        g.setFont(fonts_->mono(11.5f));
        g.drawText(noteStr, badgeRect.toNearestInt(), juce::Justification::centred, false);

        std::ostringstream ss;
        if (item.tone.detuneCents != 0) {
            if (item.tone.detuneCents > 0)
                ss << "+";
            ss << item.tone.detuneCents << "c ";
        }
        ss << "(" << std::fixed << std::setprecision(1) << item.tone.dominantFrequencyHz << " Hz)";
        g.setColour(rowIsSelected ? palette_.text : palette_.textDim);
        g.setFont(fonts_->mono(11.5f));
        g.drawText(ss.str(), area.withTrimmedLeft(badgeW + 8.0f).toNearestInt(), juce::Justification::centredLeft, true);
        return;
    }

    if (columnId == 3) {
        if (!item.hasTone) {
            g.setColour(palette_.textDim);
            g.setFont(fonts_->mono(11.5f));
            g.drawText("---", area.toNearestInt(), juce::Justification::centredLeft, true);
            return;
        }

        const auto badgeRect = juce::Rectangle<float>(area.getX(), area.getY() + 2.0f, 64.0f, area.getHeight() - 4.0f);
        g.setColour(palette_.surfaceDark);
        g.fillRoundedRectangle(badgeRect, 4.0f);
        g.setColour(palette_.panelEdge);
        g.drawRoundedRectangle(badgeRect, 4.0f, 1.0f);
        g.setColour(palette_.accentPrimary);
        g.setFont(fonts_->mono(11.5f));
        g.drawText(engine::formatDuration(item.tone), badgeRect.toNearestInt(), juce::Justification::centred, false);
    }
}

void SampleBrowserModal::selectedRowsChanged(int lastRowSelected) {
    if (restoringSelection_)
        return;
    const bool selected = lastRowSelected >= 0 && lastRowSelected < static_cast<int>(files_.size());
    commitBtn_.setEnabled(selected);
    playBtn_.setEnabled(selected);
    if (!selected)
        return;

    const auto& item = files_[static_cast<size_t>(lastRowSelected)];
    const engine::ToneAnalysis* knownTone = item.hasTone ? &item.tone : nullptr;
    auto sample = engine::loadSampleFile(item.fullPath, knownTone);
    if (sample == nullptr) {
        processor_.engine().clearAuditionSample(targetTrackIdx_);
        commitBtn_.setEnabled(false);
        return;
    }
    processor_.engine().setAuditionSample(targetTrackIdx_, sample);
    if (autoPlayToggle_.getToggleState())
        processor_.engine().triggerTrack(targetTrackIdx_, 0.9f, 0);
}

void SampleBrowserModal::cellDoubleClicked(int rowNumber, int, const juce::MouseEvent& event) {
    if (event.mods.isPopupMenu() || event.mods.isAltDown())
        return;
    if (rowNumber >= 0 && rowNumber < static_cast<int>(files_.size())) {
        table_.selectRow(rowNumber);
        commitSelection();
    }
}

void SampleBrowserModal::returnKeyPressed(int row) {
    if (row >= 0 && row < static_cast<int>(files_.size())) {
        table_.selectRow(row);
        commitSelection();
    }
}

void SampleBrowserModal::syncHeaderToSortMode() {
    syncingSort_ = true;
    auto& header = table_.getHeader();
    if (sortMode_ == 1)
        header.setSortColumnId(3, true);
    if (sortMode_ == 2)
        header.setSortColumnId(3, false);
    if (sortMode_ == 3)
        header.setSortColumnId(1, true);
    if (sortMode_ == 4)
        header.setSortColumnId(2, true);
    syncingSort_ = false;
}

void SampleBrowserModal::sortOrderChanged(int newSortColumnId, bool isForwards) {
    if (syncingSort_)
        return;
    if (newSortColumnId == 3)
        sortMode_ = isForwards ? 1 : 2;
    if (newSortColumnId == 1)
        sortMode_ = 3;
    if (newSortColumnId == 2)
        sortMode_ = 4;
    sortBox_.setSelectedId(sortMode_, juce::dontSendNotification);
    sortItems();
}

bool SampleBrowserModal::isInterestedInFileDrag(const juce::StringArray& files) {
    return std::ranges::any_of(files, [](const juce::String& path) {
        return juce::File(path).isDirectory() || engine::isSupportedAudioFile(path.toStdString());
    });
}

bool SampleBrowserModal::clearSearchIfNotEmpty() {
    if (searchBox_.getText().isEmpty())
        return false;
    searchBox_.clear();
    applyFilter();
    return true;
}

void SampleBrowserModal::revealChosenFile(const juce::File& file) {
    if (searchBox_.getText().isNotEmpty())
        searchBox_.setText({}, juce::dontSendNotification);
    if (toneBox_.getSelectedId() != 1)
        toneBox_.setSelectedId(1, juce::dontSendNotification);
    setFolder(file.getParentDirectory());
    selectFileByPath(file.getFullPathName().toStdString());
}

void SampleBrowserModal::filesDropped(const juce::StringArray& files, int, int) {
    const auto dirIt = std::ranges::find_if(files, [](const juce::String& path) {
        return juce::File(path).isDirectory();
    });
    if (dirIt != files.end()) {
        setFolder(juce::File(*dirIt));
        return;
    }
    const auto audioIt = std::ranges::find_if(files, [](const juce::String& path) {
        return juce::File(path).existsAsFile() && engine::isSupportedAudioFile(path.toStdString());
    });
    if (audioIt != files.end())
        revealChosenFile(juce::File(*audioIt));
}

void SampleBrowserModal::selectFileByPath(const std::string& fullPath) {
    for (size_t i = 0; i < files_.size(); ++i) {
        if (files_[i].fullPath == fullPath) {
            table_.selectRow(static_cast<int>(i));
            return;
        }
    }
}

void SampleBrowserModal::previewSelectedItem() {
    const int row = table_.getSelectedRow();
    if (row < 0 || row >= static_cast<int>(files_.size()))
        return;
    const auto& item = files_[static_cast<size_t>(row)];
    const engine::ToneAnalysis* knownTone = item.hasTone ? &item.tone : nullptr;
    const auto sample = engine::loadSampleFile(item.fullPath, knownTone);
    if (sample == nullptr)
        return;
    processor_.engine().setAuditionSample(targetTrackIdx_, sample);
    processor_.engine().triggerTrack(targetTrackIdx_, 0.9f, 0);
}

void SampleBrowserModal::commitSelection() {
    const int row = table_.getSelectedRow();
    if (row >= 0 && row < static_cast<int>(files_.size())) {
        auto sample = processor_.engine().auditionSample(targetTrackIdx_);
        if (sample == nullptr) {
            const auto& item = files_[static_cast<size_t>(row)];
            const engine::ToneAnalysis* knownTone = item.hasTone ? &item.tone : nullptr;
            sample = engine::loadSampleFile(item.fullPath, knownTone);
        }
        if (sample != nullptr) {
            processor_.loadSample(targetTrackIdx_, std::move(sample));
            processor_.engine().clearAuditionSample(targetTrackIdx_);
            if (onSampleLoaded)
                onSampleLoaded();
        }
    }
    if (onClose)
        onClose();
}

void SampleBrowserModal::paint(juce::Graphics& g) {
    const auto card = getLocalBounds().toFloat();
    g.setColour(palette_.panel);
    g.fillRoundedRectangle(card, 8.0f);
    g.setColour(palette_.panelEdge);
    g.drawRoundedRectangle(card.reduced(0.5f), 8.0f, 1.0f);
}

void SampleBrowserModal::resized() {
    auto area = getLocalBounds().reduced(16, 12);

    auto heading = area.removeFromTop(34);
    clearCacheBtn_.setBounds(heading.removeFromRight(96).reduced(0, 3));
    heading.removeFromRight(6);
    browseFolderBtn_.setBounds(heading.removeFromRight(120).reduced(0, 3));
    heading.removeFromRight(8);
    titleLabel_.setBounds(heading);

    area.removeFromTop(6);
    auto tools = area.removeFromTop(30);
    const int toolsW = tools.getWidth();
    const int sortW = juce::jlimit(164, 216, toolsW * 28 / 100);
    const int toneW = juce::jlimit(92, 110, toolsW * 15 / 100);
    const int searchW = juce::jlimit(148, 196, toolsW * 25 / 100);
    sortBox_.setBounds(tools.removeFromRight(sortW));
    tools.removeFromRight(8);
    toneBox_.setBounds(tools.removeFromRight(toneW));
    tools.removeFromRight(8);
    searchBox_.setBounds(tools.removeFromRight(searchW));
    tools.removeFromRight(8);
    folderChip_.setBounds(tools);

    area.removeFromTop(8);
    auto actions = area.removeFromBottom(32);
    commitBtn_.setBounds(actions.removeFromRight(108).reduced(0, 2));
    actions.removeFromRight(6);
    cancelBtn_.setBounds(actions.removeFromRight(76).reduced(0, 2));
    actions.removeFromRight(8);
    autoPlayToggle_.setBounds(actions.removeFromLeft(88).reduced(0, 2));
    actions.removeFromLeft(6);
    playBtn_.setBounds(actions.removeFromLeft(78).reduced(0, 2));
    actions.removeFromLeft(8);
    midiHintLabel_.setBounds(actions);

    area.removeFromBottom(8);
    table_.setBounds(area);
    auto& header = table_.getHeader();
    const int tableW = juce::jmax(100, table_.getWidth());
    const int w1 = tableW * 46 / 100;
    const int w2 = tableW * 38 / 100;
    header.setColumnWidth(1, w1);
    header.setColumnWidth(2, w2);
    header.setColumnWidth(3, juce::jmax(72, tableW - w1 - w2));
}

bool SampleBrowserModal::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        if (clearSearchIfNotEmpty())
            return true;
        processor_.engine().clearAuditionSample(targetTrackIdx_);
        if (onClose)
            onClose();
        return true;
    }
    if (key == juce::KeyPress::returnKey) {
        if (table_.getSelectedRow() >= 0)
            commitSelection();
        return true;
    }
    return false;
}

} // namespace openfruit::editor
