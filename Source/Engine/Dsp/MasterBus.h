#pragma once

namespace openfruit::engine::dsp {

// Master output chain: 5 ms smoothed master volume -> 10 ms ramped output dB gain ->
// continuous-envelope -0.3 dBFS soft-knee limiter -> -1 dBFS-transparent safety soft clipper.
// Zero latency; output never exceeds 0 dBFS.
class MasterBus {
public:
    void prepare(double sampleRate) noexcept;
    void reset(float masterVolumeTarget) noexcept;
    void panic() noexcept;
    void setOutputDb(float decibels) noexcept;

    void process(float* left, float* right, int numSamples, float masterVolumeTarget) noexcept;

private:
    double sampleRate_ = 44100.0;
    float masterVolumeCurrent_ = 1.0f;
    float masterVolumeAlpha_ = 0.005f;
    float outputGainCurrent_ = 1.0f;
    float outputGainTarget_ = 1.0f;
    float outputGainStep_ = 0.0f;
    int outputGainRampRemaining_ = 0;
    float limiterEnvGain_ = 1.0f;
    float limiterAttackCoeff_ = 0.96f;
    float limiterReleaseCoeff_ = 0.9995f;
};

} // namespace openfruit::engine::dsp
