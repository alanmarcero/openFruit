#pragma once

#include <cstdint>

namespace openfruit::engine::dsp {

// Kaiser-windowed sinc resampler: 16-tap polyphase table for speed <= 1,
// 32-tap bandlimited polyphase bank for 1 < speed <= 2, stretched lobe table for speed > 2.
void sampleSinc(const float* leftBuf,
                const float* rightBuf,
                int64_t length,
                double pos,
                double cutoffScale,
                int64_t regionStart,
                int64_t regionEnd,
                int startFadeLen,
                int endFadeLen,
                float& outLeft,
                float& outRight) noexcept;

// Same as sampleSinc, but edge-clamps untrimmed loop boundaries within 18 samples of
// regionStart/regionEnd so looping never introduces zero-padding Gibbs ringing at seams.
void sampleSincEdgeClamped(const float* leftBuf,
                           const float* rightBuf,
                           int64_t length,
                           double pos,
                           double cutoffScale,
                           int64_t regionStart,
                           int64_t regionEnd,
                           int startFadeLen,
                           int endFadeLen,
                           float& outLeft,
                           float& outRight) noexcept;

void sampleSincBatch(const float* leftBuf,
                     const float* rightBuf,
                     int64_t length,
                     double startPos,
                     double stepPos,
                     int count,
                     double cutoffScale,
                     int64_t regionStart,
                     int64_t regionEnd,
                     int startFadeLen,
                     int endFadeLen,
                     float* outLeft,
                     float* outRight) noexcept;

} // namespace openfruit::engine::dsp
