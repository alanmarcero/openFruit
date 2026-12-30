#include "SampleBrowserModal.h"
#include "Engine/AudioDecoder.h"
#include "Engine/PitchAnalyzer.h"
#include "Engine/ToneCache.h"
#include "FruitLookAndFeel.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <sstream>

namespace openfruit::editor {


SampleBrowserModal::SampleBrowserModal(int targetTrackIdx, OpenFruitAudioProcessor& processor,
                                       const juce::File& initialFolder)
    : targetTrackIdx_(targetTrackIdx),
      processor_(processor),
      slot_(processor.slotBrowser().state(targetTrackIdx)),
      palette_(getPalette(engine::Theme::CyberpunkNeon)) {

    sortMode_ = slot_.sortMode > 0 ? slot_.sortMode : processor_.browserMemory().sortMode();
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

    upBtn_.setTitle("Parent folder");
    upBtn_.setTooltip("Go to the parent folder (Alt+Up)");
    upBtn_.getProperties().set(prop::kSmallButton, true);
    upBtn_.onClick = [this] { goUp(); };
    addAndMakeVisible(upBtn_);

    backBtn_.setTitle("Previous folder");
    backBtn_.setTooltip("Return to the folder you came from (Alt+Left)");
    backBtn_.getProperties().set(prop::kSmallButton, true);
    backBtn_.onClick = [this] { goBack(); };
    addAndMakeVisible(backBtn_);

    foldersBtn_.setTitle("Folders");
    foldersBtn_.setTooltip("Pinned and recent folders, subfolders and common places");
    foldersBtn_.getProperties().set(prop::kSmallButton, true);
    foldersBtn_.onClick = [this] { showFolderMenu(); };
    addAndMakeVisible(foldersBtn_);

    pinBtn_.setTitle("Pin folder");
    pinBtn_.setTooltip("Keep this folder at the top of the Folders menu");
    pinBtn_.getProperties().set(prop::kSmallButton, true);
    pinBtn_.onClick = [this] { togglePin(); };
    addAndMakeVisible(pinBtn_);

    countLabel_.setJustificationType(juce::Justification::centredRight);
    countLabel_.setFont(fonts_->mono(11.5f));
    addAndMakeVisible(countLabel_);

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
    searchBox_.addKeyListener(this);
    searchBox_.setText(slot_.query, juce::dontSendNotification);
    searchBox_.onTextChange = [this] {
        slot_.query = searchBox_.getText();
        applyFilter();
    };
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
    sortBox_.setSelectedId(sortMode_, juce::dontSendNotification);
    sortBox_.setTitle("Sort");
    sortBox_.setTooltip("Change sample order");
    sortBox_.onChange = [this] {
        sortMode_ = sortBox_.getSelectedId();
        processor_.browserMemory().setSortMode(sortMode_);
        slot_.sortMode = sortMode_;
        syncHeaderToSortMode();
        sortItems();
    };
    addAndMakeVisible(sortBox_);

    toneBox_.addItem("All tones", 1);
    for (int pitchClass = 0; pitchClass < 12; ++pitchClass) {
        const auto name = engine::midiNoteName(pitchClass + 12); // octave 0: "C0", "C#0", ...
        toneBox_.addItem(juce::String(name.substr(0, name.size() - 1)), pitchClass + 2);
    }
    toneBox_.setSelectedId(juce::jlimit(-1, 11, slot_.pitchClass) + 2, juce::dontSendNotification);
    toneBox_.setTitle("Tone filter");
    toneBox_.setTooltip("Show only samples with this root tone, in any octave");
    toneBox_.onChange = [this] {
        slot_.pitchClass = toneBox_.getSelectedId() - 2;
        applyFilter();
    };
    addAndMakeVisible(toneBox_);

    table_.setRowHeight(32);
    table_.setModel(this);
    table_.getHeader().addColumn("File", 1, 240, 120, 900);
    table_.getHeader().addColumn("Tone", 2, 220, 130, 600);
    table_.getHeader().addColumn("Length", 3, 96, 72, 400);
    table_.getHeader().setStretchToFitActive(true);
    syncHeaderToSortMode();
    table_.setMultipleSelectionEnabled(false);
    table_.addKeyListener(this);
    addAndMakeVisible(table_);

    autoPlayToggle_.setTitle("Autoplay");
    autoPlayToggle_.setTooltip("Audition each sample as you select it");
    autoPlayToggle_.setToggleState(processor_.browserMemory().autoplay(), juce::dontSendNotification);
    autoPlayToggle_.onClick = [this] {
        const bool on = autoPlayToggle_.getToggleState();
        processor_.browserMemory().setAutoplay(on);
        if (!on)
            stopAudition();
    };
    addAndMakeVisible(autoPlayToggle_);

    levelMatchToggle_.setTitle("Level match");
    levelMatchToggle_.setTooltip("Lower loud samples to -8 dBFS when they load, so they sit with the Citrus kit");
    levelMatchToggle_.setToggleState(processor_.browserMemory().levelMatch(), juce::dontSendNotification);
    levelMatchToggle_.onClick = [this] {
        processor_.browserMemory().setLevelMatch(levelMatchToggle_.getToggleState());
        previewSelectedItem(); // hear the difference straight away
    };
    addAndMakeVisible(levelMatchToggle_);

    playBtn_.setTitle("Preview");
    playBtn_.setTooltip("Hear the selected sample in this track");
    playBtn_.getProperties().set(prop::kSmallButton, true);
    playBtn_.onClick = [this] { previewSelectedItem(); };
    addAndMakeVisible(playBtn_);

    const int midiCh = juce::jlimit(
        1, 16,
        juce::roundToInt(processor_.midiCc().valueFor(params::trackId(params::TrackParam::MidiChannel, targetTrackIdx_))));
    const bool isChannels = processor_.midiCc().valueFor(params::kMidiRouting) > 0.5f;
    juce::String midiHint = "MIDI channel " + juce::String(midiCh) + " plays the selected sample in the mix.";
    if (!isChannels) {
        const int assignedOctave = engine::kTrackMidiOctaves[static_cast<size_t>(targetTrackIdx_)];
        if (assignedOctave != engine::kNoMidiOctave) {
            const juce::String topNote = assignedOctave == 8 ? "G8" : ("B" + juce::String(assignedOctave));
            midiHint = "MIDI Octave " + juce::String(assignedOctave) + " (C" + juce::String(assignedOctave)
                + "-" + topNote + ") plays the selected sample in the mix.";
        }
        if (assignedOctave == engine::kNoMidiOctave) {
            midiHint = "No MIDI octave assigned to Track " + juce::String(targetTrackIdx_ + 1)
                + "; switch MIDI INPUT to Channels for tracks 12-16.";
        }
    }
    midiHintLabel_.setText(midiHint,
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

    // This slot's own folder wins, then the folder of its current sample, then the last folder used anywhere.
    auto startDir = juce::File::getSpecialLocation(juce::File::userMusicDirectory);
    if (const auto remembered = processor_.browserMemory().lastExistingFolder(); remembered.isDirectory())
        startDir = remembered;
    if (processor_.sampleFolder().isDirectory())
        startDir = processor_.sampleFolder();
    if (currentSample != nullptr) {
        const auto samplePath = juce::String::fromUTF8(currentSample->sourceLabel.c_str());
        if (juce::File::isAbsolutePath(samplePath) && juce::File(samplePath).getParentDirectory().isDirectory())
            startDir = juce::File(samplePath).getParentDirectory();
    }
    if (slot_.folder.isDirectory())
        startDir = slot_.folder;
    if (initialFolder.isDirectory())
        startDir = initialFolder;
    if (startDir.isDirectory())
        setFolder(startDir);
    else {
        updateFolderChip();
        updateNavigation();
        updateCount();
    }
}

SampleBrowserModal::~SampleBrowserModal() {
    searchBox_.removeKeyListener(this);
    table_.removeKeyListener(this);
    processor_.slotBrowser().invalidate(targetTrackIdx_);
    stopAudition();
    processor_.engine().clearAuditionSample(targetTrackIdx_);
    processor_.analysisQueue().clear();
}

void SampleBrowserModal::setPalette(const Palette& palette) {
    palette_ = palette;
    titleLabel_.setColour(juce::Label::textColourId, palette.text);
    folderChip_.setColour(juce::Label::textColourId, palette.textDim);
    countLabel_.setColour(juce::Label::textColourId, palette.textDim);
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
    enterFolder(folder, true);
}

void SampleBrowserModal::enterFolder(const juce::File& folder, bool recordHistory) {
    if (!folder.isDirectory())
        return;
    if (recordHistory && currentFolder_.isDirectory() && currentFolder_ != folder) {
        history_.push_back(currentFolder_);
        constexpr size_t kMaxHistory = 40;
        if (history_.size() > kMaxHistory)
            history_.erase(history_.begin());
    }
    currentFolder_ = folder;
    slot_.folder = folder;
    processor_.browserMemory().noteVisited(currentFolder_);
    updateFolderChip();
    updateNavigation();
    if (onFolderChanged)
        onFolderChanged(currentFolder_);
    refreshFileList();
}

void SampleBrowserModal::goUp() {
    const auto parent = currentFolder_.getParentDirectory();
    if (currentFolder_.isDirectory() && parent != currentFolder_ && parent.isDirectory())
        enterFolder(parent, true);
}

void SampleBrowserModal::goBack() {
    while (!history_.empty()) {
        const auto previous = history_.back();
        history_.pop_back();
        if (previous.isDirectory()) {
            enterFolder(previous, false);
            return;
        }
    }
    updateNavigation();
}

void SampleBrowserModal::togglePin() {
    if (!currentFolder_.isDirectory())
        return;
    auto& memory = processor_.browserMemory();
    memory.setPinned(currentFolder_, !memory.isPinned(currentFolder_));
    updateNavigation();
}

void SampleBrowserModal::showFolderMenu() {
    auto& memory = processor_.browserMemory();
    memory.load();

    enum : int { kUp = 1, kClearRecent, kReveal, kPinned = 100, kRecent = 200, kPlaces = 300, kSub = 400 };
    juce::PopupMenu menu;
    std::vector<juce::File> pinned;
    std::vector<juce::File> recent;
    std::vector<juce::File> places;
    std::vector<juce::File> subfolders;

    const auto parent = currentFolder_.getParentDirectory();
    menu.addItem(kUp, "Up one folder", currentFolder_.isDirectory() && parent != currentFolder_);

    if (currentFolder_.isDirectory()) {
        const auto found = currentFolder_.findChildFiles(juce::File::findDirectories, false);
        std::vector<juce::File> children(found.begin(), found.end());
        std::erase_if(children, [](const juce::File& dir) { return dir.getFileName().startsWithChar('.'); });
        std::sort(children.begin(), children.end(), [](const juce::File& a, const juce::File& b) {
            return a.getFileName().compareNatural(b.getFileName()) < 0;
        });
        constexpr int kMaxSubfolders = 60;
        if (static_cast<int>(children.size()) > kMaxSubfolders)
            children.resize(kMaxSubfolders);
        subfolders = std::move(children);
        juce::PopupMenu sub;
        for (size_t i = 0; i < subfolders.size(); ++i)
            sub.addItem(kSub + static_cast<int>(i), subfolders[i].getFileName());
        menu.addSubMenu("Subfolders", sub, !subfolders.empty());
    }

    for (const auto& path : memory.pinned()) {
        if (const juce::File dir(path); dir.isDirectory())
            pinned.push_back(dir);
    }
    if (!pinned.empty()) {
        menu.addSeparator();
        menu.addSectionHeader("Pinned");
        for (size_t i = 0; i < pinned.size(); ++i)
            menu.addItem(kPinned + static_cast<int>(i), pinned[i].getFileName() + "   " + pinned[i].getParentDirectory().getFullPathName(),
                         true, pinned[i] == currentFolder_);
    }

    for (const auto& path : memory.recent()) {
        const juce::File dir(path);
        if (dir.isDirectory() && dir != currentFolder_ && !memory.isPinned(dir))
            recent.push_back(dir);
    }
    if (!recent.empty()) {
        menu.addSeparator();
        menu.addSectionHeader("Recent");
        for (size_t i = 0; i < recent.size(); ++i)
            menu.addItem(kRecent + static_cast<int>(i), recent[i].getFileName() + "   " + recent[i].getParentDirectory().getFullPathName());
    }

    menu.addSeparator();
    menu.addSectionHeader("Places");
    const std::pair<const char*, juce::File::SpecialLocationType> placeTypes[] = {
        { "Music", juce::File::userMusicDirectory },
        { "Documents", juce::File::userDocumentsDirectory },
        { "Desktop", juce::File::userDesktopDirectory },
        { "Home", juce::File::userHomeDirectory },
    };
    for (const auto& [label, type] : placeTypes) {
        const auto dir = juce::File::getSpecialLocation(type);
        if (!dir.isDirectory())
            continue;
        places.push_back(dir);
        menu.addItem(kPlaces + static_cast<int>(places.size()) - 1, label);
    }

    menu.addSeparator();
    menu.addItem(kReveal, "Show in file explorer", currentFolder_.isDirectory());
    menu.addItem(kClearRecent, "Clear recent folders", !memory.recent().empty());

    juce::Component::SafePointer<SampleBrowserModal> safeThis(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&foldersBtn_),
                       [safeThis, pinned, recent, places, subfolders](int result) {
        if (safeThis == nullptr || result == 0)
            return;
        const auto pick = [&](const std::vector<juce::File>& list, int base) {
            const int index = result - base;
            if (index >= 0 && index < static_cast<int>(list.size()))
                safeThis->enterFolder(list[static_cast<size_t>(index)], true);
        };
        if (result == kUp)
            safeThis->goUp();
        else if (result == kReveal)
            safeThis->currentFolder_.revealToUser();
        else if (result == kClearRecent)
            safeThis->processor_.browserMemory().clearRecent();
        else if (result >= kSub)
            pick(subfolders, kSub);
        else if (result >= kPlaces)
            pick(places, kPlaces);
        else if (result >= kRecent)
            pick(recent, kRecent);
        else if (result >= kPinned)
            pick(pinned, kPinned);
    });
}

void SampleBrowserModal::updateFolderChip() {
    if (!currentFolder_.isDirectory()) {
        folderChip_.setText("Folder: (none)", juce::dontSendNotification);
        folderChip_.setTooltip({});
        return;
    }
    // Keep the end of a long path: the innermost folders say the most.
    const auto full = currentFolder_.getFullPathName();
    const auto font = folderChip_.getFont();
    const float room = static_cast<float>(folderChip_.getWidth());
    auto shown = full;
    if (room > 0.0f) {
        while (shown.length() > 8 && juce::GlyphArrangement::getStringWidthInt(font, shown) > room) {
            const auto cut = shown.indexOfAnyOf("/\\", 4);
            shown = "..." + (cut > 0 ? shown.substring(cut) : shown.substring(shown.length() / 4));
        }
    }
    folderChip_.setText(shown, juce::dontSendNotification);
    folderChip_.setTooltip(full);
}

void SampleBrowserModal::updateNavigation() {
    const auto parent = currentFolder_.getParentDirectory();
    upBtn_.setEnabled(currentFolder_.isDirectory() && parent != currentFolder_);
    backBtn_.setEnabled(!history_.empty());
    pinBtn_.setEnabled(currentFolder_.isDirectory());
    const bool pinned = currentFolder_.isDirectory() && processor_.browserMemory().isPinned(currentFolder_);
    pinBtn_.setButtonText(pinned ? "Unpin" : "Pin");
    pinBtn_.setTooltip(pinned ? "Remove this folder from the pinned list" : "Keep this folder at the top of the Folders menu");
}

void SampleBrowserModal::updateCount() {
    juce::String text;
    if (!currentFolder_.isDirectory())
        text = "";
    else if (files_.size() == allFiles_.size())
        text = juce::String(files_.size()) + (scanCapped_ ? "+ samples" : " samples");
    else
        text = juce::String(files_.size()) + " of " + juce::String(allFiles_.size()) + " samples";
    countLabel_.setText(text, juce::dontSendNotification);
    countLabel_.setTooltip(scanCapped_ ? "Only the first 2500 audio files of this folder are listed" : juce::String());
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

    auto scan = scanFolder(currentFolder_, processor_.toneCache());
    scanCapped_ = scan.capped;
    std::vector<std::string> pendingPaths;
    for (const auto& item : scan.files) {
        if (!item.hasTone)
            pendingPaths.push_back(item.fullPath);
    }
    allFiles_ = std::move(scan.files);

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
    sortSamples(allFiles_, sortMode_);
    applyFilter();
}
void SampleBrowserModal::applyFilter() {
    const int row = table_.getSelectedRow();
    std::string selected;
    if (row >= 0 && row < static_cast<int>(files_.size()))
        selected = files_[static_cast<size_t>(row)].fullPath;
    const juce::String query = searchBox_.getText().trim();
    const int pitchClass = toneBox_.getSelectedId() - 2; // -1: all tones

    files_ = filterSamples(allFiles_, query, pitchClass);
    table_.updateContent();
    if (!selected.empty()) {
        const juce::ScopedValueSetter<bool> preserve(restoringSelection_, true);
        selectFileByPath(selected);
    }
    if (table_.getSelectedRow() < 0)
        selectedRowsChanged(-1);
    table_.repaint();
    updateCount();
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
        if (item.tone.durationSeconds >= 0.95 && area.getWidth() >= 114.0f) {
            const double estBpm = engine::estimateLoopBpm(
                item.fileName, nullptr, static_cast<int64_t>(std::llround(item.tone.durationSeconds * 44100.0)), 44100.0);
            g.setColour(rowIsSelected ? palette_.text : palette_.textDim);
            g.setFont(fonts_->mono(10.5f));
            g.drawText(juce::String(juce::roundToInt(estBpm)) + " BPM",
                       area.withTrimmedLeft(68.0f).toNearestInt(), juce::Justification::centredLeft, true);
        }
    }
}

void SampleBrowserModal::selectedRowsChanged(int lastRowSelected) {
    if (restoringSelection_)
        return;
    const bool selected = lastRowSelected >= 0 && lastRowSelected < static_cast<int>(files_.size());
    commitBtn_.setEnabled(selected);
    playBtn_.setEnabled(selected);
    // The previous sample must not ring on under the next one.
    stopAudition();
    if (!selected)
        return;

    auto sample = loadItemSample(files_[static_cast<size_t>(lastRowSelected)]);
    if (sample == nullptr) {
        processor_.engine().clearAuditionSample(targetTrackIdx_);
        commitBtn_.setEnabled(false);
        return;
    }
    processor_.engine().setAuditionSample(targetTrackIdx_, sample);
    if (autoPlayToggle_.getToggleState())
        processor_.engine().triggerTrack(targetTrackIdx_, 0.9f, 0);
}

engine::SamplePtr SampleBrowserModal::loadItemSample(const BrowserFileItem& item) const {
    const engine::ToneAnalysis* knownTone = item.hasTone ? &item.tone : nullptr;
    const double ceiling = processor_.browserMemory().levelMatch() ? engine::kBrowsedPeakCeiling : 0.0;
    return engine::loadSampleFile(item.fullPath, knownTone, ceiling);
}

void SampleBrowserModal::stopAudition() {
    processor_.engine().stopTrack(targetTrackIdx_);
}

void SampleBrowserModal::focusOfChildComponentChanged(FocusChangeType) {
    if (!hasKeyboardFocus(true))
        stopAudition();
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
    processor_.browserMemory().setSortMode(sortMode_);
    slot_.sortMode = sortMode_;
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
    slot_.pitchClass = -1;
    slot_.query = {};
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
    const auto sample = loadItemSample(files_[static_cast<size_t>(row)]);
    if (sample == nullptr)
        return;
    stopAudition();
    processor_.engine().setAuditionSample(targetTrackIdx_, sample);
    processor_.engine().triggerTrack(targetTrackIdx_, 0.9f, 0);
}

void SampleBrowserModal::commitSelection() {
    const int row = table_.getSelectedRow();
    if (row >= 0 && row < static_cast<int>(files_.size())) {
        auto sample = processor_.engine().auditionSample(targetTrackIdx_);
        if (sample == nullptr) {
            sample = loadItemSample(files_[static_cast<size_t>(row)]);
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
    auto nav = area.removeFromTop(28);
    upBtn_.setBounds(nav.removeFromLeft(44).reduced(0, 2));
    nav.removeFromLeft(4);
    backBtn_.setBounds(nav.removeFromLeft(54).reduced(0, 2));
    nav.removeFromLeft(4);
    foldersBtn_.setBounds(nav.removeFromLeft(84).reduced(0, 2));
    nav.removeFromLeft(4);
    pinBtn_.setBounds(nav.removeFromLeft(64).reduced(0, 2));
    nav.removeFromLeft(10);
    countLabel_.setBounds(nav.removeFromRight(juce::jlimit(110, 190, nav.getWidth() / 4)));
    folderChip_.setBounds(nav);
    updateFolderChip();

    area.removeFromTop(6);
    auto tools = area.removeFromTop(30);
    const int toolsW = tools.getWidth();
    const int sortW = juce::jlimit(164, 216, toolsW * 28 / 100);
    const int toneW = juce::jlimit(92, 110, toolsW * 15 / 100);
    sortBox_.setBounds(tools.removeFromRight(sortW));
    tools.removeFromRight(8);
    toneBox_.setBounds(tools.removeFromRight(toneW));
    tools.removeFromRight(8);
    searchBox_.setBounds(tools);

    area.removeFromTop(8);
    auto actions = area.removeFromBottom(32);
    commitBtn_.setBounds(actions.removeFromRight(108).reduced(0, 2));
    actions.removeFromRight(6);
    cancelBtn_.setBounds(actions.removeFromRight(76).reduced(0, 2));
    actions.removeFromRight(8);
    autoPlayToggle_.setBounds(actions.removeFromLeft(88).reduced(0, 2));
    actions.removeFromLeft(6);
    playBtn_.setBounds(actions.removeFromLeft(78).reduced(0, 2));
    actions.removeFromLeft(6);
    levelMatchToggle_.setBounds(actions.removeFromLeft(112).reduced(0, 2));
    actions.removeFromLeft(8);
    midiHintLabel_.setBounds(actions);

    area.removeFromBottom(8);
    table_.setBounds(area);
    auto& header = table_.getHeader();
    const int tableW = juce::jmax(100, table_.getWidth());
    const int w1 = tableW * 44 / 100;
    const int w2 = tableW * 34 / 100;
    header.setColumnWidth(1, w1);
    header.setColumnWidth(2, w2);
    header.setColumnWidth(3, juce::jmax(72, tableW - w1 - w2));
}

void SampleBrowserModal::moveSelection(int delta) {
    const int rows = static_cast<int>(files_.size());
    if (rows == 0)
        return;
    const int current = table_.getSelectedRow();
    const int next = current < 0 ? (delta > 0 ? 0 : rows - 1) : juce::jlimit(0, rows - 1, current + delta);
    table_.selectRow(next);
}

bool SampleBrowserModal::handleShortcut(const juce::KeyPress& key, bool fromSearchBox) {
    const auto mods = key.getModifiers();
    if (mods.isCommandDown() && juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(key.getKeyCode())) == 'F') {
        searchBox_.grabKeyboardFocus();
        searchBox_.selectAll();
        return true;
    }
    if (mods.isAltDown() && key.isKeyCode(juce::KeyPress::upKey)) {
        goUp();
        return true;
    }
    if (mods.isAltDown() && key.isKeyCode(juce::KeyPress::leftKey)) {
        goBack();
        return true;
    }
    if (!fromSearchBox && !mods.isAnyModifierKeyDown() && key.isKeyCode(juce::KeyPress::backspaceKey)) {
        goUp();
        return true;
    }
    if (fromSearchBox && !mods.isAnyModifierKeyDown()) {
        // Let the arrows drive the list while the search box has focus.
        if (key.isKeyCode(juce::KeyPress::downKey)) {
            moveSelection(1);
            return true;
        }
        if (key.isKeyCode(juce::KeyPress::upKey)) {
            moveSelection(-1);
            return true;
        }
        if (key.isKeyCode(juce::KeyPress::pageDownKey)) {
            moveSelection(8);
            return true;
        }
        if (key.isKeyCode(juce::KeyPress::pageUpKey)) {
            moveSelection(-8);
            return true;
        }
    }
    return false;
}

bool SampleBrowserModal::keyPressed(const juce::KeyPress& key, juce::Component* originatingComponent) {
    return handleShortcut(key, originatingComponent == &searchBox_);
}

bool SampleBrowserModal::keyPressed(const juce::KeyPress& key) {
    if (handleShortcut(key, false))
        return true;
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
