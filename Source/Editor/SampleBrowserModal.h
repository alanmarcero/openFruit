#pragma once

#include "Engine/Sample.h"
#include "ParamBinding.h"
#include "Processor/PluginProcessor.h"
#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace openfruit::editor {

using BrowserFileItem = openfruit::ListedSample;

class SampleBrowserModal final : public juce::Component,
                                 public juce::TableListBoxModel,
                                 public juce::KeyListener,
                                 public juce::FileDragAndDropTarget {
public:
    SampleBrowserModal(int targetTrackIdx, OpenFruitAudioProcessor& processor, const juce::File& initialFolder = {});
    ~SampleBrowserModal() override;

    void setPalette(const Palette& palette);
    void setFolder(const juce::File& folder);
    bool clearSearchIfNotEmpty();
    [[nodiscard]] int targetTrackIndex() const noexcept { return targetTrackIdx_; }

    std::function<void()> onClose;
    std::function<void()> onSampleLoaded;
    std::function<void(const juce::File&)> onFolderChanged;

    int getNumRows() override;
    void paintRowBackground(juce::Graphics& g, int rowNumber, int width, int height, bool rowIsSelected) override;
    void paintCell(juce::Graphics& g, int rowNumber, int columnId, int width, int height, bool rowIsSelected) override;
    void selectedRowsChanged(int lastRowSelected) override;
    void cellDoubleClicked(int rowNumber, int columnId, const juce::MouseEvent& event) override;
    void returnKeyPressed(int row) override;
    void sortOrderChanged(int newSortColumnId, bool isForwards) override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool keyPressed(const juce::KeyPress& key, juce::Component* originatingComponent) override;
    // An audition must not keep sounding once focus leaves the browser.
    void focusOfChildComponentChanged(FocusChangeType cause) override;

private:
    void enterFolder(const juce::File& folder, bool recordHistory);
    void goUp();
    void goBack();
    void togglePin();
    void showFolderMenu();
    void updateFolderChip();
    void updateNavigation();
    void updateCount();
    bool handleShortcut(const juce::KeyPress& key, bool fromSearchBox);
    void moveSelection(int delta);

    void refreshFileList();
    void sortItems();
    void applyFilter();
    void revealChosenFile(const juce::File& file);
    void selectFileByPath(const std::string& fullPath);
    [[nodiscard]] engine::SamplePtr loadItemSample(const BrowserFileItem& item) const;
    void stopAudition();
    void previewSelectedItem();
    void commitSelection();
    void syncHeaderToSortMode();

    const int targetTrackIdx_;
    OpenFruitAudioProcessor& processor_;
    SlotBrowser::State& slot_; // this slot's folder and filters, shared with rack scrolling
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;
    bool syncingSort_ = false;
    bool restoringSelection_ = false;
    bool scanCapped_ = false;
    int sortMode_ = 1; // 1=Length asc, 2=Length desc, 3=Name, 4=Tone

    juce::File currentFolder_;
    std::vector<juce::File> history_; // folders left by navigation, newest last
    std::vector<BrowserFileItem> allFiles_;
    std::vector<BrowserFileItem> files_;

    juce::Label titleLabel_;
    juce::Label folderChip_;
    juce::Label countLabel_;
    juce::TextEditor searchBox_;
    MenuTextButton browseFolderBtn_ { "Browse folder..." };
    MenuTextButton clearCacheBtn_ { "Clear cache" };
    MenuTextButton upBtn_ { "Up" };
    MenuTextButton backBtn_ { "Back" };
    MenuTextButton foldersBtn_ { "Folders" };
    MenuTextButton pinBtn_ { "Pin" };
    juce::ComboBox sortBox_;
    juce::ComboBox toneBox_; // 1 = all tones, 2..13 = root C..B in any octave

    juce::TableListBox table_;

    LockableToggleButton autoPlayToggle_ { "Autoplay" };
    LockableToggleButton levelMatchToggle_ { "Level match" };
    MenuTextButton playBtn_ { "Preview" };
    juce::Label midiHintLabel_;
    MenuTextButton commitBtn_ { "Load sample" };
    MenuTextButton cancelBtn_ { "Cancel" };

    std::unique_ptr<juce::FileChooser> fileChooser_;
};

} // namespace openfruit::editor
