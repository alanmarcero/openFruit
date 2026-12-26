#pragma once

#include "Engine/Types.h"
#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace openfruit::editor {

class StepPad final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer {
public:
    StepPad(int trackIdx, int stepIdx);
    ~StepPad() override;

    void setPalette(const Palette& palette);
    void setStepData(const engine::StepData& data);
    void setPlayheadState(bool isPlayhead, bool live);
    void setSelected(bool selected);
    void setSilencedNote(const juce::String& note);
    // Decays hit glow on 30 Hz timer.
    void tickGlow();

    std::function<void(bool newActive)> onToggle;
    std::function<void(int newTune)> onTuneChange;
    std::function<void(float newVelocity)> onVelocityChange;
    std::function<void(int rowX, bool active)> onPaint;
    std::function<void()> onEditBegan;
    std::function<void()> onEditEnded;
    std::function<void()> onSelectStep;

    juce::String getTooltip() override;
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;

private:
    void timerCallback() override;

    juce::SharedResourcePointer<FruitFonts> fonts_;
    const int trackIdx_;
    const int stepIdx_;
    Palette palette_;
    engine::StepData data_ {};
    bool isPlayhead_ = false;
    bool playheadLive_ = true;
    bool isSelected_ = false;
    float glowAmount_ = 0.0f;
    juce::String silencedNote_;

    bool wasActive_ = false;
    bool velocityDragged_ = false;
    bool painting_ = false;
    bool paintActive_ = false;
    int dragStartTune_ = 0;
    bool tuneDragged_ = false;
    bool tuneGesture_ = false;
    bool leftGesture_ = false;
    juce::Point<int> dragStartPos_;
    float dragStartVelocity_ = 0.85f;
};

} // namespace openfruit::editor
