#pragma once

#include "Types.h"
#include "Voice.h"

#include <array>

namespace openfruit::engine::dsp {

// Owns the 4-voice polyphonic pool for a single track.
class Track {
public:
    void triggerVoice(const SampleData* sample,
                      float velocity,
                      int semitoneOffset,
                      double sampleRate,
                      const TrackSettings& settings,
                      VoiceSettings voiceSettings,
                      double pitchBendRatio) noexcept;

    void render(float* leftOut, float* rightOut, int numFrames, const TrackSettings& settings,
                double hostBpm = 120.0) noexcept;

    void stopAll() noexcept;
    void chokeAll() noexcept; // short fade-out of every playing voice
    void chokeGroup(int group) noexcept;
    void noteOff(int midiNote = -1) noexcept; // -1 releases all playing voices
    void setPitchBendMultiplier(double ratio) noexcept;

    [[nodiscard]] bool hasActiveVoices() const noexcept;
    [[nodiscard]] float activePlayhead() const noexcept;
    [[nodiscard]] const std::array<Voice, kVoicesPerTrack>& voices() const noexcept { return voices_; }

private:
    std::array<Voice, kVoicesPerTrack> voices_;
    int nextVoiceIndex_ = 0;
};

} // namespace openfruit::engine::dsp
