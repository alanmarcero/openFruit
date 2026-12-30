#pragma once

#include "Processor/PluginProcessor.h"
#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace openfruit::editor {

// Tracks parameter-bound controls so the 30 Hz timer mirrors MIDI CC overrides without a tree walk.
class ParamRegistry {
public:
    void registerControl(juce::Component& control, const juce::String& paramId,
                         std::function<void(float)> mirrorCallback = {});
    void unregisterControl(const juce::Component* control);
    void refreshAll(const juce::AudioProcessorValueTreeState& apvts, const MidiCcMapping& midiCc);

    bool hasCopiedValue = false;

private:
    struct Entry {
        juce::Component::SafePointer<juce::Component> control;
        juce::String paramId;
        std::function<void(float)> mirrorCallback;
    };

    std::vector<Entry> entries_;
};

void addThreeItemParamMenu(juce::PopupMenu& menu, OpenFruitAudioProcessor& processor,
                           const juce::String& paramId, std::vector<float>& valueItems,
                           bool hasCopied);

void handleParamMenuResult(juce::Component& target, OpenFruitAudioProcessor& processor,
                           const juce::String& paramId, int result,
                           const std::vector<float>& valueItems, bool& hasCopied);

void showThreeItemParamMenu(juce::Component& target, OpenFruitAudioProcessor& processor,
                            const juce::String& paramId, ParamRegistry* registry);

// Wraps a JUCE widget so right-clicks or Alt-clicks open the parameter context menu.
template <typename Base>
class PopupComponent : public Base {
public:
    template <typename... Args>
    explicit PopupComponent(Args&&... args) : Base(std::forward<Args>(args)...) {
        if constexpr (std::is_base_of_v<juce::Slider, Base>)
            Base::addMouseListener(&childListener_, true);
    }

    ~PopupComponent() override {
        if constexpr (std::is_base_of_v<juce::Slider, Base>)
            Base::removeMouseListener(&childListener_);
    }

    std::function<void()> onPopupMenu;

    void mouseDown(const juce::MouseEvent& event) override {
        popupClick_ = event.mods.isPopupMenu() || event.mods.isAltDown();
        if (popupClick_) {
            if (onPopupMenu)
                onPopupMenu();
            return;
        }
        Base::mouseDown(event);
    }

    void mouseDrag(const juce::MouseEvent& event) override {
        if (popupClick_ || event.mods.isPopupMenu() || event.mods.isAltDown())
            return;
        Base::mouseDrag(event);
    }

    void mouseDoubleClick(const juce::MouseEvent& event) override {
        if (event.mods.isPopupMenu() || event.mods.isAltDown())
            return;
        Base::mouseDoubleClick(event);
    }

    void mouseUp(const juce::MouseEvent& event) override {
        const bool blocked = popupClick_ || event.mods.isPopupMenu() || event.mods.isAltDown();
        popupClick_ = false;
        if (blocked)
            return;
        Base::mouseUp(event);
    }

private:
    struct ChildPopupListener final : public juce::MouseListener {
        explicit ChildPopupListener(PopupComponent& owner) : owner_(owner) {}
        void mouseDown(const juce::MouseEvent& event) override {
            if (event.eventComponent != &owner_ && (event.mods.isPopupMenu() || event.mods.isAltDown())
                && owner_.onPopupMenu)
                owner_.onPopupMenu();
        }
        PopupComponent& owner_;
    };

    ChildPopupListener childListener_ { *this };
    bool popupClick_ = false;
};

using PopupButton = PopupComponent<juce::Button>;
using MenuTextButton = PopupComponent<juce::TextButton>;
using LockableToggleButton = PopupComponent<juce::ToggleButton>;
using LockableSlider = PopupComponent<juce::Slider>;
using LockableComboBox = PopupComponent<juce::ComboBox>;

void bindSliderControl(LockableSlider& slider, OpenFruitAudioProcessor& processor,
                       const juce::String& paramId, ParamRegistry* registry);

void bindToggleControl(LockableToggleButton& button, OpenFruitAudioProcessor& processor,
                       const juce::String& paramId, ParamRegistry* registry);

void bindComboControl(LockableComboBox& combo, OpenFruitAudioProcessor& processor,
                      const juce::String& paramId, ParamRegistry* registry);

// Labeled rotary knob with mono value readout, fine Shift-drag, double-click reset and 3-item menu.
class FruitKnob final : public juce::Component {
public:
    FruitKnob(const juce::String& label, const juce::String& title, const juce::String& tooltip,
              bool bipolar = false);
    ~FruitKnob() override;

    void bindParameter(OpenFruitAudioProcessor& processor, const juce::String& paramId,
                       ParamRegistry* registry, double skewCentre = 0.0);
    void setAccentColour(juce::Colour colour);
    void setPalette(const Palette& palette);
    [[nodiscard]] LockableSlider& slider() noexcept { return slider_; }

    void resized() override;

private:
    juce::Label label_;
    LockableSlider slider_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment_;
    ParamRegistry* registry_ = nullptr;
};

// Horizontal segmented button strip for discrete choices or step modes.
class SegmentedControl final : public juce::Component {
public:
    SegmentedControl() = default;
    ~SegmentedControl() override;

    void configure(const juce::StringArray& labels, const juce::StringArray& titles,
                   const juce::StringArray& tooltips, bool monoText = false);
    void bindChoiceParameter(OpenFruitAudioProcessor& processor, const juce::String& paramId,
                             ParamRegistry* registry, bool useCustomPopup = false);

    void setSelectedIndex(int index, juce::NotificationType notification = juce::dontSendNotification);
    [[nodiscard]] int selectedIndex() const noexcept { return selectedIndex_; }
    void setSegmentTooltip(int index, const juce::String& tooltip);
    void setAccentColour(juce::Colour colour);

    std::function<void(int index)> onSelect;
    std::function<void(juce::Component& segment, int index)> onSegmentPopup;

    void resized() override;

private:
    std::vector<std::unique_ptr<MenuTextButton>> buttons_;
    int selectedIndex_ = 0;
    OpenFruitAudioProcessor* processor_ = nullptr;
    ParamRegistry* registry_ = nullptr;
    juce::String paramId_;
};

// Displays a mono peak waveform envelope with optional draggable start/end trim handles.
class WaveformView final : public juce::Component, public juce::SettableTooltipClient {
public:
    WaveformView();

    void setPalette(const Palette& palette);
    void setSample(engine::SamplePtr sample);
    void setMissing(bool missing);
    [[nodiscard]] bool isMissing() const noexcept { return isMissing_; }
    void setOverlayBadge(const juce::String& badge);
    [[nodiscard]] const juce::String& overlayBadge() const noexcept { return overlayBadge_; }
    void setLiveBadge(const juce::String& badge);
    [[nodiscard]] const juce::String& liveBadge() const noexcept { return liveBadge_; }
    void setTrimEditable(bool editable);
    void setTrimRegion(float start, float end, bool reversed);
    void setPlayhead(float normalizedPos);

    std::function<void()> onClick;
    std::function<void()> onTrimBegan;
    std::function<void(float start, float end)> onTrimChanged;
    std::function<void()> onTrimEnded;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;

private:
    enum class Handle { None, Start, End };

    void rebuildWaveformPath();

    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;
    engine::SamplePtr sample_;
    juce::Path waveformPath_;
    juce::String overlayBadge_;
    juce::String liveBadge_;
    bool isMissing_ = false;
    bool trimEditable_ = false;
    float trimStart_ = 0.0f;
    float trimEnd_ = 1.0f;
    float playhead_ = -1.0f;
    bool reversed_ = false;
    Handle dragging_ = Handle::None;
};

} // namespace openfruit::editor
