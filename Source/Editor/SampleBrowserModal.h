#pragma once

#include "Engine/Sample.h"
#include "Processor/PluginProcessor.h"
#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace openfruit::editor {

struct BrowserFileItem {
    std::string fullPath;
    std::string fileName;
    int64_t fileSize = 0;
    int64_t modTime = 0;
    engine::ToneAnalysis tone;
    bool hasTone = false;
};

class SampleBrowserModal final : public juce::Component,
                                 public juce::TableListBoxModel,
                                 public juce::FileDragAndDropTarget {
public:
    SampleBrowserModal(int targetTrackIdx, OpenFruitAudioProcessor& processor, const juce::File& initialFolder = {});
    ~SampleBrowserModal() override;

    void setPalette(const Palette& palette);
    void setFolder(const juce::File& folder);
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

private:
    void refreshFileList();
    void sortItems();
    void applyFilter();
    void selectFileByPath(const std::string& fullPath);
    void previewSelectedItem();
    void commitSelection();
    void syncHeaderToSortMode();

    const int targetTrackIdx_;
    OpenFruitAudioProcessor& processor_;
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;
    bool syncingSort_ = false;
    bool restoringSelection_ = false;
    int sortMode_ = 1; // 1=Length asc, 2=Length desc, 3=Name, 4=Tone

    juce::File currentFolder_;
    std::vector<BrowserFileItem> allFiles_;
    std::vector<BrowserFileItem> files_;

    juce::Label titleLabel_;
    juce::Label folderChip_;
    juce::TextEditor searchBox_;
    juce::TextButton browseFolderBtn_ { "Browse folder..." };
    juce::TextButton clearCacheBtn_ { "Clear cache" };
    juce::ComboBox sortBox_;
    juce::ComboBox toneBox_; // 1 = all tones, 2..13 = root C..B in any octave

    juce::TableListBox table_;

    juce::ToggleButton autoPlayToggle_ { "Autoplay" };
    juce::TextButton playBtn_ { "Preview" };
    juce::Label midiHintLabel_;
    juce::TextButton commitBtn_ { "Load sample" };
    juce::TextButton cancelBtn_ { "Cancel" };

    std::unique_ptr<juce::FileChooser> fileChooser_;
};

} // namespace openfruit::editor
