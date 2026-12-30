#include "Sample.h"
#include "PitchAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace openfruit::engine {

std::vector<float> analysisMono(const std::vector<std::vector<float>>& channels) {
    if (channels.empty() || channels.front().empty()) {
        return {};
    }

    const size_t numFrames = channels.front().size();
    const size_t numChannels = channels.size();
    std::vector<float> mono(numFrames, 0.0f);

    if (numChannels == 1) {
        std::ranges::transform(channels[0], mono.begin(), [](float value) {
            if (!std::isfinite(value)) return 0.0f;
            return value;
        });
        return mono;
    }

    const float invChannels = 1.0f / static_cast<float>(numChannels);
    double sumSquaresMix = 0.0;
    double sumSquaresCh0 = 0.0;

    for (size_t frame = 0; frame < numFrames; ++frame) {
        float mixSum = 0.0f;
        for (size_t channel = 0; channel < numChannels; ++channel) {
            if (frame < channels[channel].size()) {
                const float sample = channels[channel][frame];
                if (std::isfinite(sample)) mixSum += sample;
            }
        }
        const float mix = mixSum * invChannels;
        const float ch0Raw = channels[0][frame];
        const bool ch0Finite = std::isfinite(ch0Raw);
        const float ch0 = ch0Finite ? ch0Raw : 0.0f;
        mono[frame] = mix;
        sumSquaresMix += static_cast<double>(mix * mix);
        sumSquaresCh0 += static_cast<double>(ch0 * ch0);
    }

    // Out-of-phase stereo cancels in a mono sum, so fall back to channel 0 for pitch analysis.
    if (sumSquaresMix < 0.15 * sumSquaresCh0) {
        std::ranges::transform(channels[0], mono.begin(), [](float value) {
            if (!std::isfinite(value)) return 0.0f;
            return value;
        });
    }

    return mono;
}

float limitPeak(std::vector<std::vector<float>>& channels, double ceiling) {
    if (!(ceiling > 0.0)) {
        return 1.0f;
    }
    float peak = 0.0f;
    for (const auto& channel : channels) {
        for (const float value : channel) {
            if (std::isfinite(value)) {
                peak = std::max(peak, std::abs(value));
            }
        }
    }
    if (peak <= static_cast<float>(ceiling)) {
        return 1.0f;
    }
    const float gain = static_cast<float>(ceiling) / peak;
    for (auto& channel : channels) {
        for (float& value : channel) {
            value *= gain;
        }
    }
    return gain;
}

SamplePtr makeSample(std::string name,
                     std::string sourceLabel,
                     double sampleRate,
                     std::vector<std::vector<float>> channels,
                     const ToneAnalysis* knownTone,
                     double embeddedBpm) {
    if (channels.empty() || channels.front().empty()) {
        return {};
    }

    auto sample = std::make_shared<SampleData>();
    sample->name = std::move(name);
    sample->sourceLabel = std::move(sourceLabel);
    const bool validRate = sampleRate > 0.0 && std::isfinite(sampleRate);
    sample->sampleRate = validRate ? sampleRate : 44100.0;
    sample->channels = std::move(channels);

    const auto mono = analysisMono(sample->channels);
    if (knownTone != nullptr) {
        sample->tone = *knownTone;
    }
    if (knownTone == nullptr) {
        sample->tone = analyzeTone(mono.data(), static_cast<int64_t>(mono.size()), sample->sampleRate);
    }
    sample->pitchContour = analyzePitchContour(mono.data(), static_cast<int64_t>(mono.size()),
                                               sample->sampleRate, sample->tone);
    const std::string bpmLabel = sample->sourceLabel.empty() ? sample->name : sample->sourceLabel;
    sample->pitchContour.filenameKeyPitchClass = estimateKeyFromFilename(bpmLabel);
    sample->detectedBpm = estimateLoopBpm(bpmLabel, mono.data(), static_cast<int64_t>(mono.size()),
                                          sample->sampleRate, embeddedBpm);

    buildMipPyramid(*sample);
    sample->isLoaded = true;
    return sample;
}

SamplePtr makeMissingSample(const std::string& label) {
    const auto slashPos = label.find_last_of("/\\");
    std::string base = label;
    if (slashPos != std::string::npos) {
        base = label.substr(slashPos + 1);
    }
    const auto dotPos = base.find_last_of('.');
    std::string stem = base;
    if (dotPos != std::string::npos && dotPos > 0) {
        stem = base.substr(0, dotPos);
    }

    auto sample = std::make_shared<SampleData>();
    sample->name = "Missing: " + stem;
    sample->sourceLabel.clear();
    sample->isLoaded = false;
    return sample;
}

} // namespace openfruit::engine
