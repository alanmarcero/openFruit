#pragma once

#include "Sample.h"
#include "Types.h"

#include <array>
#include <atomic>
#include <memory>

namespace openfruit::engine {

// Which page plays at a song position: bars are 4 quarter notes, the song starts at ppq 0
// and loops. A section with Fill plays page D in its last bar.
[[nodiscard]] SongPosition songPositionAt(const SongSections& sections, double ppq) noexcept;

struct Transport {
    double bpm = 120.0;
    double ppq = 0.0; // NaN when the host gives no position
    bool hostPlaying = false;
};

// Live playback status for the inspector waveform indicator (lock-free atomic snapshot).
struct TrackLiveStatus {
    int midiNote = -1;     // Last triggered MIDI note (0..127), or -1 when idle / sequenced
    int tuneAction = 0;    // 0 = Unaltered, 1 = Pitch Lock, 2 = Transpose Shift
    bool tempoSynced = false;
};

// Optional per-track output. When a track has a buffer here its voices render into it
// instead of the main mix (pre master, pre limiter).
struct TrackOutputs {
    std::array<float*, kMaxTracks> left {};
    std::array<float*, kMaxTracks> right {};
};

// Threading contract:
//   [audio]   call from the audio thread (the processor calls these inside processBlock),
//             or from any thread while the audio thread is not running (tests, setup).
//   [message] call from the message thread only.
//   [any]     lock-free, any thread.
// The audio thread never locks, allocates or frees memory.
class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    void prepare(double sampleRate, int maxBlockSize); // [message], before audio starts
    void reset();                                      // [audio] stops voices, zeroes the internal clock
    void panic() noexcept;                             // [audio] hard-stops voices, clears sustain and bends
    void allNotesOff() noexcept;                       // [audio] releases every voice

    // [audio] Renders numSamples into left/right (added to whatever is there, the caller clears).
    void process(float* left, float* right, int numSamples, const Transport& transport,
                 const TrackOutputs& trackOutputs = {}) noexcept;

    // MIDI [audio]. noteOn plays only the tracks in TrackMode::MidiInput on that channel.
    void noteOn(int channel1to16, int midiNote, float velocity) noexcept;
    void noteOff(int channel1to16, int midiNote) noexcept;
    void setSustain(int channel1to16, bool down) noexcept;
    void setPitchBend(int channel1to16, float semitones) noexcept;
    void setMasterTuningRatio(double ratio) noexcept;

    // [message] Queues a one-shot hit with the track's settings (audition, row click). 64-entry
    // single-producer queue drained by the audio thread.
    void triggerTrack(int track, float velocity = 0.85f, int semitoneOffset = 0) noexcept;
    // [message] Queues a short fade-out of every voice on the track (ends an audition). Shares the queue.
    void stopTrack(int track) noexcept;

    // Transport [any]
    // When the transport stops (host stop or setPlaying(false)), every sounding voice fades out.
    void setPlaying(bool playing) noexcept; // also arms host sync when true
    void togglePlaying() noexcept;          // the Play button: toggles playing, or only the arm when following the host
    [[nodiscard]] bool isPlaying() const noexcept;
    void setHostSyncArmed(bool armed) noexcept;
    [[nodiscard]] bool isHostSyncArmed() const noexcept;
    // On (plugin hosts): the pattern plays only while armed and the host transport is playing.
    // Off (standalone, default): setPlaying(true) also runs the internal clock.
    void setFollowHostTransport(bool follow) noexcept;
    [[nodiscard]] float displayBarPhase() const noexcept; // 0..1 per 4 quarter notes
    [[nodiscard]] double displayPpq() const noexcept;
    [[nodiscard]] double displayBpm() const noexcept;

    // Global settings [any]: stored lock-free and applied by the audio thread at the start of
    // the next process() call (the processor also syncs them while restoring state).
    void setTrackCount(int count) noexcept; // 4, 8, 12 or 16 (other values snap to the nearest)
    [[nodiscard]] int trackCount() const noexcept; // [any]
    void setMidiRouting(MidiRouting routing) noexcept;
    [[nodiscard]] MidiRouting midiRouting() const noexcept; // [any]
    void setActivePage(Page page) noexcept;
    [[nodiscard]] Page activePage() const noexcept; // [any]
    void setGroove(const GrooveSettings& groove) noexcept;
    [[nodiscard]] GrooveSettings groove() const noexcept;
    void setSongMode(bool enabled) noexcept;
    [[nodiscard]] bool songMode() const noexcept;
    void setSongSection(int index, SongSection section) noexcept;
    [[nodiscard]] SongSection songSection(int index) const noexcept;
    [[nodiscard]] SongSections songSections() const noexcept;
    void setMasterVolume(float linearGain) noexcept; // 0..2, smoothed over 5 ms
    void setOutputDb(float decibels) noexcept;       // -24..+12, ramped over 10 ms
    void setTrackSettings(int track, const TrackSettings& settings) noexcept;
    [[nodiscard]] TrackSettings trackSettings(int track) const noexcept;

    // Samples [message]
    void setSample(int track, SamplePtr sample);
    [[nodiscard]] SamplePtr sample(int track) const;
    void setAuditionSample(int track, SamplePtr sample); // overrides the track's sample while browsing
    [[nodiscard]] SamplePtr auditionSample(int track) const;
    void clearAuditionSample(int track);
    void commitAuditionSample(int track); // audition becomes the track sample

    // Pattern [message]. Edits inside a batch publish once at endPatternBatch().
    [[nodiscard]] StepData step(int track, Page page, int index) const;
    void setStep(int track, Page page, int index, const StepData& step); // stores sanitized(step)
    [[nodiscard]] Pattern pattern() const;
    void setPattern(const Pattern& pattern);
    void clearPattern();
    void beginPatternBatch() noexcept;
    void endPatternBatch();

    // [message] Frees samples and pattern snapshots the audio thread has stopped using.
    // The processor calls this from a timer.
    void collectGarbage();

    // Display [any]
    [[nodiscard]] int currentStep(int track) const noexcept;     // 0..15, playhead column of that track
    [[nodiscard]] float trackLevel(int track) const noexcept;    // decaying peak, 0..~1
    [[nodiscard]] float trackPlayhead(int track) const noexcept; // active sample playhead 0..1, or -1 when idle
    [[nodiscard]] TrackLiveStatus trackLiveStatus(int track) const noexcept;
    [[nodiscard]] SongPosition playingSongPosition() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openfruit::engine
