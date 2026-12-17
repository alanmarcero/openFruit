#pragma once

#include "Engine/Engine.h"

#include <juce_data_structures/juce_data_structures.h>

namespace openfruit::plugin {

[[nodiscard]] juce::ValueTree makePatternState(const engine::Engine& engine);
void restorePatternState(const juce::ValueTree& patterns, engine::Engine& engine);

} // namespace openfruit::plugin
