#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define OPENFRUIT_SAT_SSE2 1
#include <emmintrin.h>
#else
#define OPENFRUIT_SAT_SSE2 0
#endif

namespace openfruit::engine {

namespace detail {

struct LogCoshTable {
    static constexpr int kEntries = 512;
    static constexpr double kMaxU = 10.24;
    static constexpr double kStep = kMaxU / static_cast<double>(kEntries);
    static constexpr double kInvStep = 1.0 / kStep;
    static constexpr double kLn2 = 0.69314718055994530942;

    struct Knot {
        double f1 = 0.0;
        double f0 = 0.0;
        double c2 = 0.0;
        double c3 = 0.0;
    };

    std::array<Knot, kEntries + 1> knots {};

    LogCoshTable() noexcept {
        for (int i = 0; i <= kEntries; ++i) {
            const double u = static_cast<double>(i) * kStep;
            const double e = std::exp(-2.0 * u);
            const double t = (1.0 - e) / (1.0 + e);
            const double sech2 = 1.0 - t * t;
            knots[static_cast<size_t>(i)] = {
                u + std::log1p(e) - kLn2,
                t,
                0.5 * sech2,
                (-t * sech2) * (1.0 / 3.0)
            };
        }
    }
};

inline const LogCoshTable kLogCoshTable {};

[[nodiscard]] inline double fastLogCosh(double x) noexcept {
    const double u = std::abs(x);
    if (u >= LogCoshTable::kMaxU) {
        return u - LogCoshTable::kLn2;
    }
    const int idx = static_cast<int>(u * LogCoshTable::kInvStep);
    const double du = u - static_cast<double>(idx) * LogCoshTable::kStep;
    const auto& k = kLogCoshTable.knots[static_cast<size_t>(idx)];
    return k.f1 + du * (k.f0 + du * (k.c2 + du * k.c3));
}

[[nodiscard]] inline float fastTanh(double x) noexcept {
    const double u = std::abs(x);
    if (u >= LogCoshTable::kMaxU) {
        return x >= 0.0 ? 1.0f : -1.0f;
    }
    const int idx = static_cast<int>(u * LogCoshTable::kInvStep);
    const double du = u - static_cast<double>(idx) * LogCoshTable::kStep;
    const auto& k = kLogCoshTable.knots[static_cast<size_t>(idx)];
    const float mag = static_cast<float>(k.f0 + du * (2.0 * k.c2 + du * 3.0 * k.c3));
    return x >= 0.0 ? mag : -mag;
}

} // namespace detail

// IIR polyphase halfband (two 3-stage allpass chains). One instance upsamples or downsamples.
class Halfband2x {
public:
    std::array<float, 2> upsample(float input) noexcept {
#if OPENFRUIT_SAT_SSE2
        const __m128 out = step2(_mm_set1_ps(input));
        float pair[4];
        _mm_storeu_ps(pair, out);
        return { pair[0], pair[1] };
#else
        return { allpass(input, kEvenCoeffs, even_), allpass(input, kOddCoeffs, odd_) };
#endif
    }

    float downsample(float first, float second) noexcept {
#if OPENFRUIT_SAT_SSE2
        const __m128 out = step2(_mm_set_ps(0.0f, 0.0f, first, second));
        float pair[4];
        _mm_storeu_ps(pair, out);
        return 0.5f * (pair[0] + pair[1]);
#else
        return 0.5f * (allpass(second, kEvenCoeffs, even_) + allpass(first, kOddCoeffs, odd_));
#endif
    }

private:
    static constexpr std::array<float, 3> kEvenCoeffs { 0.0798664262f, 0.5453536511f, 0.8800086975f };
    static constexpr std::array<float, 3> kOddCoeffs { 0.2838293449f, 0.7330289328f, 0.9653220863f };

#if OPENFRUIT_SAT_SSE2
    static __m128 load2(const std::array<float, 2>& v) noexcept {
        double tmp;
        std::memcpy(&tmp, v.data(), sizeof(tmp));
        return _mm_castpd_ps(_mm_set_sd(tmp));
    }

    static void store2(std::array<float, 2>& dst, __m128 v) noexcept {
        const double tmp = _mm_cvtsd_f64(_mm_castps_pd(v));
        std::memcpy(dst.data(), &tmp, sizeof(tmp));
    }

    __m128 step2(__m128 in) noexcept {
        const __m128 c0 = _mm_set_ps(0.0f, 0.0f, kOddCoeffs[0], kEvenCoeffs[0]);
        const __m128 out0 = _mm_add_ps(_mm_mul_ps(c0, _mm_sub_ps(in, load2(y_[0]))), load2(x_[0]));
        store2(x_[0], in);
        store2(y_[0], out0);

        const __m128 c1 = _mm_set_ps(0.0f, 0.0f, kOddCoeffs[1], kEvenCoeffs[1]);
        const __m128 out1 = _mm_add_ps(_mm_mul_ps(c1, _mm_sub_ps(out0, load2(y_[1]))), load2(x_[1]));
        store2(x_[1], out0);
        store2(y_[1], out1);

        const __m128 c2 = _mm_set_ps(0.0f, 0.0f, kOddCoeffs[2], kEvenCoeffs[2]);
        const __m128 out2 = _mm_add_ps(_mm_mul_ps(c2, _mm_sub_ps(out1, load2(y_[2]))), load2(x_[2]));
        store2(x_[2], out1);
        store2(y_[2], out2);
        return out2;
    }

    std::array<std::array<float, 2>, 3> x_ {};
    std::array<std::array<float, 2>, 3> y_ {};
#else
    struct AllpassChain {
        std::array<float, 3> x {};
        std::array<float, 3> y {};
    };

    static float allpass(float input, const std::array<float, 3>& coeffs, AllpassChain& chain) noexcept {
        const float out0 = coeffs[0] * (input - chain.y[0]) + chain.x[0];
        chain.x[0] = input;
        chain.y[0] = out0;
        const float out1 = coeffs[1] * (out0 - chain.y[1]) + chain.x[1];
        chain.x[1] = out0;
        chain.y[1] = out1;
        const float out2 = coeffs[2] * (out1 - chain.y[2]) + chain.x[2];
        chain.x[2] = out1;
        chain.y[2] = out2;
        return out2;
    }

    AllpassChain even_;
    AllpassChain odd_;
#endif
};

// Track drive: 2x oversampled tanh with first-order antiderivative anti-aliasing (ADAA),
// normalised so a full-scale input still peaks at 1.
class Drive {
public:
    void reset(float drive) noexcept {
        updateCoefficients(drive);
        channels_ = {};
    }

    // Changes the amount while keeping the filter state, for a voice that is already sounding.
    void setAmount(float drive) noexcept {
        const float safeDrive = std::isfinite(drive) ? drive : 0.0f;
        const float clamped = std::clamp(safeDrive, 0.0f, 1.0f);
        if (clamped == drive_) {
            return;
        }
        updateCoefficients(clamped);
    }

    [[nodiscard]] bool isActive() const noexcept { return drive_ > 0.0001f; }

    void processMono(float& sample) noexcept {
        sample = processChannel(sample, channels_[0]);
    }

    void process(float& left, float& right) noexcept {
        left = processChannel(left, channels_[0]);
        right = processChannel(right, channels_[1]);
    }

private:
    struct ChannelState {
        Halfband2x up;
        Halfband2x down;
        double previous = 0.0;
        double previousAntiderivative = 0.0;
        bool primed = false;
    };

    void updateCoefficients(float drive) noexcept {
        const float safeDrive = std::isfinite(drive) ? drive : 0.0f;
        drive_ = std::clamp(safeDrive, 0.0f, 1.0f);
        gain_ = 1.0f + drive_ * 4.0f;
        norm_ = 1.0f;
        if (isActive()) {
            norm_ = 1.0f / std::tanh(gain_);
        }
    }

    float processChannel(float sample, ChannelState& state) const noexcept {
        constexpr double kFlatSlope = 1e-5;
        const auto upsampled = state.up.upsample(sample);

        const double x0 = static_cast<double>(upsampled[0] * gain_);
        const double f0 = detail::fastLogCosh(x0);
        if (!state.primed) {
            state.previous = x0;
            state.previousAntiderivative = f0;
            state.primed = true;
        }
        const double x1 = static_cast<double>(upsampled[1] * gain_);
        const double f1 = detail::fastLogCosh(x1);
        const double slope0 = x0 - state.previous;
        const double slope1 = x1 - x0;

#if OPENFRUIT_SAT_SSE2
        if (std::abs(slope0) >= kFlatSlope && std::abs(slope1) >= kFlatSlope) {
            const __m128d num = _mm_set_pd(f1 - f0, f0 - state.previousAntiderivative);
            const __m128d den = _mm_set_pd(slope1, slope0);
            const __m128 quotF = _mm_cvtpd_ps(_mm_div_pd(num, den));
            float pair[4];
            _mm_storeu_ps(pair, quotF);
            state.previous = x1;
            state.previousAntiderivative = f1;
            return state.down.downsample(pair[0] * norm_, pair[1] * norm_);
        }
#endif
        const float sat0 = (std::abs(slope0) < kFlatSlope)
            ? (detail::fastTanh(0.5 * (state.previous + x0)) * norm_)
            : (static_cast<float>((f0 - state.previousAntiderivative) / slope0) * norm_);
        const float sat1 = (std::abs(slope1) < kFlatSlope)
            ? (detail::fastTanh(0.5 * (x0 + x1)) * norm_)
            : (static_cast<float>((f1 - f0) / slope1) * norm_);

        state.previous = x1;
        state.previousAntiderivative = f1;
        return state.down.downsample(sat0, sat1);
    }

    float drive_ = 0.0f;
    float gain_ = 1.0f;
    float norm_ = 1.0f;
    std::array<ChannelState, 2> channels_ {};
};

} // namespace openfruit::engine
