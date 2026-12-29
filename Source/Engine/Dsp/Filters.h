#pragma once

#include <algorithm>
#include <cmath>

namespace openfruit::engine::dsp {

// 12 dB/oct ZDF/TPT Butterworth SVF pair (HPF -> LPF) smoothed in log(g) per 16-sample sub-block.
class SvfFilter {
public:
    static constexpr int kSubBlockSize = 16;

    struct SubBlockCoeffs {
        bool runHpf = false;
        bool runLpf = false;
        float hpfA1 = 0.0f;
        float hpfA2 = 0.0f;
        float hpfA3 = 0.0f;
        float lpfA1 = 0.0f;
        float lpfA2 = 0.0f;
        float lpfA3 = 0.0f;
    };

    void reset(double hostSampleRate, float lowPassHz, float highPassHz) noexcept {
        lpfLeft_ = {};
        lpfRight_ = {};
        hpfLeft_ = {};
        hpfRight_ = {};
        lastLpfHz_ = -1.0f;
        lastHpfHz_ = -1.0f;
        smoothCoeff_ = 1.0f - std::exp(-static_cast<float>(kSubBlockSize) / static_cast<float>(0.002 * hostSampleRate));
        updateSettings(hostSampleRate, lowPassHz, highPassHz);
        lpfLogGCurrent_ = lpfLogGTarget_;
        hpfLogGCurrent_ = hpfLogGTarget_;
    }

    void updateSettings(double hostSampleRate, float lowPassHz, float highPassHz) noexcept {
        const float safeLpf = std::isfinite(lowPassHz) ? lowPassHz : 20000.0f;
        const float safeHpf = std::isfinite(highPassHz) ? highPassHz : 20.0f;
        if (safeLpf == lastLpfHz_ && safeHpf == lastHpfHz_) {
            return;
        }
        lastLpfHz_ = safeLpf;
        lastHpfHz_ = safeHpf;

        constexpr float kPi = 3.14159265358979323846f;
        const float sr = static_cast<float>(hostSampleRate);
        const float maxCutoff = sr * 0.485f;

        lpfTargetActive_ = (safeLpf < 19990.0f);
        const float clampedLpf = std::clamp(safeLpf, 20.0f, maxCutoff);
        const float lpfNorm = lpfTargetActive_ ? (clampedLpf / sr) : 0.485f;
        const float lpfG = std::tan(kPi * lpfNorm);
        lpfLogGTarget_ = std::log(std::max(1e-5f, lpfG));

        hpfTargetActive_ = (safeHpf > 20.5f);
        const float clampedHpf = std::clamp(safeHpf, 20.0f, maxCutoff);
        const float hpfG = std::tan(kPi * (clampedHpf / sr));
        hpfLogGTarget_ = std::log(std::max(1e-5f, hpfG));
    }

    SubBlockCoeffs advanceSubBlock() noexcept {
        const float lpfDiff = lpfLogGTarget_ - lpfLogGCurrent_;
        lpfLogGCurrent_ = (std::abs(lpfDiff) > 1e-5f) ? (lpfLogGCurrent_ + smoothCoeff_ * lpfDiff) : lpfLogGTarget_;
        const float hpfDiff = hpfLogGTarget_ - hpfLogGCurrent_;
        hpfLogGCurrent_ = (std::abs(hpfDiff) > 1e-5f) ? (hpfLogGCurrent_ + smoothCoeff_ * hpfDiff) : hpfLogGTarget_;

        SubBlockCoeffs coeffs;
        coeffs.runLpf = lpfTargetActive_ || (std::abs(lpfLogGTarget_ - lpfLogGCurrent_) > 1e-4f);
        coeffs.runHpf = hpfTargetActive_ || (std::abs(hpfLogGTarget_ - hpfLogGCurrent_) > 1e-4f);

        if (coeffs.runLpf) {
            const float lpfG = std::exp(lpfLogGCurrent_);
            coeffs.lpfA1 = 1.0f / (1.0f + lpfG * (lpfG + kButterworthK));
            coeffs.lpfA2 = lpfG * coeffs.lpfA1;
            coeffs.lpfA3 = lpfG * coeffs.lpfA2;
        }

        if (coeffs.runHpf) {
            const float hpfG = std::exp(hpfLogGCurrent_);
            coeffs.hpfA1 = 1.0f / (1.0f + hpfG * (hpfG + kButterworthK));
            coeffs.hpfA2 = hpfG * coeffs.hpfA1;
            coeffs.hpfA3 = hpfG * coeffs.hpfA2;
        }
        return coeffs;
    }

    [[nodiscard]] bool isBypassed() const noexcept {
        return !lpfTargetActive_ && !hpfTargetActive_
            && std::abs(lpfLogGTarget_ - lpfLogGCurrent_) <= 1e-4f
            && std::abs(hpfLogGTarget_ - hpfLogGCurrent_) <= 1e-4f;
    }

    void primeBypassedLpf(float left, float right) noexcept {
        lpfLeft_.ic1 = 0.0f;
        lpfLeft_.ic2 = left;
        lpfRight_.ic1 = 0.0f;
        lpfRight_.ic2 = right;
    }

    void processSampleMono(const SubBlockCoeffs& coeffs, float& sample) noexcept {
        if (coeffs.runHpf) {
            const float hpfLp = tickChannel(hpfLeft_, sample, coeffs.hpfA1, coeffs.hpfA2, coeffs.hpfA3);
            sample = sample - kButterworthK * hpfLeft_.lastV1 - hpfLp;
        }
        if (coeffs.runLpf) {
            sample = tickChannel(lpfLeft_, sample, coeffs.lpfA1, coeffs.lpfA2, coeffs.lpfA3);
            return;
        }
        lpfLeft_.ic1 = 0.0f;
        lpfLeft_.ic2 = sample;
    }

    void processSample(const SubBlockCoeffs& coeffs, float& left, float& right) noexcept {
        if (coeffs.runHpf) {
            const float hpfLpLeft = tickChannel(hpfLeft_, left, coeffs.hpfA1, coeffs.hpfA2, coeffs.hpfA3);
            const float hpfLpRight = tickChannel(hpfRight_, right, coeffs.hpfA1, coeffs.hpfA2, coeffs.hpfA3);
            left = left - kButterworthK * hpfLeft_.lastV1 - hpfLpLeft;
            right = right - kButterworthK * hpfRight_.lastV1 - hpfLpRight;
        }
        if (coeffs.runLpf) {
            left = tickChannel(lpfLeft_, left, coeffs.lpfA1, coeffs.lpfA2, coeffs.lpfA3);
            right = tickChannel(lpfRight_, right, coeffs.lpfA1, coeffs.lpfA2, coeffs.lpfA3);
            return;
        }
        // Keep bypassed LPF integrator state matched to the signal so engaging the filter never clicks.
        lpfLeft_.ic1 = 0.0f;
        lpfLeft_.ic2 = left;
        lpfRight_.ic1 = 0.0f;
        lpfRight_.ic2 = right;
    }

private:
    static constexpr float kButterworthK = 1.41421356f;

    struct ChannelState {
        float ic1 = 0.0f;
        float ic2 = 0.0f;
        float lastV1 = 0.0f;
    };

    static float tickChannel(ChannelState& state, float input, float a1, float a2, float a3) noexcept {
        const float v3 = input - state.ic2;
        const float v1 = a1 * state.ic1 + a2 * v3;
        const float v2 = state.ic2 + a2 * state.ic1 + a3 * v3;
        state.ic1 = 2.0f * v1 - state.ic1;
        state.ic2 = 2.0f * v2 - state.ic2;
        state.lastV1 = v1;
        return v2;
    }

    ChannelState lpfLeft_;
    ChannelState lpfRight_;
    ChannelState hpfLeft_;
    ChannelState hpfRight_;
    float lpfLogGCurrent_ = 0.0f;
    float lpfLogGTarget_ = 0.0f;
    float hpfLogGCurrent_ = 0.0f;
    float hpfLogGTarget_ = 0.0f;
    float smoothCoeff_ = 0.25f;
    float lastLpfHz_ = -1.0f;
    float lastHpfHz_ = -1.0f;
    bool lpfTargetActive_ = false;
    bool hpfTargetActive_ = false;
};

} // namespace openfruit::engine::dsp
