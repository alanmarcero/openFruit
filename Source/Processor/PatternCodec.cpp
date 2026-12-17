#include "PatternCodec.h"

namespace openfruit::plugin {

juce::ValueTree makePatternState(const engine::Engine& engine) {
    juce::ValueTree patterns { "StepPatterns" };
    for (int track = 0; track < engine::kMaxTracks; ++track) {
        for (int page = 0; page < engine::kNumPages; ++page) {
            for (int index = 0; index < engine::kStepsPerPage; ++index) {
                const auto step = engine.step(track, static_cast<engine::Page>(page), index);
                if (step == engine::StepData {})
                    continue;
                juce::ValueTree child { "Step" };
                child.setProperty("track", track, nullptr);
                child.setProperty("page", page, nullptr);
                child.setProperty("index", index, nullptr);
                child.setProperty("active", step.active, nullptr);
                child.setProperty("velocity", step.velocity, nullptr);
                child.setProperty("tune", step.semitoneOffset, nullptr);
                child.setProperty("probability", step.probability, nullptr);
                child.setProperty("ratchets", step.ratchets, nullptr);
                child.setProperty("timingOffset", step.timingOffset, nullptr);
                child.setProperty("sampleStart", step.sampleStart, nullptr);
                child.setProperty("sampleEnd", step.sampleEnd, nullptr);
                child.setProperty("reverse", step.reverse, nullptr);
                child.setProperty("chokeGroup", step.chokeGroup, nullptr);
                patterns.addChild(child, -1, nullptr);
            }
        }
    }
    return patterns;
}

void restorePatternState(const juce::ValueTree& patterns, engine::Engine& engine) {
    if (!patterns.hasType("StepPatterns"))
        return;

    engine.beginPatternBatch();
    engine.clearPattern();
    for (int i = 0; i < patterns.getNumChildren(); ++i) {
        const auto child = patterns.getChild(i);
        if (!child.hasType("Step"))
            continue;

        const int track = child.getProperty("track", -1);
        const int page = child.getProperty("page", 0);
        const int index = child.getProperty("index", -1);
        if (track < 0 || track >= engine::kMaxTracks || page < 0 || page >= engine::kNumPages
            || index < 0 || index >= engine::kStepsPerPage) {
            continue;
        }

        engine::StepData step;
        step.active = child.getProperty("active", false);
        step.velocity = child.getProperty("velocity", 0.85f);
        step.semitoneOffset = child.getProperty("tune", 0);
        step.probability = child.getProperty("probability", 1.0f);
        step.ratchets = child.getProperty("ratchets", 1);
        step.timingOffset = child.getProperty("timingOffset", 0.0f);
        step.sampleStart = child.getProperty("sampleStart", 0.0f);
        step.sampleEnd = child.getProperty("sampleEnd", 1.0f);
        step.reverse = child.getProperty("reverse", false);
        step.chokeGroup = child.getProperty("chokeGroup", 0);
        engine.setStep(track, static_cast<engine::Page>(page), index, step);
    }
    engine.endPatternBatch();
}

} // namespace openfruit::plugin
