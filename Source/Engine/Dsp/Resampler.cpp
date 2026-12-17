#include "Resampler.h"
#include "Sample.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace openfruit::engine {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr double kPiDouble = 3.14159265358979323846;
constexpr int kSincHalfTaps = 16;
constexpr int kSincTaps = kSincHalfTaps * 2;
constexpr int kSincPhases = 512;
constexpr int kSincLobePoints = 4096;
constexpr double kKaiserBeta = 7.857;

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

struct SincTables {
    std::array<std::array<float, kSincTaps>, kSincPhases + 1> polyphase {};
    std::array<float, kSincLobePoints + 1> lobe {};
    std::array<float, 8> halfbandOddTaps {};

    SincTables() noexcept {
        const double invI0Beta = 1.0 / besselI0(kKaiserBeta);
        const auto windowedSinc = [invI0Beta](double u, double halfWidth) noexcept -> double {
            if (std::abs(u) >= halfWidth) {
                return 0.0;
            }
            const double norm = u / halfWidth;
            const double windowArg = kKaiserBeta * std::sqrt(std::max(0.0, 1.0 - norm * norm));
            const double window = besselI0(windowArg) * invI0Beta;
            double sincVal = 1.0;
            if (std::abs(u) >= 1e-9) {
                sincVal = std::sin(kPiDouble * u) / (kPiDouble * u);
            }
            return sincVal * window;
        };

        for (int phase = 0; phase <= kSincPhases; ++phase) {
            const double frac = static_cast<double>(phase) / static_cast<double>(kSincPhases);
            double weightSum = 0.0;
            std::array<double, kSincTaps> raw {};
            for (int tap = 0; tap < kSincTaps; ++tap) {
                const double offset = static_cast<double>(tap - kSincHalfTaps + 1) - frac;
                const double weight = windowedSinc(offset, static_cast<double>(kSincHalfTaps));
                raw[static_cast<size_t>(tap)] = weight;
                weightSum += weight;
            }
            const double invSum = (std::abs(weightSum) > 1e-12) ? (1.0 / weightSum) : 0.0;
            for (int tap = 0; tap < kSincTaps; ++tap) {
                polyphase[static_cast<size_t>(phase)][static_cast<size_t>(tap)] =
                    static_cast<float>(raw[static_cast<size_t>(tap)] * invSum);
            }
        }

        for (int idx = 0; idx <= kSincLobePoints; ++idx) {
            const double u = (static_cast<double>(idx) / static_cast<double>(kSincLobePoints))
                           * static_cast<double>(kSincHalfTaps);
            lobe[static_cast<size_t>(idx)] = static_cast<float>(windowedSinc(u, static_cast<double>(kSincHalfTaps)));
        }

        double oddSum = 0.0;
        std::array<double, 8> oddRaw {};
        for (int k = 0; k < 8; ++k) {
            const int tapOffset = 2 * k + 1;
            const double norm = static_cast<double>(tapOffset) / 16.0;
            const double window = besselI0(kKaiserBeta * std::sqrt(std::max(0.0, 1.0 - norm * norm))) * invI0Beta;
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

    // Clamp outside the trimmed region to zero so untrimmed audio never bleeds across trim boundaries.
    const auto computeWindowGain = [length, regionStart, regionEnd, startFadeLen, endFadeLen](int64_t idx) noexcept -> float {
        if (idx < 0 || idx >= length || idx < regionStart || idx >= regionEnd) {
            return 0.0f;
        }
        float gain = 1.0f;
        if (startFadeLen > 0 && idx - regionStart < startFadeLen) {
            const float phase = static_cast<float>(idx - regionStart) / static_cast<float>(startFadeLen);
            gain *= 0.5f * (1.0f - std::cos(kPi * phase));
        }
        if (endFadeLen > 0 && (regionEnd - 1 - idx) < endFadeLen) {
            const float phase = static_cast<float>(regionEnd - 1 - idx) / static_cast<float>(endFadeLen);
            gain *= 0.5f * (1.0f - std::cos(kPi * phase));
        }
        return gain;
    };

    if (cutoffScale >= 0.999999) {
        const int64_t baseIndex = static_cast<int64_t>(std::floor(pos));
        const double frac = pos - static_cast<double>(baseIndex);
        const double scaledPhase = frac * static_cast<double>(kSincPhases);
        const int phaseIdx = std::clamp(static_cast<int>(scaledPhase), 0, kSincPhases - 1);
        const float phaseLerp = static_cast<float>(scaledPhase - static_cast<double>(phaseIdx));
        const auto& rowA = kSincTables.polyphase[static_cast<size_t>(phaseIdx)];
        const auto& rowB = kSincTables.polyphase[static_cast<size_t>(phaseIdx + 1)];

        float sumL = 0.0f;
        float sumR = 0.0f;
        const int64_t firstTap = baseIndex - kSincHalfTaps + 1;
        for (int tap = 0; tap < kSincTaps; ++tap) {
            const int64_t idx = firstTap + tap;
            const float gain = computeWindowGain(idx);
            if (gain == 0.0f) {
                continue;
            }
            const float weight = (rowA[static_cast<size_t>(tap)]
                               + phaseLerp * (rowB[static_cast<size_t>(tap)] - rowA[static_cast<size_t>(tap)]))
                               * gain;
            sumL += leftBuf[idx] * weight;
            if (stereo) {
                sumR += rightBuf[idx] * weight;
            }
        }
        outLeft = sumL;
        outRight = stereo ? sumR : sumL;
        return;
    }

    const double clampedScale = std::clamp(cutoffScale, 1.0 / 32.0, 1.0);
    const double radius = static_cast<double>(kSincHalfTaps) / clampedScale;
    const int64_t firstIdx = static_cast<int64_t>(std::ceil(pos - radius));
    const int64_t lastIdx = static_cast<int64_t>(std::floor(pos + radius));
    const double lobeScale = clampedScale * (static_cast<double>(kSincLobePoints) / static_cast<double>(kSincHalfTaps));

    float sumL = 0.0f;
    float sumR = 0.0f;
    float weightTotal = 0.0f;
    for (int64_t idx = firstIdx; idx <= lastIdx; ++idx) {
        const double tablePos = std::abs(static_cast<double>(idx) - pos) * lobeScale;
        if (tablePos >= static_cast<double>(kSincLobePoints)) {
            continue;
        }
        const int lobeIdx = static_cast<int>(tablePos);
        const float lobeFrac = static_cast<float>(tablePos - static_cast<double>(lobeIdx));
        const float w0 = kSincTables.lobe[static_cast<size_t>(lobeIdx)];
        const float w1 = kSincTables.lobe[static_cast<size_t>(lobeIdx + 1)];
        const float rawWeight = w0 + lobeFrac * (w1 - w0);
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

} // namespace dsp
} // namespace openfruit::engine
