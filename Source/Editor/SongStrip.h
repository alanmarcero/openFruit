#pragma once

#include "ParamBinding.h"
#include "Processor/PluginProcessor.h"
#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <memory>

namespace openfruit::editor {

class SongStrip final : public juce::Component {
public:
    static constexpr int kHeight = 56;

    SongStrip(OpenFruitAudioProcessor& processor, ParamRegistry& registry);
    ~SongStrip() override;

    void setPalette(const Palette& palette);
    void updateFromEngine();

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    struct SectionCard {
        juce::Rectangle<int> bounds;
        juce::Rectangle<int> labelBounds;
        LockableComboBox pageBox;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> pageAttachment;
        MenuTextButton minusBtn { "-" };
        LockableSlider barsSlider;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> barsAttachment;
        MenuTextButton plusBtn { "+" };
        LockableToggleButton fillBtn { "Fill" };
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> fillAttachment;
    };

    OpenFruitAudioProcessor& processor_;
    ParamRegistry& registry_;
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;
    std::array<SectionCard, engine::kNumSections> cards_;
    int playingSection_ = -1;
    int playingBar_ = 0;
    int playingTotalBars_ = 1;
    float playingProgress_ = 0.0f;
};

} // namespace openfruit::editor
