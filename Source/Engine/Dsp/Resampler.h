#pragma once

#include <cstdint>

namespace openfruit::engine::dsp {

// Kaiser-windowed sinc resampler: 32-tap 512-phase polyphase table for speed <= 1,
// stretched 4096-point single-lobe table for speed > 1.
// Computes interpolation weights once for mono or stereo buffers.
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

} // namespace openfruit::engine::dsp
