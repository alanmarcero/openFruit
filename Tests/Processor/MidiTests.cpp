#include "Processor/MidiInput.h"
#include "Processor/PluginProcessor.h"

#include "Engine/Sample.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <ranges>
#include <vector>

using namespace openfruit;

namespace {

// Tracks start in MIDI Input mode by default.
void useMidiInput(OpenFruitAudioProcessor& processor, int track = 0) {
    processor.apvts().getParameter(params::trackId(params::TrackParam::Mode, track))->setValueNotifyingHost(1.0f);
}

void useSequence(OpenFruitAudioProcessor& processor, int track = 0) {
    processor.apvts().getParameter(params::trackId(params::TrackParam::Mode, track))->setValueNotifyingHost(0.0f);
}

} // namespace

TEST_CASE("OpenFruit releases MIDI voices at their event sample offset", "[processor][midi]") {
    engine::Engine engine;
    engine.prepare(8000.0, 256);

    auto sample = engine::makeSample("test", "test.wav", 8000.0, { std::vector<float>(2048, 1.0f) });
    engine.setSample(0, sample);
    engine::TrackSettings settings;
    settings.mode = engine::TrackMode::MidiInput;
    settings.releaseSeconds = 0.02f;
    engine.setTrackSettings(0, settings);

    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 20);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 80);

    std::vector<float> left(256, 0.0f);
    std::vector<float> right(256, 0.0f);
    plugin::processMidiBlock(engine, midi, left.data(), right.data(), 256, 120.0, 0.0, false, 8000.0);

    REQUIRE(left[19] == 0.0f);
    REQUIRE(left[20] > 0.5f);
    REQUIRE(left[79] > 0.5f);
    REQUIRE(left[239] < 0.01f);
}

TEST_CASE("Assigned CC controls a track at its sample offset and survives kit recall", "[processor][midi]") {
    juce::ScopedJuceInitialiser_GUI juce;
    OpenFruitAudioProcessor source;
    const auto id = params::trackId(params::TrackParam::Mute, 0);
    source.midiCc().assignCc(id, 0);
    source.loadPresetBlock(source.captureInnerState(), "Test kit");
    REQUIRE(source.midiCc().assignment(id) == 0);

    juce::MemoryBlock state;
    source.getStateInformation(state);

    OpenFruitAudioProcessor processor;
    processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    processor.prepareToPlay(8000.0, 128);
    REQUIRE(processor.midiCc().assignment(id) == 0);

    auto sample = engine::makeSample("tone", "tone.wav", 8000.0, { std::vector<float>(256, 1.0f) });
    processor.engine().setSample(0, sample);
    useMidiInput(processor);

    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer events;
    events.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 16);
    events.addEvent(juce::MidiMessage::controllerEvent(7, 0, 127), 64);
    processor.processBlock(audio, events);

    CHECK(audio.getMagnitude(0, 16, 48) > 0.05f);
    CHECK(audio.getMagnitude(0, 64, 64) == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(id)->load() == 0.0f);
    CHECK(processor.midiCc().valueFor(id) == 1.0f);

    auto* mute = processor.apvts().getParameter(id);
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
            if (details.nonParameterStateChanged)
                ++count;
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

TEST_CASE("Processor exposes factory programs and switches current program", "[processor][programs]") {
    OpenFruitAudioProcessor processor;
    REQUIRE(processor.getNumPrograms() >= 5);
    CHECK(processor.getProgramName(0) == "Citrus");
    CHECK(processor.getProgramName(1) == "Blank");

    processor.setCurrentProgram(1);
    CHECK(processor.getCurrentProgram() == 1);
    CHECK(processor.presetName() == "Blank");

    processor.setCurrentProgram(0);
    CHECK(processor.getCurrentProgram() == 0);
    CHECK(processor.presetName() == "Citrus");
}

TEST_CASE("All 5 factory presets render finite audio with expected transport and MIDI behavior", "[processor][programs][audio]") {
    constexpr double kSampleRate = 48000.0;
    constexpr int kBlockFrames = 512;
    constexpr int kBlocks = 192; // ~2.05 s (1 bar at 120 BPM)

    OpenFruitAudioProcessor processor;
    REQUIRE(processor.getNumPrograms() == 5);

    for (int index = 0; index < 5; ++index) {
        const auto name = processor.getProgramName(index);
        INFO("Preset " << index << ": " << name.toStdString());
        processor.setCurrentProgram(index);
        processor.prepareToPlay(kSampleRate, kBlockFrames);
        processor.engine().setPlaying(true);

        float transportPeak = 0.0f;
        bool transportFinite = true;
        juce::AudioBuffer<float> buffer(2, kBlockFrames);
        juce::MidiBuffer midi;
        for (int block = 0; block < kBlocks; ++block) {
            buffer.clear();
            midi.clear();
            processor.processBlock(buffer, midi);
            for (int ch = 0; ch < 2; ++ch) {
                const float* data = buffer.getReadPointer(ch);
                for (int i = 0; i < kBlockFrames; ++i) {
                    if (!std::isfinite(data[i]))
                        transportFinite = false;
                    transportPeak = std::max(transportPeak, std::abs(data[i]));
                }
            }
        }
        REQUIRE(transportFinite);
        CHECK(transportPeak < 1.0e-5f);

        processor.engine().setPlaying(false);
        float midiPeak = 0.0f;
        bool midiFinite = true;
        for (int block = 0; block < 8; ++block) {
            buffer.clear();
            midi.clear();
            if (block == 0)
                midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(120)), 0);
            processor.processBlock(buffer, midi);
            for (int ch = 0; ch < 2; ++ch) {
                const float* data = buffer.getReadPointer(ch);
                for (int i = 0; i < kBlockFrames; ++i) {
                    if (!std::isfinite(data[i]))
                        midiFinite = false;
                    midiPeak = std::max(midiPeak, std::abs(data[i]));
                }
            }
        }
        REQUIRE(midiFinite);
        CHECK(midiPeak > 0.01f);

        if (name != "Blank") {
            processor.engine().panic();
            std::ranges::for_each(std::views::iota(0, 4), [&](int t) { useSequence(processor, t); });
            processor.engine().setPlaying(true);
            float seqPeak = 0.0f;
            std::ranges::for_each(std::views::iota(0, kBlocks), [&](int) {
                buffer.clear();
                midi.clear();
                processor.processBlock(buffer, midi);
                seqPeak = std::max(seqPeak, buffer.getMagnitude(0, 0, kBlockFrames));
            });
            CHECK(seqPeak > 0.01f);
        }
    }
}

TEST_CASE("CC 121 clears runtime MIDI CC overrides", "[processor][midi]") {
    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 128);

    const auto muteId = params::trackId(params::TrackParam::Mute, 0);
    processor.midiCc().assignCc(muteId, 11);
    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 11, 127), 0);
    processor.processBlock(audio, midi);
    REQUIRE(processor.midiCc().overrideFor(muteId).has_value());

    midi.clear();
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
    processor.processBlock(audio, midi);
    CHECK_FALSE(processor.midiCc().overrideFor(muteId).has_value());
}

TEST_CASE("MIDI Learn binds any openFruit parameter to CC 0-119 including sustain CC 64 and ignores CC 120-127", "[processor][midi-learn]") {
    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 128);
    juce::AudioBuffer<float> audio(2, 128);

    const auto volId = params::trackId(params::TrackParam::Volume, 0);
    processor.midiCc().startLearn(volId);
    REQUIRE(processor.midiCc().isLearning(volId));

    // CC 123 (All Notes Off) must not hijack armed MIDI Learn.
    juce::MidiBuffer stopMidi;
    stopMidi.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 0);
    processor.processBlock(audio, stopMidi);
    CHECK(processor.midiCc().isLearning(volId));

    // CC 64 (Sustain) is captured cleanly when learning instead of being swallowed.
    juce::MidiBuffer learnMidi;
    learnMidi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
    processor.processBlock(audio, learnMidi);
    CHECK_FALSE(processor.midiCc().isLearning());
    CHECK(processor.midiCc().assignment(volId) == 64);
    CHECK(processor.midiCc().flushHostNotification());
}

TEST_CASE("CC 120 hard-silences active voices immediately", "[processor][midi]") {
    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 128);
    auto sample = engine::makeSample("tone", "tone.wav", 8000.0, { std::vector<float>(2048, 0.8f) });
    processor.engine().setSample(0, sample);
    useMidiInput(processor);
    auto* releaseParam = processor.apvts().getParameter(params::trackId(params::TrackParam::Release, 0));
    releaseParam->setValueNotifyingHost(releaseParam->convertTo0to1(0.05f));

    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 0);
    processor.processBlock(audio, midi);
    REQUIRE(audio.getMagnitude(0, 0, 128) > 0.1f);

    midi.clear();
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
    processor.processBlock(audio, midi);
    CHECK(audio.getMagnitude(0, 0, 128) < 1.0e-5f);
}

TEST_CASE("CC 64 sustain holds notes across note-off until released", "[processor][midi]") {
    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 256);
    auto sample = engine::makeSample("tone", "tone.wav", 8000.0, { std::vector<float>(4096, 0.8f) });
    processor.engine().setSample(0, sample);
    useMidiInput(processor);
    auto* releaseParam = processor.apvts().getParameter(params::trackId(params::TrackParam::Release, 0));
    releaseParam->setValueNotifyingHost(releaseParam->convertTo0to1(0.01f));

    juce::AudioBuffer<float> audio(2, 256);
    juce::MidiBuffer midi;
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
}

TEST_CASE("Pitch bend shifts ringing voice pitch within configured bend range", "[processor][midi]") {
    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 512);

    std::vector<float> sine(4096);
    for (size_t i = 0; i < sine.size(); ++i)
        sine[i] = std::sin(2.0f * 3.14159265f * 400.0f * static_cast<float>(i) / 8000.0f);
    processor.engine().setSample(0, engine::makeSample("sine", "sine.wav", 8000.0, { sine }));
    useMidiInput(processor);

    auto ext = processor.extendedSettings();
    ext.rt.pitchBendRangeOverride = 12;
    processor.applyExtendedSettings(ext);

    auto countZeroCrossings = [](const float* data, int start, int count) {
        int crossings = 0;
        for (int i = start + 1; i < start + count; ++i) {
            if ((data[i - 1] <= 0.0f && data[i] > 0.0f) || (data[i - 1] >= 0.0f && data[i] < 0.0f))
                ++crossings;
        }
        return crossings;
    };

    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 0);
    midi.addEvent(juce::MidiMessage::pitchWheel(1, 16383), 256);
    processor.processBlock(audio, midi);

    const int firstHalf = countZeroCrossings(audio.getReadPointer(0), 16, 224);
    const int secondHalf = countZeroCrossings(audio.getReadPointer(0), 272, 224);
    CHECK(secondHalf > firstHalf + 15);
}

TEST_CASE("MIDI Program Change switches program unless ignored and ExtendedSettings round-trips", "[processor][midi][suite]") {
    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 128);

    auto ext = processor.extendedSettings();
    ext.rt.ignoreProgramChange = false;
    ext.rt.pitchBendRangeOverride = 5;
    ext.rt.masterTuneA4Hz = 432.0;
    processor.applyExtendedSettings(ext);

    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer midi;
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
}

TEST_CASE("Processor exposes 16 aux stereo buses and routes enabled track 16 exclusively to its aux bus", "[processor][multiout]") {
    OpenFruitAudioProcessor processor;
    REQUIRE(processor.getBusCount(false) == 17);
    CHECK(processor.getBus(false, 1)->getName() == "Track 1");
    CHECK(processor.getBus(false, 16)->getName() == "Track 16");
    CHECK_FALSE(processor.getBus(false, 1)->isEnabled());
    CHECK_FALSE(processor.getBus(false, 16)->isEnabled());

    auto layout = processor.getBusesLayout();
    layout.outputBuses.getReference(16) = juce::AudioChannelSet::stereo();
    REQUIRE(processor.checkBusesLayoutSupported(layout));
    REQUIRE(processor.setBusesLayout(layout));

    auto* trackCountParam = processor.apvts().getParameter(params::kTrackCount);
    REQUIRE(trackCountParam != nullptr);
    trackCountParam->setValueNotifyingHost(trackCountParam->convertTo0to1(3.0f));
    auto* routingParam = processor.apvts().getParameter(params::kMidiRouting);
    REQUIRE(routingParam != nullptr);
    routingParam->setValueNotifyingHost(1.0f); // Channels mode for track 16 MIDI channel 16

    processor.prepareToPlay(8000.0, 256);
    auto sample = engine::makeSample("aux", "aux.wav", 8000.0, { std::vector<float>(512, 0.7f) });
    processor.engine().setSample(15, sample);
    useMidiInput(processor, 15);

    const int totalChannels = processor.getTotalNumOutputChannels();
    REQUIRE(totalChannels == 4);
    juce::AudioBuffer<float> buffer(totalChannels, 256);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(16, 60, static_cast<juce::uint8>(127)), 0);
    processor.processBlock(buffer, midi);

    CHECK(buffer.getMagnitude(0, 0, 256) < 1.0e-5f);
    CHECK(buffer.getMagnitude(1, 0, 256) < 1.0e-5f);
    CHECK(buffer.getMagnitude(2, 0, 256) > 0.1f);
    CHECK(buffer.getMagnitude(3, 0, 256) > 0.1f);
}

TEST_CASE("A note-off sent while bypassed releases the voice", "[processor][midi]") {
    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 256);
    auto sample = engine::makeSample("tone", "tone.wav", 8000.0, { std::vector<float>(4096, 0.8f) });
    processor.engine().setSample(0, sample);
    useMidiInput(processor);
    auto* releaseParam = processor.apvts().getParameter(params::trackId(params::TrackParam::Release, 0));
    releaseParam->setValueNotifyingHost(releaseParam->convertTo0to1(0.01f));

    juce::AudioBuffer<float> audio(2, 256);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 0);
    processor.processBlock(audio, midi);
    REQUIRE(audio.getMagnitude(0, 128, 128) > 0.1f);

    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    processor.processBlockBypassed(audio, midi);
    CHECK(audio.getMagnitude(0, 0, 256) == 0.0f);
    midi.clear();
    processor.processBlock(audio, midi);
    CHECK(audio.getMagnitude(0, 0, 256) < 0.05f);
}

TEST_CASE("Track Mode parameter defaults to MIDI Input for all tracks and switches to Auto/Sequence", "[processor][midi][mode]") {
    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 256);
    CHECK(processor.engine().trackCount() == 4);
    CHECK(processor.apvts().getParameter(params::kTrackCount)->getCurrentValueAsText() == "4 Tracks");
    CHECK(processor.apvts().getParameter(params::trackId(params::TrackParam::Mode, 0))->getCurrentValueAsText() == "MIDI Input");
    CHECK(processor.apvts().getParameter(params::trackId(params::TrackParam::Mode, 3))->getCurrentValueAsText() == "MIDI Input");
    CHECK(processor.apvts().getParameter(params::trackId(params::TrackParam::Mode, 15))->getCurrentValueAsText() == "MIDI Input");

    processor.engine().setSample(0, engine::makeSample("tone", "tone.wav", 8000.0, { std::vector<float>(4096, 0.8f) }));
    const auto modeId = params::trackId(params::TrackParam::Mode, 0);

    const auto renderNote = [&processor] {
        juce::AudioBuffer<float> audio(2, 256);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 0);
        processor.processBlock(audio, midi);
        processor.engine().panic();
        return audio.getMagnitude(0, 0, 256);
    };

    CHECK(renderNote() > 0.1f);
    CHECK(processor.engine().trackSettings(0).mode == engine::TrackMode::MidiInput);

    useSequence(processor);
    CHECK(processor.apvts().getParameter(modeId)->getCurrentValueAsText() == "Auto/Sequence");
    CHECK(renderNote() == 0.0f);
    CHECK(processor.engine().trackSettings(0).mode == engine::TrackMode::Sequence);
}

TEST_CASE("MIDI Routing defaults to Octaves, triggers tracks by octave, and switches to Channels", "[processor][midi][octaves]") {
    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 256);
    CHECK(processor.apvts().getParameter(params::kMidiRouting)->getCurrentValueAsText() == "Octaves");
    CHECK(processor.engine().midiRouting() == engine::MidiRouting::Octaves);

    auto loud = engine::makeSample("hit", "hit.wav", 8000.0, { std::vector<float>(1024, 0.7f) });
    for (int t = 0; t < 4; ++t)
        processor.engine().setSample(t, loud);

    // Track 2 listens to Octave 2 (MIDI 48..59) on any channel.
    juce::AudioBuffer<float> audio(2, 256);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(7, 55, static_cast<juce::uint8>(127)), 0); // G2 on ch 7
    processor.processBlock(audio, midi);
    CHECK(processor.engine().trackLevel(1) > 0.2f);
    CHECK(processor.engine().trackLevel(0) == 0.0f);

    // Switching to Channels mode routes ch 2 to Track 2 regardless of octave.
    processor.engine().panic();
    processor.apvts().getParameter(params::kMidiRouting)->setValueNotifyingHost(1.0f);
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOn(2, 60, static_cast<juce::uint8>(127)), 0);
    processor.processBlock(audio, midi);
    CHECK(processor.engine().midiRouting() == engine::MidiRouting::Channels);
    CHECK(processor.engine().trackLevel(1) > 0.2f);
}

TEST_CASE("Processor auto-detects multi-note G-A-E loop for Transpose and keeps Tempo Match active through full pipeline", "[processor][midi][poly][tempo]") {
    constexpr double sr = 48000.0;
    constexpr double twoPi = 6.28318530717958647692;
    constexpr int segFrames = 24000; // 0.5 s per note -> 120 BPM
    std::vector<float> pcm(segFrames * 3, 0.0f);
    const std::array<double, 3> notes { 392.0, 440.0, 329.6276 }; // G4, A4, E4
    for (size_t seg = 0; seg < 3; ++seg) {
        for (int i = 0; i < segFrames; ++i) {
            pcm[seg * segFrames + static_cast<size_t>(i)] =
                static_cast<float>(0.55 * std::sin(twoPi * notes[seg] * static_cast<double>(i) / sr));
        }
    }
    auto loop = engine::makeSample("g_loop_120bpm", "g_loop_120bpm.wav", sr, { pcm });
    REQUIRE(loop != nullptr);
    REQUIRE(loop->pitchContour.isPolyphonic);
    REQUIRE(std::abs(loop->detectedBpm - 120.0) < 0.1);

    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(sr, 4096);
    processor.loadSample(0, loop);

    auto* rootParam = processor.apvts().getParameter(params::trackId(params::TrackParam::RootNote, 0));
    auto* tempoParam = processor.apvts().getParameter(params::trackId(params::TrackParam::TempoMatch, 0));
    REQUIRE(rootParam != nullptr);
    REQUIRE(tempoParam != nullptr);
    rootParam->setValueNotifyingHost(rootParam->convertTo0to1(67.0f)); // G4
    tempoParam->setValueNotifyingHost(1.0f); // Tempo Match ON

    // Trigger C3 in Octaves mode (-7 st -> C4, D4, A3) with host tempo 120 BPM.
    juce::AudioBuffer<float> audio(2, 4096);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 0);
    processor.processBlock(audio, midi);
    CHECK(processor.engine().trackSettings(0).tuneMode == engine::TuneMode::Auto);
    CHECK(processor.engine().trackSettings(0).tempoMatch);
    CHECK(processor.engine().trackLevel(0) > 0.2f);
}
