#pragma once

#include "ParamBinding.h"
#include "Processor/PatternEdits.h"
#include "Processor/PluginProcessor.h"
#include "StepPad.h"
#include "Theme.h"
#include "UtilityBar.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace openfruit::editor {

inline constexpr int kTrackLaneWidth = 320;
inline constexpr int kPadGroupGap = 4;

class SamplePadButton final : public PopupButton {
public:
    explicit SamplePadButton(int trackIdx);
    void setPalette(const Palette& palette);
    void setSample(engine::SamplePtr sample, const juce::String& fallbackName);
    [[nodiscard]] bool isMissing() const noexcept { return isMissing_; }
    [[nodiscard]] const juce::String& noteBadge() const noexcept { return noteBadge_; }
    void paintButton(juce::Graphics& g, bool isMouseOverButton, bool isButtonDown) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;
    // The slot's browser: the wheel or a click on the arrows shown at either end steps to the previous
    // (-1) or next (+1) sample in its folder, with the slot's filters applied.
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseMove(const juce::MouseEvent& event) override;
    void mouseExit(const juce::MouseEvent& event) override;

    std::function<void()> onDoubleClick;
    std::function<void(int delta)> onStep;

private:
    static constexpr int kArrowWidth = 16;
    [[nodiscard]] int arrowAt(juce::Point<int> position) const noexcept; // -1 left, +1 right, 0 none

    const int trackIdx_;
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;
    engine::SamplePtr sample_;
    juce::Path thumbPath_;
    juce::String noteBadge_;
    bool isMissing_ = false;
    int hoverArrow_ = 0;
    int pressedArrow_ = 0;
    float wheelAccum_ = 0.0f;
};

class TrackRow final : public juce::Component,
                       public juce::SettableTooltipClient,
                       public juce::FileDragAndDropTarget {
public:
    TrackRow(int trackIdx, OpenFruitAudioProcessor& processor, ParamRegistry& registry);
    ~TrackRow() override;

    void setPalette(const Palette& palette);
    void updateFromState(engine::Page shownPage, bool selected, bool anySolo);
    void updatePlayhead(int currentStep, bool live);
    void updateMeter();
    void tickPadGlows();
    void setSelectedStep(int stepIdx);

    [[nodiscard]] int trackIndex() const noexcept { return trackIdx_; }
    [[nodiscard]] bool isSoloed() const noexcept { return soloBtn_.getToggleState(); }

    std::function<void(int trackIdx)> onSelectTrack;
    std::function<void(int trackIdx, int stepIdx)> onSelectStep;
    std::function<void(int trackIdx)> onOpenBrowser;
    std::function<void()> onSampleLoaded;
    std::function<void(std::vector<plugin::StepChange>)> onStepsEdited;
    std::function<void(juce::Component& target, engine::Page page, int trackIdx)> onRowMenu;

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& event) override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

private:
    void paintRowSteps(int rowX, bool active);
    void commitRowEdit();

    const int trackIdx_;
    OpenFruitAudioProcessor& processor_;
    ParamRegistry& registry_;
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;

    LockableToggleButton muteBtn_ { "M" };
    LockableToggleButton soloBtn_ { "S" };
    LockableSlider levelKnob_;
    LockableSlider panKnob_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> levelAttachment_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> panAttachment_;
    SamplePadButton sampleBtn_;
    IconButton folderBtn_;

    std::array<std::unique_ptr<StepPad>, engine::kStepsPerPage> pads_;
    engine::Page shownPage_ = engine::Page::A;
    bool isSelected_ = false;
    bool fileDragHover_ = false;
    float meterLevel_ = 0.0f;
    int selectedStep_ = -1;

    bool editOpen_ = false;
    int paintStep_ = 0;
    engine::Page editPage_ = engine::Page::A;
    engine::PageSteps editBefore_ {};
};

} // namespace openfruit::editor
