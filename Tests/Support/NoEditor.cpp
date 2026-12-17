#include "Processor/PluginProcessor.h"

juce::AudioProcessorEditor* OpenFruitAudioProcessor::createEditor() {
    return new juce::GenericAudioProcessorEditor(*this);
}
