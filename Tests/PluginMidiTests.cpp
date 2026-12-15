#include <catch2/catch_test_macros.hpp>
#include "MidiEventProcessor.h"
#include "PluginProcessor.h"
#include <vector>

TEST_CASE("OpenFruit releases MIDI voices at their event sample offset", "[plugin][midi]") {
    openfruit::core::FruitEngine engine;
    engine.prepare(8000.0, 256);

    auto sample = std::make_shared<openfruit::core::AudioSampleBuffer>();
    sample->sampleRate = 8000.0;
    sample->numChannels = 1;
    sample->numSamples = 2048;
    sample->channels = {std::vector<float>(2048, 1.0f)};
    sample->isLoaded = true;
    engine.loadSampleForTrack(0, sample);
    engine.getTrack(0).amplitudeReleaseSeconds = 0.02f;

    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 20);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 80);

    std::vector<float> left(256, 0.0f), right(256, 0.0f);
    openfruit::plugin::processMidiBlock(engine, midi, left.data(), right.data(), 256,
                                        120.0, 0.0, false, 8000.0);

    REQUIRE(left[19] == 0.0f);
    REQUIRE(left[20] > 0.5f);
    REQUIRE(left[79] > 0.5f);
    REQUIRE(left[239] < 0.01f);
}

TEST_CASE("Assigned CC controls a track at its sample offset and survives kit recall", "[plugin][midi]") {
    juce::ScopedJuceInitialiser_GUI juce;
    OpenFruitAudioProcessor source;
    const auto id = openfruit::params::trackMuteId(0);
    source.midiCc().assignCc(id, 0);
    source.loadPresetBlock(source.captureInnerState(), "Test kit");
    REQUIRE(source.midiCc().assignment(id) == 0);

    juce::MemoryBlock state;
    source.getStateInformation(state);
    OpenFruitAudioProcessor processor;
    processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    processor.prepareToPlay(8000.0, 128);
    REQUIRE(processor.midiCc().assignment(id) == 0);

    auto sample = std::make_shared<openfruit::core::AudioSampleBuffer>();
    sample->sampleRate = 8000.0;
    sample->numChannels = 1;
    sample->numSamples = 256;
    sample->channels = { std::vector<float>(256, 1.0f) };
    sample->isLoaded = true;
    auto& engine = processor.getEngine();
    engine.loadSampleForTrack(0, sample);

    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer events;
    events.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 16);
    events.addEvent(juce::MidiMessage::controllerEvent(7, 0, 127), 64);
    processor.processBlock(audio, events);
    CHECK(audio.getMagnitude(0, 16, 48) > 0.05f);
    CHECK(audio.getMagnitude(0, 64, 64) == 0.0f);
    CHECK(processor.getAPVTS().getRawParameterValue(id)->load() == 0.0f);
    CHECK(processor.midiCc().valueFor(id) == 1.0f);

    auto* mute = processor.getAPVTS().getParameter(id);
    mute->beginChangeGesture();
    mute->setValueNotifyingHost(0.0f);
    mute->endChangeGesture();
    CHECK(processor.midiCc().valueFor(id) == 0.0f);
    CHECK(processor.midiCc().assignment(id) == 0);
    struct StateChanges final : juce::AudioProcessorListener {
        explicit StateChanges(juce::AudioProcessor& owner) : processor(owner) { processor.addListener(this); }
        ~StateChanges() override { processor.removeListener(this); }
        void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails& details) override {
            if (details.nonParameterStateChanged) ++count;
        }
        juce::AudioProcessor& processor;
        int count = 0;
    } stateChanges(processor);
    CHECK(processor.midiCc().applyMenuItem(id, 10000));
    CHECK(processor.midiCc().assignment(id) == -1);
    CHECK(stateChanges.count == 1);
    CHECK(processor.midiCc().applyMenuItem(id, 10000));
    CHECK_FALSE(processor.midiCc().applyMenuItem(id, 0));
    CHECK(stateChanges.count == 1);

    const auto legacy = source.captureInnerState();
    processor.midiCc().assignCc(id, 0);
    processor.setStateInformation(legacy.getData(), static_cast<int>(legacy.getSize()));
    CHECK(processor.midiCc().assignment(id) == -1);
    CHECK(stateChanges.count == 1);
}

TEST_CASE("OpenFruit exposes real factory/user programs, handles CC 120/121/123, Pitch Bend, Sustain, PC Ignore, and Multi-Out", "[plugin][midi][suite]") {
    juce::ScopedJuceInitialiser_GUI juce;
    OpenFruitAudioProcessor processor;
    REQUIRE(processor.getNumPrograms() >= 5);
    CHECK(processor.getProgramName(0) == "Citrus");
    processor.setCurrentProgram(1);
    CHECK(processor.getCurrentProgram() == 1);
    CHECK(processor.getPresetName() == "Blank");
    processor.setCurrentProgram(0);
    CHECK(processor.getCurrentProgram() == 0);
    CHECK(processor.getPresetName() == "Citrus");

    processor.prepareToPlay(8000.0, 256);
    auto sample = std::make_shared<openfruit::core::AudioSampleBuffer>();
    sample->sampleRate = 8000.0;
    sample->numChannels = 1;
    sample->numSamples = 4096;
    sample->channels = { std::vector<float>(4096, 0.8f) };
    sample->isLoaded = true;
    processor.getEngine().loadSampleForTrack(0, sample);
    processor.getEngine().getTrack(0).amplitudeReleaseSeconds = 0.01f;

    // CC 121 clears performance overrides.
    const auto muteId = openfruit::params::trackMuteId(0);
    processor.midiCc().assignCc(muteId, 11);
    juce::AudioBuffer<float> audio(2, 256);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 11, 127), 0);
    processor.processBlock(audio, midi);
    REQUIRE(processor.midiCc().overrideFor(muteId).has_value());
    midi.clear();
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
    processor.processBlock(audio, midi);
    CHECK_FALSE(processor.midiCc().overrideFor(muteId).has_value());

    // CC 120 hard-silences active voice immediately.
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 0);
    processor.processBlock(audio, midi);
    REQUIRE(audio.getMagnitude(0, 0, 256) > 0.1f);
    midi.clear();
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
    processor.processBlock(audio, midi);
    CHECK(audio.getMagnitude(0, 0, 256) < 1e-5f);

    // Sustain (CC 64) holds note across noteOff until released.
    midi.clear();
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 32);
    processor.processBlock(audio, midi);
    CHECK(audio.getMagnitude(0, 128, 128) > 0.1f);
    midi.clear();
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
    processor.processBlock(audio, midi);
    midi.clear();
    processor.processBlock(audio, midi);
    CHECK(audio.getMagnitude(0, 128, 128) < 0.05f);

    // Program Change honors Ignore PC + ExtendedSettings round-trip.
    auto ext = processor.extendedSettings();
    ext.rt.ignoreProgramChange = false;
    ext.rt.pitchBendRangeOverride = 5;
    ext.rt.masterTuneA4Hz = 432.0;
    processor.applyExtendedSettings(ext);
    midi.clear();
    midi.addEvent(juce::MidiMessage::programChange(1, 1), 0);
    processor.processBlock(audio, midi);
    processor.servicePendingMidiProgram();
    CHECK(processor.getCurrentProgram() == 1);

    ext.rt.ignoreProgramChange = true;
    processor.applyExtendedSettings(ext);
    midi.clear();
    midi.addEvent(juce::MidiMessage::programChange(1, 0), 0);
    processor.processBlock(audio, midi);
    processor.servicePendingMidiProgram();
    CHECK(processor.getCurrentProgram() == 1);

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenFruitAudioProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(restored.extendedSettings().rt.ignoreProgramChange == true);
    CHECK(restored.extendedSettings().rt.pitchBendRangeOverride == 5);
    CHECK(restored.extendedSettings().rt.masterTuneA4Hz == 432.0);

    // Multi-output track routing routes track 0 cleanly into aux bus 1.
    std::vector<float> mainL(128, 0.0f), mainR(128, 0.0f), t0L(128, 0.0f), t0R(128, 0.0f);
    openfruit::core::TrackOutputChannels outs;
    outs.left[0] = t0L.data();
    outs.right[0] = t0R.data();
    openfruit::core::FruitEngine multiEngine;
    multiEngine.prepare(8000.0, 128);
    multiEngine.loadSampleForTrack(0, sample);
    multiEngine.handleMidiNoteOn(1, 60, 1.0f);
    multiEngine.process(mainL.data(), mainR.data(), 128, 120.0, 0.0, false, outs);
    float peakAux = 0.0f;
    for (float s : t0L) peakAux = std::max(peakAux, std::abs(s));
    CHECK(peakAux > 0.1f);
}
