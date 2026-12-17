#include "PluginEditor.h"
#include "Processor/PluginProcessor.h"

juce::AudioProcessorEditor* OpenFruitAudioProcessor::createEditor() {
    return new openfruit::editor::OpenFruitAudioProcessorEditor(*this);
}
