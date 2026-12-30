#include "AutoTuner.h"
#include "Resampler.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace openfruit::engine::dsp {

namespace {

constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kMinPitchRatio = 0.25;
constexpr double kMaxPitchRatio = 4.0;
constexpr int kHannTableSize = 512;

const std::array<float, kHannTableSize + 1>& hannTable() noexcept {
    static const std::array<float, kHannTableSize + 1> table = [] {
        std::array<float, kHannTableSize + 1> t {};
        for (int i = 0; i <= kHannTableSize; ++i) {
            const double phase = static_cast<double>(i) / static_cast<double>(kHannTableSize);
            t[static_cast<size_t>(i)] = 0.5f * (1.0f - static_cast<float>(std::cos(kTwoPi * phase)));
        }
        return t;
    }();
    return table;
}

[[nodiscard]] inline float lookupHann(double phase) noexcept {
    const auto& table = hannTable();
    const double scaled = std::clamp(phase, 0.0, 1.0) * static_cast<double>(kHannTableSize);
    const int idx = std::min(kHannTableSize - 1, static_cast<int>(scaled));
    const float frac = static_cast<float>(scaled - static_cast<double>(idx));
    return table[static_cast<size_t>(idx)]
        + frac * (table[static_cast<size_t>(idx + 1)] - table[static_cast<size_t>(idx)]);
}

} // namespace

AutoTuner::AutoTuner()
    : combLeft_(static_cast<size_t>(kCombBufferSize), 0.0f),
      combRight_(static_cast<size_t>(kCombBufferSize), 0.0f) {}

void AutoTuner::reset(const SampleData* sample,
                      int64_t sampleStart,
                      int64_t sampleEnd,
                      int direction,
                      double rateRatio,
                      double hostSampleRate,
                      double subSampleOffset,
                      const AutoTuneConfig& config,
                      double initialLiveScale,
                      int trimStartFadeSamples,
                      int trimEndFadeSamples,
                      double startPosOverride) noexcept {
    sample_ = sample;
    config_ = config;
    sampleStart_ = sampleStart;
    sampleEnd_ = sampleEnd;
    direction_ = (direction < 0) ? -1 : 1;
    rateRatio_ = (std::isfinite(rateRatio) && rateRatio > 0.0) ? rateRatio : 1.0;
    hostSampleRate_ = (std::isfinite(hostSampleRate) && hostSampleRate > 1000.0) ? hostSampleRate : 44100.0;
    sampleRate_ = (sample != nullptr && std::isfinite(sample->sampleRate) && sample->sampleRate > 0.0)
        ? sample->sampleRate
        : 44100.0;
    trimStartFadeSamples_ = trimStartFadeSamples;
    trimEndFadeSamples_ = trimEndFadeSamples;

    const double baseStartPos = (direction_ < 0)
        ? static_cast<double>(sampleEnd_ - 1)
        : static_cast<double>(sampleStart_);
    timePos_ = (startPosOverride >= 0.0 && std::isfinite(startPosOverride))
        ? std::clamp(startPosOverride, static_cast<double>(sampleStart_), static_cast<double>(std::max(sampleStart_, sampleEnd_ - 1)))
        : (baseStartPos + static_cast<double>(direction_) * subSampleOffset * rateRatio_);

    activeMipIndex_ = -1;
    mipDecimation_ = 1;
    samplesElapsed_ = 0;
    dcLeft_ = 0.0f;
    dcRight_ = 0.0f;
    seamDeclickL_ = 0.0f;
    seamDeclickR_ = 0.0f;
    lastOutL_ = 0.0f;
    lastOutR_ = 0.0f;
    inputEnv_ = 0.0f;
    envAttack_ = 1.0f - std::exp(-1.0f / static_cast<float>(0.002 * hostSampleRate_));
    envRelease_ = 1.0f - std::exp(-1.0f / static_cast<float>(0.035 * hostSampleRate_));
    dcPrimed_ = false;
    combWritePos_ = 0;
    grainPhase_ = 0.5;
    grainCorr_ = 1.0f;

    if (combDirty_) {
        std::ranges::fill(combLeft_, 0.0f);
        std::ranges::fill(combRight_, 0.0f);
        combDirty_ = false;
    }

    if (!config_.enabled || sample_ == nullptr || sampleEnd_ - sampleStart_ < 32) {
        config_.enabled = false;
        return;
    }

    const double safeLive = (std::isfinite(initialLiveScale) && initialLiveScale > 0.0) ? initialLiveScale : 1.0;
    const double safeStretch = (std::isfinite(config_.timeStretchRatio) && config_.timeStretchRatio > 0.0)
        ? std::clamp(config_.timeStretchRatio, kMinPitchRatio, kMaxPitchRatio)
        : 1.0;
    const bool useWsola = config_.transientLock || !config_.hasClearTone;
    const double srcHz = lookupSourceHz(timePos_);
    const double initialRatio = computePitchRatio(srcHz, safeLive);
    const double halfWindow = chooseHalfWindow(srcHz, useWsola);
    const double initialDrift = initialRatio - safeStretch;

    // Starting at grainPhase_ = 0.5 gives w0 = 1.0 and w1 = 0.0 so Grain 0 opens directly at
    // timePos_ with zero click, including mid-playback live Tempo Match engagement.
    grains_[0] = { timePos_, halfWindow };
    grains_[1] = { timePos_, halfWindow };
    grainsActive_ = std::abs(initialDrift) > 1.0e-4;
    if (grainsActive_) {
        const double periodSrc = (srcHz > 18.0) ? (sampleRate_ / srcHz) : (sampleRate_ / 180.0);
        const double signedDir = static_cast<double>(direction_) * (initialDrift >= 0.0 ? 1.0 : -1.0);
        respawnGrain(1, periodSrc, halfWindow, signedDir, useWsola);
    }

    selectMipForSpeed(initialRatio * rateRatio_);

    // Keep the initial attack crisp on percussive hits while locking immediately on steady tones.
    int transientFrames = 0;
    if (startPosOverride < 0.0 && direction_ > 0 && sample_->pitchContour.transientEndFrame > 0) {
        transientFrames = std::max(0, sample_->pitchContour.transientEndFrame - static_cast<int>(sampleStart_));
    }
    const double transientSeconds = static_cast<double>(transientFrames) / sampleRate_;
    transientEndSamples_ = std::clamp(static_cast<int>(std::round(transientSeconds * hostSampleRate_)),
                                      0, static_cast<int>(std::round(0.006 * hostSampleRate_)));
    transientBlendSamples_ = std::max(16, static_cast<int>(std::round(0.002 * hostSampleRate_)));
    combRampSamples_ = std::max(16, static_cast<int>(std::round(
        (transientEndSamples_ > 0 ? 0.004 : 0.001) * hostSampleRate_)));

    const double initTargetHz = config_.targetHz * safeLive;
    double targetDelay = (initTargetHz > 10.0) ? (hostSampleRate_ / initTargetHz) : 128.0;
    while (targetDelay < 4.0) {
        targetDelay *= 2.0;
    }
    while (targetDelay > static_cast<double>(kCombBufferSize - 4)) {
        targetDelay *= 0.5;
    }
    combDelay_ = targetDelay;
    delaySmooth_ = 1.0 - std::exp(-1.0 / (0.002 * hostSampleRate_));
}

double AutoTuner::lookupSourceHz(double pos) const noexcept {
    if (!config_.hasClearTone || sample_ == nullptr) {
        return 0.0;
    }

    const auto& contour = sample_->pitchContour;
    if (config_.useContour && !contour.frameHz.empty() && contour.hopSamples > 0) {
        const double hopPos = std::max(0.0, pos) / static_cast<double>(contour.hopSamples);
        const size_t maxIdx = contour.frameHz.size() - 1;
        const size_t idx0 = std::min(static_cast<size_t>(hopPos), maxIdx);
        const size_t idx1 = std::min(idx0 + 1, maxIdx);
        const double frac = std::clamp(hopPos - static_cast<double>(idx0), 0.0, 1.0);

        const float hz0 = contour.frameHz[idx0];
        const float hz1 = contour.frameHz[idx1];
        double localHz = 0.0;
        if (hz0 > 10.0f && hz1 > 10.0f) {
            localHz = static_cast<double>(hz0) + frac * static_cast<double>(hz1 - hz0);
        }
        if (localHz <= 10.0 && hz0 > 10.0f) {
            localHz = static_cast<double>(hz0);
        }
        if (localHz <= 10.0 && hz1 > 10.0f) {
            localHz = static_cast<double>(hz1);
        }

        if (localHz > 10.0) {
            if (config_.baseSourceHz <= 10.0) {
                return localHz;
            }
            // Flatten pitch drift and vibrato within +/-3.5 st of the body, while letting fast
            // kick/percussion attack pitch sweeps glide naturally into the locked body.
            const double devSt = std::abs(12.0 * std::log2(localHz / config_.baseSourceHz));
            if (devSt <= 3.5) {
                return localHz;
            }
            if (devSt < 6.5) {
                const double weight = (6.5 - devSt) / 3.0;
                return std::pow(localHz, weight) * std::pow(config_.baseSourceHz, 1.0 - weight);
            }
            return config_.baseSourceHz;
        }
    }

    return config_.baseSourceHz;
}

double AutoTuner::computePitchRatio(double sourceHz, double liveScale) const noexcept {
    if (config_.hasClearTone && sourceHz > 10.0 && config_.targetHz > 10.0) {
        return std::clamp((config_.targetHz * liveScale) / sourceHz, kMinPitchRatio, kMaxPitchRatio);
    }
    return std::clamp(config_.manualRatio * liveScale, kMinPitchRatio, kMaxPitchRatio);
}

double AutoTuner::chooseHalfWindow(double sourceHz, bool useWsola) const noexcept {
    const double regionSpan = static_cast<double>(std::max<int64_t>(1, sampleEnd_ - sampleStart_));
    if (useWsola) {
        // Larger overlap window (~22 ms half-window, ~44 ms full Hann grain) preserves bass clarity
        // and smooth polyphonic chords during loop Transpose and Tempo Match.
        const double desiredHalf = 0.022 * sampleRate_;
        return std::clamp(desiredHalf, 64.0, std::max(64.0, 0.45 * regionSpan));
    }

    const double periodSrc = (sourceHz > 18.0) ? (sampleRate_ / sourceHz) : (sampleRate_ / 180.0);
    const double maxHalf = std::max(periodSrc, std::min(0.036 * sampleRate_, 0.45 * regionSpan));
    const double desiredHalf = std::min(0.016 * sampleRate_, maxHalf);
    const double periods = std::max(1.0, std::round(desiredHalf / periodSrc));
    return std::min(periods * periodSrc, maxHalf);
}

bool AutoTuner::nearInternalTransient(double pos, double toleranceSamples) const noexcept {
    if (sample_ == nullptr || sample_->pitchContour.transientFrames.empty()) {
        return false;
    }
    const auto& transients = sample_->pitchContour.transientFrames;
    const int64_t query = static_cast<int64_t>(std::llround(pos));
    const auto it = std::lower_bound(transients.begin(), transients.end(), query);
    if (it != transients.end() && std::abs(static_cast<double>(*it) - pos) <= toleranceSamples) {
        return true;
    }
    if (it != transients.begin()) {
        const auto prev = std::prev(it);
        if (std::abs(static_cast<double>(*prev) - pos) <= toleranceSamples) {
            return true;
        }
    }
    return false;
}

void AutoTuner::selectMipForSpeed(double effectiveSpeed) noexcept {
    activeMipIndex_ = -1;
    mipDecimation_ = 1;
    if (sample_ == nullptr) {
        return;
    }
    const int64_t regionSpan = sampleEnd_ - sampleStart_;
    for (size_t mipIdx = 0; mipIdx < sample_->mips.size(); ++mipIdx) {
        const auto& mip = sample_->mips[mipIdx];
        if (mip.channels.empty() || mip.channels.front().empty()) {
            continue;
        }
        if (static_cast<double>(mip.decimation) <= effectiveSpeed * 1.0001 && regionSpan / mip.decimation >= 8) {
            activeMipIndex_ = static_cast<int>(mipIdx);
            mipDecimation_ = mip.decimation;
        }
    }
}

void AutoTuner::respawnGrain(int grainIdx, double periodSrc, double desiredHalfWindow,
                             double signedDir, bool useWsola) noexcept {
    auto& grain = grains_[static_cast<size_t>(grainIdx)];
    const auto& other = grains_[static_cast<size_t>(1 - grainIdx)];

    double minPos = static_cast<double>(sampleStart_);
    const double maxPos = static_cast<double>(sampleEnd_ - 1);

    // Anti-flamming transient barrier: in forward playback, never let a newly spawned grain reach
    // backward across the opening attack or any already-passed internal drum/melodic transient.
    if (direction_ > 0 && sample_ != nullptr) {
        const double clearance = 0.004 * sampleRate_;
        if (sample_->pitchContour.transientEndFrame > sampleStart_) {
            const double attackBarrier = static_cast<double>(sample_->pitchContour.transientEndFrame);
            if (timePos_ > attackBarrier + clearance) {
                minPos = std::max(minPos, attackBarrier);
            }
        }
        const auto& transients = sample_->pitchContour.transientFrames;
        if (!transients.empty()) {
            const int64_t nowFrame = static_cast<int64_t>(std::floor(timePos_));
            const auto it = std::upper_bound(transients.begin(), transients.end(), nowFrame);
            if (it != transients.begin()) {
                const double lastTransient = static_cast<double>(*std::prev(it));
                if (timePos_ > lastTransient + clearance) {
                    minPos = std::max(minPos, std::min(timePos_, lastTransient + clearance));
                }
            }
        }
    }

    const double idealPos = std::clamp(timePos_ - signedDir * desiredHalfWindow, minPos, maxPos);

    if (useWsola && sample_ != nullptr && !sample_->channels.empty()) {
        // When a newly spawning grain lands right on an internal drum/melodic transient inside a
        // stretched loop, lock directly onto timePos_ to avoid double-hit flamming.
        const double transientGuard = 0.008 * sampleRate_;
        if (nearInternalTransient(timePos_, transientGuard)) {
            grain.readPos = std::clamp(timePos_, minPos, maxPos);
            grain.halfWindow = desiredHalfWindow;
            grainCorr_ = 0.0f;
            return;
        }

        const auto& leftCh = sample_->channels[0];
        const bool isStereo = sample_->channels.size() > 1;
        const auto& rightCh = isStereo ? sample_->channels[1] : leftCh;
        const int64_t totalLen = static_cast<int64_t>(leftCh.size());
        const int64_t refBase = std::clamp<int64_t>(static_cast<int64_t>(std::llround(other.readPos)),
                                                    sampleStart_, std::max(sampleStart_, sampleEnd_ - 1));
        const int searchRadius = std::clamp(static_cast<int>(std::round(0.010 * sampleRate_)), 32, 480);
        const int maxCorrLen = std::min<int>(
            std::clamp(static_cast<int>(std::round(0.008 * sampleRate_)), 64, 384),
            static_cast<int>(std::max<int64_t>(0, sampleEnd_ - sampleStart_)));
        const int corrLen = std::min<int>(maxCorrLen, static_cast<int>(std::max<int64_t>(0, totalLen - refBase)));
        const int64_t minCandFloor = static_cast<int64_t>(std::ceil(minPos));
        const int64_t centerIdx = static_cast<int64_t>(std::llround(idealPos));
        const int64_t candMin = std::max(minCandFloor, centerIdx - searchRadius);
        const int64_t candMax = std::min(sampleEnd_ - corrLen, centerIdx + searchRadius);
        if (corrLen >= 24 && candMin <= candMax) {
            int64_t bestIdx = std::clamp(centerIdx, minCandFloor, std::max(minCandFloor, sampleEnd_ - 1));
            double bestScore = -1.0e30;
            constexpr int kCandStride = 8;
            constexpr int kSampleStride = 4;

            double refEnergy = 1.0e-9;
            for (int k = 0; k < corrLen; k += kSampleStride) {
                const size_t rIdx = static_cast<size_t>(refBase + k);
                const float aL = leftCh[rIdx];
                refEnergy += static_cast<double>(aL * aL);
                if (isStereo) {
                    const float aR = rightCh[rIdx];
                    refEnergy += static_cast<double>(aR * aR);
                }
            }
            const double invRefNorm = 1.0 / std::sqrt(refEnergy);

            const auto scoreCandidate = [&](int64_t cand) noexcept {
                double dot = 0.0;
                double energy = 1.0e-9;
                for (int k = 0; k < corrLen; k += kSampleStride) {
                    const size_t rIdx = static_cast<size_t>(refBase + k);
                    const size_t cIdx = static_cast<size_t>(cand + k);
                    const float aL = leftCh[rIdx];
                    const float bL = leftCh[cIdx];
                    dot += static_cast<double>(aL * bL);
                    energy += static_cast<double>(bL * bL);
                    if (isStereo) {
                        const float aR = rightCh[rIdx];
                        const float bR = rightCh[cIdx];
                        dot += static_cast<double>(aR * bR);
                        energy += static_cast<double>(bR * bR);
                    }
                }
                return (dot * invRefNorm) / std::sqrt(energy);
            };
            for (int64_t cand = candMin; cand <= candMax; cand += kCandStride) {
                const double score = scoreCandidate(cand);
                if (score > bestScore) {
                    bestScore = score;
                    bestIdx = cand;
                }
            }
            const int64_t fineMin = std::max(candMin, bestIdx - kCandStride);
            const int64_t fineMax = std::min(candMax, bestIdx + kCandStride);
            for (int64_t cand = fineMin; cand <= fineMax; cand += 2) {
                const double score = scoreCandidate(cand);
                if (score > bestScore) {
                    bestScore = score;
                    bestIdx = cand;
                }
            }
            grain.readPos = std::clamp(static_cast<double>(bestIdx), minPos, maxPos);
            grain.halfWindow = desiredHalfWindow;
            grainCorr_ = static_cast<float>(std::clamp(bestScore, 0.0, 1.0));
            return;
        }
    }

    // For monophonic tonal audio, snap an exact integer number of source periods from the active
    // grain so overlapping Hann windows sum coherently in phase.
    const double safePeriod = std::max(2.0, periodSrc);
    const double periods = std::round((idealPos - other.readPos) / safePeriod);
    double snapped = other.readPos + periods * safePeriod;

    if (snapped < minPos) {
        const double stepUp = std::ceil((minPos - snapped) / safePeriod);
        snapped += stepUp * safePeriod;
    }
    if (snapped > maxPos) {
        const double stepDown = std::ceil((snapped - maxPos) / safePeriod);
        snapped -= stepDown * safePeriod;
    }

    grain.readPos = std::clamp(snapped, minPos, maxPos);
    grain.halfWindow = desiredHalfWindow;
    grainCorr_ = 1.0f;
}

void AutoTuner::processHarmonicFocus(float& sampL, float& sampR, bool stereo,
                                     double delaySamples, float wet, float feedback) noexcept {
    combDirty_ = true;

    // Track local input energy so comb resonance naturally fades with the sample tail.
    const float peakIn = stereo ? std::max(std::abs(sampL), std::abs(sampR)) : std::abs(sampL);
    const float envCoeff = (peakIn > inputEnv_) ? envAttack_ : envRelease_;
    inputEnv_ += envCoeff * (peakIn - inputEnv_);
    const float tailGate = std::clamp(inputEnv_ * 250.0f, 0.0f, 1.0f);
    const float gatedFeedback = feedback * (0.35f + 0.65f * tailGate);

    // Strip DC before harmonic comb processing so DC offsets and constant signals stay at unity
    // without a comb startup dip, while AC frequencies focus cleanly onto k * targetHz.
    if (!dcPrimed_) {
        dcLeft_ = sampL;
        dcRight_ = sampR;
        dcPrimed_ = true;
    }
    constexpr float kDcAlpha = 0.004f;
    dcLeft_ += kDcAlpha * (sampL - dcLeft_);
    const float acL = sampL - dcLeft_;

    // Single floor calculation shared across all 3 taps of the zero-phase [0.15, 0.70, 0.15] FIR.
    const double readPos = static_cast<double>(combWritePos_) - delaySamples;
    const int baseIdx = static_cast<int>(std::floor(readPos));
    const float frac = static_cast<float>(readPos - static_cast<double>(baseIdx));
    const int iM1 = (baseIdx - 1) & kCombMask;
    const int i0 = baseIdx & kCombMask;
    const int iP1 = (baseIdx + 1) & kCombMask;
    const int iP2 = (baseIdx + 2) & kCombMask;

    const float* cL = combLeft_.data();
    const float d2L = cL[iM1] + frac * (cL[i0] - cL[iM1]);
    const float d1L = cL[i0] + frac * (cL[iP1] - cL[i0]);
    const float d0L = cL[iP1] + frac * (cL[iP2] - cL[iP1]);
    const float filtL = 0.15f * d0L + 0.70f * d1L + 0.15f * d2L;

    const float normIn = 1.0f - gatedFeedback;
    const float fbL = normIn * acL + gatedFeedback * filtL;
    combLeft_[static_cast<size_t>(combWritePos_)] = fbL;
    if (wet > 1.0e-5f) {
        sampL = dcLeft_ + acL + wet * (fbL - acL);
    }

    if (stereo) {
        dcRight_ += kDcAlpha * (sampR - dcRight_);
        const float acR = sampR - dcRight_;
        const float* cR = combRight_.data();
        const float d2R = cR[iM1] + frac * (cR[i0] - cR[iM1]);
        const float d1R = cR[i0] + frac * (cR[iP1] - cR[i0]);
        const float d0R = cR[iP1] + frac * (cR[iP2] - cR[iP1]);
        const float filtR = 0.15f * d0R + 0.70f * d1R + 0.15f * d2R;
        const float fbR = normIn * acR + gatedFeedback * filtR;
        combRight_[static_cast<size_t>(combWritePos_)] = fbR;
        if (wet > 1.0e-5f) {
            sampR = dcRight_ + acR + wet * (fbR - acR);
        }
    }
    if (!stereo) {
        sampR = sampL;
    }

    combWritePos_ = (combWritePos_ + 1) & kCombMask;
}

int AutoTuner::renderSubBlock(float* outLeft, float* outRight, int count,
                              double liveScale, double timeStretchRatio) noexcept {
    if (!config_.enabled || sample_ == nullptr || count <= 0) {
        return 0;
    }

    const double safeLive = (std::isfinite(liveScale) && liveScale > 0.0) ? liveScale : 1.0;
    const double safeStretch = (std::isfinite(timeStretchRatio) && timeStretchRatio > 0.0)
        ? std::clamp(timeStretchRatio, kMinPitchRatio, kMaxPitchRatio)
        : 1.0;
    const bool useWsola = config_.transientLock || !config_.hasClearTone;
    const double srcHz = lookupSourceHz(timePos_);
    const double pitchRatio = computePitchRatio(srcHz, safeLive);
    const double effectiveSpeed = pitchRatio * rateRatio_;
    selectMipForSpeed(effectiveSpeed);

    // Hoist buffer pointers and region bounds once per sub-block instead of per sample.
    const bool useMip = activeMipIndex_ >= 0 && activeMipIndex_ < static_cast<int>(sample_->mips.size());
    const int decim = useMip ? mipDecimation_ : 1;
    const auto& mipChannels = useMip
        ? sample_->mips[static_cast<size_t>(activeMipIndex_)].channels
        : sample_->channels;
    const int64_t mipTotalLen = static_cast<int64_t>(mipChannels.front().size());
    const float* mipLeft = mipChannels[0].data();
    const float* mipRight = (mipChannels.size() > 1) ? mipChannels[1].data() : mipLeft;
    const double invDecim = 1.0 / static_cast<double>(decim);
    const int64_t mipRegionStart = sampleStart_ / decim;
    const int64_t mipRegionEnd = std::clamp<int64_t>(
        (sampleEnd_ + decim - 1) / decim, mipRegionStart + 1, mipTotalLen);
    const int mipStartFade = (trimStartFadeSamples_ > 0) ? std::max(2, trimStartFadeSamples_ / (decim * 2)) : 0;
    const int mipEndFade = (trimEndFadeSamples_ > 0) ? std::max(2, trimEndFadeSamples_ / (decim * 2)) : 0;

    const auto& fullChannels = sample_->channels;
    const int64_t fullTotalLen = static_cast<int64_t>(fullChannels.front().size());
    const float* fullLeft = fullChannels[0].data();
    const float* fullRight = (fullChannels.size() > 1) ? fullChannels[1].data() : fullLeft;
    const int fullStartFade = (trimStartFadeSamples_ > 0) ? std::max(2, trimStartFadeSamples_ / 2) : 0;
    const int fullEndFade = (trimEndFadeSamples_ > 0) ? std::max(2, trimEndFadeSamples_ / 2) : 0;

    const double cutoffScale = std::min(1.0, 1.0 / std::max(1.0e-6, effectiveSpeed * invDecim));
    const double unityCutoff = std::min(1.0, 1.0 / std::max(1.0e-6, rateRatio_));
    const double periodSrc = (srcHz > 18.0) ? (sampleRate_ / srcHz) : (sampleRate_ / 180.0);
    const double desiredHalfWindow = chooseHalfWindow(srcHz, useWsola);
    const double driftRatio = pitchRatio - safeStretch;
    const double driftMag = std::abs(driftRatio);
    const double signedDir = static_cast<double>(direction_) * (driftRatio >= 0.0 ? 1.0 : -1.0);
    const double timeStep = static_cast<double>(direction_) * rateRatio_ * safeStretch;
    const double grainStep = static_cast<double>(direction_) * effectiveSpeed;

    if (driftMag > 1.0e-4 && !grainsActive_) {
        grainsActive_ = true;
        grainPhase_ = 0.5;
        grains_[0] = { timePos_, desiredHalfWindow };
        grains_[1] = { timePos_, desiredHalfWindow };
        respawnGrain(1, periodSrc, desiredHalfWindow, signedDir, useWsola);
    }

    const double effectiveTargetHz = config_.targetHz * safeLive;
    double targetDelay = (effectiveTargetHz > 10.0) ? (hostSampleRate_ / effectiveTargetHz) : combDelay_;
    while (targetDelay < 4.0) {
        targetDelay *= 2.0;
    }
    while (targetDelay > static_cast<double>(kCombBufferSize - 4)) {
        targetDelay *= 0.5;
    }

    // Roll off harmonic comb smoothly above 1000 Hz (0 by 2000 Hz) so cymbals and hats stay clean.
    float highFreqScale = 1.0f;
    if (effectiveTargetHz > 1000.0) {
        highFreqScale = static_cast<float>(std::clamp((2000.0 - effectiveTargetHz) / 1000.0, 0.0, 1.0));
    }
    const float focusStrength = std::clamp(config_.harmonicFocusStrength, 0.0f, 1.0f) * highFreqScale;
    const float maxWet = 0.60f * focusStrength;
    const float combFeedback = 0.25f + 0.37f * focusStrength;
    const bool useHarmonicComb = config_.harmonicFocus && maxWet > 1.0e-4f && effectiveTargetHz > 10.0;
    const bool stereo = sample_->numChannels() > 1;
    const bool convergingToUnity = grainsActive_ && driftMag <= 1.0e-4;
    const double convergeStep = 1.0 / std::max(32.0, 0.012 * hostSampleRate_);
    const double phaseStep = convergingToUnity
        ? convergeStep
        : std::min(0.25, (driftMag * rateRatio_) / std::max(4.0, 2.0 * desiredHalfWindow));
    const double regionLen = static_cast<double>(std::max<int64_t>(1, sampleEnd_ - sampleStart_));
    const auto wrapPos = [&](double p) noexcept {
        double rel = std::fmod(p - static_cast<double>(sampleStart_), regionLen);
        if (rel < 0.0) {
            rel += regionLen;
        }
        return static_cast<double>(sampleStart_) + rel;
    };

    int rendered = 0;
    for (; rendered < count; ++rendered) {
        bool wrappedSeam = false;
        if (direction_ > 0 && timePos_ >= static_cast<double>(sampleEnd_)) {
            if (!config_.looping) {
                break;
            }
            timePos_ = wrapPos(timePos_);
            wrappedSeam = true;
        }
        if (direction_ < 0 && timePos_ < static_cast<double>(sampleStart_)) {
            if (!config_.looping) {
                break;
            }
            timePos_ = wrapPos(timePos_);
            wrappedSeam = true;
        }
        bool grain0Wrapped = false;
        bool grain1Wrapped = false;
        if (config_.looping && grainsActive_) {
            if (grains_[0].readPos >= static_cast<double>(sampleEnd_) || grains_[0].readPos < static_cast<double>(sampleStart_)) {
                grains_[0].readPos = wrapPos(grains_[0].readPos);
                grain0Wrapped = true;
            }
            if (grains_[1].readPos >= static_cast<double>(sampleEnd_) || grains_[1].readPos < static_cast<double>(sampleStart_)) {
                grains_[1].readPos = wrapPos(grains_[1].readPos);
                grain1Wrapped = true;
            }
        }

        float sampL = 0.0f;
        float sampR = 0.0f;
        bool activeGrainWrapped = false;

        if (!grainsActive_) {
            if (config_.looping) {
                sampleSincEdgeClamped(fullLeft, fullRight, fullTotalLen, timePos_, unityCutoff,
                                      sampleStart_, sampleEnd_, fullStartFade, fullEndFade, sampL, sampR);
            }
            if (!config_.looping) {
                sampleSinc(fullLeft, fullRight, fullTotalLen, timePos_, unityCutoff,
                           sampleStart_, sampleEnd_, fullStartFade, fullEndFade, sampL, sampR);
            }
            grains_[0].readPos = timePos_;
            grains_[1].readPos = timePos_;
        }

        if (grainsActive_) {
            // Correlation-compensated overlap-add (CC-OLA): coherent tones sum linearly (r=1),
            // while uncorrelated chords/noise/drums sum equal-power (r=0) to eliminate -3 dB flutter.
            const float raw0 = lookupHann(grainPhase_);
            const float raw1 = 1.0f - raw0;
            const float invNorm = (grainCorr_ >= 0.99f)
                ? 1.0f
                : (1.0f / std::sqrt(std::max(1.0e-6f, raw0 * raw0 + raw1 * raw1 + 2.0f * grainCorr_ * raw0 * raw1)));
            const float w0 = raw0 * invNorm;
            const float w1 = raw1 * invNorm;
            activeGrainWrapped = (grain0Wrapped && w0 > 0.05f) || (grain1Wrapped && w1 > 0.05f);

            float g0L = 0.0f;
            float g0R = 0.0f;
            float g1L = 0.0f;
            float g1R = 0.0f;
            if (w0 > 1.0e-5f) {
                if (config_.looping) {
                    sampleSincEdgeClamped(mipLeft, mipRight, mipTotalLen, grains_[0].readPos * invDecim, cutoffScale,
                                          mipRegionStart, mipRegionEnd, mipStartFade, mipEndFade, g0L, g0R);
                }
                if (!config_.looping) {
                    sampleSinc(mipLeft, mipRight, mipTotalLen, grains_[0].readPos * invDecim, cutoffScale,
                               mipRegionStart, mipRegionEnd, mipStartFade, mipEndFade, g0L, g0R);
                }
            }
            if (w1 > 1.0e-5f) {
                if (config_.looping) {
                    sampleSincEdgeClamped(mipLeft, mipRight, mipTotalLen, grains_[1].readPos * invDecim, cutoffScale,
                                          mipRegionStart, mipRegionEnd, mipStartFade, mipEndFade, g1L, g1R);
                }
                if (!config_.looping) {
                    sampleSinc(mipLeft, mipRight, mipTotalLen, grains_[1].readPos * invDecim, cutoffScale,
                               mipRegionStart, mipRegionEnd, mipStartFade, mipEndFade, g1L, g1R);
                }
            }
            sampL = w0 * g0L + w1 * g1L;
            sampR = stereo ? (w0 * g0R + w1 * g1R) : sampL;

            // Preserve crisp percussive attack clicks before blending into the tuned body.
            if (transientEndSamples_ > 0 && samplesElapsed_ < transientEndSamples_ + transientBlendSamples_) {
                float rawL = 0.0f;
                float rawR = 0.0f;
                sampleSinc(fullLeft, fullRight, fullTotalLen, timePos_, unityCutoff,
                           sampleStart_, sampleEnd_, fullStartFade, fullEndFade, rawL, rawR);
                const float blend = (samplesElapsed_ <= transientEndSamples_)
                    ? 0.0f
                    : static_cast<float>(samplesElapsed_ - transientEndSamples_)
                        / static_cast<float>(transientBlendSamples_);
                sampL = rawL + blend * (sampL - rawL);
                sampR = stereo ? (rawR + blend * (sampR - rawR)) : sampL;
            }

            const double prevPhase = grainPhase_;
            const double nextTimePos = timePos_ + timeStep;
            grainPhase_ += phaseStep;
            grains_[0].readPos += grainStep;
            grains_[1].readPos += grainStep;

            if (prevPhase < 0.5 && grainPhase_ >= 0.5) {
                if (convergingToUnity) {
                    grains_[1].readPos = nextTimePos;
                    if (std::abs(grains_[0].readPos - nextTimePos) > 4.0) {
                        grainCorr_ = 0.0f;
                    }
                    if (std::abs(grains_[0].readPos - nextTimePos) <= 1.5) {
                        grainsActive_ = false;
                        grainCorr_ = 1.0f;
                    }
                }
                if (!convergingToUnity) {
                    respawnGrain(1, periodSrc, desiredHalfWindow, signedDir, useWsola);
                }
            }
            if (grainPhase_ >= 1.0) {
                grainPhase_ -= std::floor(grainPhase_);
                if (convergingToUnity) {
                    grains_[0].readPos = nextTimePos;
                    if (std::abs(grains_[1].readPos - nextTimePos) > 4.0) {
                        grainCorr_ = 0.0f;
                    }
                    if (std::abs(grains_[1].readPos - nextTimePos) <= 1.5) {
                        grainsActive_ = false;
                        grainCorr_ = 1.0f;
                    }
                }
                if (!convergingToUnity) {
                    respawnGrain(0, periodSrc, desiredHalfWindow, signedDir, useWsola);
                }
            }
        }

        if (useHarmonicComb) {
            combDelay_ += (targetDelay - combDelay_) * delaySmooth_;
            float wet = maxWet;
            if (samplesElapsed_ < transientEndSamples_) {
                wet = 0.0f;
            }
            if (samplesElapsed_ >= transientEndSamples_
                && samplesElapsed_ < transientEndSamples_ + combRampSamples_) {
                const float ramp = static_cast<float>(samplesElapsed_ - transientEndSamples_)
                    / static_cast<float>(combRampSamples_);
                wet = maxWet * ramp;
            }
            processHarmonicFocus(sampL, sampR, stereo, combDelay_, wet, combFeedback);
        }

        // Leaky discontinuity cancellation removes clicks at non-zero loop seams with zero beat drift.
        if ((wrappedSeam || activeGrainWrapped) && samplesElapsed_ > 0) {
            seamDeclickL_ = lastOutL_ - sampL;
            seamDeclickR_ = lastOutR_ - sampR;
        }
        if (std::abs(seamDeclickL_) > 1.0e-6f || std::abs(seamDeclickR_) > 1.0e-6f) {
            sampL += seamDeclickL_;
            sampR += seamDeclickR_;
            seamDeclickL_ *= 0.90f;
            seamDeclickR_ *= 0.90f;
        }
        lastOutL_ = sampL;
        lastOutR_ = stereo ? sampR : sampL;

        outLeft[rendered] = sampL;
        outRight[rendered] = lastOutR_;

        timePos_ += timeStep;
        ++samplesElapsed_;
    }

    return rendered;
}

} // namespace openfruit::engine::dsp
