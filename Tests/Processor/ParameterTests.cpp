#include "Processor/Parameters.h"

#include "Engine/Types.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <cmath>
#include <ranges>

namespace {

class ParameterTestProcessor final : public juce::AudioProcessor {
public:
    ParameterTestProcessor()
        : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)) {}

    const juce::String getName() const override { return "ParameterTest"; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}

private:
    bool isBusesLayoutSupported(const BusesLayout&) const override { return true; }
};

} // namespace

TEST_CASE("OpenFruit keeps v1 278 parameters in exact order and appends key, root, mode, midi routing, tempo match, tune mode, loop and tempo speed", "[processor][parameters]") {
    ParameterTestProcessor processor;
    juce::AudioProcessorValueTreeState state(processor, nullptr, "Parameters", openfruit::params::createParameterLayout());

    const auto& params = processor.getParameters();
    REQUIRE(params.size() == 391);

    const auto idAt = [&params](int index) {
        return dynamic_cast<juce::RangedAudioParameter*>(params[index])->getParameterID();
    };
    CHECK(idAt(0) == openfruit::params::kPage);
    CHECK(idAt(1) == openfruit::params::kTrackCount);
    CHECK(idAt(2) == openfruit::params::kTheme);
    CHECK(idAt(3) == openfruit::params::kMasterVol);
    CHECK(idAt(4) == openfruit::params::kOutputDb);
    CHECK(idAt(5) == openfruit::params::kSongMode);
    CHECK(idAt(6) == openfruit::params::kSwing);
    CHECK(idAt(7) == openfruit::params::kAccentAmount);
    CHECK(idAt(8) == openfruit::params::kAccentEvery);
    CHECK(idAt(9) == openfruit::params::kHumanize);
    CHECK(idAt(10) == "song_section_page_0");
    CHECK(idAt(21) == "song_section_fill_3");
    CHECK(idAt(22) == "track_midi_ch_0");
    CHECK(idAt(37) == "track_release_0");
    CHECK(idAt(262) == "track_midi_ch_15");
    CHECK(idAt(277) == "track_release_15");
    CHECK(idAt(278) == "track_key_0");
    CHECK(idAt(279) == "track_root_0");
    CHECK(idAt(308) == "track_key_15");
    CHECK(idAt(309) == "track_root_15");
    CHECK(idAt(310) == "track_mode_0");
    CHECK(idAt(325) == "track_mode_15");
    CHECK(idAt(326) == openfruit::params::kMidiRouting);
    CHECK(idAt(327) == "track_tempo_match_0");
    CHECK(idAt(342) == "track_tempo_match_15");
    CHECK(idAt(343) == "track_tune_mode_0");
    CHECK(idAt(358) == "track_tune_mode_15");
    CHECK(idAt(359) == "track_loop_0");
    CHECK(idAt(374) == "track_loop_15");
    CHECK(idAt(375) == "track_tempo_mult_0");
    CHECK(idAt(390) == "track_tempo_mult_15");
    CHECK(state.getParameter(openfruit::params::kMidiRouting)->getCurrentValueAsText() == "Octaves");
    CHECK(state.getParameter("track_tune_mode_0")->getCurrentValueAsText() == "Auto");
    CHECK(state.getParameter("track_loop_0")->getValue() == 0.0f);
    CHECK(state.getParameter("track_tempo_mult_0")->getCurrentValueAsText() == "1x");

    juce::StringArray badVersions;
    std::ranges::for_each(params, [&badVersions](juce::AudioProcessorParameter* param) {
        if (param == nullptr) {
            badVersions.add("null");
            return;
        }
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param);
        if (ranged == nullptr || ranged->getVersionHint() != 1)
            badVersions.add(param->getName(64));
    });
    CHECK(badVersions.joinIntoString(", ").toStdString() == "");
}

TEST_CASE("OpenFruit output dB parameter defaults to unity and is automatable", "[processor][parameters]") {
    ParameterTestProcessor processor;
    juce::AudioProcessorValueTreeState state(processor, nullptr, "Parameters", openfruit::params::createParameterLayout());

    auto* output = state.getParameter(openfruit::params::kOutputDb);
    REQUIRE(output != nullptr);
    CHECK(output->isAutomatable());
    CHECK(std::abs(state.getRawParameterValue(openfruit::params::kOutputDb)->load()) < 0.001f);
}

TEST_CASE("OpenFruit output dB session state keeps legacy master volume", "[processor][parameters]") {
    ParameterTestProcessor processor;
    juce::AudioProcessorValueTreeState state(processor, nullptr, "Parameters", openfruit::params::createParameterLayout());

    auto* output = state.getParameter(openfruit::params::kOutputDb);
    REQUIRE(output != nullptr);
    REQUIRE(state.getParameter(openfruit::params::kMasterVol) != nullptr);

    output->setValueNotifyingHost(output->convertTo0to1(-6.0f));
    const auto saved = state.copyState();

    ParameterTestProcessor restoredProcessor;
    juce::AudioProcessorValueTreeState restored(
        restoredProcessor, nullptr, "Parameters", openfruit::params::createParameterLayout());
    restored.replaceState(saved);

    CHECK(std::abs(restored.getRawParameterValue(openfruit::params::kOutputDb)->load() + 6.0f) < 0.01f);
    CHECK(restored.getRawParameterValue(openfruit::params::kMasterVol)->load() == 1.0f);
}

TEST_CASE("OpenFruit exposes per-track filter and envelope controls", "[processor][parameters]") {
    using openfruit::params::TrackParam;
    ParameterTestProcessor processor;
    juce::AudioProcessorValueTreeState state(processor, nullptr, "Parameters", openfruit::params::createParameterLayout());

    REQUIRE(state.getParameter(openfruit::params::trackId(TrackParam::LowPass, 0)) != nullptr);
    REQUIRE(state.getParameter(openfruit::params::trackId(TrackParam::Attack, 0)) != nullptr);
    REQUIRE(state.getParameter(openfruit::params::trackId(TrackParam::Decay, 0)) != nullptr);
    REQUIRE(state.getParameter(openfruit::params::trackId(TrackParam::Sustain, 0)) != nullptr);
    REQUIRE(state.getParameter(openfruit::params::trackId(TrackParam::Release, 0)) != nullptr);
    REQUIRE(state.getParameter(openfruit::params::trackId(TrackParam::LowPass, 15)) != nullptr);
}

TEST_CASE("OpenFruit exposes song mode sections and swing automation", "[processor][parameters]") {
    using openfruit::params::SectionParam;
    ParameterTestProcessor processor;
    juce::AudioProcessorValueTreeState state(processor, nullptr, "Parameters", openfruit::params::createParameterLayout());

    REQUIRE(state.getParameter(openfruit::params::kSongMode) != nullptr);
    REQUIRE(state.getParameter(openfruit::params::kSwing) != nullptr);
    REQUIRE(state.getParameter(openfruit::params::sectionId(SectionParam::Page, 0)) != nullptr);
    REQUIRE(state.getParameter(openfruit::params::sectionId(SectionParam::Bars, 3)) != nullptr);
    REQUIRE(state.getParameter(openfruit::params::sectionId(SectionParam::Fill, 2)) != nullptr);
}

TEST_CASE("OpenFruit exposes automatable track groove and accent controls", "[processor][parameters]") {
    using openfruit::params::TrackParam;
    ParameterTestProcessor processor;
    juce::AudioProcessorValueTreeState state(processor, nullptr, "Parameters", openfruit::params::createParameterLayout());

    const auto nudgeId = openfruit::params::trackId(TrackParam::Nudge, 7);
    const auto grooveId = openfruit::params::trackId(TrackParam::Groove, 7);
    auto* nudge = state.getParameter(nudgeId);
    auto* groove = state.getParameter(grooveId);
    auto* amount = state.getParameter(openfruit::params::kAccentAmount);
    auto* interval = state.getParameter(openfruit::params::kAccentEvery);
    REQUIRE(nudge != nullptr);
    REQUIRE(groove != nullptr);
    REQUIRE(amount != nullptr);
    REQUIRE(interval != nullptr);
    CHECK(nudge->isAutomatable());
    CHECK(groove->isAutomatable());
    CHECK(amount->isAutomatable());
    CHECK(interval->isAutomatable());

    nudge->setValueNotifyingHost(nudge->convertTo0to1(0.2f));
    groove->setValueNotifyingHost(groove->convertTo0to1(0.35f));
    amount->setValueNotifyingHost(amount->convertTo0to1(0.6f));
    interval->setValueNotifyingHost(interval->convertTo0to1(3.0f));
    const auto saved = state.copyState();

    ParameterTestProcessor restoredProcessor;
    juce::AudioProcessorValueTreeState restored(
        restoredProcessor, nullptr, "Parameters", openfruit::params::createParameterLayout());
    restored.replaceState(saved);

    CHECK(std::abs(restored.getRawParameterValue(nudgeId)->load() - 0.2f) < 0.01f);
    CHECK(std::abs(restored.getRawParameterValue(grooveId)->load() - 0.35f) < 0.01f);
    CHECK(std::abs(restored.getRawParameterValue(openfruit::params::kAccentAmount)->load() - 0.6f) < 0.01f);
    CHECK(restored.getRawParameterValue(openfruit::params::kAccentEvery)->load() == 3.0f);
}

TEST_CASE("OpenFruit exposes per-track high-pass, drive, and global humanize controls", "[processor][parameters]") {
    using openfruit::params::TrackParam;
    ParameterTestProcessor processor;
    juce::AudioProcessorValueTreeState state(processor, nullptr, "Parameters", openfruit::params::createParameterLayout());

    const auto hpfId = openfruit::params::trackId(TrackParam::HighPass, 0);
    const auto driveId = openfruit::params::trackId(TrackParam::Drive, 0);
    auto* hpf = state.getParameter(hpfId);
    auto* drive = state.getParameter(driveId);
    auto* humanize = state.getParameter(openfruit::params::kHumanize);
    REQUIRE(hpf != nullptr);
    REQUIRE(drive != nullptr);
    REQUIRE(humanize != nullptr);
    CHECK(hpf->isAutomatable());
    CHECK(drive->isAutomatable());
    CHECK(humanize->isAutomatable());
    CHECK(std::abs(state.getRawParameterValue(hpfId)->load() - 20.0f) < 0.01f);
    CHECK(std::abs(state.getRawParameterValue(driveId)->load()) < 0.01f);
    CHECK(std::abs(state.getRawParameterValue(openfruit::params::kHumanize)->load()) < 0.01f);
}

TEST_CASE("Every float parameter parses its own display text", "[processor][parameters]") {
    const float normalised = GENERATE(0.0f, 0.001f, 0.013f, 0.1f, 0.25f, 0.5f, 0.618f, 0.75f, 0.9f, 0.999f, 1.0f);
    ParameterTestProcessor processor;
    juce::AudioProcessorValueTreeState state(processor, nullptr, "Parameters", openfruit::params::createParameterLayout());

    juce::StringArray unstable;
    const auto& parameters = processor.getParameters();
    std::ranges::for_each(parameters, [&unstable, normalised](juce::AudioProcessorParameter* parameter) {
        if (dynamic_cast<juce::AudioParameterFloat*>(parameter) == nullptr)
            return;
        const auto text = parameter->getText(normalised, 0);
        const auto reread = parameter->getText(parameter->getValueForText(text), 0);
        if (reread != text)
            unstable.add(parameter->getName(64) + ": " + text + " -> " + reread);
    });

    CHECK(unstable.joinIntoString(", ").toStdString() == "");
}

TEST_CASE("Typed values accept the units the display shows", "[processor][parameters]") {
    using openfruit::params::TrackParam;
    ParameterTestProcessor processor;
    juce::AudioProcessorValueTreeState state(processor, nullptr, "Parameters", openfruit::params::createParameterLayout());
    const auto typed = [&state](const juce::String& id, const juce::String& text) {
        auto* parameter = state.getParameter(id);
        return parameter->convertFrom0to1(parameter->getValueForText(text));
    };

    CHECK(typed(openfruit::params::kSwing, "25") == Catch::Approx(0.25f));
    CHECK(typed(openfruit::params::kSwing, "25%") == Catch::Approx(0.25f));
    CHECK(typed(openfruit::params::trackId(TrackParam::LowPass, 0), "6.8k") == Catch::Approx(6800.0f));
    CHECK(typed(openfruit::params::trackId(TrackParam::LowPass, 0), "6.8 kHz") == Catch::Approx(6800.0f));
    CHECK(typed(openfruit::params::trackId(TrackParam::LowPass, 0), "850 Hz") == Catch::Approx(850.0f));
    CHECK(typed(openfruit::params::trackId(TrackParam::Attack, 0), "160") == Catch::Approx(0.16f));
    CHECK(typed(openfruit::params::trackId(TrackParam::Attack, 0), "160 ms") == Catch::Approx(0.16f));
    CHECK(typed(openfruit::params::trackId(TrackParam::Attack, 0), "1.2 s") == Catch::Approx(1.2f));
    CHECK(typed(openfruit::params::kOutputDb, "-6 dB") == Catch::Approx(-6.0f));
    CHECK(typed(openfruit::params::kOutputDb, "+3") == Catch::Approx(3.0f));
    CHECK(typed(openfruit::params::kMasterVol, "-inf dB") == 0.0f);
    CHECK(typed(openfruit::params::kMasterVol, "0 dB") == Catch::Approx(1.0f));
    CHECK(typed(openfruit::params::trackId(TrackParam::Pan, 0), "C") == Catch::Approx(0.0f).margin(1.0e-6));
    CHECK(typed(openfruit::params::trackId(TrackParam::Pan, 0), "40 L") == Catch::Approx(-0.4f));
    CHECK(typed(openfruit::params::trackId(TrackParam::Pan, 0), "40 R") == Catch::Approx(0.4f));
    CHECK(typed(openfruit::params::trackId(TrackParam::Nudge, 0), "-20%") == Catch::Approx(-0.2f));
}

TEST_CASE("Parameter text uses the suite display formats", "[processor][parameters]") {
    using openfruit::params::SectionParam;
    using openfruit::params::TrackParam;
    ParameterTestProcessor processor;
    juce::AudioProcessorValueTreeState state(processor, nullptr, "Parameters", openfruit::params::createParameterLayout());
    const auto shown = [&state](const juce::String& id, float value) {
        auto* parameter = state.getParameter(id);
        return parameter->getText(parameter->convertTo0to1(value), 0).toStdString();
    };

    CHECK(shown(openfruit::params::kMasterVol, 1.0f) == "0.0 dB");
    CHECK(shown(openfruit::params::kMasterVol, 1.5f) == "+3.5 dB");
    CHECK(shown(openfruit::params::kMasterVol, 0.0f) == "-inf dB");
    CHECK(shown(openfruit::params::kOutputDb, 3.0f) == "+3.0 dB");
    CHECK(shown(openfruit::params::kOutputDb, -0.04f) == "0.0 dB");
    CHECK(shown(openfruit::params::trackId(TrackParam::LowPass, 0), 850.0f) == "850 Hz");
    CHECK(shown(openfruit::params::trackId(TrackParam::LowPass, 0), 6800.0f) == "6.80 kHz");
    CHECK(shown(openfruit::params::trackId(TrackParam::Attack, 0), 0.004f) == "4.0 ms");
    CHECK(shown(openfruit::params::trackId(TrackParam::Attack, 0), 0.16f) == "160 ms");
    CHECK(shown(openfruit::params::trackId(TrackParam::Attack, 0), 1.2f) == "1.20 s");
    CHECK(shown(openfruit::params::trackId(TrackParam::Pan, 0), 0.0f) == "C");
    CHECK(shown(openfruit::params::trackId(TrackParam::Pan, 0), -0.4f) == "40 L");
    CHECK(shown(openfruit::params::kSwing, 0.25f) == "25%");
    CHECK(shown(openfruit::params::trackId(TrackParam::Nudge, 0), 0.2f) == "+20%");
    CHECK(shown(openfruit::params::kHumanize, 55.0f) == "55%");
    CHECK(shown(openfruit::params::sectionId(SectionParam::Bars, 0), 1.0f) == "1 bar");
    CHECK(shown(openfruit::params::sectionId(SectionParam::Bars, 0), 4.0f) == "4 bars");
    CHECK(shown(openfruit::params::trackId(TrackParam::Tune, 0), 3.0f) == "+3 st");
    CHECK(shown(openfruit::params::trackId(TrackParam::TargetKey, 0), 0.0f) == "Off");
    CHECK(shown(openfruit::params::trackId(TrackParam::TargetKey, 0), 6.0f) == "F");
    CHECK(shown(openfruit::params::trackId(TrackParam::RootNote, 0), -1.0f) == "Auto");
    CHECK(shown(openfruit::params::trackId(TrackParam::RootNote, 0), 60.0f) == "C4");
    CHECK(shown(openfruit::params::trackId(TrackParam::RootNote, 0), 0.0f) == "C-1");

    const auto typedRoot = [&state](const juce::String& text) {
        auto* parameter = state.getParameter(openfruit::params::trackId(TrackParam::RootNote, 0));
        return juce::roundToInt(parameter->convertFrom0to1(parameter->getValueForText(text)));
    };
    CHECK(typedRoot("Auto") == -1);
    CHECK(typedRoot("C4") == 60);
    CHECK(typedRoot("D#2") == 39);
    CHECK(typedRoot("Db2") == 37);
    CHECK(typedRoot("C-1") == 0);
    CHECK(typedRoot("G9") == 127);
    CHECK(typedRoot("62") == 62);
}
