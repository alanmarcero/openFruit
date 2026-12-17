#include "PitchAnalyzer.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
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

} // namespace openfruit::engine
