#include "Engine.h"
#include "MasterBus.h"
#include "Sequencer.h"
#include "Track.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

namespace openfruit::engine {

namespace {

constexpr int kManualQueueCapacity = 64;

struct AtomicTrackSettings {
    std::atomic<int> midiChannel { 1 };
    std::atomic<float> volume { 1.0f };
    std::atomic<float> pan { 0.0f };
    std::atomic<int> tune { 0 };
    std::atomic<int> rate { static_cast<int>(StepRate::Sixteenth) };
    std::atomic<float> nudge { 0.0f };
    std::atomic<float> groove { 0.0f };
    std::atomic<bool> mute { false };
    std::atomic<bool> solo { false };
    std::atomic<float> lowPassHz { 20000.0f };
    std::atomic<float> highPassHz { 20.0f };
    std::atomic<float> drive { 0.0f };
    std::atomic<float> attackSeconds { 0.0f };
    std::atomic<float> decaySeconds { 0.0f };
    std::atomic<float> sustain { 1.0f };
    std::atomic<float> releaseSeconds { 0.0f };
    std::atomic<int> targetKey { -1 };
    std::atomic<int> rootNote { -1 };
    std::atomic<int> mode { static_cast<int>(TrackMode::MidiInput) };

    TrackSettings load() const noexcept {
        TrackSettings out;
        out.midiChannel = midiChannel.load(std::memory_order_relaxed);
        out.volume = volume.load(std::memory_order_relaxed);
        out.pan = pan.load(std::memory_order_relaxed);
        out.tune = tune.load(std::memory_order_relaxed);
        out.rate = static_cast<StepRate>(rate.load(std::memory_order_relaxed));
        out.nudge = nudge.load(std::memory_order_relaxed);
        out.groove = groove.load(std::memory_order_relaxed);
        out.mute = mute.load(std::memory_order_relaxed);
        out.solo = solo.load(std::memory_order_relaxed);
        out.lowPassHz = lowPassHz.load(std::memory_order_relaxed);
        out.highPassHz = highPassHz.load(std::memory_order_relaxed);
        out.drive = drive.load(std::memory_order_relaxed);
        out.attackSeconds = attackSeconds.load(std::memory_order_relaxed);
        out.decaySeconds = decaySeconds.load(std::memory_order_relaxed);
        out.sustain = sustain.load(std::memory_order_relaxed);
        out.releaseSeconds = releaseSeconds.load(std::memory_order_relaxed);
        out.targetKey = targetKey.load(std::memory_order_relaxed);
        out.rootNote = rootNote.load(std::memory_order_relaxed);
        out.mode = static_cast<TrackMode>(mode.load(std::memory_order_relaxed));
        return out;
    }
};

// The key on which an Auto-root sample plays at its natural pitch is in octave 3 (C3 = 48, the same
// note names the sample browser shows).
constexpr int kNaturalRootC3 = 48;

struct RootPitch {
    bool hasRoot = false;
    int midiNote = kNaturalRootC3;
    float detuneCancelCents = 0.0f;
};

// Uses the per-track root override when set. On Auto, a clear detected tone keeps its note name but
// moves into octave 3, so a sample never needs a high or low key to sound natural; an unclear tone
// plays naturally on C3 and is never shifted by Key tuning.
RootPitch sampleRootPitch(const SampleData& sample, const TrackSettings& cfg) noexcept {
    if (cfg.rootNote >= 0) {
        return { true, std::clamp(cfg.rootNote, 0, 127), 0.0f };
    }
    if (!sample.tone.hasClearTone) {
        return {};
    }
    const float detuneCancel = std::isfinite(sample.tone.fineDetuneCents)
        ? -std::clamp(sample.tone.fineDetuneCents, -50.0f, 50.0f)
        : 0.0f;
    const int pitchClass = ((sample.tone.midiNote % 12) + 12) % 12;
    return { true, kNaturalRootC3 + pitchClass, detuneCancel };
}

struct ManualHit {
    int track = 0;
    float velocity = 0.85f;
    int semitone = 0;
    bool stop = false; // fade out the track's voices instead of starting one
};

struct RetiredSample {
    SamplePtr sample;
    uint64_t retiredAtGen = 0;
};

struct RetiredPattern {
    std::unique_ptr<const Pattern> pattern;
    uint64_t retiredAtGen = 0;
};

} // namespace

struct Engine::Impl {
    double sampleRate = 44100.0;
    std::array<dsp::Track, kMaxTracks> tracks {};
    std::array<AtomicTrackSettings, kMaxTracks> trackSettings {};
    std::atomic<uint32_t> trackSettingsRev { 1 };
    uint32_t audioSeenSettingsRev = 0;
    std::array<TrackSettings, kMaxTracks> audioSettingsCache {};
    dsp::Sequencer sequencer;
    dsp::MasterBus masterBus;

    std::atomic<int> trackCount { 4 };
    std::atomic<int> activePage { 0 };
    std::atomic<float> swing { 0.0f };
    std::atomic<float> accentAmount { 0.0f };
    std::atomic<int> accentEvery { 4 };
    std::atomic<float> humanize { 0.0f };
    std::atomic<bool> songMode { false };
    std::array<std::atomic<uint32_t>, kNumSections> songSections {};
    std::atomic<float> masterVolume { 1.0f };
    std::atomic<float> outputDb { 0.0f };

    std::atomic<bool> isPlaying { false };
    std::atomic<bool> hostSyncArmed { false };
    std::atomic<bool> manualStart { false };
    std::atomic<bool> followHostTransport { false };
    std::atomic<bool> lastHostPlaying { false };
    bool wasHostPlaying = false;
    bool wasPlaying = false;
    double visualPpq = 0.0;
    double internalPpq = 0.0;
    std::atomic<float> displayBarPhase { 0.0f };
    std::atomic<double> displayPpq { 0.0 };
    std::atomic<double> displayBpm { 120.0 };
    std::atomic<uint32_t> playingSongPos { 0 };
    std::array<std::atomic<int>, kMaxTracks> currentSteps {};
    std::array<std::atomic<float>, kMaxTracks> trackLevels {};

    std::array<bool, 16> sustainDown {};
    std::array<std::array<bool, 128>, 16> sustainHeldNotes {};
    std::array<double, 16> channelPitchBendRatio {
        1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0,
        1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0
    };
    double masterTuningRatio = 1.0;

    std::array<ManualHit, kManualQueueCapacity> manualQueue {};
    std::atomic<int> manualWrite { 0 };
    std::atomic<int> manualRead { 0 };

    // Message-thread owned ownership + lock-free audio-thread raw pointer publication.
    std::array<SamplePtr, kMaxTracks> trackSamples {};
    std::array<SamplePtr, kMaxTracks> auditionSamples {};
    std::array<std::atomic<const SampleData*>, kMaxTracks> liveSamples {};
    std::array<std::atomic<const SampleData*>, kMaxTracks> liveAuditions {};

    Pattern messagePattern {};
    std::unique_ptr<const Pattern> currentPattern;
    std::atomic<const Pattern*> livePattern { nullptr };
    int patternBatchDepth = 0;

    std::atomic<uint64_t> publishGen { 0 };
    std::atomic<uint64_t> audioAckGen { 0 };
    std::array<std::atomic<const SampleData*>, kMaxTracks * kVoicesPerTrack> activeVoiceSamples {};
    std::vector<RetiredSample> retiredSamples;
    std::vector<RetiredPattern> retiredPatterns;

    std::vector<float> scratchLeft = std::vector<float>(4096, 0.0f);
    std::vector<float> scratchRight = std::vector<float>(4096, 0.0f);

    Impl() {
        for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
            trackSettings[static_cast<size_t>(trackIdx)].midiChannel.store(trackIdx + 1, std::memory_order_relaxed);
        }
        for (int secIdx = 0; secIdx < kNumSections; ++secIdx) {
            const uint32_t packed = static_cast<uint32_t>(secIdx) | (1u << 8);
            songSections[static_cast<size_t>(secIdx)].store(packed, std::memory_order_relaxed);
        }
        masterBus.prepare(sampleRate);
        updatePlayingSongPosition(0.0);
        publishPattern();
    }

    SongSections loadSongSections() const noexcept {
        SongSections out {};
        for (int secIdx = 0; secIdx < kNumSections; ++secIdx) {
            const uint32_t packed = songSections[static_cast<size_t>(secIdx)].load(std::memory_order_relaxed);
            out[static_cast<size_t>(secIdx)] = SongSection {
                static_cast<Page>(packed & 0xffu),
                static_cast<int>((packed >> 8) & 0xffu),
                ((packed >> 16) & 0x1u) != 0
            };
        }
        return out;
    }

    void updatePlayingSongPosition(double ppq) noexcept {
        const SongSections sections = loadSongSections();
        const double clampedPpq = (std::isfinite(ppq) && ppq >= 0.0) ? ppq : 0.0;
        const SongPosition pos = songPositionAt(sections, clampedPpq);
        const uint32_t packed = static_cast<uint32_t>(pos.section & 0xff)
            | (static_cast<uint32_t>(pos.bar & 0xff) << 8)
            | (static_cast<uint32_t>(static_cast<int>(pos.page) & 0xff) << 16);
        playingSongPos.store(packed, std::memory_order_relaxed);
    }

    void syncActiveVoiceSamples() noexcept {
        for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
            const auto& voices = tracks[static_cast<size_t>(trackIdx)].voices();
            for (int voiceIdx = 0; voiceIdx < kVoicesPerTrack; ++voiceIdx) {
                const size_t flatIdx = static_cast<size_t>(trackIdx * kVoicesPerTrack + voiceIdx);
                const SampleData* ptr = voices[static_cast<size_t>(voiceIdx)].samplePtr();
                if (activeVoiceSamples[flatIdx].load(std::memory_order_relaxed) != ptr) {
                    activeVoiceSamples[flatIdx].store(ptr, std::memory_order_release);
                }
            }
        }
    }

    const SampleData* liveSampleForTrack(int track) const noexcept {
        const auto idx = static_cast<size_t>(track);
        const SampleData* audition = liveAuditions[idx].load(std::memory_order_acquire);
        if (audition != nullptr) {
            return audition;
        }
        return liveSamples[idx].load(std::memory_order_acquire);
    }

    void publishPattern() {
        if (patternBatchDepth > 0) {
            return;
        }
        auto next = std::make_unique<const Pattern>(messagePattern);
        livePattern.store(next.get(), std::memory_order_release);
        const uint64_t gen = publishGen.fetch_add(1, std::memory_order_acq_rel) + 1;
        if (currentPattern != nullptr) {
            retiredPatterns.push_back({ std::move(currentPattern), gen });
        }
        currentPattern = std::move(next);
    }
};

Engine::Engine() : impl_(std::make_unique<Impl>()) {}

Engine::~Engine() = default;

void Engine::prepare(double sampleRate, int maxBlockSize) {
    const double safeRate = std::isfinite(sampleRate) ? sampleRate : 44100.0;
    impl_->sampleRate = std::max(8000.0, safeRate);
    const size_t scratchCapacity = static_cast<size_t>(std::max(4096, maxBlockSize));
    impl_->scratchLeft.assign(scratchCapacity, 0.0f);
    impl_->scratchRight.assign(scratchCapacity, 0.0f);
    impl_->masterBus.setOutputDb(impl_->outputDb.load(std::memory_order_relaxed));
    impl_->masterBus.prepare(impl_->sampleRate);
    reset();
}

void Engine::reset() {
    for (auto& track : impl_->tracks) {
        track.stopAll();
    }
    impl_->masterBus.reset(impl_->masterVolume.load(std::memory_order_relaxed));
    impl_->visualPpq = 0.0;
    impl_->internalPpq = 0.0;
    impl_->displayPpq.store(0.0, std::memory_order_relaxed);
    impl_->displayBarPhase.store(0.0f, std::memory_order_relaxed);
    impl_->displayBpm.store(120.0, std::memory_order_relaxed);
    impl_->updatePlayingSongPosition(0.0);
    impl_->manualStart.store(false, std::memory_order_relaxed);
    impl_->wasHostPlaying = false;
    impl_->wasPlaying = false;
    impl_->sustainDown.fill(false);
    for (auto& held : impl_->sustainHeldNotes) {
        held.fill(false);
    }
    impl_->channelPitchBendRatio.fill(1.0);
    for (auto& stepAtom : impl_->currentSteps) {
        stepAtom.store(0, std::memory_order_relaxed);
    }
    for (auto& levelAtom : impl_->trackLevels) {
        levelAtom.store(0.0f, std::memory_order_relaxed);
    }
    impl_->syncActiveVoiceSamples();
}

void Engine::panic() noexcept {
    for (auto& track : impl_->tracks) {
        track.stopAll();
    }
    impl_->sustainDown.fill(false);
    for (auto& held : impl_->sustainHeldNotes) {
        held.fill(false);
    }
    impl_->channelPitchBendRatio.fill(1.0);
    impl_->masterBus.panic();
    for (auto& levelAtom : impl_->trackLevels) {
        levelAtom.store(0.0f, std::memory_order_relaxed);
    }
    impl_->syncActiveVoiceSamples();
}

void Engine::allNotesOff() noexcept {
    impl_->sustainDown.fill(false);
    for (auto& held : impl_->sustainHeldNotes) {
        held.fill(false);
    }
    for (auto& track : impl_->tracks) {
        track.noteOff(-1);
    }
}

void Engine::process(float* left,
                     float* right,
                     int numSamples,
                     const Transport& transport,
                     const TrackOutputs& trackOutputs) noexcept {
    if (left == nullptr || right == nullptr || numSamples <= 0) {
        return;
    }

    // Snapshot publishGen before reading any atomic sample/pattern pointers so garbage collection
    // can safely prove this block finished using older generations before freeing them.
    const uint64_t seenGen = impl_->publishGen.load(std::memory_order_acquire);

    const double effectiveBpm = (std::isfinite(transport.bpm) && transport.bpm > 10.0) ? transport.bpm : 120.0;
    impl_->displayBpm.store(effectiveBpm, std::memory_order_relaxed);
    impl_->masterBus.setOutputDb(impl_->outputDb.load(std::memory_order_relaxed));

    const uint32_t curSettingsRev = impl_->trackSettingsRev.load(std::memory_order_acquire);
    if (curSettingsRev != impl_->audioSeenSettingsRev) {
        for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
            impl_->audioSettingsCache[static_cast<size_t>(trackIdx)] =
                impl_->trackSettings[static_cast<size_t>(trackIdx)].load();
        }
        impl_->audioSeenSettingsRev = curSettingsRev;
    }
    const auto& settingsSnapshot = impl_->audioSettingsCache;

    if (impl_->manualStart.exchange(false, std::memory_order_acq_rel)) {
        impl_->wasHostPlaying = transport.hostPlaying;
    }
    const bool hostJustStarted = (!impl_->wasHostPlaying && transport.hostPlaying);
    const bool hostJustStopped = (impl_->wasHostPlaying && !transport.hostPlaying);
    impl_->wasHostPlaying = transport.hostPlaying;
    impl_->lastHostPlaying.store(transport.hostPlaying, std::memory_order_relaxed);

    if (impl_->followHostTransport.load(std::memory_order_relaxed)) {
        const bool armed = impl_->hostSyncArmed.load(std::memory_order_acquire);
        impl_->isPlaying.store(armed && transport.hostPlaying, std::memory_order_release);
    } else {
        if (hostJustStopped) {
            impl_->isPlaying.store(false, std::memory_order_release);
        }
        if (!hostJustStopped && hostJustStarted
            && (impl_->isPlaying.load(std::memory_order_acquire)
                || impl_->hostSyncArmed.load(std::memory_order_acquire))) {
            impl_->isPlaying.store(true, std::memory_order_release);
        }
    }

    const bool playing = impl_->isPlaying.load(std::memory_order_acquire);
    // A stopped transport silences the plugin: sounding voices fade out (3 ms) instead of playing to
    // their end. Auditions queued below start after the fade.
    if ((impl_->wasPlaying && !playing) || hostJustStopped) {
        for (auto& track : impl_->tracks) {
            track.chokeAll();
        }
    }
    impl_->wasPlaying = playing;

    int manualReadIdx = impl_->manualRead.load(std::memory_order_relaxed);
    const int manualWriteIdx = impl_->manualWrite.load(std::memory_order_acquire);
    while (manualReadIdx != manualWriteIdx) {
        const ManualHit hit = impl_->manualQueue[static_cast<size_t>(manualReadIdx)];
        manualReadIdx = (manualReadIdx + 1) % kManualQueueCapacity;
        if (hit.track >= 0 && hit.track < kMaxTracks && hit.stop) {
            impl_->tracks[static_cast<size_t>(hit.track)].chokeAll();
        } else if (hit.track >= 0 && hit.track < kMaxTracks) {
            const SampleData* samplePtr = impl_->liveSampleForTrack(hit.track);
            if (samplePtr != nullptr) {
                const auto& trackCfg = settingsSnapshot[static_cast<size_t>(hit.track)];
                const int chIdx = std::clamp(trackCfg.midiChannel, 1, 16) - 1;
                const double combinedPitch = impl_->channelPitchBendRatio[static_cast<size_t>(chIdx)]
                                           * impl_->masterTuningRatio;
                int semitone = hit.semitone;
                dsp::VoiceSettings voiceSettings;
                if (trackCfg.targetKey >= 0 && trackCfg.targetKey < 12) {
                    const auto root = sampleRootPitch(*samplePtr, trackCfg);
                    if (root.hasRoot) {
                        semitone += ((trackCfg.targetKey - (root.midiNote % 12) + 18) % 12) - 6;
                        voiceSettings.fineTuneCents = root.detuneCancelCents;
                    }
                }
                impl_->tracks[static_cast<size_t>(hit.track)].triggerVoice(
                    samplePtr, hit.velocity, semitone, impl_->sampleRate, trackCfg, voiceSettings, combinedPitch);
            }
        }
    }
    impl_->manualRead.store(manualReadIdx, std::memory_order_release);

    const int activeTracks = impl_->trackCount.load(std::memory_order_relaxed);
    bool anySolo = false;
    for (int trackIdx = 0; trackIdx < activeTracks; ++trackIdx) {
        if (settingsSnapshot[static_cast<size_t>(trackIdx)].solo) {
            anySolo = true;
            break;
        }
    }

    const double quarterNotesPerSample = effectiveBpm / (impl_->sampleRate * 60.0);
    double ppqEnd = 0.0;

    std::array<int, kMaxTracks> scheduledCurrentSteps {};
    for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
        scheduledCurrentSteps[static_cast<size_t>(trackIdx)] =
            impl_->currentSteps[static_cast<size_t>(trackIdx)].load(std::memory_order_relaxed);
    }

    size_t scheduledCount = 0;
    if (playing) {
        const bool useHostPpq = transport.hostPlaying && std::isfinite(transport.ppq) && transport.ppq >= 0.0;
        const double ppqStart = useHostPpq ? transport.ppq : impl_->internalPpq;
        ppqEnd = ppqStart + (static_cast<double>(numSamples) * quarterNotesPerSample);

        const SongSections sections = impl_->loadSongSections();
        const GrooveSettings grooveSettings = groove();
        const Pattern* patternPtr = impl_->livePattern.load(std::memory_order_acquire);

        dsp::ScheduleContext scheduleCtx;
        scheduleCtx.ppqStart = ppqStart;
        scheduleCtx.ppqEnd = ppqEnd;
        scheduleCtx.numSamples = numSamples;
        scheduleCtx.bpm = effectiveBpm;
        scheduleCtx.sampleRate = impl_->sampleRate;
        scheduleCtx.activeTracks = activeTracks;
        scheduleCtx.anySolo = anySolo;
        scheduleCtx.activePage = activePage();
        scheduleCtx.songMode = impl_->songMode.load(std::memory_order_relaxed);
        scheduleCtx.songSections = &sections;
        scheduleCtx.groove = &grooveSettings;
        scheduleCtx.trackSettings = &settingsSnapshot;
        scheduleCtx.pattern = patternPtr;
        impl_->sequencer.schedule(scheduleCtx, scheduledCurrentSteps);
        scheduledCount = impl_->sequencer.hitCount();

        for (int trackIdx = 0; trackIdx < activeTracks; ++trackIdx) {
            impl_->currentSteps[static_cast<size_t>(trackIdx)].store(
                scheduledCurrentSteps[static_cast<size_t>(trackIdx)], std::memory_order_relaxed);
        }
        impl_->internalPpq = ppqEnd;
    }

    double songPosPpq = impl_->visualPpq;
    if (transport.hostPlaying || playing) {
        double beatEnd = ppqEnd;
        if (transport.hostPlaying) {
            const double quarter = std::isfinite(transport.ppq) ? transport.ppq : impl_->visualPpq;
            beatEnd = quarter + static_cast<double>(numSamples) * quarterNotesPerSample;
        }
        impl_->visualPpq = beatEnd;
        impl_->displayPpq.store(beatEnd, std::memory_order_relaxed);
        const double bar = beatEnd * 0.25;
        impl_->displayBarPhase.store(static_cast<float>(bar - std::floor(bar)), std::memory_order_relaxed);
        songPosPpq = beatEnd;
    }
    impl_->updatePlayingSongPosition(songPosPpq);

    std::array<float, kMaxTracks> blockPeaks {};
    const int scratchCapacity = static_cast<int>(impl_->scratchLeft.size());

    const auto renderSegment = [&](int segStart, int segEnd) noexcept {
        if (segEnd <= segStart) {
            return;
        }
        for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
            auto& track = impl_->tracks[static_cast<size_t>(trackIdx)];
            if (!track.hasActiveVoices()) {
                continue;
            }
            const auto& cfg = settingsSnapshot[static_cast<size_t>(trackIdx)];
            const bool audible = (trackIdx < activeTracks) && !cfg.mute && !(anySolo && !cfg.solo);
            float* auxL = trackOutputs.left[static_cast<size_t>(trackIdx)];
            float* auxR = trackOutputs.right[static_cast<size_t>(trackIdx)];
            const bool hasAux = (auxL != nullptr && auxR != nullptr);

            int pos = segStart;
            while (pos < segEnd) {
                const int chunkLen = std::min(segEnd - pos, scratchCapacity);
                std::fill(impl_->scratchLeft.begin(), impl_->scratchLeft.begin() + chunkLen, 0.0f);
                std::fill(impl_->scratchRight.begin(), impl_->scratchRight.begin() + chunkLen, 0.0f);
                // Muted/solo-silenced/hidden tracks advance voices into scratch and discard the audio
                // so unmuting never resumes a stale mid-sample voice.
                track.render(impl_->scratchLeft.data(), impl_->scratchRight.data(), chunkLen, cfg);
                if (!audible) {
                    pos += chunkLen;
                    continue;
                }

                float* dstL = hasAux ? (auxL + pos) : (left + pos);
                float* dstR = hasAux ? (auxR + pos) : (right + pos);
                float peak = blockPeaks[static_cast<size_t>(trackIdx)];
                for (int frame = 0; frame < chunkLen; ++frame) {
                    const float sL = impl_->scratchLeft[static_cast<size_t>(frame)];
                    const float sR = impl_->scratchRight[static_cast<size_t>(frame)];
                    peak = std::max(peak, std::max(std::abs(sL), std::abs(sR)));
                    dstL[frame] += sL;
                    dstR[frame] += sR;
                }
                blockPeaks[static_cast<size_t>(trackIdx)] = peak;
                pos += chunkLen;
            }
        }
    };

    int renderPos = 0;
    for (size_t hitIdx = 0; hitIdx < scheduledCount; ++hitIdx) {
        const auto& hit = impl_->sequencer.hit(hitIdx);
        renderSegment(renderPos, hit.sampleOffset);

        const SampleData* samplePtr = impl_->liveSampleForTrack(hit.trackIndex);
        if (samplePtr != nullptr) {
            if (hit.step.chokeGroup > 0) {
                for (auto& track : impl_->tracks) {
                    track.chokeGroup(hit.step.chokeGroup);
                }
            }
            const auto& cfg = settingsSnapshot[static_cast<size_t>(hit.trackIndex)];
            const int chIdx = std::clamp(cfg.midiChannel, 1, 16) - 1;
            const double combinedPitch = impl_->channelPitchBendRatio[static_cast<size_t>(chIdx)]
                                       * impl_->masterTuningRatio;
            dsp::VoiceSettings voiceSettings;
            voiceSettings.sampleStart = hit.step.sampleStart;
            voiceSettings.sampleEnd = hit.step.sampleEnd;
            voiceSettings.reverse = hit.step.reverse;
            voiceSettings.chokeGroup = hit.step.chokeGroup;
            voiceSettings.subSampleOffset = hit.subSampleOffset;
            voiceSettings.fineTuneCents = hit.fineTuneCents;
            voiceSettings.accentGain = hit.accentGain;
            int semitone = hit.step.semitoneOffset;
            if (cfg.targetKey >= 0 && cfg.targetKey < 12) {
                const auto root = sampleRootPitch(*samplePtr, cfg);
                if (root.hasRoot) {
                    semitone += ((cfg.targetKey - (root.midiNote % 12) + 18) % 12) - 6;
                    voiceSettings.fineTuneCents += root.detuneCancelCents;
                }
            }
            impl_->tracks[static_cast<size_t>(hit.trackIndex)].triggerVoice(
                samplePtr, hit.step.velocity, semitone, impl_->sampleRate,
                cfg, voiceSettings, combinedPitch);
        }

        renderPos = hit.sampleOffset;
    }
    renderSegment(renderPos, numSamples);

    bool anyMeterActive = false;
    for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
        if (blockPeaks[static_cast<size_t>(trackIdx)] > 0.0f
            || impl_->trackLevels[static_cast<size_t>(trackIdx)].load(std::memory_order_relaxed) > 1.0e-7f) {
            anyMeterActive = true;
            break;
        }
    }
    if (anyMeterActive) {
        const float meterDecay = std::exp(-static_cast<float>(numSamples) / static_cast<float>(0.150 * impl_->sampleRate));
        for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
            const float prevLevel = impl_->trackLevels[static_cast<size_t>(trackIdx)].load(std::memory_order_relaxed);
            const float nextLevel = std::max(prevLevel * meterDecay, blockPeaks[static_cast<size_t>(trackIdx)]);
            impl_->trackLevels[static_cast<size_t>(trackIdx)].store(nextLevel < 1.0e-7f ? 0.0f : nextLevel, std::memory_order_relaxed);
        }
    }

    impl_->masterBus.process(left, right, numSamples, impl_->masterVolume.load(std::memory_order_relaxed));

    impl_->syncActiveVoiceSamples();
    impl_->audioAckGen.store(seenGen, std::memory_order_release);
}

void Engine::noteOn(int channel1to16, int midiNote, float velocity) noexcept {
    if (channel1to16 < 1 || channel1to16 > 16) {
        return;
    }

    const int chIdx = channel1to16 - 1;
    if (midiNote >= 0 && midiNote < 128) {
        impl_->sustainHeldNotes[static_cast<size_t>(chIdx)][static_cast<size_t>(midiNote)] = false;
    }

    const int activeTracks = impl_->trackCount.load(std::memory_order_relaxed);
    const double combinedPitch = impl_->channelPitchBendRatio[static_cast<size_t>(chIdx)] * impl_->masterTuningRatio;

    for (int trackIdx = 0; trackIdx < activeTracks; ++trackIdx) {
        const TrackSettings cfg = impl_->trackSettings[static_cast<size_t>(trackIdx)].load();
        if (cfg.midiChannel != channel1to16 || cfg.mode != TrackMode::MidiInput) {
            continue;
        }
        const SampleData* samplePtr = impl_->liveSampleForTrack(trackIdx);
        if (samplePtr == nullptr) {
            continue;
        }
        const auto root = sampleRootPitch(*samplePtr, cfg);
        const int semitoneOffset = std::clamp(midiNote - root.midiNote, -48, 48);
        dsp::VoiceSettings voiceSettings;
        voiceSettings.midiNote = midiNote;
        voiceSettings.fineTuneCents = root.detuneCancelCents;
        auto& track = impl_->tracks[static_cast<size_t>(trackIdx)];
        track.triggerVoice(samplePtr, velocity, semitoneOffset, impl_->sampleRate, cfg, voiceSettings, combinedPitch);
        track.setPitchBendMultiplier(combinedPitch);
    }
    impl_->syncActiveVoiceSamples();
}

void Engine::noteOff(int channel1to16, int midiNote) noexcept {
    if (channel1to16 < 1 || channel1to16 > 16 || midiNote < 0 || midiNote > 127) {
        return;
    }
    const int chIdx = channel1to16 - 1;
    if (impl_->sustainDown[static_cast<size_t>(chIdx)]) {
        impl_->sustainHeldNotes[static_cast<size_t>(chIdx)][static_cast<size_t>(midiNote)] = true;
        return;
    }
    for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
        if (impl_->trackSettings[static_cast<size_t>(trackIdx)].midiChannel.load(std::memory_order_relaxed) != channel1to16) {
            continue;
        }
        impl_->tracks[static_cast<size_t>(trackIdx)].noteOff(midiNote);
    }
}

void Engine::setSustain(int channel1to16, bool down) noexcept {
    const int chIdx = std::clamp(channel1to16, 1, 16) - 1;
    if (impl_->sustainDown[static_cast<size_t>(chIdx)] == down) {
        return;
    }
    impl_->sustainDown[static_cast<size_t>(chIdx)] = down;
    if (down) {
        return;
    }
    auto& held = impl_->sustainHeldNotes[static_cast<size_t>(chIdx)];
    for (int note = 0; note < 128; ++note) {
        if (!held[static_cast<size_t>(note)]) {
            continue;
        }
        held[static_cast<size_t>(note)] = false;
        noteOff(channel1to16, note);
    }
}

void Engine::setPitchBend(int channel1to16, float semitones) noexcept {
    const int chIdx = std::clamp(channel1to16, 1, 16) - 1;
    const double safeSemi = std::isfinite(semitones) ? static_cast<double>(semitones) : 0.0;
    const double ratio = std::pow(2.0, std::clamp(safeSemi, -24.0, 24.0) / 12.0);
    impl_->channelPitchBendRatio[static_cast<size_t>(chIdx)] = ratio;
    const double combined = ratio * impl_->masterTuningRatio;
    for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
        if (impl_->trackSettings[static_cast<size_t>(trackIdx)].midiChannel.load(std::memory_order_relaxed) != channel1to16) {
            continue;
        }
        impl_->tracks[static_cast<size_t>(trackIdx)].setPitchBendMultiplier(combined);
    }
}

void Engine::setMasterTuningRatio(double ratio) noexcept {
    const double safeRatio = std::isfinite(ratio) ? ratio : 1.0;
    impl_->masterTuningRatio = std::clamp(safeRatio, 0.5, 2.0);
    for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
        const int ch = impl_->trackSettings[static_cast<size_t>(trackIdx)].midiChannel.load(std::memory_order_relaxed);
        const int chIdx = std::clamp(ch, 1, 16) - 1;
        const double combined = impl_->channelPitchBendRatio[static_cast<size_t>(chIdx)] * impl_->masterTuningRatio;
        impl_->tracks[static_cast<size_t>(trackIdx)].setPitchBendMultiplier(combined);
    }
}

void Engine::triggerTrack(int track, float velocity, int semitoneOffset) noexcept {
    if (track < 0 || track >= kMaxTracks) {
        return;
    }
    const int writeIdx = impl_->manualWrite.load(std::memory_order_relaxed);
    const int nextIdx = (writeIdx + 1) % kManualQueueCapacity;
    if (nextIdx == impl_->manualRead.load(std::memory_order_acquire)) {
        return;
    }
    impl_->manualQueue[static_cast<size_t>(writeIdx)] = { track, velocity, semitoneOffset };
    impl_->manualWrite.store(nextIdx, std::memory_order_release);
}

void Engine::stopTrack(int track) noexcept {
    if (track < 0 || track >= kMaxTracks) {
        return;
    }
    const int writeIdx = impl_->manualWrite.load(std::memory_order_relaxed);
    const int nextIdx = (writeIdx + 1) % kManualQueueCapacity;
    if (nextIdx == impl_->manualRead.load(std::memory_order_acquire)) {
        return;
    }
    impl_->manualQueue[static_cast<size_t>(writeIdx)] = { track, 0.0f, 0, true };
    impl_->manualWrite.store(nextIdx, std::memory_order_release);
}

void Engine::setPlaying(bool playing) noexcept {
    impl_->manualStart.store(playing, std::memory_order_release);
    const bool hostGate = !impl_->followHostTransport.load(std::memory_order_relaxed)
        || impl_->lastHostPlaying.load(std::memory_order_relaxed);
    impl_->isPlaying.store(playing && hostGate, std::memory_order_release);
    impl_->hostSyncArmed.store(playing, std::memory_order_release);
}

void Engine::togglePlaying() noexcept {
    if (impl_->followHostTransport.load(std::memory_order_relaxed)) {
        setPlaying(!isHostSyncArmed());
        return;
    }
    setPlaying(!isPlaying());
}

void Engine::setFollowHostTransport(bool follow) noexcept {
    impl_->followHostTransport.store(follow, std::memory_order_relaxed);
}

bool Engine::isPlaying() const noexcept {
    return impl_->isPlaying.load(std::memory_order_acquire);
}

void Engine::setHostSyncArmed(bool armed) noexcept {
    impl_->hostSyncArmed.store(armed, std::memory_order_release);
}

bool Engine::isHostSyncArmed() const noexcept {
    return impl_->hostSyncArmed.load(std::memory_order_acquire);
}

float Engine::displayBarPhase() const noexcept {
    return impl_->displayBarPhase.load(std::memory_order_relaxed);
}

double Engine::displayPpq() const noexcept {
    return impl_->displayPpq.load(std::memory_order_relaxed);
}

double Engine::displayBpm() const noexcept {
    return impl_->displayBpm.load(std::memory_order_relaxed);
}

void Engine::setTrackCount(int count) noexcept {
    const auto nearest = std::ranges::min_element(kTrackCountChoices, [count](int a, int b) {
        return std::abs(a - count) < std::abs(b - count);
    });
    impl_->trackCount.store(*nearest, std::memory_order_relaxed);
}

int Engine::trackCount() const noexcept {
    return impl_->trackCount.load(std::memory_order_relaxed);
}

void Engine::setActivePage(Page page) noexcept {
    const int clamped = std::clamp(static_cast<int>(page), 0, kNumPages - 1);
    impl_->activePage.store(clamped, std::memory_order_relaxed);
}

Page Engine::activePage() const noexcept {
    return static_cast<Page>(impl_->activePage.load(std::memory_order_relaxed));
}

void Engine::setGroove(const GrooveSettings& groove) noexcept {
    const float safeSwing = std::isfinite(groove.swing) ? groove.swing : 0.0f;
    const float safeAccent = std::isfinite(groove.accentAmount) ? groove.accentAmount : 0.0f;
    const float safeHumanize = std::isfinite(groove.humanize) ? groove.humanize : 0.0f;
    impl_->swing.store(std::clamp(safeSwing, 0.0f, 0.5f), std::memory_order_relaxed);
    impl_->accentAmount.store(std::clamp(safeAccent, 0.0f, 1.0f), std::memory_order_relaxed);
    impl_->accentEvery.store(std::clamp(groove.accentEvery, 2, kStepsPerPage), std::memory_order_relaxed);
    impl_->humanize.store(std::clamp(safeHumanize, 0.0f, 1.0f), std::memory_order_relaxed);
}

GrooveSettings Engine::groove() const noexcept {
    GrooveSettings out;
    out.swing = impl_->swing.load(std::memory_order_relaxed);
    out.accentAmount = impl_->accentAmount.load(std::memory_order_relaxed);
    out.accentEvery = impl_->accentEvery.load(std::memory_order_relaxed);
    out.humanize = impl_->humanize.load(std::memory_order_relaxed);
    return out;
}

void Engine::setSongMode(bool enabled) noexcept {
    impl_->songMode.store(enabled, std::memory_order_relaxed);
}

bool Engine::songMode() const noexcept {
    return impl_->songMode.load(std::memory_order_relaxed);
}

void Engine::setSongSection(int index, SongSection section) noexcept {
    if (index < 0 || index >= kNumSections) {
        return;
    }
    const uint32_t page = static_cast<uint32_t>(std::clamp(static_cast<int>(section.page), 0, kNumPages - 1));
    const uint32_t bars = static_cast<uint32_t>(std::clamp(section.bars, 1, 32));
    const uint32_t fill = section.fill ? 1u : 0u;
    impl_->songSections[static_cast<size_t>(index)].store(page | (bars << 8) | (fill << 16), std::memory_order_relaxed);
}

SongSection Engine::songSection(int index) const noexcept {
    if (index < 0 || index >= kNumSections) {
        return {};
    }
    const uint32_t packed = impl_->songSections[static_cast<size_t>(index)].load(std::memory_order_relaxed);
    return {
        static_cast<Page>(packed & 0xffu),
        static_cast<int>((packed >> 8) & 0xffu),
        ((packed >> 16) & 0x1u) != 0
    };
}

SongSections Engine::songSections() const noexcept {
    return impl_->loadSongSections();
}

void Engine::setMasterVolume(float linearGain) noexcept {
    const float safeGain = std::isfinite(linearGain) ? linearGain : 1.0f;
    impl_->masterVolume.store(std::clamp(safeGain, 0.0f, 2.0f), std::memory_order_relaxed);
}

void Engine::setOutputDb(float decibels) noexcept {
    const float safeDb = std::isfinite(decibels) ? decibels : 0.0f;
    impl_->outputDb.store(std::clamp(safeDb, -24.0f, 12.0f), std::memory_order_relaxed);
}

void Engine::setTrackSettings(int track, const TrackSettings& settings) noexcept {
    if (track < 0 || track >= kMaxTracks) {
        return;
    }
    auto& dst = impl_->trackSettings[static_cast<size_t>(track)];
    const int nextCh = std::clamp(settings.midiChannel, 1, 16);
    const float nextVol = std::max(0.0f, std::isfinite(settings.volume) ? settings.volume : 1.0f);
    const float nextPan = std::clamp(std::isfinite(settings.pan) ? settings.pan : 0.0f, -1.0f, 1.0f);
    const int nextTune = std::clamp(settings.tune, kMinTune, kMaxTune);
    const int nextRate = std::clamp(static_cast<int>(settings.rate), 0, 2);
    const float nextNudge = std::clamp(std::isfinite(settings.nudge) ? settings.nudge : 0.0f, -0.5f, 0.5f);
    const float nextGroove = std::clamp(std::isfinite(settings.groove) ? settings.groove : 0.0f, 0.0f, 0.5f);
    const float nextLpf = std::clamp(std::isfinite(settings.lowPassHz) ? settings.lowPassHz : 20000.0f, 20.0f, 20000.0f);
    const float nextHpf = std::clamp(std::isfinite(settings.highPassHz) ? settings.highPassHz : 20.0f, 20.0f, 20000.0f);
    const float nextDrive = std::clamp(std::isfinite(settings.drive) ? settings.drive : 0.0f, 0.0f, 1.0f);
    const float nextAttack = std::clamp(std::isfinite(settings.attackSeconds) ? settings.attackSeconds : 0.0f, 0.0f, 10.0f);
    const float nextDecay = std::clamp(std::isfinite(settings.decaySeconds) ? settings.decaySeconds : 0.0f, 0.0f, 10.0f);
    const float nextSustain = std::clamp(std::isfinite(settings.sustain) ? settings.sustain : 1.0f, 0.0f, 1.0f);
    const float nextRelease = std::clamp(std::isfinite(settings.releaseSeconds) ? settings.releaseSeconds : 0.0f, 0.0f, 20.0f);
    const int nextKey = std::clamp(settings.targetKey, -1, 11);
    const int nextRoot = std::clamp(settings.rootNote, -1, 127);
    const int nextMode = std::clamp(static_cast<int>(settings.mode), 0, 1);

    const bool unchanged = dst.midiChannel.load(std::memory_order_relaxed) == nextCh
        && dst.volume.load(std::memory_order_relaxed) == nextVol
        && dst.pan.load(std::memory_order_relaxed) == nextPan
        && dst.tune.load(std::memory_order_relaxed) == nextTune
        && dst.rate.load(std::memory_order_relaxed) == nextRate
        && dst.nudge.load(std::memory_order_relaxed) == nextNudge
        && dst.groove.load(std::memory_order_relaxed) == nextGroove
        && dst.mute.load(std::memory_order_relaxed) == settings.mute
        && dst.solo.load(std::memory_order_relaxed) == settings.solo
        && dst.lowPassHz.load(std::memory_order_relaxed) == nextLpf
        && dst.highPassHz.load(std::memory_order_relaxed) == nextHpf
        && dst.drive.load(std::memory_order_relaxed) == nextDrive
        && dst.attackSeconds.load(std::memory_order_relaxed) == nextAttack
        && dst.decaySeconds.load(std::memory_order_relaxed) == nextDecay
        && dst.sustain.load(std::memory_order_relaxed) == nextSustain
        && dst.releaseSeconds.load(std::memory_order_relaxed) == nextRelease
        && dst.targetKey.load(std::memory_order_relaxed) == nextKey
        && dst.rootNote.load(std::memory_order_relaxed) == nextRoot
        && dst.mode.load(std::memory_order_relaxed) == nextMode;
    if (unchanged) {
        return;
    }

    dst.midiChannel.store(nextCh, std::memory_order_relaxed);
    dst.volume.store(nextVol, std::memory_order_relaxed);
    dst.pan.store(nextPan, std::memory_order_relaxed);
    dst.tune.store(nextTune, std::memory_order_relaxed);
    dst.rate.store(nextRate, std::memory_order_relaxed);
    dst.nudge.store(nextNudge, std::memory_order_relaxed);
    dst.groove.store(nextGroove, std::memory_order_relaxed);
    dst.mute.store(settings.mute, std::memory_order_relaxed);
    dst.solo.store(settings.solo, std::memory_order_relaxed);
    dst.lowPassHz.store(nextLpf, std::memory_order_relaxed);
    dst.highPassHz.store(nextHpf, std::memory_order_relaxed);
    dst.drive.store(nextDrive, std::memory_order_relaxed);
    dst.attackSeconds.store(nextAttack, std::memory_order_relaxed);
    dst.decaySeconds.store(nextDecay, std::memory_order_relaxed);
    dst.sustain.store(nextSustain, std::memory_order_relaxed);
    dst.releaseSeconds.store(nextRelease, std::memory_order_relaxed);
    dst.targetKey.store(nextKey, std::memory_order_relaxed);
    dst.rootNote.store(nextRoot, std::memory_order_relaxed);
    dst.mode.store(nextMode, std::memory_order_relaxed);
    impl_->trackSettingsRev.fetch_add(1, std::memory_order_release);
}

TrackSettings Engine::trackSettings(int track) const noexcept {
    if (track < 0 || track >= kMaxTracks) {
        return {};
    }
    return impl_->trackSettings[static_cast<size_t>(track)].load();
}

void Engine::setSample(int track, SamplePtr sample) {
    if (track < 0 || track >= kMaxTracks) {
        return;
    }
    const size_t idx = static_cast<size_t>(track);
    if (sample.get() == impl_->trackSamples[idx].get()) {
        return;
    }
    impl_->liveSamples[idx].store(sample.get(), std::memory_order_release);
    const uint64_t gen = impl_->publishGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (impl_->trackSamples[idx] != nullptr) {
        impl_->retiredSamples.push_back({ std::move(impl_->trackSamples[idx]), gen });
    }
    impl_->trackSamples[idx] = std::move(sample);
}

SamplePtr Engine::sample(int track) const {
    if (track < 0 || track >= kMaxTracks) {
        return nullptr;
    }
    return impl_->trackSamples[static_cast<size_t>(track)];
}

void Engine::setAuditionSample(int track, SamplePtr sample) {
    if (track < 0 || track >= kMaxTracks) {
        return;
    }
    const size_t idx = static_cast<size_t>(track);
    if (sample.get() == impl_->auditionSamples[idx].get()) {
        return;
    }
    impl_->liveAuditions[idx].store(sample.get(), std::memory_order_release);
    const uint64_t gen = impl_->publishGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (impl_->auditionSamples[idx] != nullptr) {
        impl_->retiredSamples.push_back({ std::move(impl_->auditionSamples[idx]), gen });
    }
    impl_->auditionSamples[idx] = std::move(sample);
}

SamplePtr Engine::auditionSample(int track) const {
    if (track < 0 || track >= kMaxTracks) {
        return nullptr;
    }
    return impl_->auditionSamples[static_cast<size_t>(track)];
}

void Engine::clearAuditionSample(int track) {
    setAuditionSample(track, nullptr);
}

void Engine::commitAuditionSample(int track) {
    if (track < 0 || track >= kMaxTracks) {
        return;
    }
    const size_t idx = static_cast<size_t>(track);
    if (impl_->auditionSamples[idx] == nullptr) {
        return;
    }
    SamplePtr committed = std::move(impl_->auditionSamples[idx]);
    SamplePtr oldTrackSample = std::move(impl_->trackSamples[idx]);
    impl_->trackSamples[idx] = committed;
    // Publish the committed sample to liveSamples before clearing liveAuditions so the audio
    // thread never observes a null gap between audition and committed sample.
    impl_->liveSamples[idx].store(committed.get(), std::memory_order_release);
    impl_->liveAuditions[idx].store(nullptr, std::memory_order_release);
    const uint64_t gen = impl_->publishGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (oldTrackSample != nullptr && oldTrackSample.get() != committed.get()) {
        impl_->retiredSamples.push_back({ std::move(oldTrackSample), gen });
    }
}

StepData Engine::step(int track, Page page, int index) const {
    if (track < 0 || track >= kMaxTracks || index < 0 || index >= kStepsPerPage) {
        return {};
    }
    const int pageIdx = std::clamp(static_cast<int>(page), 0, kNumPages - 1);
    return impl_->messagePattern[static_cast<size_t>(track)][static_cast<size_t>(pageIdx)][static_cast<size_t>(index)];
}

void Engine::setStep(int track, Page page, int index, const StepData& step) {
    if (track < 0 || track >= kMaxTracks || index < 0 || index >= kStepsPerPage) {
        return;
    }
    const int pageIdx = std::clamp(static_cast<int>(page), 0, kNumPages - 1);
    impl_->messagePattern[static_cast<size_t>(track)][static_cast<size_t>(pageIdx)][static_cast<size_t>(index)] =
        sanitized(step);
    impl_->publishPattern();
}

Pattern Engine::pattern() const {
    return impl_->messagePattern;
}

void Engine::setPattern(const Pattern& pattern) {
    for (int trackIdx = 0; trackIdx < kMaxTracks; ++trackIdx) {
        for (int pageIdx = 0; pageIdx < kNumPages; ++pageIdx) {
            for (int stepIdx = 0; stepIdx < kStepsPerPage; ++stepIdx) {
                impl_->messagePattern[static_cast<size_t>(trackIdx)][static_cast<size_t>(pageIdx)][static_cast<size_t>(stepIdx)] =
                    sanitized(pattern[static_cast<size_t>(trackIdx)][static_cast<size_t>(pageIdx)][static_cast<size_t>(stepIdx)]);
            }
        }
    }
    impl_->publishPattern();
}

void Engine::clearPattern() {
    impl_->messagePattern = Pattern {};
    impl_->publishPattern();
}

void Engine::beginPatternBatch() noexcept {
    ++impl_->patternBatchDepth;
}

void Engine::endPatternBatch() {
    if (impl_->patternBatchDepth > 0) {
        --impl_->patternBatchDepth;
    }
    if (impl_->patternBatchDepth == 0) {
        impl_->publishPattern();
    }
}

void Engine::collectGarbage() {
    const uint64_t ackedGen = impl_->audioAckGen.load(std::memory_order_acquire);
    std::array<const SampleData*, kMaxTracks * kVoicesPerTrack> activePtrs {};
    for (size_t idx = 0; idx < activePtrs.size(); ++idx) {
        activePtrs[idx] = impl_->activeVoiceSamples[idx].load(std::memory_order_acquire);
    }

    std::erase_if(impl_->retiredSamples, [ackedGen, &activePtrs](const RetiredSample& entry) {
        if (entry.retiredAtGen > ackedGen) {
            return false;
        }
        const SampleData* raw = entry.sample.get();
        return std::ranges::none_of(activePtrs, [raw](const SampleData* active) {
            return active == raw;
        });
    });

    std::erase_if(impl_->retiredPatterns, [ackedGen](const RetiredPattern& entry) {
        return entry.retiredAtGen <= ackedGen;
    });
}

int Engine::currentStep(int track) const noexcept {
    if (track < 0 || track >= kMaxTracks) {
        return 0;
    }
    return impl_->currentSteps[static_cast<size_t>(track)].load(std::memory_order_relaxed);
}

float Engine::trackLevel(int track) const noexcept {
    if (track < 0 || track >= kMaxTracks) {
        return 0.0f;
    }
    return impl_->trackLevels[static_cast<size_t>(track)].load(std::memory_order_relaxed);
}

SongPosition Engine::playingSongPosition() const noexcept {
    const uint32_t packed = impl_->playingSongPos.load(std::memory_order_relaxed);
    return {
        static_cast<int>(packed & 0xffu),
        static_cast<int>((packed >> 8) & 0xffu),
        static_cast<Page>((packed >> 16) & 0xffu)
    };
}

} // namespace openfruit::engine
