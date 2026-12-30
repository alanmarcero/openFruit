#include "Resampler.h"
#include "Sample.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define OPENFRUIT_HAS_SSE2 1
#include <emmintrin.h>
#else
#define OPENFRUIT_HAS_SSE2 0
#endif

namespace openfruit::engine {

namespace {

constexpr double kPiDouble = 3.14159265358979323846;
constexpr int kFastHalfTaps = 8;
constexpr int kFastTaps = kFastHalfTaps * 2;
constexpr int kFastPhases = 2048;
constexpr double kFastKaiserBeta = 6.5;

constexpr int kBandHalfTaps = 16;
constexpr int kBandTaps = kBandHalfTaps * 2;
constexpr int kBandPhases = 1024;
constexpr int kCutoffBands = 8;
constexpr double kBandKaiserBeta = 6.8;

constexpr int kSincLobePoints = 4096;
constexpr double kLobeKaiserBeta = 7.857;

[[nodiscard]] inline float raisedCosFade01(float phase) noexcept {
    const float u = phase - 0.5f;
    const float u2 = u * u;
    const float sinPiU = u * (3.14159265f + u2 * (-5.16771278f + u2 * (2.55016404f - u2 * 0.59926453f)));
    return 0.5f + 0.5f * sinPiU;
}

double besselI0(double x) noexcept {
    double sum = 1.0;
    double term = 1.0;
    const double halfSquared = 0.25 * x * x;
    for (int k = 1; k <= 24; ++k) {
        const double invK = 1.0 / static_cast<double>(k);
        term *= halfSquared * invK * invK;
        sum += term;
        if (term < sum * 1e-15) {
            break;
        }
    }
    return sum;
}

struct alignas(16) FastPolyRow {
    std::array<float, kFastTaps> taps {};
};

struct alignas(16) BandPolyRow {
    std::array<float, kBandTaps> taps {};
};

struct SincTables {
    std::array<FastPolyRow, kFastPhases + 1> fastPoly {};
    std::array<std::array<BandPolyRow, kBandPhases + 1>, kCutoffBands> bandPoly {};
    std::array<float, kSincLobePoints + 2> lobe {};
    std::array<float, 8> halfbandOddTaps {};

    SincTables() noexcept {
        const auto buildRow = [](double frac, int numTaps, int halfTaps, double cutoff, double beta, float* dst) noexcept {
            const double invI0 = 1.0 / besselI0(beta);
            double weightSum = 0.0;
            std::array<double, kBandTaps> raw {};
            for (int tap = 0; tap < numTaps; ++tap) {
                const double offset = static_cast<double>(tap - halfTaps + 1) - frac;
                double weight = 0.0;
                if (std::abs(offset) < static_cast<double>(halfTaps)) {
                    const double norm = offset / static_cast<double>(halfTaps);
                    const double window = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - norm * norm))) * invI0;
                    const double u = offset * cutoff;
                    const double sincVal = (std::abs(u) >= 1e-9)
                        ? (std::sin(kPiDouble * u) / (kPiDouble * u))
                        : 1.0;
                    weight = sincVal * window;
                }
                raw[static_cast<size_t>(tap)] = weight;
                weightSum += weight;
            }
            const double invSum = (std::abs(weightSum) > 1e-12) ? (1.0 / weightSum) : 0.0;
            for (int tap = 0; tap < numTaps; ++tap) {
                dst[tap] = static_cast<float>(raw[static_cast<size_t>(tap)] * invSum);
            }
        };

        for (int phase = 0; phase <= kFastPhases; ++phase) {
            const double frac = static_cast<double>(phase) / static_cast<double>(kFastPhases);
            buildRow(frac, kFastTaps, kFastHalfTaps, 1.0, kFastKaiserBeta, fastPoly[static_cast<size_t>(phase)].taps.data());
        }

        for (int band = 0; band < kCutoffBands; ++band) {
            const double cutoff = 0.5 + static_cast<double>(band) * (0.5 / static_cast<double>(kCutoffBands));
            for (int phase = 0; phase <= kBandPhases; ++phase) {
                const double frac = static_cast<double>(phase) / static_cast<double>(kBandPhases);
                buildRow(frac, kBandTaps, kBandHalfTaps, cutoff, kBandKaiserBeta,
                         bandPoly[static_cast<size_t>(band)][static_cast<size_t>(phase)].taps.data());
            }
        }

        const double invI0Lobe = 1.0 / besselI0(kLobeKaiserBeta);
        for (int idx = 0; idx <= kSincLobePoints; ++idx) {
            const double u = (static_cast<double>(idx) / static_cast<double>(kSincLobePoints))
                           * static_cast<double>(kBandHalfTaps);
            double val = 0.0;
            if (u < static_cast<double>(kBandHalfTaps)) {
                const double norm = u / static_cast<double>(kBandHalfTaps);
                const double window = besselI0(kLobeKaiserBeta * std::sqrt(std::max(0.0, 1.0 - norm * norm))) * invI0Lobe;
                const double sincVal = (u >= 1e-9) ? (std::sin(kPiDouble * u) / (kPiDouble * u)) : 1.0;
                val = sincVal * window;
            }
            lobe[static_cast<size_t>(idx)] = static_cast<float>(val);
        }
        lobe[kSincLobePoints + 1] = 0.0f;

        double oddSum = 0.0;
        std::array<double, 8> oddRaw {};
        for (int k = 0; k < 8; ++k) {
            const int tapOffset = 2 * k + 1;
            const double norm = static_cast<double>(tapOffset) / 16.0;
            const double window = besselI0(kLobeKaiserBeta * std::sqrt(std::max(0.0, 1.0 - norm * norm))) * invI0Lobe;
            const double sincVal = std::sin(0.5 * kPiDouble * static_cast<double>(tapOffset))
                                 / (kPiDouble * static_cast<double>(tapOffset));
            oddRaw[static_cast<size_t>(k)] = sincVal * window;
            oddSum += oddRaw[static_cast<size_t>(k)];
        }
        const double oddScale = (oddSum > 1e-12) ? (0.25 / oddSum) : 0.0;
        for (int k = 0; k < 8; ++k) {
            halfbandOddTaps[static_cast<size_t>(k)] = static_cast<float>(oddRaw[static_cast<size_t>(k)] * oddScale);
        }
    }
};

const SincTables kSincTables {};

#if OPENFRUIT_HAS_SSE2
[[nodiscard]] inline float hsumPs(__m128 v) noexcept {
    const __m128 shuf = _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1));
    const __m128 sums = _mm_add_ps(v, shuf);
    const __m128 hi = _mm_movehl_ps(shuf, sums);
    return _mm_cvtss_f32(_mm_add_ss(sums, hi));
}
#endif

inline void dot16Direct(const float* srcL,
                        const float* srcR,
                        bool stereo,
                        const float* row,
                        float& outL,
                        float& outR) noexcept {
#if OPENFRUIT_HAS_SSE2
    const __m128 w0 = _mm_load_ps(row + 0);
    const __m128 w1 = _mm_load_ps(row + 4);
    const __m128 w2 = _mm_load_ps(row + 8);
    const __m128 w3 = _mm_load_ps(row + 12);
    const __m128 accL = _mm_add_ps(
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcL + 0), w0), _mm_mul_ps(_mm_loadu_ps(srcL + 4), w1)),
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcL + 8), w2), _mm_mul_ps(_mm_loadu_ps(srcL + 12), w3)));
    outL = hsumPs(accL);
    if (!stereo) {
        outR = outL;
        return;
    }
    const __m128 accR = _mm_add_ps(
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcR + 0), w0), _mm_mul_ps(_mm_loadu_ps(srcR + 4), w1)),
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcR + 8), w2), _mm_mul_ps(_mm_loadu_ps(srcR + 12), w3)));
    outR = hsumPs(accR);
#else
    float l0 = 0.0f, l1 = 0.0f, l2 = 0.0f, l3 = 0.0f;
    float r0 = 0.0f, r1 = 0.0f, r2 = 0.0f, r3 = 0.0f;
    for (int i = 0; i < 16; i += 4) {
        l0 += srcL[i + 0] * row[i + 0];
        l1 += srcL[i + 1] * row[i + 1];
        l2 += srcL[i + 2] * row[i + 2];
        l3 += srcL[i + 3] * row[i + 3];
        if (stereo) {
            r0 += srcR[i + 0] * row[i + 0];
            r1 += srcR[i + 1] * row[i + 1];
            r2 += srcR[i + 2] * row[i + 2];
            r3 += srcR[i + 3] * row[i + 3];
        }
    }
    outL = (l0 + l1) + (l2 + l3);
    outR = stereo ? ((r0 + r1) + (r2 + r3)) : outL;
#endif
}

inline void dot32Direct(const float* srcL,
                        const float* srcR,
                        bool stereo,
                        const float* row,
                        float& outL,
                        float& outR) noexcept {
#if OPENFRUIT_HAS_SSE2
    const __m128 w0 = _mm_load_ps(row + 0);
    const __m128 w1 = _mm_load_ps(row + 4);
    const __m128 w2 = _mm_load_ps(row + 8);
    const __m128 w3 = _mm_load_ps(row + 12);
    const __m128 w4 = _mm_load_ps(row + 16);
    const __m128 w5 = _mm_load_ps(row + 20);
    const __m128 w6 = _mm_load_ps(row + 24);
    const __m128 w7 = _mm_load_ps(row + 28);
    const __m128 accL0 = _mm_add_ps(
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcL + 0), w0), _mm_mul_ps(_mm_loadu_ps(srcL + 4), w1)),
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcL + 8), w2), _mm_mul_ps(_mm_loadu_ps(srcL + 12), w3)));
    const __m128 accL1 = _mm_add_ps(
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcL + 16), w4), _mm_mul_ps(_mm_loadu_ps(srcL + 20), w5)),
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcL + 24), w6), _mm_mul_ps(_mm_loadu_ps(srcL + 28), w7)));
    outL = hsumPs(_mm_add_ps(accL0, accL1));
    if (!stereo) {
        outR = outL;
        return;
    }
    const __m128 accR0 = _mm_add_ps(
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcR + 0), w0), _mm_mul_ps(_mm_loadu_ps(srcR + 4), w1)),
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcR + 8), w2), _mm_mul_ps(_mm_loadu_ps(srcR + 12), w3)));
    const __m128 accR1 = _mm_add_ps(
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcR + 16), w4), _mm_mul_ps(_mm_loadu_ps(srcR + 20), w5)),
        _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(srcR + 24), w6), _mm_mul_ps(_mm_loadu_ps(srcR + 28), w7)));
    outR = hsumPs(_mm_add_ps(accR0, accR1));
#else
    float lA = 0.0f, rA = 0.0f, lB = 0.0f, rB = 0.0f;
    dot16Direct(srcL, srcR, stereo, row, lA, rA);
    dot16Direct(srcL + 16, stereo ? (srcR + 16) : srcL, stereo, row + 16, lB, rB);
    outL = lA + lB;
    outR = stereo ? (rA + rB) : outL;
#endif
}

} // namespace

void buildMipPyramid(SampleData& sample) {
    sample.mips.clear();
    const int numChannels = sample.numChannels();
    const int64_t numFrames = sample.numFrames();
    if (numChannels <= 0 || numFrames < 16) {
        return;
    }
    const bool allChannelsMatch = std::ranges::all_of(sample.channels, [numFrames](const auto& channel) {
        return static_cast<int64_t>(channel.size()) == numFrames;
    });
    if (!allChannelsMatch) {
        return;
    }

    const auto& oddTaps = kSincTables.halfbandOddTaps;
    const std::vector<std::vector<float>>* prevChannels = &sample.channels;
    int64_t prevLength = numFrames;

    for (const int decimation : { 2, 4, 8 }) {
        const int64_t nextLength = prevLength / 2;
        if (nextLength < 8) {
            break;
        }

        MipLevel level;
        level.decimation = decimation;
        level.channels.resize(static_cast<size_t>(numChannels));

        for (int ch = 0; ch < numChannels; ++ch) {
            const auto& src = (*prevChannels)[static_cast<size_t>(ch)];
            auto& dst = level.channels[static_cast<size_t>(ch)];
            dst.resize(static_cast<size_t>(nextLength));
            for (int64_t i = 0; i < nextLength; ++i) {
                const int64_t center = i * 2;
                float acc = 0.5f * src[static_cast<size_t>(center)];
                for (int k = 0; k < 8; ++k) {
                    const int64_t tapDist = static_cast<int64_t>(2 * k + 1);
                    const int64_t leftIdx = std::clamp<int64_t>(center - tapDist, 0, prevLength - 1);
                    const int64_t rightIdx = std::clamp<int64_t>(center + tapDist, 0, prevLength - 1);
                    acc += oddTaps[static_cast<size_t>(k)]
                         * (src[static_cast<size_t>(leftIdx)] + src[static_cast<size_t>(rightIdx)]);
                }
                dst[static_cast<size_t>(i)] = acc;
            }
        }

        sample.mips.push_back(std::move(level));
        prevChannels = &sample.mips.back().channels;
        prevLength = nextLength;
    }
}

namespace dsp {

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
                float& outRight) noexcept {
    const bool stereo = (rightBuf != nullptr && rightBuf != leftBuf);
    const int64_t validStart = std::max<int64_t>(0, regionStart);
    const int64_t validEnd = std::min<int64_t>(length, regionEnd);
    const int64_t innerStart = validStart + std::max(0, startFadeLen);
    const int64_t innerEnd = validEnd - std::max(0, endFadeLen);
    const float invStartFade = (startFadeLen > 0) ? (1.0f / static_cast<float>(startFadeLen)) : 0.0f;
    const float invEndFade = (endFadeLen > 0) ? (1.0f / static_cast<float>(endFadeLen)) : 0.0f;

    const auto computeWindowGain = [&](int64_t idx) noexcept -> float {
        if (idx < validStart || idx >= validEnd) {
            return 0.0f;
        }
        float gain = 1.0f;
        if (startFadeLen > 0 && idx - regionStart < startFadeLen) {
            gain *= raisedCosFade01(static_cast<float>(idx - regionStart) * invStartFade);
        }
        if (endFadeLen > 0 && (regionEnd - 1 - idx) < endFadeLen) {
            gain *= raisedCosFade01(static_cast<float>(regionEnd - 1 - idx) * invEndFade);
        }
        return gain;
    };

    if (cutoffScale >= 0.999999) {
        const int64_t baseIndex = static_cast<int64_t>(std::floor(pos));
        const double frac = pos - static_cast<double>(baseIndex);

        if (frac <= 1.0e-7) {
            const float gain = computeWindowGain(baseIndex);
            if (gain == 0.0f) {
                outLeft = 0.0f;
                outRight = 0.0f;
                return;
            }
            outLeft = leftBuf[baseIndex] * gain;
            outRight = stereo ? (rightBuf[baseIndex] * gain) : outLeft;
            return;
        }

        const int phaseIdx = std::clamp(
            static_cast<int>(frac * static_cast<double>(kFastPhases) + 0.5), 0, kFastPhases);
        const float* row = kSincTables.fastPoly[static_cast<size_t>(phaseIdx)].taps.data();
        const int64_t firstTap = baseIndex - kFastHalfTaps + 1;

        if (firstTap >= innerStart && firstTap + kFastTaps <= innerEnd) {
            dot16Direct(leftBuf + firstTap, stereo ? (rightBuf + firstTap) : leftBuf,
                        stereo, row, outLeft, outRight);
            return;
        }

        float sumL = 0.0f;
        float sumR = 0.0f;
        for (int tap = 0; tap < kFastTaps; ++tap) {
            const int64_t idx = firstTap + tap;
            const float gain = computeWindowGain(idx);
            if (gain == 0.0f) {
                continue;
            }
            const float weight = row[tap] * gain;
            sumL += leftBuf[idx] * weight;
            if (stereo) {
                sumR += rightBuf[idx] * weight;
            }
        }
        outLeft = sumL;
        outRight = stereo ? sumR : sumL;
        return;
    }

    if (cutoffScale >= 0.5) {
        const int64_t baseIndex = static_cast<int64_t>(std::floor(pos));
        const double frac = pos - static_cast<double>(baseIndex);
        const int bandIdx = std::clamp(
            static_cast<int>((cutoffScale - 0.5) * static_cast<double>(kCutoffBands * 2)), 0, kCutoffBands - 1);
        const int phaseIdx = std::clamp(
            static_cast<int>(frac * static_cast<double>(kBandPhases) + 0.5), 0, kBandPhases);
        const float* row = kSincTables.bandPoly[static_cast<size_t>(bandIdx)][static_cast<size_t>(phaseIdx)].taps.data();
        const int64_t firstTap = baseIndex - kBandHalfTaps + 1;

        if (firstTap >= innerStart && firstTap + kBandTaps <= innerEnd) {
            dot32Direct(leftBuf + firstTap, stereo ? (rightBuf + firstTap) : leftBuf,
                        stereo, row, outLeft, outRight);
            return;
        }

        float sumL = 0.0f;
        float sumR = 0.0f;
        float weightTotal = 0.0f;
        for (int tap = 0; tap < kBandTaps; ++tap) {
            const float rawWeight = row[tap];
            weightTotal += rawWeight;
            const int64_t idx = firstTap + tap;
            const float gain = computeWindowGain(idx);
            if (gain == 0.0f) {
                continue;
            }
            const float weight = rawWeight * gain;
            sumL += leftBuf[idx] * weight;
            if (stereo) {
                sumR += rightBuf[idx] * weight;
            }
        }
        if (weightTotal <= 1e-9f) {
            outLeft = 0.0f;
            outRight = 0.0f;
            return;
        }
        const float invW = 1.0f / weightTotal;
        outLeft = sumL * invW;
        outRight = stereo ? (sumR * invW) : outLeft;
        return;
    }

    const double clampedScale = std::clamp(cutoffScale, 1.0 / 32.0, 1.0);
    const double radius = static_cast<double>(kBandHalfTaps) / clampedScale;
    const int64_t firstIdx = static_cast<int64_t>(std::ceil(pos - radius));
    const int64_t lastIdx = static_cast<int64_t>(std::floor(pos + radius));
    const double lobeScale = clampedScale * (static_cast<double>(kSincLobePoints) / static_cast<double>(kBandHalfTaps));
    const float lobeScaleF = static_cast<float>(lobeScale);
    const float* lobeData = kSincTables.lobe.data();

    float sumL = 0.0f;
    float sumR = 0.0f;
    float weightTotal = 0.0f;
    float signedPos = static_cast<float>((static_cast<double>(firstIdx) - pos) * lobeScale);
    for (int64_t idx = firstIdx; idx <= lastIdx; ++idx, signedPos += lobeScaleF) {
        const float tablePos = std::abs(signedPos);
        if (tablePos >= static_cast<float>(kSincLobePoints)) {
            continue;
        }
        const int lobeIdx = static_cast<int>(tablePos);
        const float lobeFrac = tablePos - static_cast<float>(lobeIdx);
        const float w0 = lobeData[lobeIdx];
        const float rawWeight = w0 + lobeFrac * (lobeData[lobeIdx + 1] - w0);
        weightTotal += rawWeight;

        const float gain = computeWindowGain(idx);
        if (gain == 0.0f) {
            continue;
        }
        const float weight = rawWeight * gain;
        sumL += leftBuf[idx] * weight;
        if (stereo) {
            sumR += rightBuf[idx] * weight;
        }
    }
    if (weightTotal <= 1e-9f) {
        outLeft = 0.0f;
        outRight = 0.0f;
        return;
    }
    const float invWeightTotal = 1.0f / weightTotal;
    outLeft = sumL * invWeightTotal;
    outRight = stereo ? (sumR * invWeightTotal) : outLeft;
}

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
                     float* outRight) noexcept {
    if (count <= 0) {
        return;
    }
    const bool stereo = (rightBuf != nullptr && rightBuf != leftBuf);
    const int64_t validStart = std::max<int64_t>(0, regionStart);
    const int64_t validEnd = std::min<int64_t>(length, regionEnd);
    const int64_t innerStart = validStart + std::max(0, startFadeLen);
    const int64_t innerEnd = validEnd - std::max(0, endFadeLen);
    const double endPos = startPos + stepPos * static_cast<double>(count - 1);
    const int64_t minBase = static_cast<int64_t>(std::floor(std::min(startPos, endPos)));
    const int64_t maxBase = static_cast<int64_t>(std::floor(std::max(startPos, endPos)));

    if (cutoffScale >= 0.999999 && minBase - kFastHalfTaps + 1 >= innerStart
        && maxBase - kFastHalfTaps + 1 + kFastTaps <= innerEnd) {
        double pos = startPos;
        for (int i = 0; i < count; ++i, pos += stepPos) {
            const int64_t baseIndex = static_cast<int64_t>(pos);
            const double frac = pos - static_cast<double>(baseIndex);
            const int phaseIdx = static_cast<int>(frac * static_cast<double>(kFastPhases) + 0.5);
            const float* row = kSincTables.fastPoly[static_cast<size_t>(phaseIdx)].taps.data();
            const int64_t firstTap = baseIndex - kFastHalfTaps + 1;
            dot16Direct(leftBuf + firstTap, stereo ? (rightBuf + firstTap) : leftBuf,
                        stereo, row, outLeft[i], outRight[i]);
        }
        return;
    }

    if (cutoffScale >= 0.5 && cutoffScale < 0.999999
        && minBase - kBandHalfTaps + 1 >= innerStart
        && maxBase - kBandHalfTaps + 1 + kBandTaps <= innerEnd) {
        const int bandIdx = std::clamp(
            static_cast<int>((cutoffScale - 0.5) * static_cast<double>(kCutoffBands * 2)), 0, kCutoffBands - 1);
        const auto& bandTable = kSincTables.bandPoly[static_cast<size_t>(bandIdx)];
        double pos = startPos;
        for (int i = 0; i < count; ++i, pos += stepPos) {
            const int64_t baseIndex = static_cast<int64_t>(pos);
            const double frac = pos - static_cast<double>(baseIndex);
            const int phaseIdx = static_cast<int>(frac * static_cast<double>(kBandPhases) + 0.5);
            const float* row = bandTable[static_cast<size_t>(phaseIdx)].taps.data();
            const int64_t firstTap = baseIndex - kBandHalfTaps + 1;
            dot32Direct(leftBuf + firstTap, stereo ? (rightBuf + firstTap) : leftBuf,
                        stereo, row, outLeft[i], outRight[i]);
        }
        return;
    }

    double pos = startPos;
    for (int i = 0; i < count; ++i, pos += stepPos) {
        sampleSinc(leftBuf, rightBuf, length, pos, cutoffScale,
                   regionStart, regionEnd, startFadeLen, endFadeLen, outLeft[i], outRight[i]);
    }
}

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
                           float& outRight) noexcept {
    const int64_t validStart = std::max<int64_t>(0, regionStart);
    const int64_t validEnd = std::min<int64_t>(length, regionEnd);
    if (startFadeLen == 0 && endFadeLen == 0 && validEnd > validStart
        && (pos < static_cast<double>(validStart) + 18.0 || pos > static_cast<double>(validEnd) - 18.0)) {
        constexpr int kEdgeBuf = 48;
        constexpr int kCenter = 24;
        std::array<float, kEdgeBuf> edgeL {};
        std::array<float, kEdgeBuf> edgeR {};
        const int64_t base = static_cast<int64_t>(std::floor(pos));
        const double frac = pos - static_cast<double>(base);
        const bool stereo = (rightBuf != nullptr && rightBuf != leftBuf);
        for (int k = 0; k < kEdgeBuf; ++k) {
            const int64_t idx = std::clamp<int64_t>(base + (k - kCenter), validStart, validEnd - 1);
            edgeL[static_cast<size_t>(k)] = leftBuf[idx];
            if (stereo) {
                edgeR[static_cast<size_t>(k)] = rightBuf[idx];
            }
        }
        const float* edgeRightPtr = edgeL.data();
        if (stereo) {
            edgeRightPtr = edgeR.data();
        }
        sampleSinc(edgeL.data(), edgeRightPtr, kEdgeBuf,
                   static_cast<double>(kCenter) + frac, cutoffScale, 0, kEdgeBuf, 0, 0, outLeft, outRight);
        return;
    }
    sampleSinc(leftBuf, rightBuf, length, pos, cutoffScale,
               regionStart, regionEnd, startFadeLen, endFadeLen, outLeft, outRight);
}

} // namespace dsp
} // namespace openfruit::engine
