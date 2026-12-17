#pragma once

#include "Engine/Engine.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <functional>
#include <utility>
#include <vector>

namespace openfruit::plugin {

[[nodiscard]] bool isFactoryPresetName(const juce::String& name);
[[nodiscard]] std::vector<std::pair<juce::String, juce::MemoryBlock>> buildFactoryPresets(
    engine::Engine& engine,
    juce::AudioProcessorValueTreeState& apvts,
    const std::function<juce::MemoryBlock(const juce::String& presetName)>& captureNamedState);

} // namespace openfruit::plugin
