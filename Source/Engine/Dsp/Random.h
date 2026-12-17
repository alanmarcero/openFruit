#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace openfruit::engine::dsp {

[[nodiscard]] inline uint32_t mixHash(uint32_t value) noexcept {
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    value ^= value >> 16;
    return value;
}

// Maps a deterministic seed to an approximately Gaussian offset in [-1, 1] using Box-Muller.
[[nodiscard]] inline double clampedUnitGaussian(uint32_t seed) noexcept {
    constexpr double kTwoPi = 6.28318530717958647692;
    const uint32_t firstHash = mixHash(seed);
    const uint32_t secondHash = mixHash(seed ^ 0x9e3779b9u);
    const double uniformA = std::max(1.0e-7, (static_cast<double>(firstHash >> 8) + 0.5) / 16777216.0);
    const double uniformB = static_cast<double>(secondHash >> 8) / 16777216.0;
    const double standardNormal = std::sqrt(-2.0 * std::log(uniformA)) * std::cos(kTwoPi * uniformB);
    return std::clamp(standardNormal / 3.0, -1.0, 1.0);
}

} // namespace openfruit::engine::dsp
