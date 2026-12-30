#pragma once

#include "ParamBinding.h"
#include "Processor/PluginProcessor.h"
#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>

namespace openfruit::editor {

class PlayButton final : public PopupButton {
public:
    PlayButton();
    void setPalette(const Palette& palette);
    void setTransportState(bool playing, bool armed);
    void paintButton(juce::Graphics& g, bool isMouseOverButton, bool isButtonDown) override;

private:
    Palette palette_;
    bool playing_ = false;
    bool armed_ = false;
};

class TransportStrip final : public juce::Component {
public:
    static constexpr int kHeight = 76;

    TransportStrip(OpenFruitAudioProcessor& processor, ParamRegistry& registry);
    ~TransportStrip() override;

    void setPalette(const Palette& palette);
    void updateFromParameters();

    [[nodiscard]] engine::Page shownPage() const noexcept { return shownPage_; }
    [[nodiscard]] bool playheadLive() const noexcept { return playheadLive_; }
    [[nodiscard]] int trackCount() const noexcept { return trackCount_; }
    [[nodiscard]] engine::MidiRouting midiRouting() const noexcept { return midiRouting_; }
    [[nodiscard]] bool isSongMode() const noexcept { return songMode_; }

    std::function<void()> onTrackCountChanged;
    std::function<void()> onMidiRoutingChanged;
    std::function<void()> onShownPageChanged;
    std::function<void()> onSongModeChanged;
    std::function<void(juce::Component& target, engine::Page page)> onPatternMenu;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    OpenFruitAudioProcessor& processor_;
    ParamRegistry& registry_;
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;

    PlayButton playBtn_;
    juce::Rectangle<int> lcdBounds_;
    juce::String lcdPosText_ { "001.1.1" };
    juce::String lcdStateText_ { "STOPPED" };
    juce::String lcdBpmText_ { "120.0 BPM" };
    int lcdStatusIndex_ = 0; // 0=Stopped, 1=Armed, 2=Playing

    SegmentedControl patternSeg_;
    LockableToggleButton songToggle_ { "Song" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> songAttachment_;
    LockableToggleButton followToggle_ { "Follow" };

    FruitKnob swingKnob_;
    FruitKnob accentKnob_;
    FruitKnob everyKnob_;
    FruitKnob humanKnob_;

    SegmentedControl tracksSeg_;
    SegmentedControl midiRoutingSeg_;
    FruitKnob masterKnob_;
    FruitKnob outputKnob_;

    std::array<juce::Rectangle<int>, 6> groupLabelBounds_;
    std::array<int, 4> dividerXs_ {};

    engine::Page shownPage_ = engine::Page::A;
    bool playheadLive_ = true;
    int trackCount_ = 4;
    engine::MidiRouting midiRouting_ = engine::MidiRouting::Octaves;
    bool songMode_ = false;
};

} // namespace openfruit::editor
