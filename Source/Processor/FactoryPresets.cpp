#include "FactoryPresets.h"

#include "Parameters.h"

#include <algorithm>
#include <array>

namespace openfruit::plugin {
namespace {

constexpr std::array<const char*, 5> kFactoryPresetNames {
    "Citrus", "Blank", "Syncopated Hats", "Halftime", "Tom Fill"
};

} // namespace

bool isFactoryPresetName(const juce::String& name) {
    return std::ranges::any_of(kFactoryPresetNames, [&name](const char* preset) {
        return name.equalsIgnoreCase(preset);
    });
}

std::vector<std::pair<juce::String, juce::MemoryBlock>> buildFactoryPresets(
    engine::Engine& engine,
    juce::AudioProcessorValueTreeState& apvts,
    const std::function<juce::MemoryBlock(const juce::String& presetName)>& captureNamedState) {
    // Four related phrases: straight floor, syncopated hats, halftime, and a tom fill.
    static constexpr uint16_t kPatterns[4][8] = {
        { 0x1111, 0x1010, 0x1000, 0x5555, 0x4444, 0x0080, 0x0000, 0x0000 },
        { 0x1511, 0x1010, 0x0010, 0x55d5, 0x4044, 0x2080, 0x0800, 0x0000 },
        { 0x0401, 0x0100, 0x0100, 0x5151, 0x0040, 0x2008, 0x0020, 0x8000 },
        { 0x1111, 0x9010, 0x1000, 0x1555, 0x0444, 0x0080, 0x5000, 0xa000 }
    };

    engine.beginPatternBatch();
    for (int page = 0; page < 4; ++page) {
        for (int track = 0; track < 8; ++track) {
            for (int index = 0; index < 16; ++index) {
                if ((kPatterns[page][track] & (1u << index)) == 0)
                    continue;

                float velocity = (index % 2 == 0) ? 0.72f : 0.49f;
                if (index % 4 == 0)
                    velocity = 0.80f;
                if (track == 0)
                    velocity = 0.94f;

                engine::StepData step;
                step.active = true;
                step.velocity = velocity;
                if (track == 3 || track == 4)
                    step.chokeGroup = 1;
                if (page == 3 && track == 1 && index == 15)
                    step.ratchets = 2;

                engine.setStep(track, static_cast<engine::Page>(page), index, step);
            }
        }
    }
    engine.endPatternBatch();

    const auto citrus = captureNamedState(kFactoryPresetNames[0]);

    const auto savedPattern = engine.pattern();
    engine.clearPattern();
    const auto blank = captureNamedState(kFactoryPresetNames[1]);
    engine.setPattern(savedPattern);

    auto withPage = [&](int pageIndex, const char* name) {
        if (auto* parameter = apvts.getParameter(params::kPage))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(static_cast<float>(pageIndex)));
        const auto block = captureNamedState(name);
        if (auto* parameter = apvts.getParameter(params::kPage))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(0.0f));
        return block;
    };

    return {
        { kFactoryPresetNames[0], citrus },
        { kFactoryPresetNames[1], blank },
        { kFactoryPresetNames[2], withPage(1, kFactoryPresetNames[2]) },
        { kFactoryPresetNames[3], withPage(2, kFactoryPresetNames[3]) },
        { kFactoryPresetNames[4], withPage(3, kFactoryPresetNames[4]) }
    };
}

} // namespace openfruit::plugin
