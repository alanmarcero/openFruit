#pragma once

#include "AutoTuner.h"
#include "Envelope.h"
#include "Filters.h"
#include "Sample.h"
#include "Saturation.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace openfruit::engine::dsp {

struct VoiceSettings {
    float sampleStart = 0.0f;
    float sampleEnd = 1.0f;
    bool reverse = false;
    float attackSeconds = 0.0f;
    float decaySeconds = 0.0f;
    float sustainLevel = 1.0f;
    float releaseSeconds = 0.0f;
    float lowPassHz = 20000.0f;
    float highPassHz = 20.0f;
    float drive = 0.0f;
    float fineTuneCents = 0.0f;
    double subSampleOffset = 0.0;
    int chokeGroup = 0;
    int midiNote = -1;
    float accentGain = 1.0f;
    bool loop = false;
    AutoTuneConfig autoTune {};
};

// Polyphonic sample playback voice. Holds a non-owning raw pointer to SampleData so the audio
// thread never increments or decrements shared_ptr refcounts (avoiding audio-thread frees).
class Voice {
public:
    void start(const SampleData* sample,
               float velocity,
               int semitoneOffset,
               int trackBaseTune,
               double hostSampleRate,
               float volumeGain = 1.0f,
               float pan = 0.0f,
               const VoiceSettings& settings = {}) noexcept;

    void stop() noexcept;
    void noteOff() noexcept;
    void choke() noexcept;
    void setPitchBendMultiplier(double ratio) noexcept;
    void updateFilterSettings(float lowPassHz, float highPassHz) noexcept;
    // Applies track Level, Pan, Drive, Tune and Tempo Match stretch to a voice that is already sounding.
    // Level and pan glide over about 5 ms so a moving control does not click.
    void updateLiveSettings(float volume, float pan, float driveAmount, int trackTune,
                            double timeStretchRatio = 1.0, bool loop = false) noexcept;

    [[nodiscard]] bool isPlaying() const noexcept { return isPlaying_; }
    [[nodiscard]] bool hasActiveTail() const noexcept { return tailPos_ < tailLength_; }
    [[nodiscard]] int chokeGroup() const noexcept { return chokeGroup_; }
    [[nodiscard]] int midiNote() const noexcept { return midiNote_; }
    [[nodiscard]] int activeMipDecimation() const noexcept { return mipDecimation_; }
    [[nodiscard]] const SampleData* samplePtr() const noexcept { return sample_; }
    [[nodiscard]] float normalizedPosition() const noexcept {
        if (!isPlaying_ || sample_ == nullptr || sample_->numFrames() <= 0) {
            return -1.0f;
        }
        return std::clamp(static_cast<float>(readPosition_ / static_cast<double>(sample_->numFrames())), 0.0f, 1.0f);
    }

    // Renders up to numFrames into stereo leftOut/rightOut, adding to existing contents.
    void renderNextBlock(float* leftOut, float* rightOut, int numFrames) noexcept;

private:
    static constexpr int kMaxShadowTailFrames = 768;

    void stopPrimaryVoice() noexcept;
    void updateGainTargets() noexcept;
    void updateSpeed() noexcept;

    const SampleData* sample_ = nullptr;
    double readPosition_ = 0.0;
    double speedRatio_ = 1.0;
    double pitchBendRatio_ = 1.0;
    double hostSampleRate_ = 44100.0;

    AdsrEnvelope envelope_;
    SvfFilter filter_;
    Drive drive_;
    AutoTuner autoTuner_;

    std::array<float, kMaxShadowTailFrames> tailLeft_ {};
    std::array<float, kMaxShadowTailFrames> tailRight_ {};
    int tailPos_ = 0;
    int tailLength_ = 0;
    int chokeFadeFrames_ = 0;

    int64_t sampleStart_ = 0;
    int64_t sampleEnd_ = 0;
    int trimStartFadeSamples_ = 0;
    int trimEndFadeSamples_ = 0;
    int direction_ = 1;
    float gainLeft_ = 1.0f;
    float gainRight_ = 1.0f;
    float targetLeft_ = 1.0f;
    float targetRight_ = 1.0f;
    float gainSmooth_ = 1.0f;
    float velocityAmp_ = 1.0f; // velocity * accent
    float volume_ = 1.0f;
    float pan_ = 0.0f;
    int semitoneOffset_ = 0;
    int trackTune_ = 0;
    double fineSemitones_ = 0.0;
    double rateRatio_ = 1.0; // sample rate / host rate
    double timeStretchRatio_ = 1.0;
    AutoTuneConfig baseAutoTune_ {};
    int chokeGroup_ = 0;
    int midiNote_ = -1;
    int activeMipIndex_ = -1;
    int mipDecimation_ = 1;
    float seamDeclickL_ = 0.0f;
    float seamDeclickR_ = 0.0f;
    float lastRawL_ = 0.0f;
    float lastRawR_ = 0.0f;
    bool loop_ = false;
    bool isPlaying_ = false;
};

} // namespace openfruit::engine::dsp
