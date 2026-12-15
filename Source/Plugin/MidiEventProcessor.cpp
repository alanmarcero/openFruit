#include "MidiEventProcessor.h"
#include "suite/ExtendedSettings.h"
#include <algorithm>
#include <cmath>

namespace openfruit::plugin {

void processMidiBlock(core::FruitEngine& engine,
                      const juce::MidiBuffer& midiMessages,
                      float* left,
                      float* right,
                      int numSamples,
                      double bpm,
                      double ppqPosition,
                      bool isHostPlaying,
                      double sampleRate,
                      void* ccContext,
                      void (*handleCc)(void*, int, int),
                      const MidiBlockOptions& options) {
    const double effectiveBpm = std::isfinite(bpm) && bpm > 10.0 ? bpm : 120.0;
    const double effectiveSampleRate = std::max(8000.0, sampleRate);
    const double quarterNotesPerSample = effectiveBpm / (effectiveSampleRate * 60.0);
    const auto renderSegment = [&](int start, int end) {
        if (end <= start) return;
        const double segmentPpq = std::isfinite(ppqPosition)
            ? ppqPosition + static_cast<double>(start) * quarterNotesPerSample
            : ppqPosition;
        core::TrackOutputChannels segOutputs{};
        for (size_t t = 0; t < core::kMaxTracks; ++t) {
            if (options.trackOutputs.left[t] != nullptr && options.trackOutputs.right[t] != nullptr) {
                segOutputs.left[t] = options.trackOutputs.left[t] + start;
                segOutputs.right[t] = options.trackOutputs.right[t] + start;
            }
        }
        engine.process(left + start, right + start, end - start, bpm, segmentPpq, isHostPlaying, segOutputs);
    };

    int renderedThrough = 0;
    for (const auto metadata : midiMessages) {
        const int eventOffset = std::clamp(metadata.samplePosition, renderedThrough, numSamples);
        renderSegment(renderedThrough, eventOffset);

        if (metadata.numBytes > 3) {
            renderedThrough = eventOffset;
            continue;
        }
        const auto message = metadata.getMessage();
        const int ch = message.getChannel();
        const bool channelMatches = options.midiChannelFilter == 0 || ch == options.midiChannelFilter;

        if (message.isController()) {
            const int cc = message.getControllerNumber();
            const int val = message.getControllerValue();
            if (cc == 120) {
                engine.panic();
                renderedThrough = eventOffset;
                continue;
            }
            if (cc == 123) {
                engine.allNotesOff();
                renderedThrough = eventOffset;
                continue;
            }
            if (!channelMatches) {
                renderedThrough = eventOffset;
                continue;
            }
            if (cc == 121) {
                engine.setSustain(ch, false);
                engine.setPitchBend(ch, 0.0f);
                if (options.onResetAllControllers != nullptr)
                    options.onResetAllControllers(ccContext);
                renderedThrough = eventOffset;
                continue;
            }
            const bool mapped = (options.isCcMapped != nullptr) && options.isCcMapped(ccContext, cc);
            if (cc == 64 && !mapped) {
                const bool down = (val >= 64) != options.sustainInverted;
                engine.setSustain(ch, down);
                renderedThrough = eventOffset;
                continue;
            }
            if ((cc == 0 || cc == 32) && !mapped && options.onBankSelect != nullptr) {
                options.onBankSelect(ccContext, cc, val);
            }
            if (handleCc != nullptr) {
                handleCc(ccContext, cc, val);
            }
        } else if (channelMatches && message.isNoteOn()) {
            const float vel = suite::shapeCurve01(message.getFloatVelocity(), options.velocityCurve);
            const int note = suite::applyScaleLock(message.getNoteNumber(), options.scaleLockRoot,
                                                   static_cast<suite::ScaleLockType>(options.scaleLockType));
            engine.handleMidiNoteOn(ch, note, vel);
        } else if (channelMatches && message.isNoteOff()) {
            const int note = suite::applyScaleLock(message.getNoteNumber(), options.scaleLockRoot,
                                                   static_cast<suite::ScaleLockType>(options.scaleLockType));
            engine.handleMidiNoteOff(ch, note);
        } else if (channelMatches && message.isPitchWheel()) {
            const float bendNorm = static_cast<float>(message.getPitchWheelValue() - 8192) / 8192.0f;
            engine.setPitchBend(ch, bendNorm * options.pitchBendRangeSemitones);
        } else if (channelMatches && message.isProgramChange()) {
            if (!options.ignoreProgramChange && options.onProgramChange != nullptr)
                options.onProgramChange(ccContext, message.getProgramChangeNumber());
        }

        renderedThrough = eventOffset;
    }

    renderSegment(renderedThrough, numSamples);
}

} // namespace openfruit::plugin
