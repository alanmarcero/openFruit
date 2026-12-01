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
