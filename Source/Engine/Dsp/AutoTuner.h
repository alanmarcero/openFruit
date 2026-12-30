#pragma once

#include "Sample.h"

#include <array>
#include <cstdint>
#include <vector>

namespace openfruit::engine::dsp {

struct AutoTuneConfig {
    bool enabled = false;
    bool hasClearTone = false;
    bool useContour = false;
    bool harmonicFocus = false;          // Focus off-key spectral energy onto targetHz harmonics
    bool transientLock = false;          // Use WSOLA + internal onset transient locking for loops/chords
    bool looping = false;                // Wrap seamlessly across [sampleStart, sampleEnd) with clickless de-click
    float harmonicFocusStrength = 0.0f;  // 0..1 adaptive wet ceiling scaled by measured off-harmonic energy
    double targetHz = 0.0;               // Base target frequency before live track tune and pitch bend
    double baseSourceHz = 0.0;           // Natural fundamental of sample (0 when atonal/polyphonic)
    double manualRatio = 1.0;            // Constant pitch ratio for Transpose / atonal shift
    double timeStretchRatio = 1.0;       // Playback timeline speed (hostBpm / sampleBpm when Tempo Match is on)
};

// Zero-latency time-preserving pitch-lock and loop time-stretcher for in-memory samples.
// Supports both monophonic pitch-synchronous overlap-add with adaptive harmonic focusing (Lock)
// and transient-locked polyphonic WSOLA transposition / Tempo Match (Shift).
class AutoTuner {
public:
    AutoTuner();

    void reset(const SampleData* sample,
               int64_t sampleStart,
               int64_t sampleEnd,
               int direction,
               double rateRatio,
               double hostSampleRate,
               double subSampleOffset,
               const AutoTuneConfig& config,
               double initialLiveScale,
               int trimStartFadeSamples,
               int trimEndFadeSamples,
               double startPosOverride = -1.0) noexcept;

    [[nodiscard]] bool isActive() const noexcept { return config_.enabled; }
    void setLooping(bool looping) noexcept { config_.looping = looping; }
    [[nodiscard]] double timePosition() const noexcept { return timePos_; }
    [[nodiscard]] int activeMipDecimation() const noexcept { return mipDecimation_; }

    // Renders up to count stereo frames into outLeft/outRight at timeStretchRatio timeline speed
    // while holding pitch at targetHz * liveScale (or manualRatio * liveScale).
    int renderSubBlock(float* outLeft,
                       float* outRight,
                       int count,
                       double liveScale,
                       double timeStretchRatio = 1.0) noexcept;

private:
    static constexpr int kCombBufferSize = 4096;
    static constexpr int kCombMask = kCombBufferSize - 1;

    struct Grain {
        double readPos = 0.0;
        double halfWindow = 512.0;
    };

    [[nodiscard]] double lookupSourceHz(double pos) const noexcept;
    [[nodiscard]] double computePitchRatio(double sourceHz, double liveScale) const noexcept;
    [[nodiscard]] double chooseHalfWindow(double sourceHz, bool useWsola) const noexcept;
    [[nodiscard]] bool nearInternalTransient(double pos, double toleranceSamples) const noexcept;
    void selectMipForSpeed(double effectiveSpeed) noexcept;
    void respawnGrain(int grainIdx, double periodSrc, double desiredHalfWindow,
                      double signedDir, bool useWsola) noexcept;
    void processHarmonicFocus(float& sampL, float& sampR, bool stereo,
                              double delaySamples, float wet, float feedback) noexcept;

    const SampleData* sample_ = nullptr;
    AutoTuneConfig config_ {};
    int64_t sampleStart_ = 0;
    int64_t sampleEnd_ = 0;
    int direction_ = 1;
    double rateRatio_ = 1.0;
    double sampleRate_ = 44100.0;
    double hostSampleRate_ = 44100.0;
    int trimStartFadeSamples_ = 0;
    int trimEndFadeSamples_ = 0;

    double timePos_ = 0.0;
    double grainPhase_ = 0.5; // Grain 0 phase; Grain 1 is strictly (grainPhase_ + 0.5) mod 1.
    float grainCorr_ = 1.0f;  // Measured Pearson correlation [0..1] for CC-OLA constant-power blend
    std::array<Grain, 2> grains_ {};
    bool grainsActive_ = false;
    int activeMipIndex_ = -1;
    int mipDecimation_ = 1;

    int transientEndSamples_ = 0;
    int transientBlendSamples_ = 64;
    int combRampSamples_ = 96;
    int samplesElapsed_ = 0;

    std::vector<float> combLeft_;
    std::vector<float> combRight_;
    int combWritePos_ = 0;
    double combDelay_ = 128.0;
    double delaySmooth_ = 0.05;
    float dcLeft_ = 0.0f;
    float dcRight_ = 0.0f;
    float seamDeclickL_ = 0.0f;
    float seamDeclickR_ = 0.0f;
    float lastOutL_ = 0.0f;
    float lastOutR_ = 0.0f;
    float inputEnv_ = 0.0f;
    float envAttack_ = 0.08f;
    float envRelease_ = 0.002f;
    bool dcPrimed_ = false;
    bool combDirty_ = false;
};

} // namespace openfruit::engine::dsp
