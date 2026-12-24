#pragma once

#include "Types.h"

#include <array>
#include <cstddef>
#include <vector>

namespace openfruit::engine::dsp {

struct ScheduledHit {
    int sampleOffset = 0;
    int trackIndex = 0;
    StepData step;
    double subSampleOffset = 0.0;
    float fineTuneCents = 0.0f;
    size_t sequence = 0;
    float accentGain = 1.0f;
};

struct ScheduleContext {
    double ppqStart = 0.0;
    double ppqEnd = 0.0;
    int numSamples = 0;
    double bpm = 120.0;
    double sampleRate = 44100.0;
    int activeTracks = 8;
    bool anySolo = false;
    Page activePage = Page::A;
    bool songMode = false;
    const SongSections* songSections = nullptr;
    const GrooveSettings* groove = nullptr;
    const std::array<TrackSettings, kMaxTracks>* trackSettings = nullptr;
    const Pattern* pattern = nullptr;
};

// Stateless step scheduler writing sorted hits into a pre-allocated buffer (zero audio-thread allocation).
class Sequencer {
public:
    static constexpr size_t kMaxScheduledHits = 4096;

    Sequencer() = default;

    void schedule(const ScheduleContext& context,
                  std::array<int, kMaxTracks>& currentStepOut) noexcept;

    [[nodiscard]] size_t hitCount() const noexcept { return hitCount_; }
    [[nodiscard]] const ScheduledHit& hit(size_t index) const noexcept { return hits_[index]; }

private:
    std::vector<ScheduledHit> hits_ = std::vector<ScheduledHit>(kMaxScheduledHits);
    size_t hitCount_ = 0;
};

} // namespace openfruit::engine::dsp
