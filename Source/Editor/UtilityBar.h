#pragma once

#include "ParamBinding.h"
#include "Processor/PluginProcessor.h"
#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace openfruit::editor {

class IconButton final : public PopupButton {
public:
    enum class Icon { Undo, Redo, Folder, PrevSample, NextSample };

    IconButton(Icon icon, const juce::String& title, const juce::String& tooltip);
    void setPalette(const Palette& palette);
    void paintButton(juce::Graphics& g, bool isMouseOverButton, bool isButtonDown) override;

private:
    Icon icon_;
    Palette palette_;
};

class PresetButton final : public PopupButton {
public:
    PresetButton();
    void setPalette(const Palette& palette);
    void setPresetDisplay(const juce::String& name, bool edited);
    void setPopupOpen(bool open);
    void paintButton(juce::Graphics& g, bool isMouseOverButton, bool isButtonDown) override;

private:
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;
    juce::String displayText_ { "Citrus" };
    bool isEdited_ = false;
    bool isOpen_ = false;
};

class UtilityBar final : public juce::Component, private juce::ChangeListener {
public:
    static constexpr int kHeight = 44;

    UtilityBar(OpenFruitAudioProcessor& processor, ParamRegistry& registry);
    ~UtilityBar() override;

    void setPalette(const Palette& palette);
    void updateFromEngine();
    void setPreset(const juce::String& name, bool edited);
    void setPresetPopupOpen(bool open);
    [[nodiscard]] juce::Rectangle<int> presetSelectorBounds() const noexcept;

    std::function<void()> onShowPresets;
    std::function<void(int delta)> onStepPreset;
    std::function<void()> onUndoRedo;
    std::function<void(int slot)> onSelectSlot;
    std::function<void(int from, int to)> onCopySlot;
    std::function<void()> onShowLibrary;
    std::function<void()> onShowSettings;
    std::function<void()> onPanic;
    std::function<void(engine::Theme)> onThemeChanged;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void refreshAbAndUndo();

    OpenFruitAudioProcessor& processor_;
    ParamRegistry& registry_;
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;
    std::unique_ptr<juce::Drawable> citrusLogo_;
    float lastPhase_ = -1.0f;

    IconButton undoBtn_;
    IconButton redoBtn_;
    SegmentedControl abSeg_;
    MenuTextButton copyAToB_ { "A>B" };
    MenuTextButton copyBToA_ { "B>A" };

    MenuTextButton prevPresetBtn_ { "<" };
    PresetButton presetBtn_;
    MenuTextButton nextPresetBtn_ { ">" };

    MenuTextButton libraryBtn_ { "Library" };
    MenuTextButton setupBtn_ { "Setup" };
    MenuTextButton panicBtn_ { "Panic" };
    LockableComboBox themeBox_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> themeAttachment_;
};

} // namespace openfruit::editor
