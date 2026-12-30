#include "Track.h"

#include <algorithm>

namespace openfruit::engine::dsp {

void Track::triggerVoice(const SampleData* sample,
                         float velocity,
                         int semitoneOffset,
                         double sampleRate,
                         const TrackSettings& settings,
                         VoiceSettings voiceSettings,
                         double pitchBendRatio) noexcept {
    if (sample == nullptr || !sample->isLoaded) {
        return;
    }

    voiceSettings.lowPassHz = settings.lowPassHz;
    voiceSettings.highPassHz = settings.highPassHz;
    voiceSettings.drive = settings.drive;
    voiceSettings.attackSeconds = settings.attackSeconds;
    voiceSettings.decaySeconds = settings.decaySeconds;
    voiceSettings.sustainLevel = settings.sustain;
    voiceSettings.releaseSeconds = settings.releaseSeconds;

    int chosenIndex = -1;
    for (int offset = 0; offset < kVoicesPerTrack; ++offset) {
        const int candidate = (nextVoiceIndex_ + offset) % kVoicesPerTrack;
        const auto& voice = voices_[static_cast<size_t>(candidate)];
        if (!voice.isPlaying() && !voice.hasActiveTail()) {
            chosenIndex = candidate;
            break;
        }
    }
    if (chosenIndex < 0) {
        for (int offset = 0; offset < kVoicesPerTrack; ++offset) {
            const int candidate = (nextVoiceIndex_ + offset) % kVoicesPerTrack;
            if (!voices_[static_cast<size_t>(candidate)].isPlaying()) {
                chosenIndex = candidate;
                break;
            }
        }
    }
    if (chosenIndex < 0) {
        chosenIndex = nextVoiceIndex_;
    }

    auto& voice = voices_[static_cast<size_t>(chosenIndex)];
    voice.start(sample, velocity, semitoneOffset, settings.tune, sampleRate,
                settings.volume, settings.pan, voiceSettings);
    voice.setPitchBendMultiplier(pitchBendRatio);
    nextVoiceIndex_ = (chosenIndex + 1) % kVoicesPerTrack;
}

void Track::render(float* leftOut, float* rightOut, int numFrames, const TrackSettings& settings,
                   double hostBpm) noexcept {
    for (auto& voice : voices_) {
        if (!voice.isPlaying() && !voice.hasActiveTail()) {
            continue;
        }
        double timeStretch = 1.0;
        const SampleData* sample = voice.samplePtr();
        if (settings.tempoMatch && sample != nullptr
            && std::isfinite(sample->detectedBpm) && sample->detectedBpm > 10.0
            && std::isfinite(hostBpm) && hostBpm > 10.0) {
            timeStretch = std::clamp(hostBpm / sample->detectedBpm, 0.25, 4.0);
        }
        voice.updateFilterSettings(settings.lowPassHz, settings.highPassHz);
        voice.updateLiveSettings(settings.volume, settings.pan, settings.drive, settings.tune, timeStretch);
        voice.renderNextBlock(leftOut, rightOut, numFrames);
    }
}

void Track::stopAll() noexcept {
    for (auto& voice : voices_) {
        voice.stop();
    }
}

void Track::chokeAll() noexcept {
    for (auto& voice : voices_) {
        if (voice.isPlaying()) {
            voice.choke();
        }
    }
}

void Track::chokeGroup(int group) noexcept {
    for (auto& voice : voices_) {
        if (voice.isPlaying() && voice.chokeGroup() == group) {
            voice.choke();
        }
    }
}

void Track::noteOff(int midiNote) noexcept {
    for (auto& voice : voices_) {
        if (!voice.isPlaying()) {
            continue;
        }
        if (midiNote < 0 || voice.midiNote() == midiNote) {
            voice.noteOff();
        }
    }
}

void Track::setPitchBendMultiplier(double ratio) noexcept {
    for (auto& voice : voices_) {
        voice.setPitchBendMultiplier(ratio);
    }
}

bool Track::hasActiveVoices() const noexcept {
    return std::ranges::any_of(voices_, [](const Voice& voice) {
        return voice.isPlaying() || voice.hasActiveTail();
    });
}

} // namespace openfruit::engine::dsp
