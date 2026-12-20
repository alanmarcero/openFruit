#pragma once

#include "ParamBinding.h"
#include "Processor/PatternEdits.h"
#include "Processor/PluginProcessor.h"
#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace openfruit::editor {

class InspectorPanel final : public juce::Component {
public:
    static constexpr int kWidth = 312;
    enum class Tab { Track = 0, Step = 1 };

    InspectorPanel(OpenFruitAudioProcessor& processor, ParamRegistry& registry);
    ~InspectorPanel() override;

    void setPalette(const Palette& palette);
    void setTab(Tab tab);
    [[nodiscard]] Tab activeTab() const noexcept { return activeTab_; }
    void setTarget(int trackIdx, engine::Page page, int stepIdx, int visibleTrackCount);
    void refreshFromState();

    [[nodiscard]] int selectedTrack() const noexcept { return trackIdx_; }
    [[nodiscard]] int selectedStep() const noexcept { return stepIdx_; }

    std::function<void(int trackIdx)> onStepTrack;
    std::function<void(int trackIdx)> onBrowseTrack;
    std::function<void(std::vector<plugin::StepChange>)> onStepsEdited;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void bindTrackControls();
    void refreshTrackView();
    void refreshStepView();
    void applyStepChange(const std::function<void(engine::StepData&)>& mutator);
    void beginStepGesture();
    void commitStepGesture();

    OpenFruitAudioProcessor& processor_;
    ParamRegistry& registry_;
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;

    Tab activeTab_ = Tab::Track;
    int trackIdx_ = 0;
    int stepIdx_ = 0;
    int visibleTrackCount_ = 8;
    engine::Page shownPage_ = engine::Page::A;

    SegmentedControl tabSeg_;

    juce::Component trackPage_;
    juce::Label trackIndexBadge_;
    juce::Label trackSampleLabel_;
    juce::TextButton prevTrackBtn_ { "<" };
    juce::TextButton nextTrackBtn_ { ">" };
    juce::TextButton browseBtn_ { "Browse..." };
    WaveformView trackWaveform_;
    juce::Label midiChLabel_;
    LockableComboBox midiChBox_;
    std::unique_ptr<juce::ParameterAttachment> midiChAttachment_;
    SegmentedControl stepRateSeg_;
    juce::Label keyLabel_;
    LockableComboBox keyBox_;
    std::unique_ptr<juce::ParameterAttachment> keyAttachment_;
    juce::Label rootLabel_;
    LockableComboBox rootBox_;
    std::unique_ptr<juce::ParameterAttachment> rootAttachment_;
    std::array<std::unique_ptr<FruitKnob>, 12> trackKnobs_;

    juce::Component stepPage_;
    juce::Label stepHeaderLabel_;
    juce::ToggleButton stepActiveBtn_ { "On" };
    WaveformView stepWaveform_;
    juce::Label velLabel_, probLabel_, pitchLabel_, timingLabel_;
    juce::Slider velSlider_, probSlider_, pitchSlider_, timingSlider_;
    juce::Label ratchetsLabel_;
    SegmentedControl ratchetsSeg_;
    juce::Label chokeLabel_;
    SegmentedControl chokeSeg_;
    juce::ToggleButton reverseBtn_ { "Reverse" };
    juce::TextButton resetStepBtn_ { "Reset step" };

    bool suppressStepCallbacks_ = false;
    bool stepGestureOpen_ = false;
    engine::StepData stepBefore_ {};
    engine::StepData lastDisplayedStep_ {};
    engine::SamplePtr lastWaveSample_;
};

} // namespace openfruit::editor
