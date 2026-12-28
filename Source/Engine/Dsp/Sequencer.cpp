#include "Sequencer.h"
#include "Engine.h"
#include "Random.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace openfruit::engine {

SongPosition songPositionAt(const SongSections& sections, double ppq) noexcept {
    int totalBars = 0;
    for (const auto& section : sections) {
        totalBars += std::clamp(section.bars, 1, 32);
    }
    const double safePpq = (std::isfinite(ppq) && ppq >= 0.0) ? ppq : 0.0;
    const int barInSong = static_cast<int>(std::floor(safePpq / 4.0)) % totalBars;

    int sectionStart = 0;
    for (int index = 0; index < kNumSections; ++index) {
        const auto& section = sections[static_cast<size_t>(index)];
        const int bars = std::clamp(section.bars, 1, 32);
        if (barInSong < sectionStart + bars) {
            const int bar = barInSong - sectionStart;
            const int rawPage = std::clamp(static_cast<int>(section.page), 0, kNumPages - 1);
            const Page page = (section.fill && bar == bars - 1) ? Page::D : static_cast<Page>(rawPage);
            return { index, bar, page };
        }
        sectionStart += bars;
    }
    const int lastPage = std::clamp(static_cast<int>(sections.back().page), 0, kNumPages - 1);
    return { kNumSections - 1, 0, static_cast<Page>(lastPage) };
}

namespace dsp {

void Sequencer::schedule(const ScheduleContext& context,
                         std::array<int, kMaxTracks>& currentStepOut) noexcept {
    hitCount_ = 0;
    if (context.pattern == nullptr || context.songSections == nullptr
        || context.groove == nullptr || context.trackSettings == nullptr) {
        return;
    }

    const double samplesPerQuarter = context.sampleRate * 60.0 / context.bpm;
    const int accentEvery = std::clamp(context.groove->accentEvery, 2, kStepsPerPage);
    const float accentAmount = std::clamp(context.groove->accentAmount, 0.0f, 1.0f);
    const float humanize = std::clamp(context.groove->humanize, 0.0f, 1.0f);
    const float swing = std::clamp(context.groove->swing, 0.0f, 0.5f);
    bool full = false;

    for (int trackIndex = 0; trackIndex < context.activeTracks && !full; ++trackIndex) {
        const auto& track = (*context.trackSettings)[static_cast<size_t>(trackIndex)];
        const int rateIdx = std::clamp(static_cast<int>(track.rate), 0, static_cast<int>(kStepsPerQuarter.size()) - 1);
        const double stepsPerBeat = kStepsPerQuarter[static_cast<size_t>(rateIdx)];

        const int64_t endStep = static_cast<int64_t>(std::floor(context.ppqEnd * stepsPerBeat));
        const int stepInPage = static_cast<int>((endStep % kStepsPerPage + kStepsPerPage) % kStepsPerPage);
        currentStepOut[static_cast<size_t>(trackIndex)] = stepInPage;

        // Muted, solo-silenced and MIDI Input tracks never trigger new hits or choke other tracks.
        if (track.mute || (context.anySolo && !track.solo) || track.mode == TrackMode::MidiInput) {
            continue;
        }

        int64_t firstStep = static_cast<int64_t>(std::floor(context.ppqStart * stepsPerBeat)) - 2;
        const int64_t lastStep = static_cast<int64_t>(std::ceil(context.ppqEnd * stepsPerBeat)) + 2;
        if (lastStep - firstStep > 256) {
            firstStep = lastStep - 256;
        }

        const double stepDuration = 1.0 / stepsPerBeat;
        for (int64_t absoluteStep = firstStep; absoluteStep <= lastStep && !full; ++absoluteStep) {
            const int patternStep = static_cast<int>((absoluteStep % kStepsPerPage + kStepsPerPage) % kStepsPerPage);
            const double stepStartPpq = static_cast<double>(absoluteStep) / stepsPerBeat;
            const bool useSongPage = context.songMode && std::isfinite(stepStartPpq) && stepStartPpq >= 0.0;
            Page page = context.activePage;
            if (useSongPage) {
                page = songPositionAt(*context.songSections, stepStartPpq).page;
            }
            const auto& step = (*context.pattern)[static_cast<size_t>(trackIndex)][static_cast<size_t>(page)][static_cast<size_t>(patternStep)];
            if (!step.active || step.probability <= 0.0f) {
                continue;
            }

            const uint32_t randomState = mixHash(
                static_cast<uint32_t>(absoluteStep) ^ (static_cast<uint32_t>(trackIndex + 1) * 0x9e3779b9u));
            const float randomValue = static_cast<float>(randomState >> 8) / 16777216.0f;
            if (step.probability < 1.0f && randomValue >= step.probability) {
                continue;
            }

            const double swungOffset = (patternStep % 2 == 1) ? static_cast<double>(swing + track.groove) : 0.0;
            const double stepOffset = static_cast<double>(step.timingOffset) + swungOffset + static_cast<double>(track.nudge);
            // The accent is a gain on top of the velocity, so that a step at full velocity also gets louder.
            const float accentGain = accentAmount > 0.0f && patternStep % accentEvery == 0 ? 1.0f + accentAmount : 1.0f;

            for (int ratchet = 0; ratchet < step.ratchets; ++ratchet) {
                const double baseEventPpq = stepStartPpq
                    + (stepOffset + static_cast<double>(ratchet) / static_cast<double>(step.ratchets)) * stepDuration;
                if (context.ppqStart <= 0.0 && baseEventPpq < -1.0e-9) {
                    continue;
                }

                StepData ratchetStep = step;
                double timingJitterSamples = 0.0;
                float pitchJitterCents = 0.0f;
                if (humanize > 0.0f) {
                    const uint32_t hitSeed = mixHash(randomState ^ (static_cast<uint32_t>(ratchet + 1) * 0x85ebca6bu));
                    const float velGauss = static_cast<float>(clampedUnitGaussian(hitSeed));
                    const double timeGauss = clampedUnitGaussian(hitSeed ^ 0xc2b2ae35u);
                    const float centGauss = static_cast<float>(clampedUnitGaussian(hitSeed ^ 0x27d4eb2fu));
                    ratchetStep.velocity = std::clamp(ratchetStep.velocity + velGauss * 0.25f * humanize, 0.05f, 1.0f);
                    timingJitterSamples = timeGauss * 0.003 * context.sampleRate * static_cast<double>(humanize);
                    pitchJitterCents = centGauss * 12.0f * humanize;
                }

                double exactOffset = (baseEventPpq - context.ppqStart) * samplesPerQuarter + timingJitterSamples;
                if (context.ppqStart <= 0.0 && baseEventPpq >= -1.0e-9 && exactOffset < 0.0) {
                    exactOffset = 0.0;
                }
                const double ceiled = std::ceil(exactOffset - 1.0e-9);
                if (ceiled < 0.0 || ceiled >= static_cast<double>(context.numSamples)) {
                    continue;
                }
                if (hitCount_ >= kMaxScheduledHits) {
                    full = true;
                    break;
                }

                const int offset = static_cast<int>(ceiled);
                const double frac = std::clamp(ceiled - exactOffset, 0.0, 0.999999);
                hits_[hitCount_] = { offset, trackIndex, ratchetStep, frac, pitchJitterCents, hitCount_, accentGain };
                ++hitCount_;
            }
        }
    }

    std::sort(hits_.begin(), hits_.begin() + static_cast<std::ptrdiff_t>(hitCount_),
        [](const ScheduledHit& left, const ScheduledHit& right) {
            if (left.sampleOffset != right.sampleOffset) {
                return left.sampleOffset < right.sampleOffset;
            }
            return left.sequence < right.sequence;
        });
}

} // namespace dsp
} // namespace openfruit::engine
