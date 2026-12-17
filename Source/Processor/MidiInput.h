#pragma once

#include "Engine/Engine.h"

#include <juce_audio_basics/juce_audio_basics.h>

namespace openfruit::plugin {

struct MidiBlockOptions {
    int midiChannelFilter = 0;
    float velocityCurve = 0.0f;
    float pitchBendRangeSemitones = 2.0f;
    bool sustainInverted = false;
    bool ignoreProgramChange = false;
    int scaleLockRoot = 0;
    int scaleLockType = 0;
    float* monoScratchRight = nullptr;
    int monoScratchCapacity = 0;
    engine::TrackOutputs trackOutputs {};
    void* context = nullptr;
    bool (*isCcMapped)(void*, int) = nullptr;
    void (*onCc)(void*, int, int) = nullptr;
    void (*onResetAllControllers)(void*) = nullptr;
    void (*onProgramChange)(void*, int) = nullptr;
};

// Splits rendering at every incoming MIDI event offset so sample timing is sample-accurate.
void processMidiBlock(engine::Engine& engine,
                      const juce::MidiBuffer& midiMessages,
                      float* left,
                      float* right,
                      int numSamples,
                      double bpm,
                      double ppqPosition,
                      bool isHostPlaying,
                      double sampleRate,
                      const MidiBlockOptions& options = {});

} // namespace openfruit::plugin
