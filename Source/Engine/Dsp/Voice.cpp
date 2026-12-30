#include "Voice.h"
#include "Resampler.h"
#include "Types.h"

#include <algorithm>
#include <cmath>

namespace openfruit::engine::dsp {

namespace {

constexpr float kPi = 3.14159265358979323846f;

} // namespace

void Voice::start(const SampleData* sample,
                  float velocity,
                  int semitoneOffset,
                  int trackBaseTune,
                  double hostSampleRate,
                  float volumeGain,
                  float pan,
                  const VoiceSettings& settings) noexcept {
    if (sample == nullptr || !sample->isLoaded || hostSampleRate <= 1000.0) {
        stopPrimaryVoice();
        return;
    }
    const int64_t totalFrames = sample->numFrames();
    const int numChannels = sample->numChannels();
    if (totalFrames <= 0 || numChannels <= 0) {
        stopPrimaryVoice();
        return;
    }
    const bool channelsValid = std::ranges::all_of(sample->channels, [totalFrames](const auto& channel) {
        return static_cast<int64_t>(channel.size()) == totalFrames;
    });
    if (!channelsValid) {
        stopPrimaryVoice();
        return;
    }

    if (isPlaying_) {
        choke();
    }

    sample_ = sample;
    hostSampleRate_ = hostSampleRate;
    pitchBendRatio_ = 1.0;

    const float safeStart = std::isfinite(settings.sampleStart) ? settings.sampleStart : 0.0f;
    const float safeEnd = std::isfinite(settings.sampleEnd) ? settings.sampleEnd : 1.0f;
    const int64_t rawStart = static_cast<int64_t>(std::floor(std::clamp(safeStart, 0.0f, 1.0f) * static_cast<float>(totalFrames)));
    const int64_t rawEnd = static_cast<int64_t>(std::ceil(std::clamp(safeEnd, 0.0f, 1.0f) * static_cast<float>(totalFrames)));
    sampleStart_ = std::clamp<int64_t>(rawStart, 0, totalFrames - 1);
    sampleEnd_ = std::clamp<int64_t>(rawEnd, sampleStart_ + 1, totalFrames);
    direction_ = settings.reverse ? -1 : 1;

    const double fineSemitones = (std::isfinite(settings.fineTuneCents) ? static_cast<double>(settings.fineTuneCents) : 0.0) * 0.01;
    const double totalSemitones = std::clamp(
        static_cast<double>(semitoneOffset + trackBaseTune) + fineSemitones, -48.0, 48.0);
    const double basePitchFactor = std::pow(2.0, totalSemitones / 12.0);
    const double sampleRate = (std::isfinite(sample_->sampleRate) && sample_->sampleRate > 0.0) ? sample_->sampleRate : 44100.0;
    speedRatio_ = basePitchFactor * (sampleRate / hostSampleRate);
    rateRatio_ = sampleRate / hostSampleRate;
    semitoneOffset_ = semitoneOffset;
    trackTune_ = trackBaseTune;
    fineSemitones_ = fineSemitones;

    const double rawSubSample = std::isfinite(settings.subSampleOffset) ? settings.subSampleOffset : 0.0;
    const double clampedSubSample = std::clamp(rawSubSample, 0.0, 1.0);
    const double baseStartPos = settings.reverse ? static_cast<double>(sampleEnd_ - 1) : static_cast<double>(sampleStart_);
    readPosition_ = baseStartPos + static_cast<double>(direction_) * clampedSubSample * speedRatio_;

    activeMipIndex_ = -1;
    mipDecimation_ = 1;
    const int64_t regionSpan = sampleEnd_ - sampleStart_;
    for (size_t mipIdx = 0; mipIdx < sample_->mips.size(); ++mipIdx) {
        const auto& mip = sample_->mips[mipIdx];
        if (mip.channels.empty() || mip.channels.front().empty()) {
            continue;
        }
        if (static_cast<double>(mip.decimation) <= speedRatio_ * 1.0001 && regionSpan / mip.decimation >= 8) {
            activeMipIndex_ = static_cast<int>(mipIdx);
            mipDecimation_ = mip.decimation;
        }
    }

    trimStartFadeSamples_ = 0;
    trimEndFadeSamples_ = 0;
    if (regionSpan >= 64) {
        const bool nonZeroStart = sampleStart_ > 0 && std::ranges::any_of(sample_->channels, [this](const auto& ch) {
            return std::abs(ch[static_cast<size_t>(sampleStart_)]) > 1e-5f;
        });
        const bool nonZeroEnd = sampleEnd_ < totalFrames && std::ranges::any_of(sample_->channels, [this](const auto& ch) {
            return std::abs(ch[static_cast<size_t>(sampleEnd_ - 1)]) > 1e-5f;
        });
        const int fadeLen = (speedRatio_ <= 1.5 && regionSpan >= 128) ? 48 : 32;
        if (nonZeroStart) {
            trimStartFadeSamples_ = fadeLen;
        }
        if (nonZeroEnd) {
            trimEndFadeSamples_ = fadeLen;
        }
    }

    timeStretchRatio_ = 1.0;
    baseAutoTune_ = settings.autoTune;
    if (settings.autoTune.enabled) {
        const double rawStretch = settings.autoTune.timeStretchRatio;
        timeStretchRatio_ = (std::isfinite(rawStretch) && rawStretch > 0.0) ? std::clamp(rawStretch, 0.25, 4.0) : 1.0;
        const double initialLiveScale = std::pow(
            2.0, (static_cast<double>(trackBaseTune) + fineSemitones) / 12.0);
        autoTuner_.reset(sample_, sampleStart_, sampleEnd_, direction_, rateRatio_,
                         hostSampleRate_, clampedSubSample, settings.autoTune,
                         initialLiveScale, trimStartFadeSamples_, trimEndFadeSamples_);
        readPosition_ = autoTuner_.timePosition();
        mipDecimation_ = autoTuner_.activeMipDecimation();
    }
    if (!settings.autoTune.enabled) {
        autoTuner_.reset(nullptr, 0, 0, 1, 1.0, hostSampleRate_, 0.0, {}, 1.0, 0, 0);
    }

    chokeGroup_ = std::clamp(settings.chokeGroup, 0, kMaxChokeGroup);
    midiNote_ = settings.midiNote;

    envelope_.reset(settings.attackSeconds, settings.decaySeconds, settings.sustainLevel,
                    settings.releaseSeconds, hostSampleRate_);
    filter_.reset(hostSampleRate_, settings.lowPassHz, settings.highPassHz);
    drive_.reset(settings.drive);

    const float rawVel = std::isfinite(velocity) ? velocity : 0.0f;
    velocityAmp_ = std::clamp(rawVel, 0.0f, 1.0f) * settings.accentGain;
    volume_ = std::isfinite(volumeGain) ? std::max(0.0f, volumeGain) : 0.0f;
    pan_ = std::isfinite(pan) ? std::clamp(pan, -1.0f, 1.0f) : 0.0f;
    gainSmooth_ = 1.0f - std::exp(-1.0f / static_cast<float>(0.005 * hostSampleRate_));
    updateGainTargets();
    gainLeft_ = targetLeft_;
    gainRight_ = targetRight_;
    isPlaying_ = true;
}

void Voice::setPitchBendMultiplier(double ratio) noexcept {
    const double safeRatio = std::isfinite(ratio) ? ratio : 1.0;
    pitchBendRatio_ = std::clamp(safeRatio, 0.25, 4.0);
}

void Voice::updateFilterSettings(float lowPassHz, float highPassHz) noexcept {
    filter_.updateSettings(hostSampleRate_, lowPassHz, highPassHz);
}

void Voice::stopPrimaryVoice() noexcept {
    isPlaying_ = false;
    sample_ = nullptr;
}

void Voice::updateGainTargets() noexcept {
    const float panAngle = (pan_ + 1.0f) * 0.25f * kPi;
    const float totalAmp = velocityAmp_ * volume_;
    targetLeft_ = totalAmp * std::cos(panAngle);
    targetRight_ = totalAmp * std::sin(panAngle);
}

void Voice::updateSpeed() noexcept {
    const double totalSemitones = std::clamp(
        static_cast<double>(semitoneOffset_ + trackTune_) + fineSemitones_, -48.0, 48.0);
    speedRatio_ = std::pow(2.0, totalSemitones / 12.0) * rateRatio_;
}

void Voice::updateLiveSettings(float volume, float pan, float driveAmount, int trackTune,
                               double timeStretchRatio) noexcept {
    if (!isPlaying_) {
        return;
    }
    volume_ = std::isfinite(volume) ? std::max(0.0f, volume) : 0.0f;
    pan_ = std::isfinite(pan) ? std::clamp(pan, -1.0f, 1.0f) : 0.0f;
    updateGainTargets();
    drive_.setAmount(driveAmount);
    if (trackTune != trackTune_) {
        trackTune_ = trackTune;
        updateSpeed();
    }
    if (std::isfinite(timeStretchRatio) && timeStretchRatio > 0.0) {
        timeStretchRatio_ = std::clamp(timeStretchRatio, 0.25, 4.0);
        // If Tempo Match is toggled on while an unaltered loop is already playing, engage the
        // time-stretcher clicklessly at the current readPosition_ (grainPhase_ = 0.5 -> w0 = 1).
        if (!autoTuner_.isActive() && std::abs(timeStretchRatio_ - 1.0) > 1.0e-4 && sample_ != nullptr) {
            AutoTuneConfig liveCfg = baseAutoTune_;
            liveCfg.enabled = true;
            liveCfg.hasClearTone = false;
            liveCfg.useContour = false;
            liveCfg.harmonicFocus = false;
            liveCfg.harmonicFocusStrength = 0.0f;
            liveCfg.transientLock = true;
            liveCfg.manualRatio = std::pow(2.0, static_cast<double>(semitoneOffset_) / 12.0);
            liveCfg.timeStretchRatio = timeStretchRatio_;
            const double liveScale = std::pow(
                2.0, (static_cast<double>(trackTune_) + fineSemitones_) / 12.0) * pitchBendRatio_;
            autoTuner_.reset(sample_, sampleStart_, sampleEnd_, direction_, rateRatio_,
                             hostSampleRate_, 0.0, liveCfg, liveScale,
                             trimStartFadeSamples_, trimEndFadeSamples_, readPosition_);
            mipDecimation_ = autoTuner_.activeMipDecimation();
        }
    }
}

void Voice::stop() noexcept {
    stopPrimaryVoice();
    tailPos_ = 0;
    tailLength_ = 0;
}

void Voice::noteOff() noexcept {
    if (!isPlaying_ || envelope_.isReleasing()) {
        return;
    }
    if (envelope_.rawLevel() <= 1e-6) {
        stopPrimaryVoice();
        return;
    }
    if (!envelope_.hasReleaseTail()) {
        // Release 0 uses the 3 ms raised-cosine shadow tail so MIDI note-offs never click.
        choke();
        return;
    }
    envelope_.startRelease();
}

void Voice::choke() noexcept {
    if (!isPlaying_ || sample_ == nullptr || sample_->numFrames() <= 0) {
        stopPrimaryVoice();
        return;
    }

    const int fadeFrames = std::clamp(static_cast<int>(std::round(0.003 * hostSampleRate_)), 16, kMaxShadowTailFrames);
    const int remainingOld = std::max(0, tailLength_ - tailPos_);
    const int newTailLen = std::max(remainingOld, fadeFrames);

    for (int idx = 0; idx < remainingOld; ++idx) {
        tailLeft_[static_cast<size_t>(idx)] = tailLeft_[static_cast<size_t>(tailPos_ + idx)];
        tailRight_[static_cast<size_t>(idx)] = tailRight_[static_cast<size_t>(tailPos_ + idx)];
    }
    std::fill(tailLeft_.begin() + remainingOld, tailLeft_.begin() + newTailLen, 0.0f);
    std::fill(tailRight_.begin() + remainingOld, tailRight_.begin() + newTailLen, 0.0f);

    // Temporarily clear active tail indices so renderNextBlock adds the choke fade directly into tail buffers.
    tailPos_ = 0;
    tailLength_ = 0;
    chokeFadeFrames_ = fadeFrames;
    renderNextBlock(tailLeft_.data(), tailRight_.data(), fadeFrames);
    chokeFadeFrames_ = 0;

    stopPrimaryVoice();
    tailPos_ = 0;
    tailLength_ = newTailLen;
}

void Voice::renderNextBlock(float* leftOut, float* rightOut, int numFrames) noexcept {
    if (numFrames <= 0) {
        return;
    }

    if (tailPos_ < tailLength_) {
        const int tailCount = std::min(numFrames, tailLength_ - tailPos_);
        for (int frame = 0; frame < tailCount; ++frame) {
            leftOut[frame] += tailLeft_[static_cast<size_t>(tailPos_ + frame)];
            rightOut[frame] += tailRight_[static_cast<size_t>(tailPos_ + frame)];
        }
        tailPos_ += tailCount;
        if (tailPos_ >= tailLength_) {
            tailPos_ = 0;
            tailLength_ = 0;
        }
    }

    if (!isPlaying_ || sample_ == nullptr || sample_->numFrames() <= 0) {
        return;
    }

    const bool useMip = activeMipIndex_ >= 0 && activeMipIndex_ < static_cast<int>(sample_->mips.size());
    const auto& activeChannels = useMip ? sample_->mips[static_cast<size_t>(activeMipIndex_)].channels : sample_->channels;
    const int64_t totalLength = static_cast<int64_t>(activeChannels.front().size());
    const int numChannels = static_cast<int>(activeChannels.size());
    const float* leftBuf = activeChannels[0].data();
    const float* rightBuf = leftBuf;
    if (numChannels > 1) {
        rightBuf = activeChannels[1].data();
    }

    const double invDecim = 1.0 / static_cast<double>(mipDecimation_);
    const double effectiveSpeed = speedRatio_ * pitchBendRatio_;
    const double mipSpeedRatio = effectiveSpeed * invDecim;
    const double cutoffScale = std::min(1.0, 1.0 / std::max(1e-6, mipSpeedRatio));
    const int64_t mipRegionStart = sampleStart_ / mipDecimation_;
    const int64_t mipRegionEnd = std::clamp<int64_t>(
        (sampleEnd_ + mipDecimation_ - 1) / mipDecimation_, mipRegionStart + 1, totalLength);

    int mipStartFade = 0;
    if (trimStartFadeSamples_ > 0) {
        mipStartFade = std::max(2, trimStartFadeSamples_ / (mipDecimation_ * 2));
    }
    int mipEndFade = 0;
    if (trimEndFadeSamples_ > 0) {
        mipEndFade = std::max(2, trimEndFadeSamples_ / (mipDecimation_ * 2));
    }

    const bool gainSettled = std::abs(targetLeft_ - gainLeft_) <= 1.0e-6f
                          && std::abs(targetRight_ - gainRight_) <= 1.0e-6f;
    if (gainSettled) {
        gainLeft_ = targetLeft_;
        gainRight_ = targetRight_;
    }

    // Direct unity-pitch WAV playback fast path when pitch-lock, filters, drive, fades, and envelope ramps are inactive.
    if (!autoTuner_.isActive() && direction_ > 0 && chokeFadeFrames_ == 0 && gainSettled
        && trimStartFadeSamples_ == 0 && trimEndFadeSamples_ == 0
        && filter_.isBypassed() && !drive_.isActive() && envelope_.isConstantSustain()
        && std::abs(mipSpeedRatio - 1.0) <= 1.0e-7) {
        const double mipPos = readPosition_ * invDecim;
        const int64_t startIdx = static_cast<int64_t>(std::floor(mipPos));
        if (mipPos - static_cast<double>(startIdx) <= 1.0e-7 && startIdx >= mipRegionStart && sampleEnd_ > 0) {
            const int64_t endLimit = std::min<int64_t>(mipRegionEnd, (sampleEnd_ - 1) / mipDecimation_ + 1);
            const int span = static_cast<int>(std::min<int64_t>(numFrames, std::max<int64_t>(0, endLimit - startIdx)));
            if (span > 0) {
                const float envGain = envelope_.level();
                const float totalL = gainLeft_ * envGain;
                const float totalR = gainRight_ * envGain;
                const float* srcL = leftBuf + startIdx;
                const float* srcR = rightBuf + startIdx;
                for (int i = 0; i < span; ++i) {
                    leftOut[i] += srcL[i] * totalL;
                    rightOut[i] += srcR[i] * totalR;
                }
                filter_.primeBypassedLpf(srcL[span - 1], srcR[span - 1]);
                readPosition_ += effectiveSpeed * static_cast<double>(span);
                if (readPosition_ >= static_cast<double>(sampleEnd_)) {
                    stopPrimaryVoice();
                    return;
                }
                if (span == numFrames) {
                    return;
                }
                leftOut += span;
                rightOut += span;
                numFrames -= span;
            }
        }
    }

    int frame = 0;
    const bool useAutoTune = autoTuner_.isActive();
    const double signedStep = (useAutoTune ? (rateRatio_ * timeStretchRatio_) : effectiveSpeed)
        * static_cast<double>(direction_);
    const double mipStep = signedStep * invDecim;
    const double autoTuneLiveScale = useAutoTune
        ? std::pow(2.0, (static_cast<double>(trackTune_) + fineSemitones_) / 12.0) * pitchBendRatio_
        : 1.0;
    std::array<float, SvfFilter::kSubBlockSize> subL {};
    std::array<float, SvfFilter::kSubBlockSize> subR {};

    while (frame < numFrames && isPlaying_) {
        if ((direction_ > 0 && readPosition_ >= static_cast<double>(sampleEnd_))
            || (direction_ < 0 && readPosition_ < static_cast<double>(sampleStart_))
            || envelope_.isFinished()) {
            stopPrimaryVoice();
            break;
        }

        int subCount = std::min(numFrames - frame, SvfFilter::kSubBlockSize);
        if (useAutoTune) {
            subCount = autoTuner_.renderSubBlock(subL.data(), subR.data(), subCount,
                                                 autoTuneLiveScale, timeStretchRatio_);
            mipDecimation_ = autoTuner_.activeMipDecimation();
            if (subCount <= 0) {
                stopPrimaryVoice();
                break;
            }
        }
        if (!useAutoTune) {
            if (direction_ > 0) {
                const double remSamples = static_cast<double>(sampleEnd_) - readPosition_;
                const int maxValid = static_cast<int>(std::ceil(remSamples / effectiveSpeed));
                subCount = std::clamp(std::min(subCount, maxValid), 1, SvfFilter::kSubBlockSize);
            }
            if (direction_ < 0) {
                const double remSamples = readPosition_ - static_cast<double>(sampleStart_);
                const int maxValid = static_cast<int>(std::floor(remSamples / effectiveSpeed)) + 1;
                subCount = std::clamp(std::min(subCount, maxValid), 1, SvfFilter::kSubBlockSize);
            }

            sampleSincBatch(leftBuf, rightBuf, totalLength, readPosition_ * invDecim, mipStep, subCount,
                            cutoffScale, mipRegionStart, mipRegionEnd, mipStartFade, mipEndFade,
                            subL.data(), subR.data());
        }
        const auto filterCoeffs = filter_.advanceSubBlock();

        for (int s = 0; s < subCount; ++s, ++frame) {
            if ((direction_ > 0 && readPosition_ >= static_cast<double>(sampleEnd_))
                || (direction_ < 0 && readPosition_ < static_cast<double>(sampleStart_))
                || envelope_.isFinished()) {
                stopPrimaryVoice();
                break;
            }

            float sampL = subL[static_cast<size_t>(s)];
            float sampR = subR[static_cast<size_t>(s)];

            if (trimStartFadeSamples_ > 0) {
                const double distStart = readPosition_ - static_cast<double>(sampleStart_);
                if (distStart < static_cast<double>(trimStartFadeSamples_)) {
                    const float phase = static_cast<float>(std::clamp(
                        distStart / static_cast<double>(trimStartFadeSamples_), 0.0, 1.0));
                    const float trimGain = 0.5f * (1.0f - std::cos(kPi * phase));
                    sampL *= trimGain;
                    sampR *= trimGain;
                }
            }
            if (trimEndFadeSamples_ > 0) {
                const double distEnd = static_cast<double>(sampleEnd_ - 1) - readPosition_;
                if (distEnd < static_cast<double>(trimEndFadeSamples_)) {
                    const float phase = static_cast<float>(std::clamp(
                        distEnd / static_cast<double>(trimEndFadeSamples_), 0.0, 1.0));
                    const float trimGain = 0.5f * (1.0f - std::cos(kPi * phase));
                    sampL *= trimGain;
                    sampR *= trimGain;
                }
            }

            if (numChannels == 1) {
                filter_.processSampleMono(filterCoeffs, sampL);
                if (drive_.isActive()) {
                    drive_.processMono(sampL);
                }
                sampR = sampL;
            }
            if (numChannels > 1) {
                filter_.processSample(filterCoeffs, sampL, sampR);
                if (drive_.isActive()) {
                    drive_.process(sampL, sampR);
                }
            }

            float ampEnvelope = envelope_.level();
            if (chokeFadeFrames_ > 0) {
                const float fadePhase = static_cast<float>(frame + 1) / static_cast<float>(chokeFadeFrames_);
                ampEnvelope *= 0.5f * (1.0f + std::cos(kPi * fadePhase));
            }

            if (!gainSettled) {
                gainLeft_ += (targetLeft_ - gainLeft_) * gainSmooth_;
                gainRight_ += (targetRight_ - gainRight_) * gainSmooth_;
            }
            leftOut[frame] += sampL * gainLeft_ * ampEnvelope;
            rightOut[frame] += sampR * gainRight_ * ampEnvelope;

            readPosition_ += signedStep;
            envelope_.advance();
            if ((direction_ > 0 && readPosition_ >= static_cast<double>(sampleEnd_))
                || (direction_ < 0 && readPosition_ < static_cast<double>(sampleStart_))
                || envelope_.isFinished()) {
                stopPrimaryVoice();
                break;
            }
        }
    }
}

} // namespace openfruit::engine::dsp
