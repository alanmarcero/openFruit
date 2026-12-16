#pragma once

#include "FruitEngine.h"
#include <juce_audio_basics/juce_audio_basics.h>

namespace openfruit::plugin {

struct MidiBlockOptions {
    int midiChannelFilter = 0; // 0=Omni, 1..16
    float velocityCurve = 0.0f;
    float pitchBendRangeSemitones = 2.0f;
    bool sustainInverted = false;
    bool ignoreProgramChange = false;
    int scaleLockRoot = 0;
    int scaleLockType = 0;
    float* monoScratchRight = nullptr;
    int monoScratchCapacity = 0;
    core::TrackOutputChannels trackOutputs{};
    bool (*isCcMapped)(void*, int) = nullptr;
    void (*onResetAllControllers)(void*) = nullptr;
    void (*onProgramChange)(void*, int) = nullptr;
    void (*onBankSelect)(void*, int, int) = nullptr;
};

void processMidiBlock(core::FruitEngine& engine,
                      const juce::MidiBuffer& midiMessages,
                      float* left,
                      float* right,
                      int numSamples,
                      double bpm,
                      double ppqPosition,
                      bool isHostPlaying,
                      double sampleRate,
                      void* ccContext = nullptr,
                      void (*handleCc)(void*, int, int) = nullptr,
                      const MidiBlockOptions& options = {});

} // namespace openfruit::plugin
