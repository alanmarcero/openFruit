#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "PluginProcessor.h"
#include "PatternState.h"
#include "SampleState.h"
#include "StepEditAction.h"
#include "WavReader.h"
#include "suite/PresetLibrary.h"
#include <juce_audio_formats/juce_audio_formats.h>

using namespace openfruit;

namespace {

juce::File writeTone(const juce::File& file, float amplitude) {
    file.deleteFile();
    juce::AudioBuffer<float> buffer(1, 2048);
    for (int i = 0; i < buffer.getNumSamples(); ++i)
        buffer.setSample(0, i, amplitude * std::sin(0.07f * static_cast<float>(i)));
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    juce::AudioFormat& format = wav;
    const auto options = juce::AudioFormatWriterOptions{}
        .withSampleRate(44100.0)
        .withNumChannels(1)
        .withBitsPerSample(24);
    auto writer = format.createWriterFor(stream, options);
    REQUIRE(writer != nullptr);
    REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
    writer.reset();
    return file;
}

float sampleAt(const core::AudioSampleBuffer& buffer, int index) {
    return buffer.channels.at(0).at(static_cast<size_t>(index));
}

} // namespace

TEST_CASE("Embedded samples round-trip without the original file", "[plugin][state]") {
    const auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-embedded-session");
    directory.createDirectory();
    const auto file = writeTone(directory.getChildFile("rim.wav"), 0.55f);

    OpenFruitAudioProcessor source;
    auto loaded = core::WavReader::loadSample(file.getFullPathName().toStdString());
    REQUIRE(loaded != nullptr);
    const float expected = sampleAt(*loaded, 40);
    source.getEngine().loadSampleForTrack(3, loaded);
    source.getEngine().loadSampleForTrack(5, loaded);

    juce::MemoryBlock session;
    source.getStateInformation(session);
    auto xml = juce::AudioProcessor::getXmlFromBinary(session.getData(), static_cast<int>(session.getSize()));
    REQUIRE(xml != nullptr);
    auto* files = xml->getChildByName("SampleFiles");
    REQUIRE(files != nullptr);
    int blobs = 0;
    for (auto* child = files->getFirstChildElement(); child != nullptr; child = child->getNextElement())
        if (child->hasTagName("Blob"))
            ++blobs;
    REQUIRE(blobs == 1);
    REQUIRE(files->getStringAttribute("track3") == file.getFileName());

    file.deleteFile();
    OpenFruitAudioProcessor restored;
    restored.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    const auto sample = restored.getEngine().loadedSample(3);
    REQUIRE(sample != nullptr);
    REQUIRE(sample->isLoaded);
    REQUIRE(sample->numSamples == loaded->numSamples);
    REQUIRE_THAT(sampleAt(*sample, 40), Catch::Matchers::WithinAbs(expected, 1.0e-4));
    REQUIRE(sample->filePath == file.getFileName().toStdString());
    REQUIRE(restored.getEngine().loadedSample(5)->numSamples == loaded->numSamples);
    directory.deleteRecursively();
}

TEST_CASE("Untrusted path-only sessions do not load or embed local filesystem files", "[plugin][state]") {
    const auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-legacy-session");
    directory.createDirectory();
    const auto file = writeTone(directory.getChildFile("hat.wav"), 0.4f);

    OpenFruitAudioProcessor donor;
    auto state = donor.getAPVTS().copyState();
    state.setProperty("factoryKit", 2, nullptr);
    juce::ValueTree files { "SampleFiles" };
    files.setProperty("track0", file.getFullPathName(), nullptr);
    state.addChild(files, -1, nullptr);
    state.addChild(plugin::makePatternState(donor.getEngine()), -1, nullptr);
    juce::MemoryBlock legacy;
    donor.copyXmlToBinary(*state.createXml(), legacy);

    OpenFruitAudioProcessor fromPath;
    fromPath.setStateInformation(legacy.getData(), static_cast<int>(legacy.getSize()));
    auto loaded = fromPath.getEngine().loadedSample(0);
    REQUIRE(loaded != nullptr);
    REQUIRE_FALSE(loaded->isLoaded);
    REQUIRE(loaded->filePath.empty());

    juce::MemoryBlock reSaved;
    fromPath.getStateInformation(reSaved);
    auto xml = juce::AudioProcessor::getXmlFromBinary(reSaved.getData(), static_cast<int>(reSaved.getSize()));
    REQUIRE(xml != nullptr);
    auto* savedFiles = xml->getChildByName("SampleFiles");
    REQUIRE((savedFiles == nullptr || savedFiles->getChildByName("Blob") == nullptr));
    directory.deleteRecursively();
}

TEST_CASE("Parameter gestures and step edits undo as one step", "[plugin][undo]") {
    OpenFruitAudioProcessor processor;
    auto* swing = processor.getAPVTS().getParameter(params::kSwing);
    const float start = swing->getValue();
    swing->beginChangeGesture();
    swing->setValueNotifyingHost(swing->convertTo0to1(0.2f));
    swing->setValueNotifyingHost(swing->convertTo0to1(0.45f));
    swing->endChangeGesture();
    REQUIRE(processor.getUndo().canUndo());
    processor.getUndo().undo();
    REQUIRE_THAT(swing->getValue(), Catch::Matchers::WithinAbs(start, 1.0e-5));
    processor.getUndo().redo();
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.45f, 1.0e-3));

    auto& engine = processor.getEngine();
    const auto before = engine.getStep(1, core::PageIndex::PageA, 4);
    core::StepData after = before;
    after.active = true;
    after.velocity = 0.33f;
    after.ratchets = 3;
    engine.setStepData(1, core::PageIndex::PageA, 4, after);
    processor.getUndo().beginNewTransaction();
    processor.getUndo().perform(new plugin::StepEditAction(engine, { { 1, core::PageIndex::PageA, 4, before, after } }));
    processor.getUndo().undo();
    REQUIRE(engine.getStep(1, core::PageIndex::PageA, 4) == before);
    processor.getUndo().redo();
    REQUIRE(engine.getStep(1, core::PageIndex::PageA, 4) == after);
}

TEST_CASE("A/B slots keep two full sessions", "[plugin][ab]") {
    OpenFruitAudioProcessor processor;
    auto* swing = processor.getAPVTS().getParameter(params::kSwing);
    swing->beginChangeGesture();
    swing->setValueNotifyingHost(swing->convertTo0to1(0.3f));
    swing->endChangeGesture();

    processor.selectAbSlot(1);
    REQUIRE(processor.getAb().active() == 1);
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.0f, 1.0e-3));
    swing->beginChangeGesture();
    swing->setValueNotifyingHost(swing->convertTo0to1(0.1f));
    swing->endChangeGesture();

    processor.selectAbSlot(0);
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.3f, 1.0e-3));
    processor.selectAbSlot(1);
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.1f, 1.0e-3));

    processor.copyAbSlot(0, 1);
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.3f, 1.0e-3));
    processor.selectAbSlot(0);
    processor.copyAbSlot(1, 0);
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.3f, 1.0e-3));
}

TEST_CASE("Each A/B slot keeps its own undo history", "[plugin][ab][undo]") {
    OpenFruitAudioProcessor processor;
    auto* swing = processor.getAPVTS().getParameter(params::kSwing);
    const auto gesture = [swing](float value) {
        swing->beginChangeGesture();
        swing->setValueNotifyingHost(swing->convertTo0to1(value));
        swing->endChangeGesture();
    };
    gesture(0.3f);

    processor.selectAbSlot(1);
    REQUIRE_FALSE(processor.getUndo().canUndo());
    gesture(0.1f);
    processor.selectAbSlot(0);
    processor.getUndo().undo();
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.0f, 1.0e-3));

    processor.selectAbSlot(1);
    REQUIRE(processor.getUndo().canUndo());
    processor.copyAbSlot(0, 1);
    REQUIRE_FALSE(processor.getUndo().canUndo());
}

TEST_CASE("A kit load is one undo step that keeps earlier edits", "[plugin][presets][undo]") {
    OpenFruitAudioProcessor processor;
    auto* swing = processor.getAPVTS().getParameter(params::kSwing);
    swing->beginChangeGesture();
    swing->setValueNotifyingHost(swing->convertTo0to1(0.3f));
    swing->endChangeGesture();
    const auto kits = processor.getPresets().list();
    const auto blank = std::find_if(kits.begin(), kits.end(), [](const openfruit::suite::PresetEntry& kit) { return kit.name == "Blank"; });
    REQUIRE(blank != kits.end());
    juce::MemoryBlock block;
    juce::String error;
    REQUIRE(processor.getPresets().load(*blank, block, error));

    processor.loadPresetBlock(block, blank->name);
    REQUIRE_FALSE(processor.getEngine().getStep(0, core::PageIndex::PageA, 0).active);
    REQUIRE(processor.getPresetName() == "Blank");
    REQUIRE_FALSE(processor.isPresetEdited());

    processor.getUndo().undo();
    REQUIRE(processor.getEngine().getStep(0, core::PageIndex::PageA, 0).active);
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.3f, 1.0e-3));
    REQUIRE(processor.getPresetName() == "Citrus");
    REQUIRE(processor.isPresetEdited());
    processor.getUndo().undo();
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.0f, 1.0e-3));
}

TEST_CASE("The kit name and edit mark travel with each slot and the session", "[plugin][presets][ab]") {
    OpenFruitAudioProcessor processor;
    REQUIRE(processor.getPresetName() == "Citrus");
    REQUIRE_FALSE(processor.isPresetEdited());
    auto* swing = processor.getAPVTS().getParameter(params::kSwing);
    swing->beginChangeGesture();
    swing->setValueNotifyingHost(swing->convertTo0to1(0.2f));
    swing->endChangeGesture();
    REQUIRE(processor.isPresetEdited());
    processor.presetSaved("Room Kit");
    REQUIRE(processor.getPresetName() == "Room Kit");
    REQUIRE_FALSE(processor.isPresetEdited());
    processor.markEdited();

    processor.selectAbSlot(1);
    REQUIRE(processor.getPresetName() == "Citrus");
    REQUIRE_FALSE(processor.isPresetEdited());
    processor.selectAbSlot(0);
    REQUIRE(processor.getPresetName() == "Room Kit");
    REQUIRE(processor.isPresetEdited());

    juce::MemoryBlock session;
    processor.getStateInformation(session);
    OpenFruitAudioProcessor restored;
    restored.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    REQUIRE(restored.getPresetName() == "Room Kit");
    REQUIRE(restored.isPresetEdited());
}

TEST_CASE("An armed sequencer is still armed when the session reopens", "[plugin][transport]") {
    OpenFruitAudioProcessor processor;
    auto& engine = processor.getEngine();
    engine.prepare(48000.0, 480);
    std::vector<float> left(480), right(480);
    engine.setPlaying(true);
    engine.process(left.data(), right.data(), 480, 120.0, 0.0, true);
    engine.process(left.data(), right.data(), 480, 120.0, 0.1, false);
    REQUIRE_FALSE(engine.isPlaying());
    REQUIRE(engine.isHostSyncArmed());

    juce::MemoryBlock session;
    processor.getStateInformation(session);
    OpenFruitAudioProcessor restored;
    restored.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    auto& reopened = restored.getEngine();
    reopened.prepare(48000.0, 480);
    REQUIRE(reopened.isHostSyncArmed());
    reopened.process(left.data(), right.data(), 480, 120.0, 0.0, true);
    REQUIRE(reopened.isPlaying());
}

TEST_CASE("User presets save and factory presets stay read-only", "[plugin][presets]") {
    const auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-presets");
    directory.deleteRecursively();
    directory.createDirectory();

    OpenFruitAudioProcessor processor;
    processor.getPresets().setDirectory(directory);
    const auto factory = processor.getPresets().list();
    REQUIRE(factory.size() >= 4);
    REQUIRE(factory.front().factory);

    auto* swing = processor.getAPVTS().getParameter(params::kSwing);
    swing->setValueNotifyingHost(swing->convertTo0to1(0.22f));
    juce::String error;
    REQUIRE(processor.getPresets().save("Room Kit", processor.captureInnerState(), error));
    REQUIRE_FALSE(processor.getPresets().save("Citrus", processor.captureInnerState(), error));

    openfruit::suite::PresetEntry saved;
    bool found = false;
    for (const auto& entry : processor.getPresets().list("room")) {
        if (!entry.factory && entry.name == "Room Kit") {
            saved = entry;
            found = true;
        }
    }
    REQUIRE(found);
    REQUIRE(processor.getPresets().setFavorite(saved, true));
    REQUIRE(processor.getPresets().list().front().favorite);

    juce::MemoryBlock block;
    REQUIRE(processor.getPresets().load(saved, block, error));
    swing->setValueNotifyingHost(swing->convertTo0to1(0.0f));
    processor.loadPresetBlock(block, saved.name);
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.22f, 1.0e-3));

    REQUIRE(processor.getPresets().rename(saved, "Closer Kit", error));
    REQUIRE_FALSE(processor.getPresets().remove(factory.front(), error));
    openfruit::suite::PresetEntry renamed;
    renamed.name = "Closer Kit";
    renamed.file = directory.getChildFile("Closer Kit.preset");
    REQUIRE(processor.getPresets().remove(renamed, error));
    REQUIRE(processor.getPresets().list("Closer").empty());
    directory.deleteRecursively();
}

TEST_CASE("Every RangedAudioParameter can be locked, survives state roundtrip, and is preserved across preset loads", "[plugin][locks]") {
    OpenFruitAudioProcessor processor;
    const auto baselinePreset = processor.captureInnerState();

    std::vector<std::pair<juce::String, float>> expectedValues;
    for (auto* param : processor.getParameters()) {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param);
        REQUIRE(ranged != nullptr);
        const auto id = ranged->getParameterID();
        processor.setParamLocked(id, true);
        REQUIRE(processor.isParamLocked(id));

        const float target = ranged->getDefaultValue() < 0.5f ? 0.85f : 0.15f;
        const float snapped = ranged->convertTo0to1(ranged->convertFrom0to1(target));
        ranged->setValueNotifyingHost(snapped);
        expectedValues.emplace_back(id, ranged->getValue());
    }
    REQUIRE(processor.hasAnyLockedParam());

    juce::MemoryBlock savedState;
    processor.getStateInformation(savedState);

    OpenFruitAudioProcessor restored;
    restored.setStateInformation(savedState.getData(), static_cast<int>(savedState.getSize()));
    REQUIRE(restored.hasAnyLockedParam());
    for (const auto& [id, expected] : expectedValues) {
        REQUIRE(restored.isParamLocked(id));
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(restored.getAPVTS().getParameter(id));
        REQUIRE(ranged != nullptr);
        REQUIRE_THAT(ranged->getValue(), Catch::Matchers::WithinAbs(expected, 1.0e-4f));
    }

    restored.loadPresetBlock(baselinePreset, "Baseline");
    for (const auto& [id, expected] : expectedValues) {
        REQUIRE(restored.isParamLocked(id));
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(restored.getAPVTS().getParameter(id));
        REQUIRE(ranged != nullptr);
        REQUIRE_THAT(ranged->getValue(), Catch::Matchers::WithinAbs(expected, 1.0e-4f));
    }

    restored.unlockAllParams();
    REQUIRE_FALSE(restored.hasAnyLockedParam());
    for (const auto& [id, _] : expectedValues)
        REQUIRE_FALSE(restored.isParamLocked(id));

    restored.loadPresetBlock(baselinePreset, "Baseline");
    auto* swing = restored.getAPVTS().getParameter(params::kSwing);
    REQUIRE(swing != nullptr);
    REQUIRE_THAT(swing->getValue(), Catch::Matchers::WithinAbs(swing->getDefaultValue(), 1.0e-4f));
}

TEST_CASE("LastSessionState recalls kit, parameter edits, and pattern edits across restart", "[plugin][session]") {
    const auto stateFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-last-session-test.bin");
    stateFile.deleteFile();

    {
        OpenFruitAudioProcessor p1;
        p1.getLastSession().enableForTesting(stateFile);
        const auto kits = p1.getPresets().list();
        const auto halftime = std::find_if(kits.begin(), kits.end(),
            [](const openfruit::suite::PresetEntry& kit) { return kit.name == "Halftime"; });
        REQUIRE(halftime != kits.end());
        juce::MemoryBlock block;
        juce::String error;
        REQUIRE(p1.getPresets().load(*halftime, block, error));
        p1.loadPresetBlock(block, halftime->name);

        auto* swing = p1.getAPVTS().getParameter(params::kSwing);
        REQUIRE(swing != nullptr);
        swing->setValueNotifyingHost(swing->convertTo0to1(0.37f));

        core::StepData custom;
        custom.active = true;
        custom.velocity = 0.61f;
        custom.ratchets = 4;
        p1.getEngine().setStepData(2, core::PageIndex::PageB, 9, custom);
        p1.markEdited();
        REQUIRE(p1.getLastSession().isDirty());
    }

    REQUIRE(stateFile.existsAsFile());
    {
        OpenFruitAudioProcessor p2;
        p2.getLastSession().enableForTesting(stateFile);
        REQUIRE(p2.getPresetName() == "Halftime");
        REQUIRE(p2.isPresetEdited());
        auto* swing = p2.getAPVTS().getParameter(params::kSwing);
        REQUIRE(swing != nullptr);
        REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.37f, 1.0e-3f));
        const auto step = p2.getEngine().getStep(2, core::PageIndex::PageB, 9);
        REQUIRE(step.active);
        REQUIRE_THAT(step.velocity, Catch::Matchers::WithinAbs(0.61f, 1.0e-3f));
        REQUIRE(step.ratchets == 4);
    }

    stateFile.deleteFile();
}

TEST_CASE("openFruit mono/partial-bus buffer bounds safety and lockMasterSection recall", "[plugin][mono][masterlock]") {
    OpenFruitAudioProcessor proc;
    proc.prepareToPlay(48000.0, 512);

    // 1-channel buffer (128, 2048, and 8192 > monoScratchR_.size()) under stereo main bus must render finite mono audio without OOB or dropping samples
    for (int n : { 128, 2048, 8192 }) {
        juce::AudioBuffer<float> mono(1, n);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(120)), 0);
        if (n > 5000)
            midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(120)), 5000);
        proc.processBlock(mono, midi);
        float peak = 0.0f;
        float tailPeak = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float s = mono.getSample(0, i);
            REQUIRE(std::isfinite(s));
            peak = std::max(peak, std::abs(s));
            if (i >= 5000)
                tailPeak = std::max(tailPeak, std::abs(s));
        }
        CHECK(peak > 0.005f);
        if (n > 5000)
            CHECK(tailPeak > 0.005f);
    }

    // 2-channel buffer with aux buses enabled must not OOB
    auto layout = proc.getBusesLayout();
    for (int b = 1; b < layout.outputBuses.size(); ++b)
        layout.outputBuses.getReference(b) = juce::AudioChannelSet::stereo();
    if (proc.checkBusesLayoutSupported(layout))
        proc.setBusesLayout(layout);
    {
        juce::AudioBuffer<float> twoCh(2, 256);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(110)), 0);
        proc.processBlock(twoCh, midi);
        CHECK(twoCh.getMagnitude(0, 256) > 0.005f);
    }

    // lockMasterSection preserves master volume, output dB, and limiter settings across setStateInformation() and program changes
    auto setVal = [](OpenFruitAudioProcessor& p, const char* id, float v) {
        auto* param = p.getAPVTS().getParameter(id);
        REQUIRE(param != nullptr);
        param->setValueNotifyingHost(param->convertTo0to1(v));
    };
    OpenFruitAudioProcessor src;
    setVal(src, params::kMasterVol, 0.95f);
    setVal(src, params::kOutputDb, 3.0f);
    auto extSrc = src.extendedSettings();
    extSrc.rt.lockMasterSection = false;
    extSrc.rt.masterVolumeDb = 1.5f;
    extSrc.rt.limiterMode = 0;
    extSrc.rt.limiterCeilingDb = -0.1f;
    src.applyExtendedSettings(extSrc);
    juce::MemoryBlock state;
    src.getStateInformation(state);

    OpenFruitAudioProcessor dst;
    setVal(dst, params::kMasterVol, 0.42f);
    setVal(dst, params::kOutputDb, -4.5f);
    auto extDst = dst.extendedSettings();
    extDst.rt.lockMasterSection = true;
    extDst.rt.masterVolumeDb = -5.0f;
    extDst.rt.limiterMode = 2;
    extDst.rt.limiterCeilingDb = -1.6f;
    dst.applyExtendedSettings(extDst);

    dst.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(dst.extendedSettings().rt.lockMasterSection);
    CHECK_THAT(dst.extendedSettings().rt.masterVolumeDb, Catch::Matchers::WithinAbs(-5.0f, 0.05f));
    CHECK(dst.extendedSettings().rt.limiterMode == 2);
    CHECK_THAT(dst.extendedSettings().rt.limiterCeilingDb, Catch::Matchers::WithinAbs(-1.6f, 0.05f));
    CHECK_THAT(dst.getAPVTS().getRawParameterValue(params::kMasterVol)->load(), Catch::Matchers::WithinAbs(0.42f, 0.02f));
    CHECK_THAT(dst.getAPVTS().getRawParameterValue(params::kOutputDb)->load(), Catch::Matchers::WithinAbs(-4.5f, 0.1f));

    dst.setCurrentProgram(1);
    CHECK_THAT(dst.getAPVTS().getRawParameterValue(params::kMasterVol)->load(), Catch::Matchers::WithinAbs(0.42f, 0.02f));
    CHECK_THAT(dst.getAPVTS().getRawParameterValue(params::kOutputDb)->load(), Catch::Matchers::WithinAbs(-4.5f, 0.1f));
}
