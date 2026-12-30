#include "TrackRow.h"
#include "Engine/AudioDecoder.h"
#include "Engine/PitchAnalyzer.h"
#include "FruitLookAndFeel.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace openfruit::editor {

SamplePadButton::SamplePadButton(int trackIdx)
    : PopupButton("Track " + juce::String(trackIdx + 1) + " sample"),
      trackIdx_(trackIdx),
      palette_(getPalette(engine::Theme::CyberpunkNeon)) {
    setTitle("Track " + juce::String(trackIdx + 1) + " sample");
    setTooltip("Click to select and audition. Use < and > (or Left/Right arrows or scroll wheel) to step samples. Double-click to browse.");
    setClickingTogglesState(false);
}

void SamplePadButton::setPalette(const Palette& palette) {
    palette_ = palette;
    repaint();
}

void SamplePadButton::setSample(engine::SamplePtr sample, const juce::String& fallbackName) {
    if (sample_ == sample && (sample != nullptr || getButtonText() == fallbackName))
        return;

    sample_ = std::move(sample);
    thumbPath_.clear();
    isMissing_ = false;

    if (sample_ == nullptr) {
        setButtonText(fallbackName);
        noteBadge_.clear();
        setTooltip("Audition " + fallbackName + " (use < and > or scroll to step samples, double-click to browse)");
        repaint();
        return;
    }

    juce::String displayName = fallbackName;
    if (!sample_->name.empty())
        displayName = sample_->name;
    setButtonText(displayName);

    if (!sample_->isLoaded) {
        isMissing_ = true;
        noteBadge_ = "MISSING";
        setTooltip(displayName + " — sample file could not be loaded. Drop an audio file or double-click to browse.");
        repaint();
        return;
    }

    noteBadge_ = sample_->tone.noteName;
    if (!sample_->tone.hasClearTone)
        noteBadge_ = "~" + noteBadge_;
    setTooltip("Audition " + displayName + "   " + juce::String(engine::formatTone(sample_->tone))
               + " (use < and > or scroll to step samples, double-click to browse)");

    if (!sample_->channels.empty() && !sample_->channels.front().empty()) {
        const auto& ch = sample_->channels.front();
        const size_t total = ch.size();
        constexpr int bins = 64;
        std::vector<float> peaks(bins, 0.0f);
        for (int i = 0; i < bins; ++i) {
            const size_t start = static_cast<size_t>(i) * total / static_cast<size_t>(bins);
            const size_t end = juce::jmax(start + 1, static_cast<size_t>(i + 1) * total / static_cast<size_t>(bins));
            float peak = 0.0f;
            for (size_t s = start; s < end && s < total; ++s)
                peak = juce::jmax(peak, std::abs(ch[s]));
            peaks[static_cast<size_t>(i)] = juce::jmin(1.0f, peak);
        }

        thumbPath_.preallocateSpace(bins * 2 + 4);
        for (int i = 0; i < bins; ++i) {
            const float x = (static_cast<float>(i) + 0.5f) / static_cast<float>(bins);
            const float y = 0.5f - 0.44f * peaks[static_cast<size_t>(i)];
            if (i == 0)
                thumbPath_.startNewSubPath(x, y);
            if (i > 0)
                thumbPath_.lineTo(x, y);
        }
        for (int i = bins - 1; i >= 0; --i) {
            const float x = (static_cast<float>(i) + 0.5f) / static_cast<float>(bins);
            const float y = 0.5f + 0.44f * peaks[static_cast<size_t>(i)];
            thumbPath_.lineTo(x, y);
        }
        thumbPath_.closeSubPath();
    }

    repaint();
}

void SamplePadButton::paintButton(juce::Graphics& g, bool hover, bool down) {
    const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    auto fill = palette_.surfaceWell;
    if (hover)
        fill = palette_.panel;
    if (down)
        fill = palette_.surfaceHover;

    g.setColour(fill);
    g.fillRoundedRectangle(bounds, 5.0f);

    if (!thumbPath_.isEmpty()) {
        const auto waveArea = bounds.reduced(3.0f, 3.0f);
        auto scaled = thumbPath_;
        scaled.applyTransform(juce::AffineTransform::scale(waveArea.getWidth(), waveArea.getHeight())
                                  .translated(waveArea.getX(), waveArea.getY()));
        auto trackAccent = palette_.accentSecondary;
        if (trackIdx_ % 4 < 2)
            trackAccent = palette_.accentPrimary;
        g.setColour(trackAccent.withAlpha(0.22f));
        g.fillPath(scaled);
    }

    const bool hot = hover || hasKeyboardFocus(false);
    const auto borderColour = isMissing_ ? palette_.danger : (hot ? palette_.accentSecondary : palette_.panelEdge);
    g.setColour(borderColour);
    g.drawRoundedRectangle(bounds, 5.0f, isMissing_ ? 1.25f : 1.0f);

    auto inner = getLocalBounds().reduced(6, 2);
    if (noteBadge_.isNotEmpty()) {
        const auto badgeFont = fonts_->mono(9.5f);
        const int maxBadgeW = isMissing_ ? 52 : 34;
        const int badgeW = juce::jlimit(24, maxBadgeW, juce::roundToInt(juce::TextLayout::getStringWidth(badgeFont, noteBadge_)) + 8);
        const auto badge = inner.removeFromRight(badgeW).withSizeKeepingCentre(badgeW, 16).toFloat();
        g.setColour(isMissing_ ? palette_.danger.withAlpha(0.18f) : palette_.panel);
        g.fillRoundedRectangle(badge, 3.0f);
        g.setColour(isMissing_ ? palette_.danger : palette_.accentSecondary);
        g.setFont(badgeFont);
        g.drawText(noteBadge_, badge.toNearestInt(), juce::Justification::centred, false);
        inner.removeFromRight(4);
    }

    g.setColour(isMissing_ ? palette_.danger : palette_.text);
    g.setFont(fonts_->label(13.0f));
    g.drawText(getButtonText(), inner, juce::Justification::centredLeft, true);
}

void SamplePadButton::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) {
    if (!onStep) {
        PopupButton::mouseWheelMove(event, wheel);
        return;
    }
    // A wheel notch is about 0.5 and a trackpad sends many small amounts, so collect them before stepping.
    wheelAccum_ += wheel.isReversed ? -wheel.deltaY : wheel.deltaY;
    constexpr float kStepAmount = 0.15f;
    if (wheelAccum_ >= kStepAmount) {
        wheelAccum_ = 0.0f;
        onStep(-1); // wheel up = earlier in the list
    } else if (wheelAccum_ <= -kStepAmount) {
        wheelAccum_ = 0.0f;
        onStep(1);
    }
}

void SamplePadButton::mouseDoubleClick(const juce::MouseEvent& event) {
    if (event.mods.isPopupMenu() || event.mods.isAltDown())
        return;
    if (onDoubleClick)
        onDoubleClick();
}

TrackRow::TrackRow(int trackIdx, OpenFruitAudioProcessor& processor, ParamRegistry& registry)
    : trackIdx_(trackIdx),
      processor_(processor),
      registry_(registry),
      palette_(getPalette(engine::Theme::CyberpunkNeon)),
      prevSampleBtn_(IconButton::Icon::PrevSample,
                     "Track " + juce::String(trackIdx + 1) + " previous sample",
                     "Load and audition the previous sample for track " + juce::String(trackIdx + 1) + " (Left arrow)"),
      sampleBtn_(trackIdx),
      nextSampleBtn_(IconButton::Icon::NextSample,
                     "Track " + juce::String(trackIdx + 1) + " next sample",
                     "Load and audition the next sample for track " + juce::String(trackIdx + 1) + " (Right arrow)"),
      folderBtn_(IconButton::Icon::Folder, "Browse", "Choose a sample for track " + juce::String(trackIdx + 1)) {

    setTooltip("Right-click the track number to copy, paste, clear or shift this row.");

    const auto muteId = params::trackId(params::TrackParam::Mute, trackIdx_);
    const auto soloId = params::trackId(params::TrackParam::Solo, trackIdx_);
    const auto tempoId = params::trackId(params::TrackParam::TempoMatch, trackIdx_);
    const auto volId = params::trackId(params::TrackParam::Volume, trackIdx_);
    const auto panId = params::trackId(params::TrackParam::Pan, trackIdx_);

    muteBtn_.setTitle("Mute");
    muteBtn_.setTooltip("Mute track " + juce::String(trackIdx_ + 1));
    muteBtn_.getProperties().set(prop::kSmallButton, true);
    muteBtn_.setClickingTogglesState(true);
    if (auto* param = processor_.apvts().getParameter(muteId)) {
        muteBtn_.onClick = [this, param] {
            param->beginChangeGesture();
            param->setValueNotifyingHost(muteBtn_.getToggleState() ? 1.0f : 0.0f);
            param->endChangeGesture();
        };
    }
    bindToggleControl(muteBtn_, processor_, muteId, &registry_);
    addAndMakeVisible(muteBtn_);

    soloBtn_.setTitle("Solo");
    soloBtn_.setTooltip("Solo track " + juce::String(trackIdx_ + 1));
    soloBtn_.getProperties().set(prop::kSmallButton, true);
    soloBtn_.setClickingTogglesState(true);
    if (auto* param = processor_.apvts().getParameter(soloId)) {
        soloBtn_.onClick = [this, param] {
            param->beginChangeGesture();
            param->setValueNotifyingHost(soloBtn_.getToggleState() ? 1.0f : 0.0f);
            param->endChangeGesture();
        };
    }
    bindToggleControl(soloBtn_, processor_, soloId, &registry_);
    addAndMakeVisible(soloBtn_);

    tempoBtn_.setTitle("Tempo match");
    tempoBtn_.setTooltip("Tempo match loop to DAW BPM for track " + juce::String(trackIdx_ + 1));
    tempoBtn_.getProperties().set(prop::kSmallButton, true);
    tempoBtn_.setClickingTogglesState(true);
    if (auto* param = processor_.apvts().getParameter(tempoId)) {
        tempoBtn_.onClick = [this, param] {
            param->beginChangeGesture();
            param->setValueNotifyingHost(tempoBtn_.getToggleState() ? 1.0f : 0.0f);
            param->endChangeGesture();
        };
    }
    bindToggleControl(tempoBtn_, processor_, tempoId, &registry_);
    addAndMakeVisible(tempoBtn_);

    levelKnob_.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    levelKnob_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    levelKnob_.setTitle("Level");
    levelKnob_.setTooltip("Level for track " + juce::String(trackIdx_ + 1));
    levelAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor_.apvts(), volId, levelKnob_);
    bindSliderControl(levelKnob_, processor_, volId, &registry_);
    addAndMakeVisible(levelKnob_);

    panKnob_.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    panKnob_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    panKnob_.setTitle("Pan");
    panKnob_.setTooltip("Pan for track " + juce::String(trackIdx_ + 1));
    panKnob_.getProperties().set(prop::kBipolarKnob, true);
    panAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor_.apvts(), panId, panKnob_);
    bindSliderControl(panKnob_, processor_, panId, &registry_);
    addAndMakeVisible(panKnob_);

    prevSampleBtn_.onClick = [this] { stepSample(-1); };
    addAndMakeVisible(prevSampleBtn_);

    sampleBtn_.onClick = [this] {
        if (onSelectTrack)
            onSelectTrack(trackIdx_);
        processor_.engine().triggerTrack(trackIdx_);
    };
    sampleBtn_.onDoubleClick = [this] {
        if (onOpenBrowser)
            onOpenBrowser(trackIdx_);
    };
    sampleBtn_.onStep = [this](int delta) { stepSample(delta); };
    addAndMakeVisible(sampleBtn_);

    nextSampleBtn_.onClick = [this] { stepSample(1); };
    addAndMakeVisible(nextSampleBtn_);

    folderBtn_.onClick = [this] {
        if (onOpenBrowser)
            onOpenBrowser(trackIdx_);
    };
    addAndMakeVisible(folderBtn_);

    for (int s = 0; s < engine::kStepsPerPage; ++s) {
        auto pad = std::make_unique<StepPad>(trackIdx_, s);
        pad->onToggle = [this, s](bool active) {
            const auto page = editOpen_ ? editPage_ : shownPage_;
            auto step = processor_.engine().step(trackIdx_, page, s);
            step.active = active;
            processor_.engine().setStep(trackIdx_, page, s, step);
        };
        pad->onTuneChange = [this, s](int tune) {
            const auto page = editOpen_ ? editPage_ : shownPage_;
            auto step = processor_.engine().step(trackIdx_, page, s);
            step.semitoneOffset = tune;
            processor_.engine().setStep(trackIdx_, page, s, step);
        };
        pad->onVelocityChange = [this, s](float velocity) {
            const auto page = editOpen_ ? editPage_ : shownPage_;
            auto step = processor_.engine().step(trackIdx_, page, s);
            step.velocity = velocity;
            processor_.engine().setStep(trackIdx_, page, s, step);
        };
        pad->onPaint = [this](int rowX, bool active) { paintRowSteps(rowX, active); };
        pad->onEditBegan = [this, s] {
            paintStep_ = s;
            if (editOpen_)
                return;
            editOpen_ = true;
            editPage_ = shownPage_;
            editBefore_ = plugin::copyRows(processor_.engine(), editPage_, trackIdx_, 1).front();
        };
        pad->onEditEnded = [this] { commitRowEdit(); };
        pad->onSelectStep = [this, s] {
            if (onSelectStep)
                onSelectStep(trackIdx_, s);
        };

        addAndMakeVisible(*pad);
        pads_[static_cast<size_t>(s)] = std::move(pad);
    }
}

TrackRow::~TrackRow() {
    registry_.unregisterControl(&muteBtn_);
    registry_.unregisterControl(&soloBtn_);
    registry_.unregisterControl(&tempoBtn_);
    registry_.unregisterControl(&levelKnob_);
    registry_.unregisterControl(&panKnob_);
}

void TrackRow::setPalette(const Palette& palette) {
    palette_ = palette;
    muteBtn_.setColour(juce::TextButton::buttonOnColourId, palette.danger);
    soloBtn_.setColour(juce::TextButton::buttonOnColourId, palette.accentSecondary);
    tempoBtn_.setColour(juce::TextButton::buttonOnColourId, palette.accentPrimary);
    levelKnob_.setColour(juce::Slider::rotarySliderFillColourId, palette.accentPrimary);
    panKnob_.setColour(juce::Slider::rotarySliderFillColourId, palette.accentSecondary);
    prevSampleBtn_.setPalette(palette);
    sampleBtn_.setPalette(palette);
    nextSampleBtn_.setPalette(palette);
    folderBtn_.setPalette(palette);
    for (auto& pad : pads_)
        pad->setPalette(palette);
    repaint();
}

void TrackRow::updateFromState(engine::Page shownPage, bool selected, bool anySolo) {
    shownPage_ = shownPage;
    if (isSelected_ != selected) {
        isSelected_ = selected;
        repaint();
    }

    const auto& midiCc = processor_.midiCc();
    const bool muted = midiCc.valueFor(params::trackId(params::TrackParam::Mute, trackIdx_)) > 0.5f;
    const bool soloed = midiCc.valueFor(params::trackId(params::TrackParam::Solo, trackIdx_)) > 0.5f;
    const bool tempoMatched = midiCc.valueFor(params::trackId(params::TrackParam::TempoMatch, trackIdx_)) > 0.5f;
    const bool looped = midiCc.valueFor(params::trackId(params::TrackParam::Loop, trackIdx_)) > 0.5f;
    const int tempoMultVal = juce::jlimit(
        0, 2, juce::roundToInt(midiCc.valueFor(params::trackId(params::TrackParam::TempoMult, trackIdx_))));
    muteBtn_.setToggleState(muted, juce::dontSendNotification);
    soloBtn_.setToggleState(soloed, juce::dontSendNotification);
    tempoBtn_.setToggleState(tempoMatched, juce::dontSendNotification);

    const auto& engine = processor_.engine();
    auto activeSample = engine.auditionSample(trackIdx_);
    if (activeSample == nullptr)
        activeSample = engine.sample(trackIdx_);
    sampleBtn_.setSample(activeSample, "Track " + juce::String(trackIdx_ + 1));

    static constexpr std::array<const char*, 3> kMultLabels { "1/2x", "1x", "2x" };
    juce::String tempoTip = "Tempo match loop to DAW BPM for track " + juce::String(trackIdx_ + 1);
    if (activeSample != nullptr && activeSample->isLoaded && activeSample->detectedBpm > 10.0) {
        tempoTip += " (detected " + juce::String(activeSample->detectedBpm, 1) + " BPM";
        if (tempoMultVal != 1) {
            tempoTip += ", " + juce::String(kMultLabels[static_cast<size_t>(tempoMultVal)]) + " speed";
        }
        tempoTip += ")";
    }
    if (looped) {
        tempoTip += " [Loop on]";
    }
    tempoBtn_.setTooltip(tempoTip);

    juce::String silenceNote;
    if (anySolo && !soloed)
        silenceNote = "\nSilent while another track is soloed.";
    if (muted)
        silenceNote = "\nSilent: unmute this track to hear it.";

    levelKnob_.setAlpha(silenceNote.isEmpty() ? 1.0f : 0.4f);
    panKnob_.setAlpha(silenceNote.isEmpty() ? 1.0f : 0.4f);

    auto padNote = silenceNote;
    const bool isMidiInput = midiCc.valueFor(params::trackId(params::TrackParam::Mode, trackIdx_)) > 0.5f;
    const bool isChannels = midiCc.valueFor(params::kMidiRouting) > 0.5f;
    const int assignedOctave = engine::kTrackMidiOctaves[static_cast<size_t>(trackIdx_)];
    const int channel = juce::roundToInt(midiCc.valueFor(params::trackId(params::TrackParam::MidiChannel, trackIdx_)));

    juce::String nextBadge = "Seq";
    bool nextBadgeActive = false;
    juce::String rowTip = "Right-click the track number to copy, paste, clear or shift this row.";

    if (isMidiInput && !isChannels) {
        if (assignedOctave != engine::kNoMidiOctave) {
            const int manualRootVal = juce::roundToInt(
                midiCc.valueFor(params::trackId(params::TrackParam::RootNote, trackIdx_)));
            const int naturalPc = engine::naturalAnchorPitchClass(activeSample.get(), manualRootVal);
            const juce::String naturalKey = juce::String(engine::midiNoteName(naturalPc + 12)).dropLastCharacters(1)
                + juce::String(assignedOctave);
            const juce::String topNote = assignedOctave == 8 ? "G8" : ("B" + juce::String(assignedOctave));
            const juce::String rangeText = "C" + juce::String(assignedOctave) + "-" + topNote;
            nextBadge = "Oct " + juce::String(assignedOctave);
            nextBadgeActive = true;
            padNote = "\nMIDI Input (Octaves): Octave " + juce::String(assignedOctave) + " (" + rangeText
                + ") on any channel plays Track " + juce::String(trackIdx_ + 1)
                + " (natural key " + naturalKey + " plays unaltered). Steps are ignored." + silenceNote;
            rowTip = "Track " + juce::String(trackIdx_ + 1) + " listens to MIDI Octave "
                + juce::String(assignedOctave) + " (" + rangeText + ", natural key " + naturalKey
                + "). Right-click the track number for row menu.";
        }
        if (assignedOctave == engine::kNoMidiOctave) {
            nextBadge = "---";
            nextBadgeActive = false;
            padNote = "\nMIDI Input (Octaves): Tracks 12-16 have no MIDI octave (MIDI covers 11 octaves). "
                      "Switch MIDI INPUT to Channels to trigger this track by MIDI." + silenceNote;
            rowTip = "Track " + juce::String(trackIdx_ + 1)
                + " has no octave slot in Octaves mode. Switch MIDI INPUT to Channels for tracks 12-16.";
        }
    }
    if (isMidiInput && isChannels) {
        const int manualRootVal = juce::roundToInt(
            midiCc.valueFor(params::trackId(params::TrackParam::RootNote, trackIdx_)));
        const int naturalPc = engine::naturalAnchorPitchClass(activeSample.get(), manualRootVal);
        const int naturalOct = (manualRootVal >= 0) ? ((manualRootVal / 12) - 2) : 3;
        const juce::String naturalKey = juce::String(engine::midiNoteName(naturalPc + 12)).dropLastCharacters(1)
            + juce::String(naturalOct);
        nextBadge = "Ch " + juce::String(channel);
        nextBadgeActive = true;
        padNote = "\nMIDI Input (Channels): MIDI notes on channel " + juce::String(channel)
            + " play this track (natural key " + naturalKey + " plays unaltered). The steps are ignored." + silenceNote;
        rowTip = "Track " + juce::String(trackIdx_ + 1) + " listens to MIDI channel " + juce::String(channel)
            + " (natural key " + naturalKey + "). Right-click the track number for row menu.";
    }

    if (nextBadge != midiBadgeText_ || nextBadgeActive != midiBadgeActive_) {
        midiBadgeText_ = nextBadge;
        midiBadgeActive_ = nextBadgeActive;
        repaint(30, 0, 56, getHeight());
    }
    setTooltip(rowTip);

    for (int s = 0; s < engine::kStepsPerPage; ++s) {
        auto& pad = *pads_[static_cast<size_t>(s)];
        pad.setStepData(engine.step(trackIdx_, shownPage_, s));
        pad.setSilencedNote(padNote);
        pad.setSelected(isSelected_ && s == selectedStep_);
    }
}

void TrackRow::setSelectedStep(int stepIdx) {
    if (selectedStep_ == stepIdx)
        return;
    selectedStep_ = stepIdx;
    for (int s = 0; s < engine::kStepsPerPage; ++s)
        pads_[static_cast<size_t>(s)]->setSelected(isSelected_ && s == selectedStep_);
}

void TrackRow::updatePlayhead(int currentStep, bool live) {
    for (int s = 0; s < engine::kStepsPerPage; ++s)
        pads_[static_cast<size_t>(s)]->setPlayheadState(s == currentStep, live);
}

void TrackRow::updateMeter() {
    const float raw = juce::jlimit(0.0f, 1.0f, processor_.engine().trackLevel(trackIdx_));
    float next = juce::jmax(0.0f, meterLevel_ * 0.82f);
    if (raw > meterLevel_)
        next = raw;
    if (next < 0.01f)
        next = 0.0f;
    if (std::abs(next - meterLevel_) > 0.001f) {
        meterLevel_ = next;
        repaint(0, 0, 10, getHeight());
    }
}

void TrackRow::stepSample(int delta) {
    if (onSelectTrack)
        onSelectTrack(trackIdx_);
    if (!processor_.stepSlotSample(trackIdx_, delta))
        return;
    // Hear the new sample at once; the old one must not ring on under it.
    processor_.engine().stopTrack(trackIdx_);
    processor_.engine().triggerTrack(trackIdx_);
    if (onSampleLoaded)
        onSampleLoaded();
}

void TrackRow::tickPadGlows() {
    for (auto& pad : pads_)
        pad->tickGlow();
}

void TrackRow::paintRowSteps(int rowX, bool active) {
    int targetStep = paintStep_;
    for (int s = 0; s < engine::kStepsPerPage; ++s) {
        const auto& pad = *pads_[static_cast<size_t>(s)];
        if (rowX >= pad.getX() && rowX < pad.getRight()) {
            targetStep = s;
            break;
        }
    }
    if (rowX < pads_.front()->getX())
        targetStep = 0;
    if (rowX >= pads_.back()->getRight())
        targetStep = engine::kStepsPerPage - 1;

    auto& engine = processor_.engine();
    const int lo = std::min(paintStep_, targetStep);
    const int hi = std::max(paintStep_, targetStep);
    engine.beginPatternBatch();
    for (int idx = lo; idx <= hi; ++idx) {
        auto step = engine.step(trackIdx_, editPage_, idx);
        step.active = active;
        engine.setStep(trackIdx_, editPage_, idx, step);
        pads_[static_cast<size_t>(idx)]->setStepData(engine.step(trackIdx_, editPage_, idx));
    }
    engine.endPatternBatch();
    paintStep_ = targetStep;
}

void TrackRow::commitRowEdit() {
    if (!editOpen_)
        return;
    editOpen_ = false;
    const auto after = plugin::copyRows(processor_.engine(), editPage_, trackIdx_, 1).front();
    std::vector<plugin::StepChange> changes;
    for (int s = 0; s < engine::kStepsPerPage; ++s) {
        const auto idx = static_cast<size_t>(s);
        if (!(after[idx] == editBefore_[idx]))
            changes.push_back({ trackIdx_, editPage_, s, editBefore_[idx], after[idx] });
    }
    if (!changes.empty() && onStepsEdited)
        onStepsEdited(std::move(changes));
}

void TrackRow::paint(juce::Graphics& g) {
    auto rowFill = palette_.panel;
    if (trackIdx_ % 2 != 0)
        rowFill = palette_.background.interpolatedWith(palette_.panel, 0.40f);
    if (isSelected_)
        rowFill = rowFill.interpolatedWith(palette_.accentPrimary, 0.08f);

    g.fillAll(rowFill);

    const auto stripeBase = trackIdx_ % 4 < 2 ? palette_.accentPrimary : palette_.accentSecondary;
    const float brightness = 0.36f + 0.64f * meterLevel_;
    g.setColour(stripeBase.withMultipliedAlpha(brightness));
    g.fillRoundedRectangle(3.0f, 4.0f, 4.0f, static_cast<float>(getHeight() - 8), 2.0f);

    g.setColour(isSelected_ ? palette_.accentPrimary : palette_.textDim);
    g.setFont(fonts_->mono(12.0f));
    g.drawText(juce::String(trackIdx_ + 1).paddedLeft('0', 2), 8, 0, 20, getHeight(),
               juce::Justification::centred, false);

    if (midiBadgeText_.isNotEmpty()) {
        const auto badge = juce::Rectangle<float>(30.0f, (static_cast<float>(getHeight()) - 20.0f) * 0.5f, 44.0f, 20.0f);
        const auto activeAccent = trackIdx_ % 4 < 2 ? palette_.accentPrimary : palette_.accentSecondary;
        g.setColour(midiBadgeActive_ ? activeAccent.withAlpha(0.14f) : palette_.surfaceWell);
        g.fillRoundedRectangle(badge, 4.0f);
        g.setColour(midiBadgeActive_ ? activeAccent.withAlpha(0.55f) : palette_.borderSubtle);
        g.drawRoundedRectangle(badge.reduced(0.5f), 4.0f, 1.0f);
        g.setColour(midiBadgeActive_ ? activeAccent : palette_.textDim);
        g.setFont(fonts_->mono(10.0f));
        g.drawText(midiBadgeText_, badge.toNearestInt(), juce::Justification::centred, false);
    }

    g.setColour(palette_.borderSubtle);
    g.drawHorizontalLine(getHeight() - 1, 0.0f, static_cast<float>(getWidth()));

    if (isSelected_) {
        g.setColour(palette_.accentPrimary.withAlpha(0.5f));
        g.drawRect(getLocalBounds().toFloat().reduced(0.5f), 1.0f);
    }
}

void TrackRow::paintOverChildren(juce::Graphics& g) {
    if (!fileDragHover_)
        return;
    g.setColour(palette_.accentPrimary);
    g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
}

void TrackRow::mouseDown(const juce::MouseEvent& event) {
    if (event.mods.isPopupMenu() || event.mods.isAltDown()) {
        if (event.x < 34 && onRowMenu)
            onRowMenu(*this, shownPage_, trackIdx_);
        return;
    }
    if (event.mods.isLeftButtonDown() && onSelectTrack)
        onSelectTrack(trackIdx_);
}

bool TrackRow::isInterestedInFileDrag(const juce::StringArray& files) {
    return std::ranges::any_of(files, [](const juce::String& path) {
        return engine::isSupportedAudioFile(path.toStdString());
    });
}

void TrackRow::fileDragEnter(const juce::StringArray&, int, int) {
    fileDragHover_ = true;
    repaint();
}

void TrackRow::fileDragExit(const juce::StringArray&) {
    fileDragHover_ = false;
    repaint();
}

void TrackRow::filesDropped(const juce::StringArray& files, int, int) {
    fileDragHover_ = false;
    repaint();
    for (const auto& path : files) {
        if (!engine::isSupportedAudioFile(path.toStdString()))
            continue;
        if (processor_.loadSampleFile(trackIdx_, juce::File(path))) {
            if (onSampleLoaded)
                onSampleLoaded();
        }
        return;
    }
}

void TrackRow::resized() {
    auto area = getLocalBounds();
    auto lane = area.removeFromLeft(kTrackLaneWidth);
    lane.removeFromLeft(78);

    const int btnH = juce::jlimit(24, 30, getHeight() - 10);
    const int cy = (getHeight() - btnH) / 2;
    const int knobSize = juce::jlimit(26, 36, getHeight() - 12);
    const int ky = (getHeight() - knobSize) / 2;

    muteBtn_.setBounds(lane.getX(), cy, 24, btnH);
    soloBtn_.setBounds(lane.getX() + 26, cy, 24, btnH);
    tempoBtn_.setBounds(lane.getX() + 52, cy, 24, btnH);
    levelKnob_.setBounds(lane.getX() + 79, ky, knobSize, knobSize);
    panKnob_.setBounds(lane.getX() + 81 + knobSize, ky, knobSize, knobSize);

    const int prevX = lane.getX() + 84 + knobSize * 2;
    prevSampleBtn_.setBounds(prevX, cy, 24, btnH);

    const int folderX = lane.getRight() - 30;
    folderBtn_.setBounds(folderX, cy, 26, btnH);

    const int nextX = folderX - 26;
    nextSampleBtn_.setBounds(nextX, cy, 24, btnH);

    const int sampleX = prevX + 26;
    sampleBtn_.setBounds(sampleX, cy, juce::jmax(60, nextX - sampleX - 2), btnH);

    // Remaining width splits into 16 pads grouped in 4s with kPadGroupGap spacing.
    const int padAreaX = area.getX();
    const int padTotalW = juce::jmax(16, area.getWidth() - kPadGroupGap * 3 - 4);
    for (int s = 0; s < engine::kStepsPerPage; ++s) {
        const int groupOffset = (s / 4) * kPadGroupGap;
        const int left = padAreaX + groupOffset + s * padTotalW / engine::kStepsPerPage;
        const int right = padAreaX + groupOffset + (s + 1) * padTotalW / engine::kStepsPerPage;
        pads_[static_cast<size_t>(s)]->setBounds(left, 1, right - left, getHeight() - 2);
    }
}

} // namespace openfruit::editor
