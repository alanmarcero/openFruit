#include "MidiInput.h"

#include "suite/ExtendedSettings.h"

#include <algorithm>
#include <cmath>

namespace openfruit::plugin {
namespace {

void renderSegment(engine::Engine& engine,
                   float* left,
                   float* right,
                   int start,
                   int end,
                   double bpm,
                   double ppqPosition,
                   bool isHostPlaying,
                   double quarterNotesPerSample,
                   const MidiBlockOptions& options) {
    if (end <= start)
        return;

    const bool monoChunked = (options.monoScratchRight != nullptr && options.monoScratchCapacity > 0);
    int pos = start;
    while (pos < end) {
        int chunk = end - pos;
        if (monoChunked)
            chunk = std::min(chunk, options.monoScratchCapacity);
        double segmentPpq = ppqPosition;
        if (std::isfinite(ppqPosition))
            segmentPpq = ppqPosition + static_cast<double>(pos) * quarterNotesPerSample;

        engine::TrackOutputs segOutputs {};
        for (size_t t = 0; t < engine::kMaxTracks; ++t) {
            if (options.trackOutputs.left[t] != nullptr && options.trackOutputs.right[t] != nullptr) {
                segOutputs.left[t] = options.trackOutputs.left[t] + pos;
                segOutputs.right[t] = options.trackOutputs.right[t] + pos;
            }
        }

        const engine::Transport transport { bpm, segmentPpq, isHostPlaying };
        if (monoChunked) {
            std::fill_n(options.monoScratchRight, static_cast<size_t>(chunk), 0.0f);
            engine.process(left + pos, options.monoScratchRight, chunk, transport, segOutputs);
            for (int i = 0; i < chunk; ++i)
                left[pos + i] = 0.5f * (left[pos + i] + options.monoScratchRight[i]);
            pos += chunk;
            continue;
        }

        engine.process(left + pos, right + pos, chunk, transport, segOutputs);
        pos += chunk;
    }
}

} // namespace

void processMidiBlock(engine::Engine& engine,
                      const juce::MidiBuffer& midiMessages,
                      float* left,
                      float* right,
                      int numSamples,
                      double bpm,
                      double ppqPosition,
                      bool isHostPlaying,
                      double sampleRate,
                      const MidiBlockOptions& options) {
    double effectiveBpm = 120.0;
    if (std::isfinite(bpm) && bpm > 10.0)
        effectiveBpm = bpm;
    const double effectiveSampleRate = std::max(8000.0, sampleRate);
    const double quarterNotesPerSample = effectiveBpm / (effectiveSampleRate * 60.0);

    int renderedThrough = 0;
    for (const auto metadata : midiMessages) {
        const int eventOffset = std::clamp(metadata.samplePosition, renderedThrough, numSamples);
        renderSegment(engine, left, right, renderedThrough, eventOffset,
                      bpm, ppqPosition, isHostPlaying, quarterNotesPerSample, options);
        renderedThrough = eventOffset;

        if (metadata.numBytes > 3)
            continue;

        const auto message = metadata.getMessage();
        const int ch = message.getChannel();
        const bool channelMatches = options.midiChannelFilter == 0 || ch == options.midiChannelFilter;

        if (message.isController()) {
            const int cc = message.getControllerNumber();
            const int val = message.getControllerValue();
            // CC 120 (All Sound Off) and CC 123 (All Notes Off) act across all channels.
            if (cc == 120) {
                engine.panic();
                continue;
            }
            if (cc == 123) {
                engine.allNotesOff();
                continue;
            }
            if (!channelMatches)
                continue;
            if (cc == 121) {
                engine.setSustain(ch, false);
                engine.setPitchBend(ch, 0.0f);
                if (options.onResetAllControllers != nullptr)
                    options.onResetAllControllers(options.context);
                continue;
            }
            const bool mapped = (options.isCcMapped != nullptr) && options.isCcMapped(options.context, cc);
            if (cc == 64 && !mapped) {
                const bool down = (val >= 64) != options.sustainInverted;
                engine.setSustain(ch, down);
                continue;
            }
            if (options.onCc != nullptr)
                options.onCc(options.context, cc, val);
            continue;
        }

        if (!channelMatches)
            continue;

        if (message.isNoteOn()) {
            const float vel = suite::shapeCurve01(message.getFloatVelocity(), options.velocityCurve);
            const int note = suite::applyScaleLock(message.getNoteNumber(), options.scaleLockRoot,
                                                   static_cast<suite::ScaleLockType>(options.scaleLockType));
            engine.noteOn(ch, note, vel);
            continue;
        }

        if (message.isNoteOff()) {
            const int note = suite::applyScaleLock(message.getNoteNumber(), options.scaleLockRoot,
                                                   static_cast<suite::ScaleLockType>(options.scaleLockType));
            engine.noteOff(ch, note);
            continue;
        }

        if (message.isPitchWheel()) {
            const float bendNorm = static_cast<float>(message.getPitchWheelValue() - 8192) / 8192.0f;
            engine.setPitchBend(ch, bendNorm * options.pitchBendRangeSemitones);
            continue;
        }

        if (message.isProgramChange() && !options.ignoreProgramChange && options.onProgramChange != nullptr)
            options.onProgramChange(options.context, message.getProgramChangeNumber());
    }

    renderSegment(engine, left, right, renderedThrough, numSamples,
                  bpm, ppqPosition, isHostPlaying, quarterNotesPerSample, options);
}

} // namespace openfruit::plugin
