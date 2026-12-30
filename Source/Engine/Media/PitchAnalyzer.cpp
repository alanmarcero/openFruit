#include "PitchAnalyzer.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <numbers>
#include <numeric>
#include <sstream>
#include <vector>

namespace openfruit::engine {

namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;
constexpr double kMinPitchHz = 24.0;
constexpr double kMaxPitchHz = 4200.0;
constexpr double kFallbackFrequencyHz = 130.81278265; // C3

constexpr std::array<const char*, 12> kNoteNames {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

struct FrameEstimate {
    double frequencyHz = 0.0;
    double clarity = 0.0;
    double spectralFreqHz = 0.0;
    double spectralCrest = 0.0;
    double centroidHz = 0.0;
    double frameRms = 0.0;
    bool isBodyFrame = false;
};

struct LobeCandidate {
    int lag = 0;
    double refinedLag = 0.0;
    double nsdfPeak = 0.0;
    double cmndfVal = 1.0;
};

void fftInPlace(std::vector<double>& real, std::vector<double>& imag, bool inverse) noexcept {
    const size_t count = real.size();
    if (count <= 1) {
        return;
    }

    size_t bitReversed = 0;
    for (size_t index = 1; index < count; ++index) {
        size_t bit = count >> 1;
        while ((bitReversed & bit) != 0) {
            bitReversed ^= bit;
            bit >>= 1;
        }
        bitReversed ^= bit;
        if (index < bitReversed) {
            std::swap(real[index], real[bitReversed]);
            std::swap(imag[index], imag[bitReversed]);
        }
    }

    const double sign = inverse ? 1.0 : -1.0;
    for (size_t stageLen = 2; stageLen <= count; stageLen <<= 1) {
        const size_t half = stageLen >> 1;
        const double angle = sign * kTwoPi / static_cast<double>(stageLen);
        const double stepReal = std::cos(angle);
        const double stepImag = std::sin(angle);

        for (size_t blockStart = 0; blockStart < count; blockStart += stageLen) {
            double twiddleReal = 1.0;
            double twiddleImag = 0.0;
            for (size_t offset = 0; offset < half; ++offset) {
                const size_t evenIdx = blockStart + offset;
                const size_t oddIdx = evenIdx + half;
                const double termReal = twiddleReal * real[oddIdx] - twiddleImag * imag[oddIdx];
                const double termImag = twiddleReal * imag[oddIdx] + twiddleImag * real[oddIdx];

                real[oddIdx] = real[evenIdx] - termReal;
                imag[oddIdx] = imag[evenIdx] - termImag;
                real[evenIdx] += termReal;
                imag[evenIdx] += termImag;

                const double nextTwiddleReal = twiddleReal * stepReal - twiddleImag * stepImag;
                twiddleImag = twiddleReal * stepImag + twiddleImag * stepReal;
                twiddleReal = nextTwiddleReal;
            }
        }
    }

    if (!inverse) {
        return;
    }

    const double invCount = 1.0 / static_cast<double>(count);
    for (size_t index = 0; index < count; ++index) {
        real[index] *= invCount;
        imag[index] *= invCount;
    }
}

void removeDcAndNormalizeEnvelope(std::vector<double>& frame, double sampleRate) {
    const size_t count = frame.size();
    if (count == 0) {
        return;
    }

    const double sum = std::accumulate(frame.begin(), frame.end(), 0.0);
    const double mean = sum / static_cast<double>(count);

    double peak = 0.0;
    for (double& sample : frame) {
        sample -= mean;
        peak = std::max(peak, std::abs(sample));
    }
    if (peak < 1e-12) {
        return;
    }

    const double invPeak = 1.0 / peak;
    for (double& sample : frame) {
        sample *= invPeak;
    }

    // Level slow exponential amplitude decay on percussive hits so early transient cycles do not
    // dominate correlation over the settled body.
    const size_t quarter = std::max<size_t>(1, count / 4);
    double earlyEnergy = 0.0;
    double lateEnergy = 0.0;
    for (size_t index = 0; index < quarter; ++index) {
        earlyEnergy += frame[index] * frame[index];
        lateEnergy += frame[count - 1 - index] * frame[count - 1 - index];
    }

    if (earlyEnergy <= 4.0 * lateEnergy || lateEnergy < 1e-6 * static_cast<double>(quarter)) {
        return;
    }

    const int smoothRadius = std::clamp(static_cast<int>(sampleRate * 0.006), 16, static_cast<int>(count / 4));
    std::vector<double> prefixAbs(count + 1, 0.0);
    for (size_t index = 0; index < count; ++index) {
        prefixAbs[index + 1] = prefixAbs[index] + std::abs(frame[index]);
    }

    double leveledPeak = 0.0;
    for (size_t index = 0; index < count; ++index) {
        const int left = std::max(0, static_cast<int>(index) - smoothRadius);
        const int right = std::min(static_cast<int>(count), static_cast<int>(index) + smoothRadius + 1);
        const double localEnv = (prefixAbs[static_cast<size_t>(right)] - prefixAbs[static_cast<size_t>(left)])
                                / static_cast<double>(right - left);
        frame[index] /= std::max(0.08, localEnv);
        leveledPeak = std::max(leveledPeak, std::abs(frame[index]));
    }

    if (leveledPeak > 1e-9) {
        const double scale = 1.0 / leveledPeak;
        for (double& sample : frame) {
            sample *= scale;
        }
    }
}

void analyzeSpectralFeatures(const std::vector<double>& powerSpectrum,
                             size_t fftSize,
                             double sampleRate,
                             double& outSpectralPeakHz,
                             double& outSpectralCrest,
                             double& outCentroidHz) {
    const double binHz = sampleRate / static_cast<double>(fftSize);
    const size_t halfFft = fftSize / 2;
    const size_t minPeakBin = std::max<size_t>(1, static_cast<size_t>(std::ceil(30.0 / binHz)));
    size_t maxPeakBin = 0;
    if (halfFft >= 2) {
        maxPeakBin = std::min<size_t>(halfFft - 2, static_cast<size_t>(std::floor(kMaxPitchHz / binHz)));
    }

    if (halfFft < 4 || minPeakBin > maxPeakBin) {
        outSpectralPeakHz = kFallbackFrequencyHz;
        outSpectralCrest = 0.0;
        outCentroidHz = kFallbackFrequencyHz;
        return;
    }

    std::vector<double> magnitudes(halfFft, 0.0);
    for (size_t bin = 1; bin < halfFft; ++bin) {
        magnitudes[bin] = std::sqrt(std::max(0.0, powerSpectrum[bin]));
    }

    double maxHpsScore = 0.0;
    size_t bestBin = minPeakBin;
    double magnitudeSum = 0.0;
    size_t magnitudeCount = 0;

    for (size_t bin = minPeakBin; bin <= maxPeakBin; ++bin) {
        const double mag1 = magnitudes[bin];
        magnitudeSum += mag1;
        ++magnitudeCount;

        if (mag1 <= magnitudes[bin - 1] || mag1 < magnitudes[bin + 1]) {
            continue;
        }

        const double mag2 = (2 * bin < halfFft) ? magnitudes[2 * bin] : 0.0;
        const double mag3 = (3 * bin < halfFft) ? magnitudes[3 * bin] : 0.0;
        const double hpsScore = mag1 * (1.0 + 0.45 * (mag2 / (mag1 + 1e-12)) + 0.25 * (mag3 / (mag1 + 1e-12)));
        if (hpsScore > maxHpsScore) {
            maxHpsScore = hpsScore;
            bestBin = bin;
        }
    }

    const double meanMagnitude = (magnitudeCount > 0) ? (magnitudeSum / static_cast<double>(magnitudeCount)) : 0.0;
    outSpectralCrest = (meanMagnitude > 1e-12) ? (magnitudes[bestBin] / meanMagnitude) : 0.0;

    const double logLeft = std::log(std::max(1e-12, magnitudes[bestBin - 1]));
    const double logCenter = std::log(std::max(1e-12, magnitudes[bestBin]));
    const double logRight = std::log(std::max(1e-12, magnitudes[bestBin + 1]));
    const double denom = 2.0 * (2.0 * logCenter - logLeft - logRight);
    const bool hasCurvature = std::abs(denom) >= 1e-12;
    const double rawDelta = hasCurvature ? ((logRight - logLeft) / denom) : 0.0;
    const double binDelta = std::clamp(rawDelta, -0.5, 0.5);
    outSpectralPeakHz = std::clamp((static_cast<double>(bestBin) + binDelta) * binHz, kMinPitchHz, kMaxPitchHz);

    const size_t minCentroidBin = std::max<size_t>(1, static_cast<size_t>(std::ceil(50.0 / binHz)));
    const size_t maxCentroidBin = std::min<size_t>(halfFft - 1, static_cast<size_t>(std::floor(5500.0 / binHz)));

    double weightedLogSum = 0.0;
    double weightSum = 0.0;
    for (size_t bin = minCentroidBin; bin <= maxCentroidBin; ++bin) {
        const double freq = static_cast<double>(bin) * binHz;
        const double weight = powerSpectrum[bin];
        weightedLogSum += weight * std::log2(freq);
        weightSum += weight;
    }

    if (weightSum > 1e-12) {
        outCentroidHz = std::clamp(std::exp2(weightedLogSum / weightSum), 50.0, 5500.0);
        return;
    }

    outCentroidHz = kFallbackFrequencyHz;
}

std::vector<LobeCandidate> extractLobeCandidates(const std::vector<double>& nsdf,
                                                 const std::vector<double>& cmndf,
                                                 int minLag,
                                                 int maxLag) {
    std::vector<LobeCandidate> candidates;
    if (maxLag <= minLag + 2) {
        return candidates;
    }

    // Advance past the initial lag-0 self-correlation descent.
    int startLag = minLag;
    while (startLag < maxLag - 1
           && nsdf[static_cast<size_t>(startLag)] > 0.0
           && nsdf[static_cast<size_t>(startLag + 1)] <= nsdf[static_cast<size_t>(startLag)]) {
        ++startLag;
    }

    bool inPositiveLobe = false;
    int bestLagInLobe = -1;
    double bestValInLobe = -1.0;

    // Run one step past maxLag - 1 so an open trailing positive lobe commits on exit.
    for (int lag = std::max(minLag + 1, startLag); lag <= maxLag; ++lag) {
        const bool isPositive = lag < maxLag && nsdf[static_cast<size_t>(lag)] > 0.0;
        if (isPositive) {
            if (!inPositiveLobe) {
                inPositiveLobe = true;
                bestLagInLobe = -1;
                bestValInLobe = -1.0;
            }
            const double value = nsdf[static_cast<size_t>(lag)];
            const double prev = nsdf[static_cast<size_t>(lag - 1)];
            const double next = nsdf[static_cast<size_t>(lag + 1)];
            if (value >= prev && value >= next && value > bestValInLobe) {
                bestValInLobe = value;
                bestLagInLobe = lag;
            }
            continue;
        }

        if (inPositiveLobe && bestLagInLobe > minLag) {
            const double y0 = nsdf[static_cast<size_t>(bestLagInLobe - 1)];
            const double y1 = nsdf[static_cast<size_t>(bestLagInLobe)];
            const double y2 = nsdf[static_cast<size_t>(bestLagInLobe + 1)];
            const double denom = 2.0 * (2.0 * y1 - y0 - y2);
            double delta = 0.0;
            double refinedValue = y1;
            if (std::abs(denom) >= 1e-12) {
                delta = std::clamp((y2 - y0) / denom, -0.5, 0.5);
                refinedValue = y1 + 0.25 * (y2 - y0) * delta;
            }
            candidates.push_back({
                bestLagInLobe,
                static_cast<double>(bestLagInLobe) + delta,
                std::min(1.0, refinedValue),
                cmndf[static_cast<size_t>(bestLagInLobe)]
            });
        }

        inPositiveLobe = false;
        bestLagInLobe = -1;
        bestValInLobe = -1.0;
    }

    return candidates;
}

FrameEstimate analyzeFrame(const float* monoSignal,
                           int64_t frameStart,
                           int windowSize,
                           double sampleRate,
                           bool isBodyFrame) {
    FrameEstimate estimate {};
    estimate.isBodyFrame = isBodyFrame;
    if (windowSize < 16) {
        return estimate;
    }

    std::vector<double> frame(static_cast<size_t>(windowSize));
    double sumSq = 0.0;
    for (int index = 0; index < windowSize; ++index) {
        const double sample = static_cast<double>(monoSignal[frameStart + index]);
        frame[static_cast<size_t>(index)] = sample;
        sumSq += sample * sample;
    }
    estimate.frameRms = std::sqrt(sumSq / static_cast<double>(windowSize));
    if (estimate.frameRms < 1e-7) {
        return estimate;
    }

    removeDcAndNormalizeEnvelope(frame, sampleRate);

    const size_t fftSize = std::bit_ceil(static_cast<size_t>(windowSize) * 2);
    std::vector<double> fftReal(fftSize, 0.0);
    std::vector<double> fftImag(fftSize, 0.0);
    std::copy(frame.begin(), frame.end(), fftReal.begin());

    fftInPlace(fftReal, fftImag, false);
    std::vector<double> powerSpectrum(fftSize, 0.0);
    for (size_t bin = 0; bin < fftSize; ++bin) {
        powerSpectrum[bin] = fftReal[bin] * fftReal[bin] + fftImag[bin] * fftImag[bin];
        fftReal[bin] = powerSpectrum[bin];
        fftImag[bin] = 0.0;
    }

    analyzeSpectralFeatures(powerSpectrum, fftSize, sampleRate,
                            estimate.spectralFreqHz, estimate.spectralCrest, estimate.centroidHz);

    // Inverse FFT of power spectrum gives exact linear autocorrelation r(lag).
    fftInPlace(fftReal, fftImag, true);

    const int minLag = std::max(2, static_cast<int>(std::floor(sampleRate / kMaxPitchHz)));
    const int maxLag = std::min((windowSize * 3) / 4, static_cast<int>(std::ceil(sampleRate / kMinPitchHz)));
    if (maxLag <= minLag + 2) {
        estimate.frequencyHz = estimate.spectralFreqHz;
        estimate.clarity = (estimate.spectralCrest > 6.0) ? 0.55 : 0.0;
        return estimate;
    }

    std::vector<double> prefixSq(static_cast<size_t>(windowSize + 1), 0.0);
    for (int index = 0; index < windowSize; ++index) {
        const double value = frame[static_cast<size_t>(index)];
        prefixSq[static_cast<size_t>(index + 1)] = prefixSq[static_cast<size_t>(index)] + value * value;
    }

    const double totalSq = prefixSq[static_cast<size_t>(windowSize)];
    std::vector<double> nsdf(static_cast<size_t>(maxLag + 1), 0.0);
    std::vector<double> cmndf(static_cast<size_t>(maxLag + 1), 1.0);

    double runningDiffSum = 0.0;
    for (int lag = 1; lag <= maxLag; ++lag) {
        const double autocorr = fftReal[static_cast<size_t>(lag)];
        const double normDenom = prefixSq[static_cast<size_t>(windowSize - lag)]
                                 + (totalSq - prefixSq[static_cast<size_t>(lag)]);
        const double diff = std::max(0.0, normDenom - 2.0 * autocorr);
        runningDiffSum += diff;

        if (runningDiffSum > 1e-12) {
            cmndf[static_cast<size_t>(lag)] = (diff * static_cast<double>(lag)) / runningDiffSum;
        }
        if (normDenom > 1e-12) {
            const double overlapRatio = static_cast<double>(windowSize - lag) / static_cast<double>(windowSize);
            const double taper = (overlapRatio < 0.45) ? (0.85 + 0.33 * overlapRatio) : 1.0;
            nsdf[static_cast<size_t>(lag)] = ((2.0 * autocorr) / normDenom) * taper;
        }
    }

    const auto candidates = extractLobeCandidates(nsdf, cmndf, minLag, maxLag);
    double maxPeakVal = 0.0;
    for (const auto& candidate : candidates) {
        maxPeakVal = std::max(maxPeakVal, candidate.nsdfPeak);
    }

    if (maxPeakVal >= 0.35 && !candidates.empty()) {
        const double threshold = std::max(0.35, 0.85 * maxPeakVal);
        const LobeCandidate* chosen = nullptr;

        for (size_t idx = 0; idx < candidates.size(); ++idx) {
            const auto& candidate = candidates[idx];
            if (candidate.nsdfPeak < threshold) {
                continue;
            }

            // Guard against locking onto the 2nd or 3rd harmonic when a later fundamental is stronger.
            const bool harmonicOfStronger = std::any_of(
                candidates.begin() + static_cast<ptrdiff_t>(idx + 1), candidates.end(),
                [&](const LobeCandidate& later) {
                    const double ratio = later.refinedLag / candidate.refinedLag;
                    const bool nearIntMultiple = std::abs(ratio - 2.0) < 0.08 || std::abs(ratio - 3.0) < 0.08;
                    return nearIntMultiple
                        && later.nsdfPeak > candidate.nsdfPeak + 0.05
                        && later.cmndfVal + 0.02 < candidate.cmndfVal;
                });

            if (!harmonicOfStronger) {
                chosen = &candidate;
                break;
            }
        }

        if (chosen == nullptr) {
            const auto firstAbove = std::ranges::find_if(candidates, [threshold](const LobeCandidate& candidate) {
                return candidate.nsdfPeak >= threshold;
            });
            if (firstAbove != candidates.end()) {
                chosen = &(*firstAbove);
            }
        }

        if (chosen != nullptr && chosen->refinedLag > 0.0) {
            estimate.frequencyHz = sampleRate / chosen->refinedLag;
            estimate.clarity = chosen->nsdfPeak;
            return estimate;
        }
    }

    if (estimate.spectralCrest >= 4.5 && estimate.spectralFreqHz >= kMinPitchHz) {
        estimate.frequencyHz = estimate.spectralFreqHz;
        estimate.clarity = std::clamp((estimate.spectralCrest - 3.5) / 10.0, 0.25, 0.55);
        return estimate;
    }

    estimate.frequencyHz = estimate.centroidHz;
    estimate.clarity = 0.0;
    return estimate;
}

} // namespace

std::string midiNoteName(int midiNote) {
    if (midiNote < 0 || midiNote > 127) {
        return "---";
    }
    const int noteIndex = midiNote % 12;
    const int octave = (midiNote / 12) - 1;
    return std::string(kNoteNames[static_cast<size_t>(noteIndex)]) + std::to_string(octave);
}

NoteEstimate frequencyToNote(double frequencyHz) {
    if (frequencyHz <= 10.0 || !std::isfinite(frequencyHz)) {
        return { 60, 0, "---" };
    }

    const double exactMidi = 69.0 + 12.0 * std::log2(frequencyHz / 440.0);
    const int nearestMidi = std::clamp(static_cast<int>(std::round(exactMidi)), 0, 127);
    const int cents = std::clamp(static_cast<int>(std::round((exactMidi - nearestMidi) * 100.0)), -50, 50);
    return { nearestMidi, cents, midiNoteName(nearestMidi) };
}

std::string formatTone(const ToneAnalysis& tone) {
    if (tone.dominantFrequencyHz <= 10.0 || !std::isfinite(tone.dominantFrequencyHz)
        || tone.noteName.empty() || tone.noteName == "---") {
        return "~C3 (130.8 Hz)";
    }

    std::ostringstream stream;
    if (!tone.hasClearTone) {
        stream << '~';
    }
    stream << tone.noteName;
    if (tone.detuneCents > 0) {
        stream << " +" << tone.detuneCents << 'c';
    }
    if (tone.detuneCents < 0) {
        stream << ' ' << tone.detuneCents << 'c';
    }
    if (!tone.hasClearTone) {
        stream << " (~" << static_cast<int>(std::round(tone.dominantFrequencyHz)) << " Hz)";
        return stream.str();
    }

    stream << " (" << std::fixed << std::setprecision(1) << tone.dominantFrequencyHz << " Hz)";
    return stream.str();
}

std::string formatDuration(const ToneAnalysis& tone) {
    if (!std::isfinite(tone.durationSeconds) || tone.durationSeconds <= 0.0) {
        return "0 ms";
    }
    if (tone.durationSeconds < 1.0) {
        const int milliseconds = static_cast<int>(std::round(tone.durationSeconds * 1000.0));
        return std::to_string(milliseconds) + " ms";
    }

    std::ostringstream stream;
    stream << std::fixed << std::setprecision(2) << tone.durationSeconds << " s";
    return stream.str();
}

ToneAnalysis analyzeTone(const float* mono, int64_t numFrames, double sampleRate) {
    ToneAnalysis result {};
    if (numFrames <= 0 || sampleRate <= 1000.0 || !std::isfinite(sampleRate) || mono == nullptr) {
        return result;
    }

    result.durationSamples = numFrames;
    result.durationSeconds = static_cast<double>(numFrames) / sampleRate;

    const int64_t maxAnalysisSamples = std::min<int64_t>(numFrames, static_cast<int64_t>(sampleRate * 1.5));
    std::vector<float> signal(static_cast<size_t>(maxAnalysisSamples), 0.0f);

    double sumSquares = 0.0;
    float peak = 0.0f;
    for (int64_t index = 0; index < maxAnalysisSamples; ++index) {
        const float raw = mono[index];
        const bool isFinite = std::isfinite(raw);
        const float sample = isFinite ? raw : 0.0f;
        signal[static_cast<size_t>(index)] = sample;
        peak = std::max(peak, std::abs(sample));
        sumSquares += static_cast<double>(sample * sample);
    }

    result.peakAmplitude = peak;
    result.rmsAmplitude = static_cast<float>(std::sqrt(sumSquares / static_cast<double>(maxAnalysisSamples)));
    if (peak < 1e-7f) {
        return result;
    }

    const float onsetThreshold = 0.05f * peak;
    const auto onsetIt = std::ranges::find_if(signal, [onsetThreshold](float sample) {
        return std::abs(sample) >= onsetThreshold;
    });
    int64_t onsetIdx = 0;
    if (onsetIt != signal.end()) {
        onsetIdx = std::distance(signal.begin(), onsetIt);
    }

    int64_t activeEndIdx = maxAnalysisSamples;
    const float tailThreshold = 0.005f * peak;
    for (int64_t index = maxAnalysisSamples - 1; index > onsetIdx; --index) {
        if (std::abs(signal[static_cast<size_t>(index)]) >= tailThreshold) {
            activeEndIdx = index + 1;
            break;
        }
    }

    const int64_t activeLength = std::max<int64_t>(1, activeEndIdx - onsetIdx);
    double effectiveSampleRate = sampleRate;
    const float* analysisPtr = signal.data() + onsetIdx;
    int64_t analysisLen = activeLength;
    std::vector<float> decimated;

    if (sampleRate > 64000.0 && activeLength >= 128) {
        effectiveSampleRate = sampleRate * 0.5;
        analysisLen = activeLength / 2;
        decimated.resize(static_cast<size_t>(analysisLen));
        for (int64_t index = 0; index < analysisLen; ++index) {
            decimated[static_cast<size_t>(index)] = 0.5f * (analysisPtr[2 * index] + analysisPtr[2 * index + 1]);
        }
        analysisPtr = decimated.data();
    }

    const size_t targetWindowRaw = std::bit_ceil(static_cast<size_t>(effectiveSampleRate * 0.065));
    const int maxTargetWindow = std::clamp(static_cast<int>(targetWindowRaw), 1024, 4096);
    const int baseWindow = static_cast<int>(std::min<int64_t>(analysisLen, maxTargetWindow));

    std::vector<FrameEstimate> estimates;
    estimates.reserve(4);
    estimates.push_back(analyzeFrame(analysisPtr, 0, baseWindow, effectiveSampleRate, false));

    const int bodyWindow = static_cast<int>(std::min<int64_t>(
        std::max<int64_t>(512, analysisLen / 3),
        maxTargetWindow));

    if (analysisLen > bodyWindow + 64) {
        const int64_t maxOffset = analysisLen - bodyWindow;
        for (const double fraction : { 0.30, 0.60, 0.85 }) {
            const int64_t offset = std::clamp<int64_t>(
                static_cast<int64_t>(std::round(fraction * static_cast<double>(maxOffset))),
                1, maxOffset);
            const auto frameEstimate = analyzeFrame(analysisPtr, offset, bodyWindow, effectiveSampleRate, true);
            if (frameEstimate.frameRms >= 0.008 * estimates[0].frameRms) {
                estimates.push_back(frameEstimate);
            }
        }
    }

    size_t bestIdx = 0;
    double bestScore = -1.0;

    const double progressDenom = static_cast<double>(std::max<size_t>(1, estimates.size() - 1));
    for (size_t idx = 0; idx < estimates.size(); ++idx) {
        const auto& estimate = estimates[idx];
        if (estimate.frequencyHz <= 10.0) {
            continue;
        }

        double agreementBonus = 1.0;
        for (size_t otherIdx = 0; otherIdx < estimates.size(); ++otherIdx) {
            if (idx == otherIdx || estimates[otherIdx].frequencyHz <= 10.0 || estimates[otherIdx].clarity < 0.40) {
                continue;
            }
            const double semitoneDiff = 12.0 * std::abs(std::log2(estimate.frequencyHz / estimates[otherIdx].frequencyHz));
            if (semitoneDiff <= 0.85) {
                agreementBonus += 0.30;
            }
        }

        const double progress = static_cast<double>(idx) / progressDenom;
        const double clarityBase = (estimate.clarity > 0.0) ? (estimate.clarity * estimate.clarity) : 0.05;
        const double bodyBonus = (estimate.isBodyFrame && estimate.clarity >= 0.55) ? (1.25 + 0.35 * progress) : 1.0;
        const double score = clarityBase * bodyBonus * agreementBonus;
        if (score > bestScore) {
            bestScore = score;
            bestIdx = idx;
        }
    }

    const auto& winner = estimates[bestIdx];
    const bool validWinner = winner.frequencyHz > 10.0 && std::isfinite(winner.frequencyHz);
    result.dominantFrequencyHz = validWinner ? winner.frequencyHz : kFallbackFrequencyHz;
    result.hasClearTone = winner.clarity >= 0.40;

    const auto note = frequencyToNote(result.dominantFrequencyHz);
    result.midiNote = note.midiNote;
    result.detuneCents = note.detuneCents;
    result.noteName = note.noteName;

    if (validWinner) {
        const double exactMidi = 69.0 + 12.0 * std::log2(result.dominantFrequencyHz / 440.0);
        result.fineDetuneCents = static_cast<float>(std::clamp(
            (exactMidi - static_cast<double>(result.midiNote)) * 100.0, -50.0, 50.0));
    }

    return result;
}

PitchContour analyzePitchContour(const float* mono, int64_t numFrames,
                                 double sampleRate, const ToneAnalysis& tone) {
    PitchContour contour {};
    if (mono == nullptr || numFrames < 128 || sampleRate <= 1000.0 || !std::isfinite(sampleRate)) {
        return contour;
    }

    if (tone.hasClearTone && tone.dominantFrequencyHz > 10.0 && std::isfinite(tone.dominantFrequencyHz)) {
        contour.baseFrequencyHz = tone.dominantFrequencyHz;
    }

    float peak = 0.0f;
    for (int64_t i = 0; i < numFrames; ++i) {
        const float raw = mono[i];
        if (std::isfinite(raw)) {
            peak = std::max(peak, std::abs(raw));
        }
    }
    if (peak < 1e-7f) {
        return contour;
    }

    // Locate sample onset and measure whether the start has a percussive transient spike so steady
    // tones lock immediately while drums keep their crisp initial click.
    int64_t onsetIdx = 0;
    const float onsetThreshold = 0.05f * peak;
    for (int64_t i = 0; i < numFrames; ++i) {
        if (std::isfinite(mono[i]) && std::abs(mono[i]) >= onsetThreshold) {
            onsetIdx = i;
            break;
        }
    }

    const int64_t earlyLen = std::clamp<int64_t>(static_cast<int64_t>(std::round(0.005 * sampleRate)), 16, numFrames);
    const int64_t earlyEnd = std::min(numFrames, onsetIdx + earlyLen);
    const int64_t bodyEnd = std::min(numFrames, earlyEnd + static_cast<int64_t>(std::round(0.035 * sampleRate)));
    double earlySq = 0.0;
    for (int64_t i = onsetIdx; i < earlyEnd; ++i) {
        const double s = std::isfinite(mono[i]) ? static_cast<double>(mono[i]) : 0.0;
        earlySq += s * s;
    }
    double bodySq = 0.0;
    for (int64_t i = earlyEnd; i < bodyEnd; ++i) {
        const double s = std::isfinite(mono[i]) ? static_cast<double>(mono[i]) : 0.0;
        bodySq += s * s;
    }
    const double earlyRms = std::sqrt(earlySq / static_cast<double>(std::max<int64_t>(1, earlyEnd - onsetIdx)));
    const double bodyRms = std::sqrt(bodySq / static_cast<double>(std::max<int64_t>(1, bodyEnd - earlyEnd)));
    const bool hasPercussiveAttack = !tone.hasClearTone || (bodyEnd > earlyEnd && earlyRms > 1.35 * bodyRms);
    if (hasPercussiveAttack) {
        const int64_t transientLen = static_cast<int64_t>(std::round(0.004 * sampleRate));
        contour.transientEndFrame = static_cast<int>(std::min<int64_t>(onsetIdx + transientLen, numFrames / 3));
    }

    // Cap contour resolution to at most 128 hops so sample load stays under ~2 ms even on long files.
    constexpr int kMaxContourHops = 128;
    const int baseHop = std::clamp(static_cast<int>(std::round(sampleRate * 0.008)), 128, 512);
    const int scaledHop = static_cast<int>(std::max<int64_t>(baseHop, (numFrames + kMaxContourHops - 1) / kMaxContourHops));
    contour.hopSamples = std::max(64, scaledHop);

    const size_t rawWindow = std::bit_ceil(static_cast<size_t>(sampleRate * 0.032));
    const int windowSize = static_cast<int>(std::min<int64_t>(numFrames, std::clamp<int>(static_cast<int>(rawWindow), 512, 2048)));
    const int hopCount = static_cast<int>((numFrames + contour.hopSamples - 1) / contour.hopSamples);

    contour.frameHz.assign(static_cast<size_t>(hopCount), 0.0f);
    contour.frameClarity.assign(static_cast<size_t>(hopCount), 0.0f);

    if (windowSize < 64) {
        return contour;
    }

    const int64_t maxStart = std::max<int64_t>(0, numFrames - windowSize);
    for (int h = 0; h < hopCount; ++h) {
        const int64_t center = static_cast<int64_t>(h) * static_cast<int64_t>(contour.hopSamples);
        const int64_t start = std::clamp<int64_t>(center - windowSize / 2, 0, maxStart);
        const FrameEstimate est = analyzeFrame(mono, start, windowSize, sampleRate, true);
        contour.frameClarity[static_cast<size_t>(h)] = static_cast<float>(std::clamp(est.clarity, 0.0, 1.0));
        if (est.clarity >= 0.38 && est.frequencyHz >= kMinPitchHz && est.frequencyHz <= kMaxPitchHz) {
            contour.frameHz[static_cast<size_t>(h)] = static_cast<float>(est.frequencyHz);
        }
    }

    // Reject isolated single-hop octave/harmonic spikes when both immediate neighbors agree.
    if (hopCount >= 3) {
        std::vector<float> smoothed = contour.frameHz;
        for (int h = 1; h < hopCount - 1; ++h) {
            const float prev = contour.frameHz[static_cast<size_t>(h - 1)];
            const float curr = contour.frameHz[static_cast<size_t>(h)];
            const float next = contour.frameHz[static_cast<size_t>(h + 1)];
            if (prev <= 10.0f || curr <= 10.0f || next <= 10.0f) {
                continue;
            }
            const double neighborSpan = 12.0 * std::abs(std::log2(static_cast<double>(prev) / static_cast<double>(next)));
            const double avgNeighbor = 0.5 * (static_cast<double>(prev) + static_cast<double>(next));
            const double currJump = 12.0 * std::abs(std::log2(static_cast<double>(curr) / avgNeighbor));
            if (neighborSpan <= 2.0 && currJump > 4.5) {
                smoothed[static_cast<size_t>(h)] = static_cast<float>(avgNeighbor);
            }
        }
        contour.frameHz = std::move(smoothed);
    }

    // Measure spectral harmonicity (fraction of body energy already sitting on k * f0 harmonics)
    // and body pitch drift so already-in-tune tones can play transparently unaltered.
    if (tone.hasClearTone && contour.baseFrequencyHz > 10.0) {
        const double f0 = contour.baseFrequencyHz;
        const int64_t bodyStart = std::clamp<int64_t>(
            std::max<int64_t>(onsetIdx, contour.transientEndFrame), 0, numFrames - 1);
        const int64_t bodyAvail = numFrames - bodyStart;
        const int specLen = static_cast<int>(std::min<int64_t>(bodyAvail, 4096));
        if (specLen >= 256) {
            const size_t fftSize = std::bit_ceil(static_cast<size_t>(specLen));
            std::vector<double> re(fftSize, 0.0);
            std::vector<double> im(fftSize, 0.0);
            const double invDenom = 1.0 / static_cast<double>(std::max(1, specLen - 1));
            for (int i = 0; i < specLen; ++i) {
                const double win = 0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) * invDenom));
                const float raw = mono[bodyStart + i];
                re[static_cast<size_t>(i)] = (std::isfinite(raw) ? static_cast<double>(raw) : 0.0) * win;
            }
            fftInPlace(re, im, false);

            const double binHz = sampleRate / static_cast<double>(fftSize);
            const size_t halfFft = fftSize / 2;
            const double loHz = std::max(20.0, 0.5 * f0);
            const double hiHz = std::min({ 8000.0, 10.0 * f0, 0.45 * sampleRate });
            const size_t minBin = std::max<size_t>(1, static_cast<size_t>(std::floor(loHz / binHz)));
            const size_t maxBin = std::min<size_t>(halfFft - 1, static_cast<size_t>(std::ceil(hiHz / binHz)));

            double totalPower = 0.0;
            double harmonicPower = 0.0;
            for (size_t bin = minBin; bin <= maxBin; ++bin) {
                const double freq = static_cast<double>(bin) * binHz;
                const double power = re[bin] * re[bin] + im[bin] * im[bin];
                totalPower += power;
                const double nearestK = std::max(1.0, std::round(freq / f0));
                const double harmHz = nearestK * f0;
                const double tolHz = std::max(binHz * 1.35, harmHz * 0.025);
                if (std::abs(freq - harmHz) <= tolHz) {
                    harmonicPower += power;
                }
            }
            if (totalPower > 1.0e-12) {
                contour.harmonicity = static_cast<float>(std::clamp(harmonicPower / totalPower, 0.0, 1.0));
            }

            // Detect simultaneous chord notes: strong narrowband spectral peaks in [80, 2500] Hz
            // that do not lie on any integer harmonic k * f0 (or subharmonic f0 / 2).
            const size_t chordMinBin = std::max<size_t>(2, static_cast<size_t>(std::floor(80.0 / binHz)));
            const size_t chordMaxBin = std::min<size_t>(halfFft - 3, static_cast<size_t>(std::ceil(2500.0 / binHz)));
            double maxBinPower = 0.0;
            for (size_t bin = chordMinBin; bin <= chordMaxBin; ++bin) {
                maxBinPower = std::max(maxBinPower, re[bin] * re[bin] + im[bin] * im[bin]);
            }
            int nonHarmonicPeaks = 0;
            if (maxBinPower > 1.0e-12 && chordMaxBin > chordMinBin + 8) {
                for (size_t bin = chordMinBin + 2; bin + 2 <= chordMaxBin; ++bin) {
                    const double p = re[bin] * re[bin] + im[bin] * im[bin];
                    if (p < 0.05 * maxBinPower) {
                        continue;
                    }
                    const double pL = re[bin - 1] * re[bin - 1] + im[bin - 1] * im[bin - 1];
                    const double pR = re[bin + 1] * re[bin + 1] + im[bin + 1] * im[bin + 1];
                    if (p <= pL || p < pR) {
                        continue;
                    }
                    // Narrowband peak check: must stand well above surrounding noise floor.
                    double sideAvg = 0.0;
                    int sideCount = 0;
                    for (int off : { -5, -4, 4, 5 }) {
                        const int idx = static_cast<int>(bin) + off;
                        if (idx >= 1 && idx < static_cast<int>(halfFft)) {
                            const size_t sb = static_cast<size_t>(idx);
                            sideAvg += re[sb] * re[sb] + im[sb] * im[sb];
                            ++sideCount;
                        }
                    }
                    if (sideCount > 0 && p < 10.0 * (sideAvg / static_cast<double>(sideCount))) {
                        continue;
                    }
                    const double freq = static_cast<double>(bin) * binHz;
                    const double nearestK = std::max(1.0, std::round(freq / f0));
                    const double harmHz = nearestK * f0;
                    const double tolHz = std::max(binHz * 1.6, harmHz * 0.032);
                    const bool onSubHarm = std::abs(freq - 0.5 * f0) <= std::max(binHz * 1.6, 0.5 * f0 * 0.032);
                    if (std::abs(freq - harmHz) > tolHz && !onSubHarm) {
                        ++nonHarmonicPeaks;
                    }
                }
            }
            if (nonHarmonicPeaks >= 2) {
                contour.isPolyphonic = true;
            }
        }

        double driftSqSum = 0.0;
        int driftCount = 0;
        std::array<int, 12> pitchClassCounts {};
        int firstSustainedPc = -1;
        int prevClearPc = -1;
        int runCount = 0;
        // Short one-shots (<0.8 s) skip the first 45 ms so pitch-swept drum attacks do not look
        // like melody notes; longer loops start right after the initial transient to catch beat 1.
        const bool isLoopLength = numFrames >= static_cast<int64_t>(std::round(0.8 * sampleRate));
        int64_t melodyStartFrame = static_cast<int64_t>(contour.transientEndFrame);
        if (!isLoopLength) {
            const int64_t minDrumBody = static_cast<int64_t>(std::round(0.045 * sampleRate));
            melodyStartFrame = std::max<int64_t>(melodyStartFrame, minDrumBody);
        }
        for (int h = 0; h < hopCount; ++h) {
            const int64_t framePos = static_cast<int64_t>(h) * static_cast<int64_t>(contour.hopSamples);
            if (framePos < contour.transientEndFrame) {
                continue;
            }
            const float hz = contour.frameHz[static_cast<size_t>(h)];
            const float clarity = contour.frameClarity[static_cast<size_t>(h)];
            if (hz <= 10.0f || clarity < 0.45f) {
                continue;
            }
            const double cents = 1200.0 * std::log2(static_cast<double>(hz) / f0);
            if (std::abs(cents) <= 400.0) {
                driftSqSum += cents * cents;
                ++driftCount;
            }
            if (framePos >= melodyStartFrame && clarity >= 0.50f) {
                const int midi = static_cast<int>(std::llround(69.0 + 12.0 * std::log2(static_cast<double>(hz) / 440.0)));
                const int pc = ((midi % 12) + 12) % 12;
                ++pitchClassCounts[static_cast<size_t>(pc)];
                if (firstSustainedPc < 0) {
                    runCount = (pc == prevClearPc) ? (runCount + 1) : 1;
                    prevClearPc = pc;
                    if (runCount >= 2) {
                        firstSustainedPc = pc;
                    }
                }
            }
        }
        if (driftCount >= 2) {
            contour.pitchDriftCents = static_cast<float>(std::sqrt(driftSqSum / static_cast<double>(driftCount)));
        }

        // Detect multi-note melodic loops: at least two distinct sustained pitch classes separated
        // by 2..10 semitones (not merely +/-1 st vibrato around one note).
        const int minNoteHops = std::max(2, static_cast<int>(std::round(0.045 * sampleRate / contour.hopSamples)));
        std::vector<int> sustainedPcs;
        for (int pc = 0; pc < 12; ++pc) {
            if (pitchClassCounts[static_cast<size_t>(pc)] >= minNoteHops) {
                sustainedPcs.push_back(pc);
            }
        }
        bool isMelodicLoop = false;
        for (size_t a = 0; a < sustainedPcs.size() && !isMelodicLoop; ++a) {
            for (size_t b = a + 1; b < sustainedPcs.size(); ++b) {
                const int diff = std::abs(sustainedPcs[b] - sustainedPcs[a]);
                const int circularDist = std::min(diff, 12 - diff);
                if (circularDist >= 2) {
                    isMelodicLoop = true;
                    break;
                }
            }
        }
        if (isMelodicLoop) {
            contour.isPolyphonic = true;
            contour.melodicStartPitchClass = firstSustainedPc;
        }
    }

    // Detect internal onset transients across the sample so loop time-stretching locks cleanly
    // onto drum hits without double-hit flamming.
    const int onsetHop = std::max(64, static_cast<int>(std::round(sampleRate * 0.004)));
    const int onsetFrames = static_cast<int>(numFrames / onsetHop);
    if (onsetFrames >= 8) {
        const double floorRms = 0.04 * static_cast<double>(peak);
        const int minGapFrames = std::max(2, static_cast<int>(std::round(0.035 * sampleRate / onsetHop)));
        constexpr size_t kMaxTransients = 512;
        double slowRms = 0.0;
        double prevRms = 0.0;
        int lastTransientBin = -minGapFrames;
        for (int f = 0; f < onsetFrames && contour.transientFrames.size() < kMaxTransients; ++f) {
            const int64_t base = static_cast<int64_t>(f) * onsetHop;
            double sq = 0.0;
            for (int i = 0; i < onsetHop; ++i) {
                const float raw = mono[base + i];
                const double s = std::isfinite(raw) ? static_cast<double>(raw) : 0.0;
                sq += s * s;
            }
            const double rms = std::sqrt(sq / static_cast<double>(onsetHop));
            const bool isRise = rms >= floorRms && rms > std::max(slowRms * 2.1, prevRms * 1.45);
            if (isRise && (f - lastTransientBin) >= minGapFrames) {
                contour.transientFrames.push_back(base);
                lastTransientBin = f;
            }
            slowRms = 0.80 * slowRms + 0.20 * rms;
            prevRms = rms;
        }
    }

    return contour;
}

double estimateLoopBpm(const std::string& nameOrPath,
                       const float* mono,
                       int64_t numFrames,
                       double sampleRate,
                       double embeddedBpm) {
    // 1. Parse explicit BPM tags from the filename or sample name (e.g. "128bpm", "124_BPM", "bpm135").
    if (!nameOrPath.empty()) {
        const auto slashPos = nameOrPath.find_last_of("/\\");
        std::string lower = (slashPos != std::string::npos) ? nameOrPath.substr(slashPos + 1) : nameOrPath;
        std::ranges::transform(lower, lower.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });

        const auto parseCandidate = [](const std::string& text) -> double {
            if (text.empty()) {
                return 0.0;
            }
            char* endPtr = nullptr;
            const double val = std::strtod(text.c_str(), &endPtr);
            if (endPtr == text.c_str() || !std::isfinite(val)) {
                return 0.0;
            }
            if (val >= 40.0 && val <= 240.0) {
                return val;
            }
            return 0.0;
        };

        size_t pos = 0;
        while ((pos = lower.find("bpm", pos)) != std::string::npos) {
            const bool wordStart = (pos == 0) || !std::isalpha(static_cast<unsigned char>(lower[pos - 1]));
            const bool wordEnd = (pos + 3 >= lower.size())
                || !std::isalpha(static_cast<unsigned char>(lower[pos + 3]));
            if (wordStart && wordEnd) {
                size_t before = pos;
                while (before > 0 && (lower[before - 1] == ' ' || lower[before - 1] == '_' || lower[before - 1] == '-')) {
                    --before;
                }
                size_t numStart = before;
                bool sawDot = false;
                while (numStart > 0) {
                    const unsigned char c = static_cast<unsigned char>(lower[numStart - 1]);
                    if (std::isdigit(c)) {
                        --numStart;
                        continue;
                    }
                    if (c == '.' && !sawDot && numStart < before) {
                        sawDot = true;
                        --numStart;
                        continue;
                    }
                    break;
                }
                if (numStart < before) {
                    const double val = parseCandidate(lower.substr(numStart, before - numStart));
                    if (val > 0.0) {
                        return val;
                    }
                }

                size_t after = pos + 3;
                while (after < lower.size() && (lower[after] == ' ' || lower[after] == '_' || lower[after] == '-')) {
                    ++after;
                }
                size_t numEnd = after;
                sawDot = false;
                while (numEnd < lower.size()) {
                    const unsigned char c = static_cast<unsigned char>(lower[numEnd]);
                    if (std::isdigit(c)) {
                        ++numEnd;
                        continue;
                    }
                    if (c == '.' && !sawDot && numEnd > after) {
                        sawDot = true;
                        ++numEnd;
                        continue;
                    }
                    break;
                }
                if (numEnd > after) {
                    const double val = parseCandidate(lower.substr(after, numEnd - after));
                    if (val > 0.0) {
                        return val;
                    }
                }
            }
            pos += 3;
        }
    }

    // 2. Use embedded WAV acid chunk tempo when present.
    if (std::isfinite(embeddedBpm) && embeddedBpm >= 40.0 && embeddedBpm <= 240.0) {
        return embeddedBpm;
    }

    // 3. Infer exact bar-aligned BPM from duration (power-of-two beat count landing in [85, 170) BPM),
    // disambiguating half-time / double-time via onset-envelope autocorrelation.
    if (numFrames <= 0 || sampleRate <= 1000.0 || !std::isfinite(sampleRate)) {
        return 120.0;
    }
    const double durationSec = static_cast<double>(numFrames) / sampleRate;
    if (durationSec < 0.05) {
        return 120.0;
    }

    double beats = 1.0;
    while ((60.0 * beats / durationSec) < 85.0 && beats < 256.0) {
        beats *= 2.0;
    }
    while ((60.0 * beats / durationSec) >= 170.0 && beats > 0.25) {
        beats *= 0.5;
    }
    double bestBpm = 60.0 * beats / durationSec;

    if (mono != nullptr && durationSec >= 1.2) {
        const int envHop = std::max(64, static_cast<int>(std::round(sampleRate * 0.01)));
        const int envCount = static_cast<int>(numFrames / envHop);
        if (envCount >= 64) {
            std::vector<double> onset(static_cast<size_t>(envCount), 0.0);
            double prevEnergy = 0.0;
            for (int f = 0; f < envCount; ++f) {
                double energy = 0.0;
                const int64_t base = static_cast<int64_t>(f) * envHop;
                for (int i = 0; i < envHop; ++i) {
                    const double s = static_cast<double>(mono[base + i]);
                    energy += s * s;
                }
                const double rms = std::sqrt(energy / static_cast<double>(envHop));
                onset[static_cast<size_t>(f)] = std::max(0.0, rms - prevEnergy);
                prevEnergy = rms;
            }

            const double envRate = sampleRate / static_cast<double>(envHop);
            const auto corrAtBpm = [&](double candidateBpm) -> double {
                const int lag = static_cast<int>(std::round((60.0 / candidateBpm) * envRate));
                if (lag < 4 || lag >= envCount - 8) {
                    return 0.0;
                }
                double dot = 0.0;
                double norm = 0.0;
                const int span = envCount - lag;
                for (int i = 0; i < span; ++i) {
                    const double a = onset[static_cast<size_t>(i)];
                    const double b = onset[static_cast<size_t>(i + lag)];
                    dot += a * b;
                    norm += a * a + b * b;
                }
                return (norm > 1.0e-12) ? (2.0 * dot / norm) : 0.0;
            };

            const double baseScore = corrAtBpm(bestBpm);
            const double halfBpm = bestBpm * 0.5;
            const double doubleBpm = bestBpm * 2.0;
            const double halfScore = (halfBpm >= 60.0) ? corrAtBpm(halfBpm) : 0.0;
            const double doubleScore = (doubleBpm <= 190.0) ? corrAtBpm(doubleBpm) : 0.0;
            const double threshold = std::max(0.25, baseScore * 1.35);
            if (halfScore > threshold && halfScore >= doubleScore) {
                bestBpm = halfBpm;
            }
            if (doubleScore > threshold && doubleScore > halfScore) {
                bestBpm = doubleBpm;
            }

            // If the bar-length estimate disagrees with the loop's actual beat periodicity
            // (for example, a loop exported with a reverb/delay tail), recover BPM from the
            // strongest periodic onset autocorrelation peak in [75, 170] BPM.
            const double chosenScore = corrAtBpm(bestBpm);
            if (chosenScore < 0.18) {
                double peakScore = 0.0;
                double peakBpm = bestBpm;
                for (int candBpm = 75; candBpm <= 170; ++candBpm) {
                    const double b = static_cast<double>(candBpm);
                    const double score = 0.70 * corrAtBpm(b) + 0.30 * corrAtBpm(b * 0.5);
                    if (score > peakScore) {
                        peakScore = score;
                        peakBpm = b;
                    }
                }
                if (peakScore >= 0.36 && peakScore > chosenScore * 1.8) {
                    bestBpm = peakBpm;
                }
            }
        }
    }

    return std::clamp(bestBpm, 40.0, 240.0);
}

int estimateKeyFromFilename(const std::string& nameOrPath) {
    if (nameOrPath.empty()) {
        return -1;
    }

    const auto slashPos = nameOrPath.find_last_of("/\\");
    std::string stem = nameOrPath;
    if (slashPos != std::string::npos) {
        stem = nameOrPath.substr(slashPos + 1);
    }
    const auto dotPos = stem.find_last_of('.');
    if (dotPos != std::string::npos && dotPos > 0) {
        stem = stem.substr(0, dotPos);
    }

    std::vector<std::string> tokens;
    std::string current;
    for (const char ch : stem) {
        const bool isSep = (ch == '_' || ch == '-' || ch == ' ' || ch == '(' || ch == ')'
                            || ch == '[' || ch == ']' || ch == '.');
        if (isSep) {
            if (!current.empty()) {
                tokens.push_back(current);
                current.clear();
            }
            continue;
        }
        current.push_back(ch);
    }
    if (!current.empty()) {
        tokens.push_back(current);
    }

    const auto toLower = [](std::string s) {
        std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };

    const auto parseNotePrefix = [](const std::string& tok, int& outPc, size_t& outConsumed,
                                    bool& outHasAccidental, bool& outUpperLead) -> bool {
        if (tok.empty()) {
            return false;
        }
        const char lead = tok[0];
        outUpperLead = (lead >= 'A' && lead <= 'G');
        const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(lead)));
        int basePc = -1;
        if (upper == 'C') basePc = 0;
        if (upper == 'D') basePc = 2;
        if (upper == 'E') basePc = 4;
        if (upper == 'F') basePc = 5;
        if (upper == 'G') basePc = 7;
        if (upper == 'A') basePc = 9;
        if (upper == 'B') basePc = 11;
        if (basePc < 0) {
            return false;
        }
        outConsumed = 1;
        outHasAccidental = false;
        if (tok.size() >= 2 && tok[1] == '#') {
            basePc = (basePc + 1) % 12;
            outConsumed = 2;
            outHasAccidental = true;
        }
        if (tok.size() >= 2 && tok[1] == 'b') {
            // Require uppercase note letter for flats so "dB" or lowercase words never false-match.
            if (!outUpperLead) {
                return false;
            }
            basePc = (basePc + 11) % 12;
            outConsumed = 2;
            outHasAccidental = true;
        }
        outPc = basePc;
        return true;
    };

    for (size_t i = 0; i < tokens.size(); ++i) {
        const std::string& tok = tokens[i];
        const std::string low = toLower(tok);

        // Rule A: "key" followed by a note token with optional quality (e.g. "loop_key_G", "key_gm").
        if (low == "key" && i + 1 < tokens.size()) {
            int pc = -1;
            size_t consumed = 0;
            bool hasAcc = false;
            bool upperLead = false;
            if (parseNotePrefix(tokens[i + 1], pc, consumed, hasAcc, upperLead)) {
                const std::string keyRest = toLower(tokens[i + 1].substr(consumed));
                if (keyRest.empty() || keyRest == "m" || keyRest == "min" || keyRest == "minor"
                    || keyRest == "maj" || keyRest == "major") {
                    return pc;
                }
            }
        }

        int pc = -1;
        size_t consumed = 0;
        bool hasAcc = false;
        bool upperLead = false;
        if (!parseNotePrefix(tok, pc, consumed, hasAcc, upperLead)) {
            continue;
        }

        const std::string rest = toLower(tok.substr(consumed));

        // Rule B: Explicit quality suffix in the same token (e.g. "Gm", "F#min", "C#maj", "Ebminor").
        if (rest == "min" || rest == "minor" || rest == "maj" || rest == "major") {
            return pc;
        }
        if (rest == "m" && (upperLead || hasAcc)) {
            return pc;
        }

        // Rule C: Exact note token with accidental ("F#", "Bb") or uppercase note + octave ("G3", "C#4").
        if (rest.empty() && hasAcc) {
            return pc;
        }
        if (upperLead && rest.size() == 1 && rest[0] >= '0' && rest[0] <= '7') {
            return pc;
        }

        // Rule D: Standalone note followed by explicit scale/quality keyword ("G_scale", "G_minor", "G_chords").
        if (rest.empty() && i + 1 < tokens.size()) {
            const std::string nextLow = toLower(tokens[i + 1]);
            const bool isChordWord = upperLead && (nextLow == "chord" || nextLow == "chords");
            if (isChordWord || nextLow == "scale" || nextLow == "key" || nextLow == "min"
                || nextLow == "minor" || nextLow == "maj" || nextLow == "major") {
                return pc;
            }
        }
    }

    return -1;
}

} // namespace openfruit::engine
