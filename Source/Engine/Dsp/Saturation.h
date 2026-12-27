#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace openfruit::engine {

// IIR polyphase halfband (two 3-stage allpass chains). One instance upsamples or downsamples.
class Halfband2x {
public:
    std::array<float, 2> upsample(float input) noexcept {
        return { allpass(input, kEvenCoeffs, even_), allpass(input, kOddCoeffs, odd_) };
    }

    float downsample(float first, float second) noexcept {
        return 0.5f * (allpass(second, kEvenCoeffs, even_) + allpass(first, kOddCoeffs, odd_));
    }

private:
    static constexpr std::array<float, 3> kEvenCoeffs { 0.0798664262f, 0.5453536511f, 0.8800086975f };
    static constexpr std::array<float, 3> kOddCoeffs { 0.2838293449f, 0.7330289328f, 0.9653220863f };

    struct AllpassChain {
        std::array<float, 3> x {};
        std::array<float, 3> y {};
    };

    static float allpass(float input, const std::array<float, 3>& coeffs, AllpassChain& chain) noexcept {
        float signal = input;
        for (size_t stage = 0; stage < coeffs.size(); ++stage) {
            const float output = coeffs[stage] * (signal - chain.y[stage]) + chain.x[stage];
            chain.x[stage] = signal;
            chain.y[stage] = output;
            signal = output;
        }
        return signal;
    }

    AllpassChain even_;
    AllpassChain odd_;
};

// Track drive: 2x oversampled tanh with first-order antiderivative anti-aliasing (ADAA),
// normalised so a full-scale input still peaks at 1.
class Drive {
public:
    void reset(float drive) noexcept {
        const float safeDrive = std::isfinite(drive) ? drive : 0.0f;
        drive_ = std::clamp(safeDrive, 0.0f, 1.0f);
        gain_ = 1.0f + drive_ * 4.0f;
        norm_ = 1.0f;
        if (isActive()) {
            norm_ = 1.0f / std::tanh(gain_);
        }
        channels_ = {};
    }

    // Changes the amount while keeping the filter state, for a voice that is already sounding.
    void setAmount(float drive) noexcept {
        const auto state = channels_;
        reset(drive);
        channels_ = state;
    }

    [[nodiscard]] bool isActive() const noexcept { return drive_ > 0.0001f; }

    void process(float& left, float& right) noexcept {
        constexpr double kLn2 = 0.69314718055994530942;
        constexpr double kFlatSlope = 1e-5;
        std::array<float*, 2> samples { &left, &right };

        for (size_t ch = 0; ch < channels_.size(); ++ch) {
            auto& state = channels_[ch];
            const auto upsampled = state.up.upsample(*samples[ch]);
            std::array<float, 2> saturated {};

            for (size_t sampleIdx = 0; sampleIdx < upsampled.size(); ++sampleIdx) {
                const double x = static_cast<double>(upsampled[sampleIdx] * gain_);
                const double absX = std::abs(x);
                const double antiderivative = absX + std::log1p(std::exp(-2.0 * absX)) - kLn2;
                // Priming both sample and antiderivative avoids a step error on the first sample.
                if (!state.primed) {
                    state.previous = x;
                    state.previousAntiderivative = antiderivative;
                    state.primed = true;
                }
                const double slope = x - state.previous;
                const double start = state.previous;
                const double startAntiderivative = state.previousAntiderivative;
                state.previous = x;
                state.previousAntiderivative = antiderivative;
                if (std::abs(slope) < kFlatSlope) {
                    saturated[sampleIdx] = static_cast<float>(std::tanh(0.5 * (start + x))) * norm_;
                    continue;
                }
                saturated[sampleIdx] = static_cast<float>((antiderivative - startAntiderivative) / slope) * norm_;
            }

            *samples[ch] = state.down.downsample(saturated[0], saturated[1]);
        }
    }

private:
    struct ChannelState {
        Halfband2x up;
        Halfband2x down;
        double previous = 0.0;
        double previousAntiderivative = 0.0;
        bool primed = false;
    };

    float drive_ = 0.0f;
    float gain_ = 1.0f;
    float norm_ = 1.0f;
    std::array<ChannelState, 2> channels_ {};
};

} // namespace openfruit::engine
