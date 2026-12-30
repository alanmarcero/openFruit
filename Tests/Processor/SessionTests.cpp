#include "Processor/PatternCodec.h"
#include "Processor/PatternEdits.h"
#include "Processor/PluginProcessor.h"

#include "Engine/AudioDecoder.h"
#include "suite/PresetLibrary.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <ranges>

namespace engine = openfruit::engine;
namespace params = openfruit::params;
namespace plugin = openfruit::plugin;
namespace session = openfruit::session;
namespace ofsuite = openfruit::suite;

namespace {

// Tracks start in Auto/Sequence mode, which ignores MIDI notes.
void useMidiInput(OpenFruitAudioProcessor& processor, int track = 0) {
    processor.apvts().getParameter(params::trackId(params::TrackParam::Mode, track))->setValueNotifyingHost(1.0f);
}

juce::File writeTone(const juce::File& file, float amplitude) {
    file.deleteFile();
    juce::AudioBuffer<float> buffer(1, 2048);
    for (int i = 0; i < buffer.getNumSamples(); ++i)
        buffer.setSample(0, i, amplitude * std::sin(0.07f * static_cast<float>(i)));
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    const auto options = juce::AudioFormatWriterOptions{}
        .withSampleRate(44100.0)
        .withNumChannels(1)
        .withBitsPerSample(24);
    auto writer = wav.createWriterFor(stream, options);
    REQUIRE(writer != nullptr);
    REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
    writer.reset();
    return file;
}

float sampleAt(const engine::SampleData& sample, int index) {
    return sample.channels.at(0).at(static_cast<size_t>(index));
}

} // namespace

TEST_CASE("Embedded samples round-trip without the original file", "[processor][state]") {
    const auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-embedded-session");
    directory.createDirectory();
    const auto file = writeTone(directory.getChildFile("rim.wav"), 0.55f);

    OpenFruitAudioProcessor source;
    auto loaded = engine::loadSampleFile(file.getFullPathName().toStdString());
    REQUIRE(loaded != nullptr);
    const float expected = sampleAt(*loaded, 40);
    source.engine().setSample(3, loaded);
    source.engine().setSample(5, loaded);

    juce::MemoryBlock session;
    source.getStateInformation(session);
    auto xml = juce::AudioProcessor::getXmlFromBinary(session.getData(), static_cast<int>(session.getSize()));
    REQUIRE(xml != nullptr);
    auto* files = xml->getChildByName("SampleFiles");
    REQUIRE(files != nullptr);

    int blobs = 0;
    for (auto* child = files->getFirstChildElement(); child != nullptr; child = child->getNextElement()) {
        if (child->hasTagName("Blob"))
            ++blobs;
    }
    REQUIRE(blobs == 1);
    REQUIRE(files->getStringAttribute("track3") == file.getFileName());

    file.deleteFile();
    OpenFruitAudioProcessor restored;
    restored.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    const auto sample = restored.engine().sample(3);
    REQUIRE(sample != nullptr);
    REQUIRE(sample->isLoaded);
    REQUIRE(sample->numFrames() == loaded->numFrames());
    REQUIRE_THAT(sampleAt(*sample, 40), Catch::Matchers::WithinAbs(expected, 1.0e-4));
    REQUIRE(sample->sourceLabel == file.getFileName().toStdString());
    REQUIRE(restored.engine().sample(5)->numFrames() == loaded->numFrames());
    directory.deleteRecursively();
}

TEST_CASE("Untrusted path-only sessions do not load or embed local filesystem files", "[processor][state]") {
    const auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-legacy-session");
    directory.createDirectory();
    const auto file = writeTone(directory.getChildFile("hat.wav"), 0.4f);

    OpenFruitAudioProcessor donor;
    auto state = donor.apvts().copyState();
    state.setProperty("factoryKit", 2, nullptr);
    juce::ValueTree files { "SampleFiles" };
    files.setProperty("track0", file.getFullPathName(), nullptr);
    state.addChild(files, -1, nullptr);
    state.addChild(plugin::makePatternState(donor.engine()), -1, nullptr);
    juce::MemoryBlock legacy;
    donor.copyXmlToBinary(*state.createXml(), legacy);

    OpenFruitAudioProcessor fromPath;
    fromPath.setStateInformation(legacy.getData(), static_cast<int>(legacy.getSize()));
    auto loaded = fromPath.engine().sample(0);
    REQUIRE(loaded != nullptr);
    REQUIRE_FALSE(loaded->isLoaded);
    REQUIRE(loaded->sourceLabel.empty());
    REQUIRE(loaded->name == "Missing: hat");

    juce::MemoryBlock reSaved;
    fromPath.getStateInformation(reSaved);
    auto xml = juce::AudioProcessor::getXmlFromBinary(reSaved.getData(), static_cast<int>(reSaved.getSize()));
    REQUIRE(xml != nullptr);
    auto* savedFiles = xml->getChildByName("SampleFiles");
    REQUIRE((savedFiles == nullptr || savedFiles->getChildByName("Blob") == nullptr));
    directory.deleteRecursively();
}

TEST_CASE("Parameter gestures and step edits undo as one step", "[processor][undo]") {
    OpenFruitAudioProcessor processor;
    auto* swing = processor.apvts().getParameter(params::kSwing);
    const float start = swing->getValue();
    swing->beginChangeGesture();
    swing->setValueNotifyingHost(swing->convertTo0to1(0.2f));
    swing->setValueNotifyingHost(swing->convertTo0to1(0.45f));
    swing->endChangeGesture();
    REQUIRE(processor.undo().canUndo());
    processor.undo().undo();
    REQUIRE_THAT(swing->getValue(), Catch::Matchers::WithinAbs(start, 1.0e-5));
    processor.undo().redo();
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.45f, 1.0e-3));

    auto& engine = processor.engine();
    const auto before = engine.step(1, engine::Page::A, 4);
    engine::StepData after = before;
    after.active = true;
    after.velocity = 0.33f;
    after.ratchets = 3;
    processor.performEdit(new plugin::StepEditAction(engine, { { 1, engine::Page::A, 4, before, after } }));
    REQUIRE(engine.step(1, engine::Page::A, 4) == after);
    processor.undo().undo();
    REQUIRE(engine.step(1, engine::Page::A, 4) == before);
    processor.undo().redo();
    REQUIRE(engine.step(1, engine::Page::A, 4) == after);
}

TEST_CASE("A/B slots keep two full sessions", "[processor][ab]") {
    OpenFruitAudioProcessor processor;
    auto* swing = processor.apvts().getParameter(params::kSwing);
    swing->beginChangeGesture();
    swing->setValueNotifyingHost(swing->convertTo0to1(0.3f));
    swing->endChangeGesture();

    processor.selectAbSlot(1);
    REQUIRE(processor.ab().active() == 1);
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

TEST_CASE("Each A/B slot keeps its own undo history", "[processor][ab][undo]") {
    OpenFruitAudioProcessor processor;
    auto* swing = processor.apvts().getParameter(params::kSwing);
    const auto gesture = [swing](float value) {
        swing->beginChangeGesture();
        swing->setValueNotifyingHost(swing->convertTo0to1(value));
        swing->endChangeGesture();
    };
    gesture(0.3f);

    processor.selectAbSlot(1);
    REQUIRE_FALSE(processor.undo().canUndo());
    gesture(0.1f);
    processor.selectAbSlot(0);
    processor.undo().undo();
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.0f, 1.0e-3));

    processor.selectAbSlot(1);
    REQUIRE(processor.undo().canUndo());
    processor.copyAbSlot(0, 1);
    REQUIRE_FALSE(processor.undo().canUndo());
}

TEST_CASE("A kit load is one undo step that keeps earlier edits", "[processor][presets][undo]") {
    OpenFruitAudioProcessor processor;
    auto* swing = processor.apvts().getParameter(params::kSwing);
    swing->beginChangeGesture();
    swing->setValueNotifyingHost(swing->convertTo0to1(0.3f));
    swing->endChangeGesture();

    const auto kits = processor.presets().list();
    const auto blank = std::ranges::find_if(kits, [](const ofsuite::PresetEntry& kit) { return kit.name == "Blank"; });
    REQUIRE(blank != kits.end());
    juce::MemoryBlock block;
    juce::String error;
    REQUIRE(processor.presets().load(*blank, block, error));

    processor.loadPresetBlock(block, blank->name);
    REQUIRE_FALSE(processor.engine().step(0, engine::Page::A, 0).active);
    REQUIRE(processor.presetName() == "Blank");
    REQUIRE_FALSE(processor.isPresetEdited());

    processor.undo().undo();
    REQUIRE(processor.engine().step(0, engine::Page::A, 0).active);
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.3f, 1.0e-3));
    REQUIRE(processor.presetName() == "Citrus");
    REQUIRE(processor.isPresetEdited());

    processor.undo().undo();
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.0f, 1.0e-3));
}

TEST_CASE("The kit name and edit mark travel with each slot and the session", "[processor][presets][ab]") {
    OpenFruitAudioProcessor processor;
    REQUIRE(processor.presetName() == "Citrus");
    REQUIRE_FALSE(processor.isPresetEdited());

    auto* swing = processor.apvts().getParameter(params::kSwing);
    swing->beginChangeGesture();
    swing->setValueNotifyingHost(swing->convertTo0to1(0.2f));
    swing->endChangeGesture();
    REQUIRE(processor.isPresetEdited());

    processor.presetSaved("Room Kit");
    REQUIRE(processor.presetName() == "Room Kit");
    REQUIRE_FALSE(processor.isPresetEdited());
    processor.markEdited();

    processor.selectAbSlot(1);
    REQUIRE(processor.presetName() == "Citrus");
    REQUIRE_FALSE(processor.isPresetEdited());
    processor.selectAbSlot(0);
    REQUIRE(processor.presetName() == "Room Kit");
    REQUIRE(processor.isPresetEdited());

    juce::MemoryBlock session;
    processor.getStateInformation(session);
    OpenFruitAudioProcessor restored;
    restored.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    REQUIRE(restored.presetName() == "Room Kit");
    REQUIRE(restored.isPresetEdited());
}

TEST_CASE("An armed sequencer is still armed when the session reopens", "[processor][transport]") {
    OpenFruitAudioProcessor processor;
    auto& engine = processor.engine();
    engine.prepare(48000.0, 480);
    std::vector<float> left(480);
    std::vector<float> right(480);
    engine.setPlaying(true);
    engine.process(left.data(), right.data(), 480, { 120.0, 0.0, true });
    engine.process(left.data(), right.data(), 480, { 120.0, 0.1, false });
    REQUIRE_FALSE(engine.isPlaying());
    REQUIRE(engine.isHostSyncArmed());

    juce::MemoryBlock session;
    processor.getStateInformation(session);
    OpenFruitAudioProcessor restored;
    restored.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    auto& reopened = restored.engine();
    reopened.prepare(48000.0, 480);
    REQUIRE(reopened.isHostSyncArmed());
    reopened.process(left.data(), right.data(), 480, { 120.0, 0.0, true });
    REQUIRE(reopened.isPlaying());
}

TEST_CASE("User presets save and factory presets stay read-only", "[processor][presets]") {
    const auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-presets");
    directory.deleteRecursively();
    directory.createDirectory();

    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(directory);
    const auto factory = processor.presets().list();
    REQUIRE(factory.size() >= 4);
    REQUIRE(factory.front().factory);

    auto* swing = processor.apvts().getParameter(params::kSwing);
    swing->setValueNotifyingHost(swing->convertTo0to1(0.22f));
    juce::String error;
    REQUIRE(processor.presets().save("Room Kit", processor.captureInnerState(), error));
    REQUIRE_FALSE(processor.presets().save("Citrus", processor.captureInnerState(), error));

    const auto roomMatches = processor.presets().list("room");
    const auto savedIt = std::ranges::find_if(roomMatches, [](const ofsuite::PresetEntry& entry) {
        return !entry.factory && entry.name == "Room Kit";
    });
    REQUIRE(savedIt != roomMatches.end());
    const auto saved = *savedIt;

    REQUIRE(processor.presets().setFavorite(saved, true));
    REQUIRE(processor.presets().list().front().favorite);

    juce::MemoryBlock block;
    REQUIRE(processor.presets().load(saved, block, error));
    swing->setValueNotifyingHost(swing->convertTo0to1(0.0f));
    processor.loadPresetBlock(block, saved.name);
    REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.22f, 1.0e-3));

    REQUIRE(processor.presets().rename(saved, "Closer Kit", error));
    REQUIRE_FALSE(processor.presets().remove(factory.front(), error));

    ofsuite::PresetEntry renamed;
    renamed.name = "Closer Kit";
    renamed.file = directory.getChildFile("Closer Kit.preset");
    REQUIRE(processor.presets().remove(renamed, error));
    REQUIRE(processor.presets().list("Closer").empty());
    directory.deleteRecursively();
}

TEST_CASE("Every RangedAudioParameter can be locked, survives state roundtrip, and is preserved across preset loads", "[processor][locks]") {
    OpenFruitAudioProcessor processor;
    const auto baselinePreset = processor.captureInnerState();

    std::vector<std::pair<juce::String, float>> expectedValues;
    std::ranges::for_each(processor.getParameters(), [&](juce::AudioProcessorParameter* param) {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param);
        REQUIRE(ranged != nullptr);
        const auto id = ranged->getParameterID();
        processor.setParamLocked(id, true);
        REQUIRE(processor.isParamLocked(id));

        const float defVal = ranged->getDefaultValue();
        const float target = defVal < 0.5f ? 0.85f : 0.15f;
        const float snapped = ranged->convertTo0to1(ranged->convertFrom0to1(target));
        ranged->setValueNotifyingHost(snapped);
        expectedValues.emplace_back(id, ranged->getValue());
    });
    REQUIRE(processor.hasAnyLockedParam());

    juce::MemoryBlock savedState;
    processor.getStateInformation(savedState);

    OpenFruitAudioProcessor restored;
    restored.setStateInformation(savedState.getData(), static_cast<int>(savedState.getSize()));
    REQUIRE(restored.hasAnyLockedParam());
    std::ranges::for_each(expectedValues, [&](const auto& pair) {
        const auto& [id, expected] = pair;
        CAPTURE(id);
        REQUIRE(restored.isParamLocked(id));
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(restored.apvts().getParameter(id));
        REQUIRE(ranged != nullptr);
        REQUIRE_THAT(ranged->getValue(), Catch::Matchers::WithinAbs(expected, 1.0e-4f));
    });

    restored.loadPresetBlock(baselinePreset, "Baseline");
    std::ranges::for_each(expectedValues, [&](const auto& pair) {
        const auto& [id, expected] = pair;
        CAPTURE(id);
        REQUIRE(restored.isParamLocked(id));
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(restored.apvts().getParameter(id));
        REQUIRE(ranged != nullptr);
        REQUIRE_THAT(ranged->getValue(), Catch::Matchers::WithinAbs(expected, 1.0e-4f));
    });

    restored.unlockAllParams();
    REQUIRE_FALSE(restored.hasAnyLockedParam());
    std::ranges::for_each(expectedValues, [&](const auto& pair) {
        CAPTURE(pair.first);
        REQUIRE_FALSE(restored.isParamLocked(pair.first));
    });

    restored.loadPresetBlock(baselinePreset, "Baseline");
    auto* swing = restored.apvts().getParameter(params::kSwing);
    REQUIRE(swing != nullptr);
    REQUIRE_THAT(swing->getValue(), Catch::Matchers::WithinAbs(swing->getDefaultValue(), 1.0e-4f));
}

TEST_CASE("LastSessionState recalls kit, parameter edits, and pattern edits across restart", "[processor][session]") {
    const auto stateFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-last-session-test.bin");
    stateFile.deleteFile();

    {
        OpenFruitAudioProcessor p1;
        p1.lastSession().enableForTesting(stateFile);
        const auto kits = p1.presets().list();
        const auto halftime = std::ranges::find_if(kits, [](const ofsuite::PresetEntry& kit) {
            return kit.name == "Halftime";
        });
        REQUIRE(halftime != kits.end());
        juce::MemoryBlock block;
        juce::String error;
        REQUIRE(p1.presets().load(*halftime, block, error));
        p1.loadPresetBlock(block, halftime->name);

        auto* swing = p1.apvts().getParameter(params::kSwing);
        REQUIRE(swing != nullptr);
        swing->setValueNotifyingHost(swing->convertTo0to1(0.37f));

        engine::StepData custom;
        custom.active = true;
        custom.velocity = 0.61f;
        custom.ratchets = 4;
        p1.engine().setStep(2, engine::Page::B, 9, custom);
        p1.markEdited();
        REQUIRE(p1.lastSession().isDirty());
    }

    REQUIRE(stateFile.existsAsFile());
    {
        OpenFruitAudioProcessor p2;
        p2.lastSession().enableForTesting(stateFile);
        REQUIRE(p2.presetName() == "Halftime");
        REQUIRE(p2.isPresetEdited());
        auto* swing = p2.apvts().getParameter(params::kSwing);
        REQUIRE(swing != nullptr);
        REQUIRE_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.37f, 1.0e-3f));
        const auto step = p2.engine().step(2, engine::Page::B, 9);
        REQUIRE(step.active);
        REQUIRE_THAT(step.velocity, Catch::Matchers::WithinAbs(0.61f, 1.0e-3f));
        REQUIRE(step.ratchets == 4);
    }

    stateFile.deleteFile();
}

TEST_CASE("openFruit mono buffer bounds safety chunks large blocks without OOB", "[processor][mono]") {
    const int n = GENERATE(128, 2048, 8192);
    OpenFruitAudioProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    useMidiInput(proc);

    juce::AudioBuffer<float> mono(1, n);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(120)), 0);
    if (n > 5000)
        midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(120)), 5000);
    proc.processBlock(mono, midi);

    const float* ptr = mono.getReadPointer(0);
    REQUIRE(std::all_of(ptr, ptr + n, [](float s) { return std::isfinite(s); }));
    CHECK(mono.getMagnitude(0, 0, n) > 0.005f);
    if (n > 5000)
        CHECK(mono.getMagnitude(0, 5000, n - 5000) > 0.005f);
}

TEST_CASE("openFruit undersized buffer with enabled aux buses renders main safely without OOB", "[processor][multiout]") {
    OpenFruitAudioProcessor proc;
    proc.prepareToPlay(48000.0, 512);

    auto layout = proc.getBusesLayout();
    for (int b = 1; b < layout.outputBuses.size(); ++b)
        layout.outputBuses.getReference(b) = juce::AudioChannelSet::stereo();
    if (proc.checkBusesLayoutSupported(layout))
        proc.setBusesLayout(layout);

    juce::AudioBuffer<float> twoCh(2, 256);
    juce::MidiBuffer midi;
    useMidiInput(proc);
    midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(110)), 0);
    proc.processBlock(twoCh, midi);
    CHECK(twoCh.getMagnitude(0, 256) > 0.005f);
}

TEST_CASE("lockMasterSection preserves master volume, output dB, and limiter settings across state restore and program change", "[processor][masterlock]") {
    const auto setVal = [](OpenFruitAudioProcessor& p, const char* id, float v) {
        auto* param = p.apvts().getParameter(id);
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
    CHECK_THAT(dst.apvts().getRawParameterValue(params::kMasterVol)->load(), Catch::Matchers::WithinAbs(0.42f, 0.02f));
    CHECK_THAT(dst.apvts().getRawParameterValue(params::kOutputDb)->load(), Catch::Matchers::WithinAbs(-4.5f, 0.1f));

    dst.setCurrentProgram(1);
    CHECK_THAT(dst.apvts().getRawParameterValue(params::kMasterVol)->load(), Catch::Matchers::WithinAbs(0.42f, 0.02f));
    CHECK_THAT(dst.apvts().getRawParameterValue(params::kOutputDb)->load(), Catch::Matchers::WithinAbs(-4.5f, 0.1f));
}

TEST_CASE("saveCurrentPatchToUserBank treats unknown bank id as default user bank and refuses factory names", "[processor][fix2]") {
    const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-fix2-presets");
    tempRoot.deleteRecursively();
    const auto presetsDir = tempRoot.getChildFile("Presets");
    presetsDir.createDirectory();

    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(presetsDir);
    processor.patchManager().setDatabaseFile(tempRoot.getChildFile("patch-db.json"));
    processor.rebuildPatchManagerBanks();

    CHECK_FALSE(processor.saveCurrentPatchToUserBank("Citrus", "user_default"));
    CHECK_FALSE(processor.saveCurrentPatchToUserBank("citrus", "All"));
    REQUIRE(processor.createUserPatchBank("Custom Bank"));
    CHECK_FALSE(processor.saveCurrentPatchToUserBank("Blank", "user_Custom Bank"));

    REQUIRE(processor.saveCurrentPatchToUserBank("Acid Groove", "All"));
    CHECK(presetsDir.getChildFile("Acid Groove.preset").existsAsFile());
    CHECK_FALSE(presetsDir.getChildFile("Citrus.preset").existsAsFile());

    REQUIRE(processor.saveCurrentPatchToUserBank("Bank Groove", "user_Custom Bank"));
    CHECK(tempRoot.getChildFile("UserBanks").getChildFile("Custom Bank").getChildFile("Bank Groove.preset").existsAsFile());

    tempRoot.deleteRecursively();
}

TEST_CASE("Sample folder is kept out of Session and old Session.sampleFolder and mixView are ignored", "[processor][fix13]") {
    OpenFruitAudioProcessor source;
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory);
    source.setSampleFolder(folder);
    CHECK(source.sampleFolder() == folder);

    juce::MemoryBlock saved;
    source.getStateInformation(saved);
    auto xml = juce::AudioProcessor::getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
    REQUIRE(xml != nullptr);
    auto* sessionXml = xml->getChildByName("Session");
    REQUIRE(sessionXml != nullptr);
    CHECK_FALSE(sessionXml->hasAttribute("sampleFolder"));
    CHECK_FALSE(sessionXml->hasAttribute("mixView"));

    sessionXml->setAttribute("sampleFolder", "C:\\legacy\\samples");
    sessionXml->setAttribute("mixView", true);
    sessionXml->setAttribute("editorWidth", 1360);
    juce::MemoryBlock modified;
    source.copyXmlToBinary(*xml, modified);

    OpenFruitAudioProcessor restored;
    restored.setStateInformation(modified.getData(), static_cast<int>(modified.getSize()));
    CHECK_FALSE(restored.sessionState().hasProperty("sampleFolder"));
    CHECK_FALSE(restored.sessionState().hasProperty("mixView"));
    CHECK(static_cast<int>(restored.sessionState().getProperty(session::kEditorWidth, 0)) == 1360);
    CHECK(restored.sampleFolder() == juce::File());
}

TEST_CASE("mutateCurrentPatch skips protected parameters and undoes in one step", "[processor][fix14]") {
    using params::TrackParam;
    OpenFruitAudioProcessor processor;
    const auto lockedId = params::trackId(TrackParam::Drive, 0);
    processor.setParamLocked(lockedId, true);

    auto* filterParam = processor.apvts().getParameter(params::trackId(TrackParam::LowPass, 0));
    const float initialFilter = filterParam->getValue();
    const float initialOutputDb = processor.apvts().getRawParameterValue(params::kOutputDb)->load();

    processor.mutateCurrentPatch(1.0f);

    CHECK(processor.apvts().getRawParameterValue(params::kPage)->load() == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(params::kTheme)->load() == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(params::kTrackCount)->load() == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(params::kMidiRouting)->load() == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(params::kSongMode)->load() == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(params::kMasterVol)->load() == 1.0f);
    CHECK(processor.apvts().getRawParameterValue(params::kOutputDb)->load() == initialOutputDb);
    CHECK(processor.apvts().getRawParameterValue(params::trackId(TrackParam::Mute, 0))->load() == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(params::trackId(TrackParam::Solo, 0))->load() == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(params::trackId(TrackParam::MidiChannel, 0))->load() == 1.0f);
    CHECK(processor.apvts().getRawParameterValue(params::trackId(TrackParam::Timing, 0))->load() == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(params::trackId(TrackParam::TargetKey, 0))->load() == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(params::trackId(TrackParam::RootNote, 0))->load() == -1.0f);
    CHECK(processor.apvts().getRawParameterValue(params::trackId(TrackParam::Mode, 0))->load() == 1.0f);
    CHECK(processor.apvts().getRawParameterValue(params::trackId(TrackParam::TempoMatch, 0))->load() == 0.0f);
    CHECK(processor.apvts().getRawParameterValue(lockedId)->load() == 0.0f);
    CHECK(processor.isPresetEdited());
    REQUIRE(processor.undo().canUndo());

    processor.undo().undo();
    CHECK_THAT(filterParam->getValue(), Catch::Matchers::WithinAbs(initialFilter, 1.0e-5f));
    CHECK_FALSE(processor.undo().canUndo());
}

TEST_CASE("presetSaved updates the block that revertToSavedPatch returns to", "[processor][fix16]") {
    const auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-fix16");
    tempDir.deleteRecursively();
    tempDir.createDirectory();

    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(tempDir);
    auto* swing = processor.apvts().getParameter(params::kSwing);
    swing->setValueNotifyingHost(swing->convertTo0to1(0.25f));

    juce::String error;
    REQUIRE(processor.presets().save("Saved Mix", processor.captureInnerState(), error));
    processor.presetSaved("Saved Mix");
    REQUIRE(processor.presetName() == "Saved Mix");
    REQUIRE_FALSE(processor.isPresetEdited());

    swing->setValueNotifyingHost(swing->convertTo0to1(0.45f));
    processor.markEdited();
    REQUIRE(processor.isPresetEdited());

    processor.revertToSavedPatch();
    CHECK_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.25f, 1.0e-3f));
    CHECK(processor.presetName() == "Saved Mix");
    CHECK_FALSE(processor.isPresetEdited());

    tempDir.deleteRecursively();
}

TEST_CASE("Program list cache updates when presets folder changes or new kits are saved", "[processor][fix17][fix18]") {
    const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-fix17");
    tempRoot.deleteRecursively();
    const auto presetsDir = tempRoot.getChildFile("Presets");
    presetsDir.createDirectory();

    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(presetsDir);
    processor.patchManager().setDatabaseFile(tempRoot.getChildFile("patch-db.json"));
    CHECK(processor.getNumPrograms() == 5);

    REQUIRE(processor.saveCurrentPatchToUserBank("Fresh Kit", "user_default"));
    CHECK(processor.getNumPrograms() == 6);
    CHECK(processor.getProgramName(5) == "Fresh Kit");

    tempRoot.deleteRecursively();
}

TEST_CASE("Factory library kit loads and Init are single undo steps", "[processor][fix27]") {
    OpenFruitAudioProcessor processor;
    auto* swing = processor.apvts().getParameter(params::kSwing);
    swing->beginChangeGesture();
    swing->setValueNotifyingHost(swing->convertTo0to1(0.32f));
    swing->endChangeGesture();

    ::suite::PatchRecord blankRec;
    blankRec.uri = "factory::Blank";
    blankRec.bankId = "factory";
    blankRec.slotIndex = 1;
    blankRec.name = "Blank";
    REQUIRE(processor.loadPatchRecord(blankRec));
    CHECK(processor.presetName() == "Blank");
    CHECK_FALSE(processor.engine().step(0, engine::Page::A, 0).active);

    processor.undo().undo();
    CHECK(processor.presetName() == "Citrus");
    CHECK(processor.engine().step(0, engine::Page::A, 0).active);
    CHECK_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.32f, 1.0e-3f));

    processor.initPatch();
    CHECK(processor.presetName() == "Citrus");
    CHECK_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.0f, 1.0e-3f));

    processor.undo().undo();
    CHECK_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.32f, 1.0e-3f));
}

TEST_CASE("Hand-built v1-format session blob loads identically", "[processor][v1]") {
    const auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-v1-blob");
    tempDir.deleteRecursively();
    tempDir.createDirectory();
    const auto wavFile = writeTone(tempDir.getChildFile("snare.wav"), 0.6f);

    // Encode a single FLAC blob using JUCE directly so this test owns a raw v1 XML fixture.
    juce::AudioBuffer<float> rawBuf(1, 512);
    for (int i = 0; i < 512; ++i)
        rawBuf.setSample(0, i, 0.5f * std::sin(0.05f * static_cast<float>(i)));
    juce::MemoryBlock flacBytes;
    {
        auto stream = std::unique_ptr<juce::OutputStream>(new juce::MemoryOutputStream(flacBytes, false));
        juce::FlacAudioFormat flac;
        auto writer = flac.createWriterFor(stream, juce::AudioFormatWriterOptions{}
                                                       .withSampleRate(44100.0)
                                                       .withNumChannels(1)
                                                       .withBitsPerSample(24));
        REQUIRE(writer != nullptr);
        REQUIRE(writer->writeFromAudioSampleBuffer(rawBuf, 0, 512));
    }
    const auto flacBase64 = juce::Base64::toBase64(flacBytes.getData(), flacBytes.getSize());

    juce::XmlElement slotZero("Parameters");
    slotZero.setAttribute("factoryKit", 1);
    slotZero.setAttribute("presetName", "Slot Zero");
    slotZero.setAttribute("presetEdited", 0);
    auto* slotZeroSwing = slotZero.createNewChildElement("PARAM");
    slotZeroSwing->setAttribute("id", "swing");
    slotZeroSwing->setAttribute("value", 0.15);
    juce::MemoryBlock slotZeroBlock;
    juce::AudioProcessor::copyXmlToBinary(slotZero, slotZeroBlock);
    const auto otherSlotBase64 = juce::Base64::toBase64(slotZeroBlock.getData(), slotZeroBlock.getSize());

    juce::XmlElement root("Parameters");
    root.setAttribute("factoryKit", 1);
    root.setAttribute("presetName", "Legacy Beat");
    root.setAttribute("presetEdited", 1);

    auto* pSwing = root.createNewChildElement("PARAM");
    pSwing->setAttribute("id", "swing");
    pSwing->setAttribute("value", 0.28);
    auto* pTracks = root.createNewChildElement("PARAM");
    pTracks->setAttribute("id", "track_count");
    pTracks->setAttribute("value", 2);

    auto* sampleFiles = root.createNewChildElement("SampleFiles");
    sampleFiles->setAttribute("track0", wavFile.getFullPathName());
    sampleFiles->setAttribute("track1", "custom/snare.wav");
    auto* blobEl = sampleFiles->createNewChildElement("Blob");
    blobEl->setAttribute("id", 0);
    blobEl->setAttribute("codec", "flac");
    blobEl->setAttribute("data", flacBase64);
    auto* useEl = sampleFiles->createNewChildElement("Use");
    useEl->setAttribute("track", 1);
    useEl->setAttribute("blob", 0);
    useEl->setAttribute("name", "V1 Snare");

    auto* patterns = root.createNewChildElement("StepPatterns");
    auto* stepEl = patterns->createNewChildElement("Step");
    stepEl->setAttribute("track", 1);
    stepEl->setAttribute("page", 2);
    stepEl->setAttribute("index", 5);
    stepEl->setAttribute("active", 1);
    stepEl->setAttribute("velocity", 0.67);
    stepEl->setAttribute("tune", -4);
    stepEl->setAttribute("probability", 0.5);
    stepEl->setAttribute("ratchets", 3);
    stepEl->setAttribute("timingOffset", -0.2);
    stepEl->setAttribute("sampleStart", 0.1);
    stepEl->setAttribute("sampleEnd", 0.9);
    stepEl->setAttribute("reverse", 1);
    stepEl->setAttribute("chokeGroup", 2);

    auto* abSlots = root.createNewChildElement("AbSlots");
    abSlots->setAttribute("active", 1);
    abSlots->setAttribute("other", otherSlotBase64);

    auto* sessionEl = root.createNewChildElement("Session");
    sessionEl->setAttribute("editorWidth", 1400);
    sessionEl->setAttribute("editorHeight", 900);
    sessionEl->setAttribute("hostSyncArmed", 1);
    sessionEl->setAttribute("sampleFolder", tempDir.getFullPathName());
    sessionEl->setAttribute("mixView", 1);

    auto* lockedEl = root.createNewChildElement("LockedParams");
    auto* lockedParam = lockedEl->createNewChildElement("Param");
    lockedParam->setAttribute("id", "swing");

    auto* ccEl = root.createNewChildElement("MidiCcMappings");
    auto* mapEl = ccEl->createNewChildElement("Mapping");
    mapEl->setAttribute("id", "track_vol_0");
    mapEl->setAttribute("cc", 7);
    mapEl->setAttribute("min", 0.2);
    mapEl->setAttribute("max", 0.8);
    mapEl->setAttribute("invert", 1);
    mapEl->setAttribute("curve", 0.5);

    auto* extEl = root.createNewChildElement("OpenAMExtendedSettings");
    extEl->setAttribute("version", 1);
    extEl->setAttribute("masterTuneA4Hz", 435.0);
    extEl->setAttribute("midiChannelFilter", 3);

    juce::MemoryBlock v1Blob;
    juce::AudioProcessor::copyXmlToBinary(root, v1Blob);

    OpenFruitAudioProcessor processor;
    processor.setStateInformation(v1Blob.getData(), static_cast<int>(v1Blob.getSize()));

    CHECK(processor.presetName() == "Legacy Beat");
    CHECK(processor.isPresetEdited());
    CHECK(processor.engine().trackCount() == 12);
    CHECK_THAT(processor.apvts().getRawParameterValue(params::kSwing)->load(),
               Catch::Matchers::WithinAbs(0.28f, 1.0e-3f));

    // Track 0 path-only reference yields an unloaded placeholder; Track 2 falls back to legacy kit; Track 1 decodes FLAC.
    const auto t0 = processor.engine().sample(0);
    REQUIRE(t0 != nullptr);
    CHECK_FALSE(t0->isLoaded);
    CHECK(t0->name == "Missing: snare");

    const auto t1 = processor.engine().sample(1);
    REQUIRE(t1 != nullptr);
    CHECK(t1->isLoaded);
    CHECK(t1->name == "V1 Snare");
    CHECK(t1->sourceLabel == "custom/snare.wav");
    CHECK(t1->numFrames() == 512);

    const auto t2 = processor.engine().sample(2);
    REQUIRE(t2 != nullptr);
    CHECK(t2->isLoaded);
    CHECK(t2->name == "Clap");

    const auto restoredStep = processor.engine().step(1, engine::Page::C, 5);
    CHECK(restoredStep.active);
    CHECK_THAT(restoredStep.velocity, Catch::Matchers::WithinAbs(0.67f, 1.0e-3f));
    CHECK(restoredStep.semitoneOffset == -4);
    CHECK_THAT(restoredStep.probability, Catch::Matchers::WithinAbs(0.5f, 1.0e-3f));
    CHECK(restoredStep.ratchets == 3);
    CHECK_THAT(restoredStep.timingOffset, Catch::Matchers::WithinAbs(-0.2f, 1.0e-3f));
    CHECK_THAT(restoredStep.sampleStart, Catch::Matchers::WithinAbs(0.1f, 1.0e-3f));
    CHECK_THAT(restoredStep.sampleEnd, Catch::Matchers::WithinAbs(0.9f, 1.0e-3f));
    CHECK(restoredStep.reverse);
    CHECK(restoredStep.chokeGroup == 2);

    CHECK(processor.ab().active() == 1);
    CHECK(processor.isParamLocked(params::kSwing));
    CHECK(processor.midiCc().assignment(params::trackId(params::TrackParam::Volume, 0)) == 7);
    CHECK(processor.extendedSettings().rt.masterTuneA4Hz == 435.0);
    CHECK(processor.extendedSettings().rt.midiChannelFilter == 3);
    CHECK(static_cast<int>(processor.sessionState().getProperty(session::kEditorWidth, 0)) == 1400);
    CHECK(static_cast<int>(processor.sessionState().getProperty(session::kEditorHeight, 0)) == 900);
    CHECK(processor.engine().isHostSyncArmed());
    CHECK_FALSE(processor.sessionState().hasProperty("sampleFolder"));
    CHECK_FALSE(processor.sessionState().hasProperty("mixView"));

    processor.selectAbSlot(0);
    CHECK(processor.presetName() == "Slot Zero");
    CHECK_THAT(processor.apvts().getRawParameterValue(params::kSwing)->load(),
               Catch::Matchers::WithinAbs(0.28f, 1.0e-3f)); // locked swing preserved across A/B switch

    tempDir.deleteRecursively();
}

TEST_CASE("loadSample and loadSampleFile mark edited without adding undo steps", "[processor][samples]") {
    const auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-load-sample");
    tempDir.deleteRecursively();
    tempDir.createDirectory();
    const auto wavFile = writeTone(tempDir.getChildFile("tone.wav"), 0.5f);
    const auto bogusFile = tempDir.getChildFile("notes.txt");
    bogusFile.replaceWithText("not audio");

    OpenFruitAudioProcessor processor;
    CHECK_FALSE(processor.loadSampleFile(0, bogusFile));
    CHECK_FALSE(processor.isPresetEdited());
    CHECK_FALSE(processor.undo().canUndo());

    REQUIRE(processor.loadSampleFile(2, wavFile));
    CHECK(processor.isPresetEdited());
    CHECK_FALSE(processor.undo().canUndo());
    const auto loaded = processor.engine().sample(2);
    REQUIRE(loaded != nullptr);
    CHECK(loaded->isLoaded);
    CHECK(loaded->name == "tone");

    const auto stamp = engine::fileStamp(wavFile.getFullPathName().toStdString());
    REQUIRE(stamp.has_value());
    CHECK(processor.toneCache().get(wavFile.getFullPathName().toStdString(), *stamp).has_value());

    tempDir.deleteRecursively();
}

TEST_CASE("Patch clipboard copies and pastes inner state as one undo step", "[processor][library]") {
    OpenFruitAudioProcessor processor;
    CHECK_FALSE(processor.pastePatchFromClipboard());

    auto* swing = processor.apvts().getParameter(params::kSwing);
    swing->setValueNotifyingHost(swing->convertTo0to1(0.41f));
    processor.copyPatchToClipboard();

    swing->setValueNotifyingHost(swing->convertTo0to1(0.05f));
    REQUIRE(processor.pastePatchFromClipboard());
    CHECK_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.41f, 1.0e-3f));

    processor.undo().undo();
    CHECK_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.05f, 1.0e-3f));
}

TEST_CASE("User patch banks support create, rename, duplicate, and delete while protecting built-in banks", "[processor][library]") {
    const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-user-banks");
    tempRoot.deleteRecursively();
    const auto presetsDir = tempRoot.getChildFile("Presets");
    presetsDir.createDirectory();

    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(presetsDir);
    processor.patchManager().setDatabaseFile(tempRoot.getChildFile("patch-db.json"));
    processor.rebuildPatchManagerBanks();

    REQUIRE(processor.createUserPatchBank("Live Bank"));
    CHECK(processor.renameUserPatchBank("user_Live Bank", "Stage Bank"));
    CHECK(processor.duplicateUserPatchBank("user_Stage Bank"));
    CHECK_FALSE(processor.deleteUserPatchBank("factory"));
    CHECK_FALSE(processor.deleteUserPatchBank("user_default"));
    CHECK(processor.deleteUserPatchBank("user_Stage Bank Copy"));
    CHECK(processor.deleteUserPatchBank("user_Stage Bank"));

    tempRoot.deleteRecursively();
}

TEST_CASE("Patch library exports zip packs and imports FXP kits", "[processor][library]") {
    const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-zip-fxp");
    tempRoot.deleteRecursively();
    const auto presetsDir = tempRoot.getChildFile("Presets");
    presetsDir.createDirectory();

    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(presetsDir);
    processor.patchManager().setDatabaseFile(tempRoot.getChildFile("patch-db.json"));
    processor.rebuildPatchManagerBanks();

    REQUIRE(processor.createUserPatchBank("Stage Bank"));
    REQUIRE(processor.saveCurrentPatchToUserBank("Stage One", "user_Stage Bank"));
    const auto zipFile = tempRoot.getChildFile("pack.zip");
    REQUIRE(processor.exportPatchPackZip(zipFile));
    CHECK(zipFile.existsAsFile());

    const auto fxpFile = tempRoot.getChildFile("imported.fxp");
    REQUIRE(::suite::PatchBankManager::writeFxpChunk(fxpFile, 0x4F667274u, "FXP Kit", processor.captureInnerState()));
    REQUIRE(processor.importPatchFile(fxpFile));
    CHECK(processor.presetName() == "FXP Kit");

    tempRoot.deleteRecursively();
}

TEST_CASE("triggerPanic silences active voices and clears CC overrides on the next processBlock", "[processor][midi]") {
    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 128);
    auto sample = engine::makeSample("hold", "hold.wav", 8000.0, { std::vector<float>(1024, 0.8f) });
    processor.engine().setSample(0, sample);
    useMidiInput(processor);

    const auto muteId = params::trackId(params::TrackParam::Mute, 1);
    processor.midiCc().assignCc(muteId, 9);

    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(127)), 0);
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 9, 127), 0);
    processor.processBlock(audio, midi);
    REQUIRE(audio.getMagnitude(0, 0, 128) > 0.1f);
    REQUIRE(processor.midiCc().overrideFor(muteId).has_value());

    processor.triggerPanic();
    midi.clear();
    processor.processBlock(audio, midi);
    CHECK(audio.getMagnitude(0, 0, 128) < 1.0e-5f);
    CHECK_FALSE(processor.midiCc().overrideFor(muteId).has_value());
}

TEST_CASE("Revert restores the active factory program with its own name and pattern", "[processor][fix16]") {
    OpenFruitAudioProcessor processor;
    processor.setCurrentProgram(1);
    REQUIRE(processor.presetName() == "Blank");
    REQUIRE_FALSE(processor.engine().step(0, engine::Page::A, 0).active);

    auto* swing = processor.apvts().getParameter(params::kSwing);
    swing->setValueNotifyingHost(swing->convertTo0to1(0.35f));
    processor.engine().setStep(0, engine::Page::A, 0, { true, 0.9f });
    processor.markEdited();

    processor.revertToSavedPatch();
    CHECK(processor.presetName() == "Blank");
    CHECK_FALSE(processor.isPresetEdited());
    CHECK_FALSE(processor.engine().step(0, engine::Page::A, 0).active);
    CHECK_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.0f, 1.0e-4f));

    processor.setCurrentProgram(3);
    REQUIRE(processor.presetName() == "Halftime");
    swing->setValueNotifyingHost(swing->convertTo0to1(0.25f));
    processor.markEdited();

    processor.revertToSavedPatch();
    CHECK(processor.presetName() == "Halftime");
    CHECK_FALSE(processor.isPresetEdited());
    CHECK(static_cast<int>(processor.engine().activePage()) == 2);
}

TEST_CASE("Undoing a kit load restores the previous Revert target", "[processor][fix16]") {
    const auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-fix16-undo");
    tempDir.deleteRecursively();
    tempDir.createDirectory();

    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(tempDir);
    auto* swing = processor.apvts().getParameter(params::kSwing);
    swing->setValueNotifyingHost(swing->convertTo0to1(0.22f));
    juce::String error;
    REQUIRE(processor.presets().save("Room Kit", processor.captureInnerState(), error));
    processor.presetSaved("Room Kit");

    swing->setValueNotifyingHost(swing->convertTo0to1(0.41f));
    processor.markEdited();

    const auto kits = processor.presets().list();
    const auto blank = std::ranges::find_if(kits, [](const ofsuite::PresetEntry& kit) { return kit.name == "Blank"; });
    REQUIRE(blank != kits.end());
    juce::MemoryBlock blankBlock;
    REQUIRE(processor.presets().load(*blank, blankBlock, error));
    processor.loadPresetBlock(blankBlock, "Blank");
    REQUIRE(processor.presetName() == "Blank");

    processor.undo().undo();
    REQUIRE(processor.presetName() == "Room Kit");
    REQUIRE(processor.isPresetEdited());

    processor.revertToSavedPatch();
    CHECK(processor.presetName() == "Room Kit");
    CHECK_FALSE(processor.isPresetEdited());
    CHECK_THAT(swing->convertFrom0to1(swing->getValue()), Catch::Matchers::WithinAbs(0.22f, 1.0e-3f));

    tempDir.deleteRecursively();
}

TEST_CASE("Revert after host session restore restores the reopened session state", "[processor][fix16]") {
    OpenFruitAudioProcessor source;
    source.setCurrentProgram(3);
    auto* swing = source.apvts().getParameter(params::kSwing);
    swing->setValueNotifyingHost(swing->convertTo0to1(0.37f));
    source.engine().setStep(2, engine::Page::B, 7, { true, 0.66f });
    source.markEdited();

    juce::MemoryBlock sessionBlob;
    source.getStateInformation(sessionBlob);

    OpenFruitAudioProcessor reopened;
    reopened.setStateInformation(sessionBlob.getData(), static_cast<int>(sessionBlob.getSize()));
    auto* reopenedSwing = reopened.apvts().getParameter(params::kSwing);
    reopenedSwing->setValueNotifyingHost(reopenedSwing->convertTo0to1(0.11f));
    reopened.engine().setStep(2, engine::Page::B, 7, {});

    reopened.revertToSavedPatch();
    CHECK(reopened.presetName() == "Halftime");
    CHECK_THAT(reopenedSwing->convertFrom0to1(reopenedSwing->getValue()), Catch::Matchers::WithinAbs(0.37f, 1.0e-3f));
    CHECK(reopened.engine().step(2, engine::Page::B, 7).active);
}

TEST_CASE("Program list immediately reflects rename and remove through PresetLibrary", "[processor][fix17][fix18]") {
    const auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openfruit-program-watch");
    tempDir.deleteRecursively();
    tempDir.createDirectory();

    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(tempDir);
    REQUIRE(processor.getNumPrograms() == 5);

    juce::String error;
    REQUIRE(processor.presets().save("Kit A", processor.captureInnerState(), error));
    REQUIRE(processor.getNumPrograms() == 6);
    CHECK(processor.getProgramName(5) == "Kit A");

    ofsuite::PresetEntry saved;
    saved.name = "Kit A";
    saved.file = tempDir.getChildFile("Kit A.preset");
    REQUIRE(processor.presets().rename(saved, "Kit B", error));
    REQUIRE(processor.getNumPrograms() == 6);
    CHECK(processor.getProgramName(5) == "Kit B");

    ofsuite::PresetEntry renamed;
    renamed.name = "Kit B";
    renamed.file = tempDir.getChildFile("Kit B.preset");
    REQUIRE(processor.presets().remove(renamed, error));
    CHECK(processor.getNumPrograms() == 5);

    tempDir.deleteRecursively();
}

TEST_CASE("Host session restore clears any pending MIDI program change", "[processor][session]") {
    OpenFruitAudioProcessor source;
    juce::MemoryBlock sessionBlob;
    source.getStateInformation(sessionBlob);

    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(8000.0, 128);
    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::programChange(1, 1), 0);
    processor.processBlock(audio, midi);

    processor.setStateInformation(sessionBlob.getData(), static_cast<int>(sessionBlob.getSize()));
    processor.servicePendingMidiProgram();
    CHECK(processor.presetName() == "Citrus");
    CHECK(processor.getCurrentProgram() == 0);
}

TEST_CASE("Validators and plugin scanners leave the last session alone", "[processor][session]") {
    CHECK(openfruit::suite::LastSessionState::isPluginHelperProcessName("pluginval"));
    CHECK(openfruit::suite::LastSessionState::isPluginHelperProcessName("auvaltool"));
    CHECK(openfruit::suite::LastSessionState::isPluginHelperProcessName("python"));
    CHECK(openfruit::suite::LastSessionState::isPluginHelperProcessName("python3"));
    CHECK(openfruit::suite::LastSessionState::isPluginHelperProcessName("python3.12"));
    CHECK(openfruit::suite::LastSessionState::isPluginHelperProcessName("pythonw"));
    CHECK_FALSE(openfruit::suite::LastSessionState::isPluginHelperProcessName("live"));
}

TEST_CASE("Crash recovery checks the file the Standalone app saves", "[processor][session]") {
#if JUCE_MAC
    CHECK(openfruit::suite::LastSessionState::standaloneSettingsFile()
          == juce::File("~/Library/Application Support/" JucePlugin_Name ".settings"));
#endif
}

TEST_CASE("Restored toggles report exactly on or off", "[processor][state]") {
    OpenFruitAudioProcessor processor;
    std::vector<juce::AudioProcessorParameter*> toggles;
    for (auto* parameter : processor.getParameters())
        if (dynamic_cast<juce::AudioParameterBool*>(parameter) != nullptr) toggles.push_back(parameter);
    REQUIRE_FALSE(toggles.empty());
    for (auto* toggle : toggles) toggle->setValueNotifyingHost(1.0f);
    juce::MemoryBlock saved;
    processor.getStateInformation(saved);
    for (auto* toggle : toggles) toggle->setValueNotifyingHost(0.6f);
    processor.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    for (auto* toggle : toggles) CHECK(toggle->getValue() == 1.0f);
}

TEST_CASE("Every parameter round-trips formatted text and parses plain zero and unit inputs", "[processor][parameters]") {
    OpenFruitAudioProcessor processor;
    const std::array<float, 5> stops { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
    std::ranges::for_each(processor.getParameters(), [&](juce::AudioProcessorParameter* rawParam) {
        auto* param = dynamic_cast<juce::RangedAudioParameter*>(rawParam);
        REQUIRE(param != nullptr);
        CAPTURE(param->getParameterID());
        const auto defText = param->getText(param->getDefaultValue(), 64);
        CHECK(param->getText(param->getValueForText(defText), 64) == defText);
        std::ranges::for_each(stops, [&](float stop) {
            const auto text = param->getText(stop, 64);
            CAPTURE(stop, text);
            CHECK(param->getText(param->getValueForText(text), 64) == text);
        });
    });

    const auto textAfterParse = [&](const juce::String& id, const juce::String& input) {
        auto* param = processor.apvts().getParameter(id);
        REQUIRE(param != nullptr);
        return param->getText(param->getValueForText(input), 64);
    };
    CHECK(textAfterParse(openfruit::params::kMasterVol, "0") == "0.0 dB");
    CHECK(textAfterParse(openfruit::params::kMasterVol, "-inf") == "-inf dB");
    CHECK(textAfterParse(openfruit::params::kOutputDb, "0") == "0.0 dB");
    CHECK(textAfterParse(openfruit::params::kOutputDb, "-6") == "-6.0 dB");
    CHECK(textAfterParse(openfruit::params::trackId(openfruit::params::TrackParam::Volume, 0), "0") == "0.0 dB");

    const auto panId = openfruit::params::trackId(openfruit::params::TrackParam::Pan, 0);
    CHECK(textAfterParse(panId, "0") == "C");
    CHECK(textAfterParse(panId, "Center") == "C");
    CHECK(textAfterParse(panId, "L40") == "40 L");
    CHECK(textAfterParse(panId, "40 L") == "40 L");
    CHECK(textAfterParse(panId, "R40") == "40 R");
    CHECK(textAfterParse(panId, "-40") == "40 L");
    CHECK(textAfterParse(panId, "+40") == "40 R");

    const auto tuneId = openfruit::params::trackId(openfruit::params::TrackParam::Tune, 0);
    CHECK(textAfterParse(tuneId, "0") == "0 st");
    CHECK(textAfterParse(tuneId, "-6") == "-6 st");
    CHECK(textAfterParse(tuneId, "+6.0") == "+6 st");
    CHECK(textAfterParse(tuneId, "-6.5") == "-6 st");
    CHECK(textAfterParse(tuneId, "-6.6") == "-7 st");

    const auto rootId = openfruit::params::trackId(openfruit::params::TrackParam::RootNote, 0);
    CHECK(textAfterParse(rootId, "Auto") == "Auto");
    CHECK(textAfterParse(rootId, "C4") == "C4");
    CHECK(textAfterParse(rootId, "C-1") == "C-1");
    CHECK(textAfterParse(rootId, "Bb3") == "A#3");
    CHECK(textAfterParse(rootId, "60.0") == "C4");
    CHECK(textAfterParse(rootId, "0") == "C-1");

    CHECK(textAfterParse(openfruit::params::trackId(openfruit::params::TrackParam::Drive, 0), "50%") == "50%");
    CHECK(textAfterParse(openfruit::params::trackId(openfruit::params::TrackParam::LowPass, 0), "100 Hz") == "100 Hz");
    CHECK(textAfterParse(openfruit::params::trackId(openfruit::params::TrackParam::LowPass, 0), "1.5 kHz") == "1.50 kHz");
}
