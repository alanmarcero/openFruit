#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

// Existing parameter IDs, ranges and order (0..277) are frozen: hosts address automation and
// saved sessions by these IDs (all with version hint 1). New parameters are appended at the end.
namespace openfruit::params {

inline constexpr const char* kPage = "page";
inline constexpr const char* kTrackCount = "track_count";
inline constexpr const char* kTheme = "theme";
inline constexpr const char* kMasterVol = "master_vol";
inline constexpr const char* kOutputDb = "output_db";
inline constexpr const char* kSongMode = "song_mode";
inline constexpr const char* kSwing = "swing";
inline constexpr const char* kAccentAmount = "accent_amount";
inline constexpr const char* kAccentEvery = "accent_every";
inline constexpr const char* kHumanize = "humanize";
inline constexpr const char* kMidiRouting = "midi_routing";

enum class TrackParam {
    MidiChannel, // track_midi_ch_<i>   Int 1..16, default i+1
    Volume,      // track_vol_<i>       0..1.5 linear gain
    Pan,         // track_pan_<i>       -1..1
    Tune,        // track_tune_<i>      Int -24..24 st
    Timing,      // track_timing_<i>    Choice 1/16, 1/32, 1/64
    Nudge,       // track_nudge_<i>     -0.5..0.5 step
    Groove,      // track_groove_<i>    0..0.5 step
    Mute,        // track_mute_<i>
    Solo,        // track_solo_<i>
    LowPass,     // track_filter_<i>    20..20000 Hz, skew 0.35
    HighPass,    // track_hpf_<i>       20..2000 Hz, skew 0.35
    Drive,       // track_drive_<i>     0..100 %
    Attack,      // track_attack_<i>    0..10 s
    Decay,       // track_decay_<i>     0..10 s
    Sustain,     // track_sustain_<i>   0..100 %
    Release,     // track_release_<i>   0..20 s
    TargetKey,   // track_key_<i>          Choice Off, C..B
    RootNote,    // track_root_<i>         Int -1 (Auto)..127
    Mode,        // track_mode_<i>         Choice Auto/Sequence, MIDI Input
    TempoMatch,  // track_tempo_match_<i>  Bool Off/On (time-stretch loop to DAW BPM)
    TuneMode,    // track_tune_mode_<i>    Choice Auto, Pitch Lock, Transpose
    Loop,        // track_loop_<i>         Bool Off/On (repeat sample seamlessly while held)
    TempoMult    // track_tempo_mult_<i>   Choice 1/2x, 1x, 2x (Tempo Match speed multiplier)
};

enum class SectionParam {
    Page, // song_section_page_<s>  Choice Page A..Page D, default s
    Bars, // song_section_bars_<s>  Int 1..32
    Fill  // song_section_fill_<s>
};

[[nodiscard]] juce::String trackId(TrackParam param, int track);
[[nodiscard]] juce::String sectionId(SectionParam param, int section);

[[nodiscard]] juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

} // namespace openfruit::params
