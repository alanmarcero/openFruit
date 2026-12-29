#include "MasterBus.h"

#include <algorithm>
#include <cmath>

namespace openfruit::engine::dsp {

namespace {

// Limiter ceiling at -0.3 dBFS with a +-1.2 dB soft knee (-1.5 dBFS knee start).
constexpr float kLimiterCeilingDb = -0.3f;
constexpr float kLimiterCeilingLinear = 0.96605088f; // 10^(-0.3 / 20)
constexpr float kLimiterHalfKneeDb = 1.2f;
constexpr float kLimiterKneeStartDb = kLimiterCeilingDb - kLimiterHalfKneeDb;
constexpr float kLimiterKneeEndDb = kLimiterCeilingDb + kLimiterHalfKneeDb;
constexpr float kLimiterKneeStartLinear = 0.84139514f; // 10^(-1.5 / 20)

// Soft clipper is transparent below -1 dBFS (10^(-1 / 20)) and asymptotically approaches 0 dBFS.
constexpr float kClipThreshold = 0.89125094f;
constexpr float kClipHeadroom = 1.0f - kClipThreshold;

} // namespace

void MasterBus::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(8000.0, sampleRate);
    masterVolumeAlpha_ = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(sampleRate_ * 0.005)));
    limiterAttackCoeff_ = std::exp(-1.0f / std::max(1.0f, static_cast<float>(sampleRate_ * 0.0006)));
    limiterReleaseCoeff_ = std::exp(-1.0f / std::max(1.0f, static_cast<float>(sampleRate_ * 0.050)));
    outputGainCurrent_ = outputGainTarget_;
    outputGainStep_ = 0.0f;
    outputGainRampRemaining_ = 0;
}

void MasterBus::reset(float masterVolumeTarget) noexcept {
    const float safeVol = std::isfinite(masterVolumeTarget) ? masterVolumeTarget : 1.0f;
    masterVolumeCurrent_ = std::clamp(safeVol, 0.0f, 2.0f);
    limiterEnvGain_ = 1.0f;
}

void MasterBus::panic() noexcept {
    limiterEnvGain_ = 1.0f;
}

void MasterBus::setOutputDb(float decibels) noexcept {
    const float safeDb = std::clamp(std::isfinite(decibels) ? decibels : 0.0f, -24.0f, 12.0f);
    const float target = std::pow(10.0f, safeDb / 20.0f);
    if (target == outputGainTarget_) {
        return;
    }
    outputGainTarget_ = target;
    outputGainRampRemaining_ = std::max(1, static_cast<int>(sampleRate_ * 0.01));
    outputGainStep_ = (outputGainTarget_ - outputGainCurrent_) / static_cast<float>(outputGainRampRemaining_);
}

void MasterBus::process(float* left, float* right, int numSamples, float masterVolumeTarget) noexcept {
    const float safeTargetVol = std::clamp(std::isfinite(masterVolumeTarget) ? masterVolumeTarget : 1.0f, 0.0f, 2.0f);

    if (outputGainRampRemaining_ == 0
        && std::abs(safeTargetVol - masterVolumeCurrent_) <= 1.0e-6f
        && limiterEnvGain_ >= 0.999999f) {
        masterVolumeCurrent_ = safeTargetVol;
        limiterEnvGain_ = 1.0f;
        const float preGain = masterVolumeCurrent_ * outputGainCurrent_;
        float maxAbs = 0.0f;
        bool allFinite = true;
        for (int frame = 0; frame < numSamples; ++frame) {
            const float l = left[frame];
            const float r = right[frame];
            if (!std::isfinite(l) || !std::isfinite(r)) {
                allFinite = false;
                break;
            }
            maxAbs = std::max(maxAbs, std::max(std::abs(l), std::abs(r)));
        }
        if (allFinite && maxAbs * preGain <= kLimiterKneeStartLinear) {
            if (maxAbs == 0.0f || std::abs(preGain - 1.0f) <= 1.0e-7f) {
                return;
            }
            for (int frame = 0; frame < numSamples; ++frame) {
                left[frame] *= preGain;
                right[frame] *= preGain;
            }
            return;
        }
    }

    for (int frame = 0; frame < numSamples; ++frame) {
        masterVolumeCurrent_ += masterVolumeAlpha_ * (safeTargetVol - masterVolumeCurrent_);
        if (outputGainRampRemaining_ > 0) {
            outputGainCurrent_ += outputGainStep_;
            if (--outputGainRampRemaining_ == 0) {
                outputGainCurrent_ = outputGainTarget_;
                outputGainStep_ = 0.0f;
            }
        }

        const float preGain = masterVolumeCurrent_ * outputGainCurrent_;
        float busL = std::isfinite(left[frame]) ? (left[frame] * preGain) : 0.0f;
        float busR = std::isfinite(right[frame]) ? (right[frame] * preGain) : 0.0f;

        const float instantPeak = std::max(std::abs(busL), std::abs(busR));
        float instantGain = 1.0f;
        if (instantPeak > kLimiterKneeStartLinear) {
            const float peakDb = 20.0f * std::log10(std::max(instantPeak, 1.0e-6f));
            if (peakDb >= kLimiterKneeEndDb) {
                instantGain = kLimiterCeilingLinear / instantPeak;
            }
            if (peakDb > kLimiterKneeStartDb && peakDb < kLimiterKneeEndDb) {
                const float delta = peakDb - kLimiterKneeStartDb;
                const float gainDb = -(delta * delta) / (4.0f * kLimiterHalfKneeDb);
                instantGain = std::exp2(gainDb * 0.16609640f);
            }
        }
        const float coeff = (instantGain < limiterEnvGain_) ? limiterAttackCoeff_ : limiterReleaseCoeff_;
        limiterEnvGain_ = instantGain + coeff * (limiterEnvGain_ - instantGain);
        const float limiterGain = std::min(limiterEnvGain_, instantGain);

        busL *= limiterGain;
        busR *= limiterGain;

        for (float* channel : { &busL, &busR }) {
            const float absVal = std::abs(*channel);
            if (absVal > kClipThreshold) {
                const float excess = (absVal - kClipThreshold) / kClipHeadroom;
                const float shaped = kClipThreshold + kClipHeadroom * std::tanh(excess);
                *channel = std::clamp(std::copysign(shaped, *channel), -1.0f, 1.0f);
            }
        }

        left[frame] = busL;
        right[frame] = busR;
    }
}

} // namespace openfruit::engine::dsp
