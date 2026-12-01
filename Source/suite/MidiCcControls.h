#pragma once

#include "MidiCcMapping.h"

inline void refreshMidiCcControl(juce::Component& control, const juce::String& id,
                                 const juce::AudioProcessorValueTreeState& state, const MidiCcMapping& mapping)
{
    const auto* raw = state.getRawParameterValue(id);
    if (raw == nullptr || control.isMouseButtonDown(true))
        return;

    const float host = raw->load(std::memory_order_relaxed);
    const float effective = mapping.valueFor(raw);
    const bool showingMidi = !juce::approximatelyEqual(host, effective);
    const juce::Identifier mirrorProperty("midiCcMirror");
    auto& properties = control.getProperties();
    if (!showingMidi && !properties.contains(mirrorProperty))
        return;

    if (auto* slider = dynamic_cast<juce::Slider*>(&control)) {
        for (auto* child : slider->getChildren())
            if (auto* label = dynamic_cast<juce::Label*>(child); label != nullptr && label->isBeingEdited())
                return;
        slider->setValue(effective, juce::dontSendNotification);
    } else if (auto* combo = dynamic_cast<juce::ComboBox*>(&control)) {
        const auto normalized = state.getParameter(id)->convertTo0to1(effective);
        combo->setSelectedItemIndex(juce::roundToInt(normalized * static_cast<float>(combo->getNumItems() - 1)),
                                    juce::dontSendNotification);
    } else if (auto* button = dynamic_cast<juce::Button*>(&control)) {
        button->setToggleState(effective > 0.5f, juce::dontSendNotification);
    } else {
        return;
    }

    if (showingMidi)
        properties.set(mirrorProperty, true);
    else
        properties.remove(mirrorProperty);
}
