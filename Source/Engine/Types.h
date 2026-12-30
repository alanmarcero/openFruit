#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace openfruit::engine {

inline constexpr int kMaxTracks = 16;
inline constexpr int kStepsPerPage = 16;
inline constexpr int kNumPages = 4;
inline constexpr int kNumSections = 4;
inline constexpr int kVoicesPerTrack = 4;
inline constexpr int kMaxRatchets = 8;
inline constexpr int kMaxChokeGroup = 4;
inline constexpr int kMinTune = -24;
inline constexpr int kMaxTune = 24;
inline constexpr std::array<int, 4> kTrackCountChoices { 4, 8, 12, 16 };

// Pages are stored and serialised as 0..3 (A..D).
enum class Page : int { A = 0, B = 1, C = 2, D = 3 };

inline constexpr std::array<const char*, kNumPages> kPageNames { "A", "B", "C", "D" };

// Step rate of one track. A page always holds 16 steps, so a page lasts 1, 1/2 or 1/4 bar.
enum class StepRate : int { Sixteenth = 0, ThirtySecond = 1, SixtyFourth = 2 };

inline constexpr std::array<double, 3> kStepsPerQuarter { 4.0, 8.0, 16.0 };

// What plays a track: its step pattern (with the transport), or MIDI notes on its MIDI channel/octave.
enum class TrackMode : int { Sequence = 0, MidiInput = 1 };

// How incoming MIDI notes choose which track to play: one octave per track on any channel
// (default), or per-track MIDI channel 1..16 across the full keyboard.
enum class MidiRouting : int { Octaves = 0, Channels = 1 };

// Per-track Tempo Match multiplier choices: 0 = 1/2x (half-time), 1 = 1x (normal), 2 = 2x (double-time).
inline constexpr std::array<double, 3> kTempoMultipliers { 0.5, 1.0, 2.0 };

// Per-track pitch engine behavior: Auto chooses Pitch Lock for single-note tonal samples and
// Transpose for chords, multi-note loops, and percussion; Lock forces monophonic contour &
// harmonic focusing; Shift forces polyphonic time-preserving constant-interval transposition.
enum class TuneMode : int { Auto = 0, Lock = 1, Shift = 2 };

// DAW MIDI note convention (Middle C = C3 = MIDI 60, octave = midiNote / 12 - 2).
inline constexpr int kMidiC3 = 60;
inline constexpr int kNoMidiOctave = -99;

// Assigned MIDI octave per track in Octaves routing: Track 1 = Oct 3 (C3-B3), Track 2 = Oct 2,
// Track 3 = Oct 1, Track 4 = Oct 0, Track 5 = Oct 4, continuing up to Oct 8 then Oct -1 and -2.
// Tracks 12..16 exceed the 11 octaves in MIDI 0..127 and have no octave slot.
inline constexpr std::array<int, kMaxTracks> kTrackMidiOctaves {
    3, 2, 1, 0, 4, 5, 6, 7, 8, -1, -2,
    kNoMidiOctave, kNoMidiOctave, kNoMidiOctave, kNoMidiOctave, kNoMidiOctave
};

enum class Theme : int { CyberpunkNeon = 0, CitrusClassic = 1, SynthwaveOutrun = 2, AcidMatrix = 3 };

inline constexpr std::array<const char*, 4> kThemeNames { "Cyberpunk Neon", "Citrus Classic", "Synthwave Outrun",
                                                          "Acid Matrix" };

struct StepData {
    bool active = false;
    float velocity = 0.85f;
    int semitoneOffset = 0;
    float probability = 1.0f;
    int ratchets = 1;
    float timingOffset = 0.0f;
    float sampleStart = 0.0f;
    float sampleEnd = 1.0f;
    bool reverse = false;
    int chokeGroup = 0;

    // Float fields compare with a 1e-4 tolerance so serialised values round-trip as equal.
    bool operator==(const StepData& other) const noexcept {
        constexpr float tolerance = 1e-4f;
        return active == other.active && semitoneOffset == other.semitoneOffset && ratchets == other.ratchets
            && reverse == other.reverse && chokeGroup == other.chokeGroup
            && std::abs(velocity - other.velocity) < tolerance
            && std::abs(probability - other.probability) < tolerance
            && std::abs(timingOffset - other.timingOffset) < tolerance
            && std::abs(sampleStart - other.sampleStart) < tolerance
            && std::abs(sampleEnd - other.sampleEnd) < tolerance;
    }
};

// Clamps every field into its legal range: velocity 0..1 (NaN -> 0.85), tune -24..24,
// probability 0..1 (NaN -> 1), ratchets 1..8, timing -0.5..0.5, start 0..0.999,
// end start+0.001..1, choke 0..4.
[[nodiscard]] inline StepData sanitized(StepData step) noexcept {
    const float velocity = std::isfinite(step.velocity) ? step.velocity : 0.85f;
    const float probability = std::isfinite(step.probability) ? step.probability : 1.0f;
    const float timingOffset = std::isfinite(step.timingOffset) ? step.timingOffset : 0.0f;
    const float sampleStart = std::isfinite(step.sampleStart) ? step.sampleStart : 0.0f;
    const float sampleEnd = std::isfinite(step.sampleEnd) ? step.sampleEnd : 1.0f;
    step.velocity = std::clamp(velocity, 0.0f, 1.0f);
    step.semitoneOffset = std::clamp(step.semitoneOffset, kMinTune, kMaxTune);
    step.probability = std::clamp(probability, 0.0f, 1.0f);
    step.ratchets = std::clamp(step.ratchets, 1, kMaxRatchets);
    step.timingOffset = std::clamp(timingOffset, -0.5f, 0.5f);
    step.sampleStart = std::clamp(sampleStart, 0.0f, 0.999f);
    step.sampleEnd = std::clamp(sampleEnd, step.sampleStart + 0.001f, 1.0f);
    step.chokeGroup = std::clamp(step.chokeGroup, 0, kMaxChokeGroup);
    return step;
}

using PageSteps = std::array<StepData, kStepsPerPage>;
using TrackPages = std::array<PageSteps, kNumPages>;
using Pattern = std::array<TrackPages, kMaxTracks>;

struct SongSection {
    Page page = Page::A;
    int bars = 1;
    bool fill = false;
};

using SongSections = std::array<SongSection, kNumSections>;

struct SongPosition {
    int section = 0;
    int bar = 0;
    Page page = Page::A;
};

// Per-track sound and timing settings. The processor copies them from the parameters each block.
struct TrackSettings {
    int midiChannel = 1;
    float volume = 1.0f;
    float pan = 0.0f;
    int tune = 0;
    StepRate rate = StepRate::Sixteenth;
    float nudge = 0.0f;
    float groove = 0.0f;
    bool mute = false;
    bool solo = false;
    float lowPassHz = 20000.0f;
    float highPassHz = 20.0f;
    float drive = 0.0f;
    float attackSeconds = 0.0f;
    float decaySeconds = 0.0f;
    float sustain = 1.0f;
    float releaseSeconds = 0.0f;
    int targetKey = -1; // -1 = off, 0..11 = C..B
    int rootNote = -1;  // -1 = auto (detected note contour), 0..127 = manual MIDI root
    TrackMode mode = TrackMode::MidiInput;
    bool tempoMatch = false; // Time-stretch loop playback to match DAW BPM without changing pitch
    TuneMode tuneMode = TuneMode::Auto;
    bool loop = false;       // Repeat the sample seamlessly while held until note-off or transport stop
    int tempoMult = 1;       // 0 = 1/2x, 1 = 1x, 2 = 2x Tempo Match speed multiplier
};

struct GrooveSettings {
    float swing = 0.0f;
    float accentAmount = 0.0f;
    int accentEvery = 4;
    float humanize = 0.0f;
};

} // namespace openfruit::engine
