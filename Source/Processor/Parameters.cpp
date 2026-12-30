#include "Parameters.h"

#include "Engine/PitchAnalyzer.h"
#include "Engine/Types.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

namespace openfruit::params {
namespace {

juce::AudioParameterFloatAttributes percentAttributes(float scale, bool showPlus) {
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([scale, showPlus](float value, int) {
            const int whole = juce::roundToInt(value * scale);
            const juce::String sign = (showPlus && whole > 0) ? "+" : "";
            return sign + juce::String(whole) + "%";
        })
        .withValueFromStringFunction([scale](const juce::String& text) { return text.getFloatValue() / scale; });
}

} // namespace

juce::String trackId(TrackParam param, int track) {
    static constexpr std::array<const char*, 23> kPrefixes {
        "track_midi_ch_", "track_vol_",     "track_pan_",    "track_tune_",
        "track_timing_",  "track_nudge_",   "track_groove_", "track_mute_",
        "track_solo_",    "track_filter_",  "track_hpf_",    "track_drive_",
        "track_attack_",  "track_decay_",   "track_sustain_","track_release_",
        "track_key_",     "track_root_",    "track_mode_",   "track_tempo_match_",
        "track_tune_mode_", "track_loop_",  "track_tempo_mult_"
    };
    const auto index = static_cast<size_t>(param);
    jassert(index < kPrefixes.size());
    return juce::String(kPrefixes[index]) + juce::String(track);
}

juce::String sectionId(SectionParam param, int section) {
    static constexpr std::array<const char*, 3> kPrefixes {
        "song_section_page_", "song_section_bars_", "song_section_fill_"
    };
    const auto index = static_cast<size_t>(param);
    jassert(index < kPrefixes.size());
    return juce::String(kPrefixes[index]) + juce::String(section);
}

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout() {
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    params.reserve(391);

    const auto decibels = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float value, int) -> juce::String {
            const float rounded = std::round(value * 10.0f) / 10.0f;
            if (rounded == 0.0f)
                return "0.0 dB";
            const juce::String sign = rounded > 0.0f ? "+" : "";
            return sign + juce::String(rounded, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text) { return text.getFloatValue(); });

    const auto gain = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([toText = decibels.getStringFromValueFunction()](float value, int length) {
            if (value <= 0.0f)
                return juce::String("-inf dB");
            return toText(juce::Decibels::gainToDecibels(value), length);
        })
        .withValueFromStringFunction([](const juce::String& text) {
            if (text.trim().startsWithIgnoreCase("-inf"))
                return 0.0f;
            return juce::Decibels::decibelsToGain(text.getFloatValue());
        });

    const auto hertz = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float value, int) {
            const int whole = juce::roundToInt(value);
            if (whole < 1000)
                return juce::String(whole) + " Hz";
            return juce::String(value / 1000.0f, 2) + " kHz";
        })
        .withValueFromStringFunction([](const juce::String& text) {
            if (text.containsIgnoreCase("k"))
                return text.getFloatValue() * 1000.0f;
            return text.getFloatValue();
        });

    const auto seconds = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float value, int) {
            const float milliseconds = value * 1000.0f;
            if (milliseconds < 9.95f)
                return juce::String(milliseconds, 1) + " ms";
            if (milliseconds < 999.5f)
                return juce::String(juce::roundToInt(milliseconds)) + " ms";
            return juce::String(value, 2) + " s";
        })
        .withValueFromStringFunction([](const juce::String& text) {
            // Bare numbers parse as milliseconds to match sub-second display units.
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("s") && !trimmed.endsWithIgnoreCase("ms"))
                return trimmed.getFloatValue();
            return trimmed.getFloatValue() / 1000.0f;
        });

    const auto pan = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float value, int) {
            const int amount = juce::roundToInt(std::abs(value) * 100.0f);
            if (amount == 0)
                return juce::String("C");
            const juce::String side = value < 0.0f ? " L" : " R";
            return juce::String(amount) + side;
        })
        .withValueFromStringFunction([](const juce::String& text) {
            const auto trimmed = text.trim();
            if (trimmed.equalsIgnoreCase("c") || trimmed.equalsIgnoreCase("center") || trimmed.equalsIgnoreCase("centre"))
                return 0.0f;
            const float amount = std::abs(trimmed.trimCharactersAtStart("lLrR+ \t").getFloatValue()) / 100.0f;
            if (trimmed.containsIgnoreCase("l"))
                return -amount;
            if (trimmed.containsIgnoreCase("r"))
                return amount;
            return trimmed.getFloatValue() / 100.0f;
        });

    const auto tune = juce::AudioParameterIntAttributes()
        .withStringFromValueFunction([](int semitones, int) {
            const juce::String sign = semitones > 0 ? "+" : "";
            return sign + juce::String(semitones) + " st";
        })
        .withValueFromStringFunction([](const juce::String& text) {
            return juce::roundToInt(text.getFloatValue());
        });

    const auto barsAttr = juce::AudioParameterIntAttributes().withStringFromValueFunction([](int bars, int) {
        const juce::String unit = bars == 1 ? " bar" : " bars";
        return juce::String(bars) + unit;
    });

    const auto rootNote = juce::AudioParameterIntAttributes()
        .withStringFromValueFunction([](int note, int) -> juce::String {
            if (note < 0)
                return "Auto";
            return engine::midiNoteName(note);
        })
        .withValueFromStringFunction([](const juce::String& text) {
            const auto trimmed = text.trim();
            if (trimmed.isEmpty() || trimmed.equalsIgnoreCase("auto"))
                return -1;
            static constexpr std::array<int, 7> kLetterPc { 9, 11, 0, 2, 4, 5, 7 }; // A..G
            const juce::juce_wchar first = juce::CharacterFunctions::toLowerCase(trimmed[0]);
            if (first >= 'a' && first <= 'g') {
                int pitchClass = kLetterPc[static_cast<size_t>(first - 'a')];
                int pos = 1;
                if (pos < trimmed.length() && trimmed[pos] == '#') {
                    ++pitchClass;
                    ++pos;
                }
                if (pos == 1 && pos < trimmed.length() && (trimmed[pos] == 'b' || trimmed[pos] == 'B')) {
                    --pitchClass;
                    ++pos;
                }
                const auto octaveText = trimmed.substring(pos).trim();
                const auto digits = octaveText.startsWithChar('-') ? octaveText.substring(1) : octaveText;
                if (digits.isNotEmpty() && digits.containsOnly("0123456789"))
                    return std::clamp((octaveText.getIntValue() + 1) * 12 + pitchClass, 0, 127);
            }
            return std::clamp(juce::roundToInt(trimmed.getFloatValue()), -1, 127);
        });

    const juce::StringArray pageChoices { "Page A", "Page B", "Page C", "Page D" };
    const juce::StringArray trackCountChoices { "4 Tracks", "8 Tracks", "12 Tracks", "16 Tracks" };
    const juce::StringArray themeChoices { "Cyberpunk Neon", "Citrus Classic", "Synthwave Outrun", "Acid Matrix" };
    const juce::StringArray timingChoices { "1/16", "1/32", "1/64" };
    const juce::StringArray keyChoices { "Off", "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID(kPage, 1), "Active Page", pageChoices, 0));
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID(kTrackCount, 1), "Track Count", trackCountChoices, 0));
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID(kTheme, 1), "Color Theme", themeChoices, 0));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(kMasterVol, 1), "Master Volume",
        juce::NormalisableRange<float>(0.0f, 1.5f, 0.01f), 1.0f, gain));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(kOutputDb, 1), "Output",
        juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f), 0.0f, decibels));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID(kSongMode, 1), "Song Mode", false));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(kSwing, 1), "Swing",
        juce::NormalisableRange<float>(0.0f, 0.5f, 0.001f), 0.0f, percentAttributes(100.0f, false)));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(kAccentAmount, 1), "Accent Amount",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f, percentAttributes(100.0f, false)));
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID(kAccentEvery, 1), "Accent Every", 2, 16, 4));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(kHumanize, 1), "Humanize",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentAttributes(1.0f, false)));

    for (int section = 0; section < engine::kNumSections; ++section) {
        const juce::String sectionTitle = "Song Section " + juce::String(section + 1) + " ";
        params.push_back(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID(sectionId(SectionParam::Page, section), 1), sectionTitle + "Page", pageChoices, section));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID(sectionId(SectionParam::Bars, section), 1), sectionTitle + "Bars", 1, 32, 1, barsAttr));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID(sectionId(SectionParam::Fill, section), 1), sectionTitle + "Fill", false));
    }

    for (int i = 0; i < engine::kMaxTracks; ++i) {
        const juce::String prefix = "Track " + juce::String(i + 1) + " ";
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID(trackId(TrackParam::MidiChannel, i), 1), prefix + "MIDI Channel", 1, 16, i + 1));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::Volume, i), 1), prefix + "Volume",
            juce::NormalisableRange<float>(0.0f, 1.5f, 0.01f), 1.0f, gain));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::Pan, i), 1), prefix + "Pan",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), 0.0f, pan));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID(trackId(TrackParam::Tune, i), 1), prefix + "Tune", -24, 24, 0, tune));
        params.push_back(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID(trackId(TrackParam::Timing, i), 1), prefix + "Timing", timingChoices, 0));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::Nudge, i), 1), prefix + "Nudge",
            juce::NormalisableRange<float>(-0.5f, 0.5f, 0.001f), 0.0f, percentAttributes(100.0f, true)));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::Groove, i), 1), prefix + "Groove",
            juce::NormalisableRange<float>(0.0f, 0.5f, 0.001f), 0.0f, percentAttributes(100.0f, false)));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID(trackId(TrackParam::Mute, i), 1), prefix + "Mute", false));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID(trackId(TrackParam::Solo, i), 1), prefix + "Solo", false));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::LowPass, i), 1), prefix + "Filter",
            juce::NormalisableRange<float>(20.0f, 20000.0f, 1.0f, 0.35f), 20000.0f, hertz));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::HighPass, i), 1), prefix + "High-Pass",
            juce::NormalisableRange<float>(20.0f, 2000.0f, 1.0f, 0.35f), 20.0f, hertz));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::Drive, i), 1), prefix + "Drive",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentAttributes(1.0f, false)));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::Attack, i), 1), prefix + "Attack",
            juce::NormalisableRange<float>(0.0f, 10.0f, 0.001f), 0.0f, seconds));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::Decay, i), 1), prefix + "Decay",
            juce::NormalisableRange<float>(0.0f, 10.0f, 0.001f), 0.0f, seconds));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::Sustain, i), 1), prefix + "Sustain",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f, percentAttributes(1.0f, false)));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(trackId(TrackParam::Release, i), 1), prefix + "Release",
            juce::NormalisableRange<float>(0.0f, 20.0f, 0.001f), 0.0f, seconds));
    }

    // Appended after the frozen v1 range (0..277) so host automation indices never shift.
    for (int i = 0; i < engine::kMaxTracks; ++i) {
        const juce::String prefix = "Track " + juce::String(i + 1) + " ";
        params.push_back(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID(trackId(TrackParam::TargetKey, i), 1), prefix + "Key", keyChoices, 0));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID(trackId(TrackParam::RootNote, i), 1), prefix + "Root Note", -1, 127, -1, rootNote));
    }

    const juce::StringArray modeChoices { "Auto/Sequence", "MIDI Input" };
    for (int i = 0; i < engine::kMaxTracks; ++i) {
        params.push_back(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID(trackId(TrackParam::Mode, i), 1), "Track " + juce::String(i + 1) + " Mode",
            modeChoices, 1));
    }

    const juce::StringArray midiRoutingChoices { "Octaves", "Channels" };
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID(kMidiRouting, 1), "MIDI Routing", midiRoutingChoices, 0));

    for (int i = 0; i < engine::kMaxTracks; ++i) {
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID(trackId(TrackParam::TempoMatch, i), 1),
            "Track " + juce::String(i + 1) + " Tempo Match", false));
    }

    const juce::StringArray tuneModeChoices { "Auto", "Pitch Lock", "Transpose" };
    for (int i = 0; i < engine::kMaxTracks; ++i) {
        params.push_back(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID(trackId(TrackParam::TuneMode, i), 1),
            "Track " + juce::String(i + 1) + " Tune Mode", tuneModeChoices, 0));
    }

    for (int i = 0; i < engine::kMaxTracks; ++i) {
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID(trackId(TrackParam::Loop, i), 1),
            "Track " + juce::String(i + 1) + " Loop", false));
    }

    const juce::StringArray tempoMultChoices { "1/2x", "1x", "2x" };
    for (int i = 0; i < engine::kMaxTracks; ++i) {
        params.push_back(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID(trackId(TrackParam::TempoMult, i), 1),
            "Track " + juce::String(i + 1) + " Tempo Speed", tempoMultChoices, 1));
    }

    return { params.begin(), params.end() };
}

} // namespace openfruit::params
