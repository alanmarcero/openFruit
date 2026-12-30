#include "InspectorPanel.h"
#include "Engine/AudioDecoder.h"
#include "Engine/PitchAnalyzer.h"
#include "FruitLookAndFeel.h"

#include <algorithm>
#include <cmath>

namespace openfruit::editor {

namespace {

struct KnobSpec {
    const char* shortLabel;
    const char* title;
    params::TrackParam param;
    bool bipolar;
    double skewCentre;
};

constexpr std::array<KnobSpec, 12> kTrackKnobSpecs {{
    { "PITCH", "Pitch", params::TrackParam::Tune, true, 0.0 },
    { "LEVEL", "Level", params::TrackParam::Volume, false, 0.0 },
    { "PAN", "Pan", params::TrackParam::Pan, true, 0.0 },
    { "DRIVE", "Drive", params::TrackParam::Drive, false, 0.0 },
    { "NUDGE", "Nudge", params::TrackParam::Nudge, true, 0.0 },
    { "GROOVE", "Groove", params::TrackParam::Groove, false, 0.0 },
    { "HIGH-PASS", "High-pass", params::TrackParam::HighPass, false, 0.0 },
    { "LOW-PASS", "Low-pass", params::TrackParam::LowPass, false, 0.0 },
    { "ATTACK", "Attack", params::TrackParam::Attack, false, 0.5 },
    { "DECAY", "Decay", params::TrackParam::Decay, false, 0.5 },
    { "SUSTAIN", "Sustain", params::TrackParam::Sustain, false, 0.0 },
    { "RELEASE", "Release", params::TrackParam::Release, false, 1.0 },
}};

} // namespace

InspectorPanel::InspectorPanel(OpenFruitAudioProcessor& processor, ParamRegistry& registry)
    : processor_(processor),
      registry_(registry),
      palette_(getPalette(engine::Theme::CyberpunkNeon)) {

    tabSeg_.configure({ "TRACK", "STEP" },
                      { "Track inspector", "Step inspector" },
                      { "Inspect track voice, filters, and envelope", "Inspect selected step trim, pitch, ratchets, and choke" });
    tabSeg_.onSelect = [this](int index) {
        setTab(index == 1 ? Tab::Step : Tab::Track);
    };
    addAndMakeVisible(tabSeg_);

    addAndMakeVisible(trackPage_);

    trackIndexBadge_.setJustificationType(juce::Justification::centred);
    trackIndexBadge_.setFont(fonts_->mono(12.0f));
    trackPage_.addAndMakeVisible(trackIndexBadge_);

    trackSampleLabel_.setJustificationType(juce::Justification::centredLeft);
    trackSampleLabel_.setBorderSize(juce::BorderSize<int>(0, 7, 0, 7));
    trackSampleLabel_.setFont(fonts_->label(13.0f));
    trackPage_.addAndMakeVisible(trackSampleLabel_);

    prevSampleBtn_.onClick = [this] {
        if (onStepSample)
            onStepSample(trackIdx_, -1);
    };
    trackPage_.addAndMakeVisible(prevSampleBtn_);

    nextSampleBtn_.onClick = [this] {
        if (onStepSample)
            onStepSample(trackIdx_, 1);
    };
    trackPage_.addAndMakeVisible(nextSampleBtn_);

    browseBtn_.setTitle("Browse");
    browseBtn_.setTooltip("Choose a sample for this track");
    browseBtn_.getProperties().set(prop::kSmallButton, true);
    browseBtn_.onClick = [this] {
        if (onBrowseTrack)
            onBrowseTrack(trackIdx_);
    };
    trackPage_.addAndMakeVisible(browseBtn_);

    trackWaveform_.setTitle("Track waveform");
    trackWaveform_.setTooltip("Click to audition, or drop an audio file to replace");
    trackWaveform_.onClick = [this] {
        processor_.engine().triggerTrack(trackIdx_);
    };
    trackPage_.addAndMakeVisible(trackWaveform_);

    modeLabel_.setText("PLAY", juce::dontSendNotification);
    modeLabel_.setFont(fonts_->label(10.5f));
    modeLabel_.setJustificationType(juce::Justification::centredLeft);
    trackPage_.addAndMakeVisible(modeLabel_);

    modeSeg_.configure({ "Auto/Sequence", "MIDI Input" },
                       { "Auto/Sequence mode", "MIDI Input mode" },
                       { "Play this track's step pattern while the DAW plays. MIDI notes are ignored.",
                         "Play this track from MIDI notes (by octave in Octaves mode, or by channel in Channels mode). Steps are ignored." });
    trackPage_.addAndMakeVisible(modeSeg_);

    tempoMatchBtn_.setTitle("Track tempo match");
    tempoMatchBtn_.setTooltip("Tempo match loop to DAW BPM without changing pitch");
    tempoMatchBtn_.getProperties().set(prop::kSmallButton, true);
    tempoMatchBtn_.setClickingTogglesState(true);
    trackPage_.addAndMakeVisible(tempoMatchBtn_);

    midiChLabel_.setText("MIDI", juce::dontSendNotification);
    midiChLabel_.setFont(fonts_->label(10.5f));
    midiChLabel_.setJustificationType(juce::Justification::centredLeft);
    trackPage_.addAndMakeVisible(midiChLabel_);

    for (int ch = 1; ch <= 16; ++ch)
        midiChBox_.addItem("Ch " + juce::String(ch), ch);
    midiChBox_.setTitle("MIDI input");
    midiChBox_.setTooltip("Incoming MIDI channel for this track in Channels MIDI mode");
    trackPage_.addAndMakeVisible(midiChBox_);

    midiOctaveLabel_.setJustificationType(juce::Justification::centred);
    midiOctaveLabel_.setFont(fonts_->mono(10.5f));
    midiOctaveLabel_.setTitle("MIDI octave");
    trackPage_.addAndMakeVisible(midiOctaveLabel_);

    stepRateSeg_.configure({ "1/16", "1/32", "1/64" },
                           { "1/16 step rate", "1/32 step rate", "1/64 step rate" },
                           { "Set step rate to 1/16", "Set step rate to 1/32", "Set step rate to 1/64" },
                           true);
    trackPage_.addAndMakeVisible(stepRateSeg_);

    keyLabel_.setText("KEY", juce::dontSendNotification);
    keyLabel_.setFont(fonts_->label(10.5f));
    keyLabel_.setJustificationType(juce::Justification::centredLeft);
    trackPage_.addAndMakeVisible(keyLabel_);

    keyBox_.addItem("Off", 1);
    for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
        keyBox_.addItem(juce::String(engine::midiNoteName(pitchClass + 12)).dropLastCharacters(1), pitchClass + 2);
    keyBox_.setTitle("Target key");
    keyBox_.setTooltip("Pitch-lock sequenced and auditioned hits to the nearest octave of this note without changing duration");
    trackPage_.addAndMakeVisible(keyBox_);

    rootLabel_.setText("ROOT", juce::dontSendNotification);
    rootLabel_.setFont(fonts_->label(10.5f));
    rootLabel_.setJustificationType(juce::Justification::centredLeft);
    trackPage_.addAndMakeVisible(rootLabel_);

    rootBox_.addItem("Auto", 1);
    for (int midiNote = 0; midiNote < 128; ++midiNote)
        rootBox_.addItem(engine::midiNoteName(midiNote), midiNote + 2);
    rootBox_.setTitle("Root note");
    rootBox_.setTooltip("Override the sample's detected root note for pitch correction, Transpose, and MIDI playback (Auto uses the sample's detected pitch)");
    trackPage_.addAndMakeVisible(rootBox_);

    tuneModeLabel_.setText("TUNE", juce::dontSendNotification);
    tuneModeLabel_.setFont(fonts_->label(10.5f));
    tuneModeLabel_.setJustificationType(juce::Justification::centredLeft);
    trackPage_.addAndMakeVisible(tuneModeLabel_);

    tuneModeSeg_.configure(
        { "Auto", "Lock", "Shift" },
        { "Auto tune mode", "Pitch lock mode", "Transpose shift mode" },
        { "Auto: uses Pitch Lock on single-note samples and polyphonic Transpose on chords, multi-note loops, and percussion",
          "Lock: monophonic pitch-lock with contour tracking and adaptive harmonic focus (natural in-tune root plays unaltered)",
          "Shift: polyphonic time-preserving transpose for chords, multi-note melody loops (e.g. G-A-E to C-D-A), and Tempo Match" });
    trackPage_.addAndMakeVisible(tuneModeSeg_);

    tempoMultBtn_.setTitle("Tempo speed");
    tempoMultBtn_.setTooltip("Cycle Tempo Match speed: 1/2x (half-time), 1x (normal), or 2x (double-time)");
    tempoMultBtn_.getProperties().set(prop::kSmallButton, true);
    tempoMultBtn_.getProperties().set(prop::kMonoFont, true);
    trackPage_.addAndMakeVisible(tempoMultBtn_);

    loopBtn_.setTitle("Track loop");
    loopBtn_.setTooltip("Repeat this sample seamlessly while a MIDI note is held (stops on release or DAW stop)");
    loopBtn_.getProperties().set(prop::kSmallButton, true);
    loopBtn_.setClickingTogglesState(true);
    trackPage_.addAndMakeVisible(loopBtn_);

    for (size_t i = 0; i < kTrackKnobSpecs.size(); ++i) {
        const auto& spec = kTrackKnobSpecs[i];
        trackKnobs_[i] = std::make_unique<FruitKnob>(spec.shortLabel, spec.title,
                                                     juce::String(spec.title) + " for track 1", spec.bipolar);
        trackPage_.addAndMakeVisible(*trackKnobs_[i]);
    }

    addChildComponent(stepPage_);

    stepHeaderLabel_.setFont(fonts_->title(13.5f));
    stepHeaderLabel_.setJustificationType(juce::Justification::centredLeft);
    stepPage_.addAndMakeVisible(stepHeaderLabel_);

    stepActiveBtn_.setTitle("Step active");
    stepActiveBtn_.setTooltip("Enable or disable this step");
    stepActiveBtn_.getProperties().set(prop::kSmallButton, true);
    stepActiveBtn_.onClick = [this] {
        if (suppressStepCallbacks_)
            return;
        const bool nextActive = stepActiveBtn_.getToggleState();
        applyStepChange([nextActive](engine::StepData& step) { step.active = nextActive; });
    };
    stepPage_.addAndMakeVisible(stepActiveBtn_);

    stepWaveform_.setTrimEditable(true);
    stepWaveform_.setTitle("Step trim waveform");
    stepWaveform_.setTooltip("Drag start and end handles to trim playback for this step (double-click to reset)");
    stepWaveform_.onTrimBegan = [this] { beginStepGesture(); };
    stepWaveform_.onTrimChanged = [this](float start, float end) {
        auto step = processor_.engine().step(trackIdx_, shownPage_, stepIdx_);
        step.sampleStart = start;
        step.sampleEnd = end;
        processor_.engine().setStep(trackIdx_, shownPage_, stepIdx_, step);
    };
    stepWaveform_.onTrimEnded = [this] { commitStepGesture(); };
    stepPage_.addAndMakeVisible(stepWaveform_);

    const auto configureStepSlider = [this](juce::Label& lbl, const juce::String& cap,
                                            juce::Slider& slider, const juce::String& title,
                                            const juce::String& tip, double lo, double hi, double step,
                                            double def, bool bipolar) {
        lbl.setText(cap, juce::dontSendNotification);
        lbl.setJustificationType(juce::Justification::centred);
        lbl.setFont(fonts_->label(11.0f).withExtraKerningFactor(0.07f));
        lbl.setBorderSize(juce::BorderSize<int>(0));
        stepPage_.addAndMakeVisible(lbl);

        slider.setSliderStyle(juce::Slider::RotaryVerticalDrag);
        slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 68, 13);
        slider.setRange(lo, hi, step);
        slider.setValue(def, juce::dontSendNotification);
        slider.setDoubleClickReturnValue(true, def);
        slider.setMouseDragSensitivity(180);
        slider.setVelocityModeParameters(0.35, 1, 0.0, true, juce::ModifierKeys::shiftModifier);
        slider.setTitle(title);
        slider.setTooltip(tip);
        slider.getProperties().set(prop::kBipolarKnob, bipolar);
        slider.onDragStart = [this] { beginStepGesture(); };
        slider.onValueChange = [this] {
            if (suppressStepCallbacks_)
                return;
            const bool singleEdit = !stepGestureOpen_;
            if (singleEdit)
                beginStepGesture();
            auto step = processor_.engine().step(trackIdx_, shownPage_, stepIdx_);
            step.velocity = static_cast<float>(velSlider_.getValue()) / 100.0f;
            step.probability = static_cast<float>(probSlider_.getValue()) / 100.0f;
            step.semitoneOffset = juce::roundToInt(pitchSlider_.getValue());
            step.timingOffset = static_cast<float>(timingSlider_.getValue()) / 100.0f;
            processor_.engine().setStep(trackIdx_, shownPage_, stepIdx_, step);
            if (singleEdit)
                commitStepGesture();
        };
        slider.onDragEnd = [this] { commitStepGesture(); };
        stepPage_.addAndMakeVisible(slider);
    };

    configureStepSlider(velLabel_, "VELOCITY", velSlider_, "Step velocity", "Step trigger velocity", 0.0, 100.0, 1.0, 85.0, false);
    configureStepSlider(probLabel_, "PROB", probSlider_, "Step probability", "Chance that this step triggers", 0.0, 100.0, 1.0, 100.0, false);
    configureStepSlider(pitchLabel_, "PITCH", pitchSlider_, "Step pitch", "Per-step semitone offset (-24 to +24)", -24.0, 24.0, 1.0, 0.0, true);
    configureStepSlider(timingLabel_, "TIMING", timingSlider_, "Step timing", "Micro-timing offset within the step (-50% to +50%)", -50.0, 50.0, 1.0, 0.0, true);

    velSlider_.textFromValueFunction = [](double v) { return juce::String(juce::roundToInt(v)) + "%"; };
    probSlider_.textFromValueFunction = [](double v) { return juce::String(juce::roundToInt(v)) + "%"; };
    pitchSlider_.textFromValueFunction = [](double v) {
        const int st = juce::roundToInt(v);
        juce::String prefix;
        if (st > 0)
            prefix = "+";
        return prefix + juce::String(st) + " st";
    };
    timingSlider_.textFromValueFunction = [](double v) {
        const int pct = juce::roundToInt(v);
        juce::String prefix;
        if (pct > 0)
            prefix = "+";
        return prefix + juce::String(pct) + "%";
    };
    velSlider_.updateText();
    probSlider_.updateText();
    pitchSlider_.updateText();
    timingSlider_.updateText();

    ratchetsLabel_.setText("RATCHETS", juce::dontSendNotification);
    ratchetsLabel_.setFont(fonts_->label(11.5f).withExtraKerningFactor(0.08f));
    ratchetsLabel_.setJustificationType(juce::Justification::centredLeft);
    stepPage_.addAndMakeVisible(ratchetsLabel_);

    ratchetsSeg_.configure(
        { "1", "2", "3", "4", "5", "6", "7", "8" },
        { "1 ratchet", "2 ratchets", "3 ratchets", "4 ratchets", "5 ratchets", "6 ratchets", "7 ratchets", "8 ratchets" },
        { "1 hit", "2 ratchets", "3 ratchets", "4 ratchets", "5 ratchets", "6 ratchets", "7 ratchets", "8 ratchets" },
        true);
    ratchetsSeg_.onSelect = [this](int index) {
        if (suppressStepCallbacks_)
            return;
        const int count = index + 1;
        applyStepChange([count](engine::StepData& step) { step.ratchets = count; });
    };
    stepPage_.addAndMakeVisible(ratchetsSeg_);

    chokeLabel_.setText("CHOKE GROUP", juce::dontSendNotification);
    chokeLabel_.setFont(fonts_->label(11.5f).withExtraKerningFactor(0.08f));
    chokeLabel_.setJustificationType(juce::Justification::centredLeft);
    stepPage_.addAndMakeVisible(chokeLabel_);

    chokeSeg_.configure(
        { "Off", "1", "2", "3", "4" },
        { "Choke off", "Choke group 1", "Choke group 2", "Choke group 3", "Choke group 4" },
        { "No choke group", "Assign step to choke group 1", "Assign step to choke group 2",
          "Assign step to choke group 3", "Assign step to choke group 4" });
    chokeSeg_.onSelect = [this](int index) {
        if (suppressStepCallbacks_)
            return;
        applyStepChange([index](engine::StepData& step) { step.chokeGroup = index; });
    };
    stepPage_.addAndMakeVisible(chokeSeg_);

    reverseBtn_.setTitle("Reverse");
    reverseBtn_.setTooltip("Play this step backwards");
    reverseBtn_.getProperties().set(prop::kSmallButton, true);
    reverseBtn_.onClick = [this] {
        if (suppressStepCallbacks_)
            return;
        const bool nextRev = reverseBtn_.getToggleState();
        applyStepChange([nextRev](engine::StepData& step) { step.reverse = nextRev; });
    };
    stepPage_.addAndMakeVisible(reverseBtn_);

    resetStepBtn_.setTitle("Reset step");
    resetStepBtn_.setTooltip("Reset step probability, pitch, timing, ratchets, trim, reverse, and choke");
    resetStepBtn_.getProperties().set(prop::kSmallButton, true);
    resetStepBtn_.onClick = [this] {
        applyStepChange([](engine::StepData& step) {
            engine::StepData defaults;
            defaults.active = step.active;
            defaults.velocity = step.velocity;
            step = defaults;
        });
    };
    stepPage_.addAndMakeVisible(resetStepBtn_);

    bindTrackControls();
    setPalette(palette_);
    refreshFromState();
}

InspectorPanel::~InspectorPanel() {
    registry_.unregisterControl(&midiChBox_);
    registry_.unregisterControl(&keyBox_);
    registry_.unregisterControl(&rootBox_);
    registry_.unregisterControl(&stepRateSeg_);
    registry_.unregisterControl(&modeSeg_);
    registry_.unregisterControl(&tempoMatchBtn_);
    registry_.unregisterControl(&tuneModeSeg_);
    registry_.unregisterControl(&tempoMultBtn_);
    registry_.unregisterControl(&loopBtn_);
}

void InspectorPanel::setPalette(const Palette& palette) {
    palette_ = palette;
    tabSeg_.setAccentColour(palette.accentPrimary);
    trackIndexBadge_.setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    trackIndexBadge_.setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
    trackIndexBadge_.setColour(juce::Label::textColourId, palette.accentPrimary);
    prevSampleBtn_.setPalette(palette);
    trackSampleLabel_.setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    trackSampleLabel_.setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
    trackSampleLabel_.setColour(juce::Label::textColourId, palette.text);
    nextSampleBtn_.setPalette(palette);
    midiChLabel_.setColour(juce::Label::textColourId, palette.textDim);
    midiOctaveLabel_.setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    midiOctaveLabel_.setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
    midiOctaveLabel_.setColour(juce::Label::textColourId, palette.accentPrimary);
    modeLabel_.setColour(juce::Label::textColourId, palette.textDim);
    modeSeg_.setAccentColour(palette.accentPrimary);
    tempoMatchBtn_.setColour(juce::TextButton::buttonOnColourId, palette.accentPrimary);
    keyLabel_.setColour(juce::Label::textColourId, palette.textDim);
    rootLabel_.setColour(juce::Label::textColourId, palette.textDim);
    tuneModeLabel_.setColour(juce::Label::textColourId, palette.textDim);
    tuneModeSeg_.setAccentColour(palette.accentPrimary);
    tempoMultBtn_.setColour(juce::TextButton::buttonOnColourId, palette.accentSecondary);
    loopBtn_.setColour(juce::TextButton::buttonOnColourId, palette.accentPrimary);
    stepRateSeg_.setAccentColour(palette.accentPrimary);
    trackWaveform_.setPalette(palette);
    for (auto& knob : trackKnobs_) {
        knob->setPalette(palette);
        knob->setAccentColour(palette.accentPrimary);
    }

    stepHeaderLabel_.setColour(juce::Label::textColourId, palette.text);
    stepWaveform_.setPalette(palette);
    for (auto* lbl : { &velLabel_, &probLabel_, &pitchLabel_, &timingLabel_, &ratchetsLabel_, &chokeLabel_ })
        lbl->setColour(juce::Label::textColourId, palette.textDim);
    for (auto* slider : { &velSlider_, &probSlider_, &pitchSlider_, &timingSlider_ })
        slider->setColour(juce::Slider::rotarySliderFillColourId, palette.accentPrimary);
    ratchetsSeg_.setAccentColour(palette.accentPrimary);
    chokeSeg_.setAccentColour(palette.accentSecondary);
    reverseBtn_.setColour(juce::TextButton::buttonOnColourId, palette.accentSecondary);
    repaint();
}

void InspectorPanel::setTab(Tab tab) {
    if (activeTab_ == tab)
        return;
    activeTab_ = tab;
    tabSeg_.setSelectedIndex(tab == Tab::Step ? 1 : 0, juce::dontSendNotification);
    trackPage_.setVisible(tab == Tab::Track);
    stepPage_.setVisible(tab == Tab::Step);
    refreshFromState();
    if (onTabChanged)
        onTabChanged(activeTab_);
}

void InspectorPanel::setTarget(int trackIdx, engine::Page page, int stepIdx, int visibleTrackCount) {
    visibleTrackCount_ = std::clamp(visibleTrackCount, 4, engine::kMaxTracks);
    const int clampedTrack = std::clamp(trackIdx, 0, visibleTrackCount_ - 1);
    const int clampedStep = std::clamp(stepIdx, 0, engine::kStepsPerPage - 1);
    const bool trackChanged = clampedTrack != trackIdx_;
    if (stepGestureOpen_ && (trackChanged || page != shownPage_ || clampedStep != stepIdx_))
        commitStepGesture();

    trackIdx_ = clampedTrack;
    shownPage_ = page;
    stepIdx_ = clampedStep;

    if (trackChanged)
        bindTrackControls();
    refreshFromState();
}

void InspectorPanel::bindTrackControls() {
    const auto midiParamId = params::trackId(params::TrackParam::MidiChannel, trackIdx_);
    midiChAttachment_.reset();
    if (auto* param = processor_.apvts().getParameter(midiParamId)) {
        midiChAttachment_ = std::make_unique<juce::ParameterAttachment>(*param,
            [this](float value) {
                midiChBox_.setSelectedId(juce::jlimit(1, 16, juce::roundToInt(value)), juce::dontSendNotification);
            });
        midiChAttachment_->sendInitialUpdate();
        midiChBox_.onChange = [this] {
            midiChAttachment_->setValueAsCompleteGesture(static_cast<float>(midiChBox_.getSelectedId()));
        };
    }
    bindComboControl(midiChBox_, processor_, midiParamId, &registry_);

    const auto keyParamId = params::trackId(params::TrackParam::TargetKey, trackIdx_);
    keyAttachment_.reset();
    if (auto* param = processor_.apvts().getParameter(keyParamId)) {
        keyAttachment_ = std::make_unique<juce::ParameterAttachment>(*param,
            [this](float value) {
                keyBox_.setSelectedId(juce::jlimit(1, 13, juce::roundToInt(value) + 1), juce::dontSendNotification);
            });
        keyAttachment_->sendInitialUpdate();
        keyBox_.onChange = [this] {
            keyAttachment_->setValueAsCompleteGesture(static_cast<float>(keyBox_.getSelectedId() - 1));
        };
    }
    bindComboControl(keyBox_, processor_, keyParamId, &registry_);

    const auto rootParamId = params::trackId(params::TrackParam::RootNote, trackIdx_);
    rootAttachment_.reset();
    if (auto* param = processor_.apvts().getParameter(rootParamId)) {
        rootAttachment_ = std::make_unique<juce::ParameterAttachment>(*param,
            [this](float value) {
                rootBox_.setSelectedId(juce::jlimit(1, 129, juce::roundToInt(value) + 2), juce::dontSendNotification);
            });
        rootAttachment_->sendInitialUpdate();
        rootBox_.onChange = [this] {
            rootAttachment_->setValueAsCompleteGesture(static_cast<float>(rootBox_.getSelectedId() - 2));
            refreshTrackView();
        };
    }
    bindComboControl(rootBox_, processor_, rootParamId, &registry_);

    const auto timingParamId = params::trackId(params::TrackParam::Timing, trackIdx_);
    stepRateSeg_.bindChoiceParameter(processor_, timingParamId, &registry_);
    const int timingVal = juce::jlimit(0, 2, juce::roundToInt(processor_.midiCc().valueFor(timingParamId)));
    stepRateSeg_.setSelectedIndex(timingVal, juce::dontSendNotification);

    const auto modeParamId = params::trackId(params::TrackParam::Mode, trackIdx_);
    modeSeg_.bindChoiceParameter(processor_, modeParamId, &registry_);
    modeSeg_.setSelectedIndex(juce::roundToInt(processor_.midiCc().valueFor(modeParamId)), juce::dontSendNotification);

    const auto tempoParamId = params::trackId(params::TrackParam::TempoMatch, trackIdx_);
    tempoMatchAttachment_.reset();
    if (auto* param = processor_.apvts().getParameter(tempoParamId)) {
        tempoMatchAttachment_ = std::make_unique<juce::ParameterAttachment>(*param,
            [this](float value) {
                tempoMatchBtn_.setToggleState(value > 0.5f, juce::dontSendNotification);
            });
        tempoMatchAttachment_->sendInitialUpdate();
        tempoMatchBtn_.onClick = [this] {
            tempoMatchAttachment_->setValueAsCompleteGesture(tempoMatchBtn_.getToggleState() ? 1.0f : 0.0f);
            refreshTrackView();
        };
    }
    bindToggleControl(tempoMatchBtn_, processor_, tempoParamId, &registry_);

    const auto tuneModeParamId = params::trackId(params::TrackParam::TuneMode, trackIdx_);
    tuneModeSeg_.bindChoiceParameter(processor_, tuneModeParamId, &registry_);
    const int tuneModeVal = juce::jlimit(0, 2, juce::roundToInt(processor_.midiCc().valueFor(tuneModeParamId)));
    tuneModeSeg_.setSelectedIndex(tuneModeVal, juce::dontSendNotification);

    const auto tempoMultParamId = params::trackId(params::TrackParam::TempoMult, trackIdx_);
    tempoMultBtn_.setComponentID(tempoMultParamId);
    tempoMultAttachment_.reset();
    const auto updateTempoMultLabel = [this](int idx) {
        static constexpr std::array<const char*, 3> kLabels { "1/2x", "1x", "2x" };
        const int clamped = juce::jlimit(0, 2, idx);
        tempoMultBtn_.setButtonText(kLabels[static_cast<size_t>(clamped)]);
        tempoMultBtn_.setToggleState(tempoMatchBtn_.getToggleState() && clamped != 1, juce::dontSendNotification);
    };
    if (auto* param = processor_.apvts().getParameter(tempoMultParamId)) {
        tempoMultAttachment_ = std::make_unique<juce::ParameterAttachment>(*param,
            [updateTempoMultLabel](float value) {
                updateTempoMultLabel(juce::roundToInt(value));
            });
        tempoMultAttachment_->sendInitialUpdate();
        tempoMultBtn_.onClick = [this, tempoMultParamId] {
            static constexpr std::array<int, 3> kCycleOrder { 1, 2, 0 }; // 1/2x->1x, 1x->2x, 2x->1/2x
            const int cur = juce::jlimit(0, 2, juce::roundToInt(processor_.midiCc().valueFor(tempoMultParamId)));
            const int next = kCycleOrder[static_cast<size_t>(cur)];
            tempoMultAttachment_->setValueAsCompleteGesture(static_cast<float>(next));
            refreshTrackView();
        };
    }
    tempoMultBtn_.onPopupMenu = [this, tempoMultParamId] {
        showThreeItemParamMenu(tempoMultBtn_, processor_, tempoMultParamId, &registry_);
    };
    registry_.registerControl(tempoMultBtn_, tempoMultParamId,
        [updateTempoMultLabel](float effectiveValue) {
            updateTempoMultLabel(juce::roundToInt(effectiveValue));
        });

    const auto loopParamId = params::trackId(params::TrackParam::Loop, trackIdx_);
    loopAttachment_.reset();
    if (auto* param = processor_.apvts().getParameter(loopParamId)) {
        loopAttachment_ = std::make_unique<juce::ParameterAttachment>(*param,
            [this](float value) {
                loopBtn_.setToggleState(value > 0.5f, juce::dontSendNotification);
            });
        loopAttachment_->sendInitialUpdate();
        loopBtn_.onClick = [this] {
            loopAttachment_->setValueAsCompleteGesture(loopBtn_.getToggleState() ? 1.0f : 0.0f);
        };
    }
    bindToggleControl(loopBtn_, processor_, loopParamId, &registry_);

    for (size_t i = 0; i < kTrackKnobSpecs.size(); ++i) {
        const auto& spec = kTrackKnobSpecs[i];
        const auto paramId = params::trackId(spec.param, trackIdx_);
        trackKnobs_[i]->slider().setTooltip(juce::String(spec.title) + " for track " + juce::String(trackIdx_ + 1));
        trackKnobs_[i]->bindParameter(processor_, paramId, &registry_, spec.skewCentre);
    }
}

void InspectorPanel::refreshFromState() {
    refreshTrackView();
    refreshStepView();
}

void InspectorPanel::refreshTrackView() {
    trackIndexBadge_.setText(juce::String(trackIdx_ + 1).paddedLeft('0', 2), juce::dontSendNotification);

    const auto& engine = processor_.engine();
    auto sample = engine.auditionSample(trackIdx_);
    if (sample == nullptr)
        sample = engine.sample(trackIdx_);

    juce::String name = "Track " + juce::String(trackIdx_ + 1);
    juce::String badge;
    const bool missing = sample != nullptr && !sample->isLoaded;
    if (sample != nullptr && !sample->name.empty())
        name = sample->name;
    if (missing) {
        badge = "MISSING";
        trackWaveform_.setTooltip(name + " — sample file could not be loaded. Drop an audio file here or click Browse.");
    }
    const bool tempoMatched = processor_.midiCc().valueFor(
        params::trackId(params::TrackParam::TempoMatch, trackIdx_)) > 0.5f;
    tempoMatchBtn_.setToggleState(tempoMatched, juce::dontSendNotification);

    const int tempoMultVal = juce::jlimit(
        0, 2,
        juce::roundToInt(processor_.midiCc().valueFor(params::trackId(params::TrackParam::TempoMult, trackIdx_))));
    static constexpr std::array<const char*, 3> kMultLabels { "1/2x", "1x", "2x" };
    tempoMultBtn_.setButtonText(kMultLabels[static_cast<size_t>(tempoMultVal)]);
    tempoMultBtn_.setToggleState(tempoMatched && tempoMultVal != 1, juce::dontSendNotification);
    tempoMultBtn_.setAlpha(tempoMatched ? 1.0f : 0.45f);

    const int tuneModeVal = juce::jlimit(
        0, 2,
        juce::roundToInt(processor_.midiCc().valueFor(params::trackId(params::TrackParam::TuneMode, trackIdx_))));
    tuneModeSeg_.setSelectedIndex(tuneModeVal, juce::dontSendNotification);
    const bool looped = processor_.midiCc().valueFor(
        params::trackId(params::TrackParam::Loop, trackIdx_)) > 0.5f;
    loopBtn_.setToggleState(looped, juce::dontSendNotification);

    const bool isMidiInput = processor_.midiCc().valueFor(
        params::trackId(params::TrackParam::Mode, trackIdx_)) > 0.5f;
    const bool isChannels = processor_.midiCc().valueFor(params::kMidiRouting) > 0.5f;
    const int assignedOctave = engine::kTrackMidiOctaves[static_cast<size_t>(trackIdx_)];
    const int manualRootVal = juce::roundToInt(
        processor_.midiCc().valueFor(params::trackId(params::TrackParam::RootNote, trackIdx_)));

    const int naturalPc = engine::naturalAnchorPitchClass(sample.get(), manualRootVal);
    const juce::String naturalPitchName = juce::String(engine::midiNoteName(naturalPc + 12)).dropLastCharacters(1);
    juce::String naturalKeyText = naturalPitchName;
    if (!isChannels && assignedOctave != engine::kNoMidiOctave) {
        naturalKeyText += juce::String(assignedOctave);
    }
    if (isChannels) {
        const int chanNaturalOctave = (manualRootVal >= 0) ? ((manualRootVal / 12) - 2) : 3;
        naturalKeyText += juce::String(chanNaturalOctave);
    }

    tempoMatchBtn_.setTooltip("Tempo match loop to DAW BPM without changing pitch");
    if (sample != nullptr && sample->isLoaded) {
        const bool autoUsesLock = (manualRootVal >= 0 || sample->tone.hasClearTone)
            && !sample->pitchContour.isPolyphonic;
        tuneModeSeg_.setSegmentTooltip(
            0, autoUsesLock
                ? "Auto (active: Pitch Lock for single-note sample): locks pitch contour without changing duration; natural key plays unaltered when in tune"
                : "Auto (active: Transpose for chords, multi-note loop, or percussion): shifts all notes uniformly while keeping duration and Tempo Match intact");

        const bool showBpm = tempoMatched && sample->detectedBpm > 10.0;
        const bool showNat = isMidiInput && (isChannels || assignedOctave != engine::kNoMidiOctave);
        juce::String bpmSuffix = juce::String(sample->detectedBpm, 1) + " BPM";
        if (tempoMultVal != 1) {
            bpmSuffix = juce::String(sample->detectedBpm, 0) + " " + kMultLabels[static_cast<size_t>(tempoMultVal)];
        }
        if (showBpm && showNat) {
            const juce::String prefix = sample->tone.hasClearTone ? "" : "~";
            badge = prefix + juce::String(sample->tone.noteName) + " | "
                + juce::String(engine::formatDuration(sample->tone))
                + " | " + bpmSuffix + " | Nat " + naturalKeyText;
        }
        if (!(showBpm && showNat)) {
            badge = juce::String(engine::formatTone(sample->tone)) + " | "
                + juce::String(engine::formatDuration(sample->tone));
            if (showBpm) {
                badge += " | " + bpmSuffix;
            }
            if (showNat) {
                badge += " | Nat " + naturalKeyText;
            }
        }
        trackWaveform_.setTooltip(name + " — " + badge + " (click to audition, drop audio file to replace)");
        juce::String tempoTip = "Tempo match loop to DAW BPM without changing pitch (detected "
            + juce::String(sample->detectedBpm, 1) + " BPM";
        if (tempoMultVal != 1) {
            tempoTip += ", " + juce::String(kMultLabels[static_cast<size_t>(tempoMultVal)]) + " speed";
        }
        tempoTip += ")";
        tempoMatchBtn_.setTooltip(tempoTip);
    }
    if (sample == nullptr)
        trackWaveform_.setTooltip("Click to audition or drop an audio file to load");

    trackSampleLabel_.setColour(juce::Label::textColourId, missing ? palette_.danger : palette_.text);
    trackSampleLabel_.setText(name, juce::dontSendNotification);
    if (sample != lastWaveSample_) {
        lastWaveSample_ = sample;
        trackWaveform_.setSample(sample);
        stepWaveform_.setSample(sample);
    }
    trackWaveform_.setMissing(missing);
    stepWaveform_.setMissing(missing);
    trackWaveform_.setOverlayBadge(badge);
    const float playhead = engine.trackPlayhead(trackIdx_);
    trackWaveform_.setPlayhead(playhead);
    juce::String liveBadge;
    const auto liveStatus = engine.trackLiveStatus(trackIdx_);
    if (playhead >= 0.0f && liveStatus.midiNote >= 0) {
        const int livePc = ((liveStatus.midiNote % 12) + 12) % 12;
        const int liveOct = (liveStatus.midiNote / 12) - 2;
        const juce::String keyName = juce::String(engine::midiNoteName(livePc + 12)).dropLastCharacters(1)
            + juce::String(liveOct);
        static constexpr std::array<const char*, 3> kActionLabels { "Unaltered", "Lock", "Shift" };
        const int actionIdx = juce::jlimit(0, 2, liveStatus.tuneAction);
        liveBadge = keyName + " | " + kActionLabels[static_cast<size_t>(actionIdx)];
        if (liveStatus.tempoSynced) {
            liveBadge += " | Sync";
        }
    }
    trackWaveform_.setLiveBadge(liveBadge);

    const int timingVal = juce::jlimit(
        0, 2,
        juce::roundToInt(processor_.midiCc().valueFor(params::trackId(params::TrackParam::Timing, trackIdx_))));
    stepRateSeg_.setSelectedIndex(timingVal, juce::dontSendNotification);
    modeSeg_.setSelectedIndex(isMidiInput ? 1 : 0, juce::dontSendNotification);

    const bool visibilityChanged = midiChBox_.isVisible() != isChannels;
    midiChBox_.setVisible(isChannels);
    midiOctaveLabel_.setVisible(!isChannels);

    if (assignedOctave != engine::kNoMidiOctave) {
        const juce::String topNote = assignedOctave == 8 ? "G8" : ("B" + juce::String(assignedOctave));
        const juce::String rangeText = "C" + juce::String(assignedOctave) + "-" + topNote;
        midiOctaveLabel_.setColour(juce::Label::textColourId,
                                   isMidiInput ? palette_.accentPrimary : palette_.textDim);
        midiOctaveLabel_.setText("Oct " + juce::String(assignedOctave) + " (" + rangeText + ")",
                                 juce::dontSendNotification);
        midiOctaveLabel_.setTooltip("Octaves MIDI mode: Octave " + juce::String(assignedOctave) + " (" + rangeText
                                    + ") on any channel plays Track " + juce::String(trackIdx_ + 1)
                                    + ". Natural key " + naturalKeyText
                                    + " plays unaltered; lower keys tune down and higher keys tune up.");
    }
    if (assignedOctave == engine::kNoMidiOctave) {
        midiOctaveLabel_.setColour(juce::Label::textColourId, palette_.textDim);
        midiOctaveLabel_.setText("No octave", juce::dontSendNotification);
        midiOctaveLabel_.setTooltip("Octaves MIDI mode maps tracks 1-11 across all 11 MIDI octaves (Oct -2 to Oct 8). "
                                    "Switch MIDI INPUT to Channels to trigger Track " + juce::String(trackIdx_ + 1) + " by MIDI.");
    }
    if (visibilityChanged)
        repaint();
}

void InspectorPanel::refreshStepView() {
    stepWaveform_.setPlayhead(processor_.engine().trackPlayhead(trackIdx_));
    const auto nextHeader = "Step " + juce::String(stepIdx_ + 1) + " | Track "
        + juce::String(trackIdx_ + 1).paddedLeft('0', 2);
    if (stepGestureOpen_) {
        stepHeaderLabel_.setText(nextHeader, juce::dontSendNotification);
        return;
    }

    const auto step = processor_.engine().step(trackIdx_, shownPage_, stepIdx_);
    if (step == lastDisplayedStep_ && stepHeaderLabel_.getText() == nextHeader)
        return;
    stepHeaderLabel_.setText(nextHeader, juce::dontSendNotification);
    lastDisplayedStep_ = step;

    const juce::ScopedValueSetter<bool> guard(suppressStepCallbacks_, true);
    stepActiveBtn_.setToggleState(step.active, juce::dontSendNotification);
    stepWaveform_.setTrimRegion(step.sampleStart, step.sampleEnd, step.reverse);
    juce::String trimBadge;
    if (step.sampleStart > 0.005f || step.sampleEnd < 0.995f) {
        trimBadge = juce::String(juce::roundToInt(step.sampleStart * 100.0f)) + "% - "
            + juce::String(juce::roundToInt(step.sampleEnd * 100.0f)) + "%";
    }
    stepWaveform_.setOverlayBadge(trimBadge);
    velSlider_.setValue(std::round(step.velocity * 100.0f), juce::dontSendNotification);
    probSlider_.setValue(std::round(step.probability * 100.0f), juce::dontSendNotification);
    pitchSlider_.setValue(step.semitoneOffset, juce::dontSendNotification);
    timingSlider_.setValue(std::round(step.timingOffset * 100.0f), juce::dontSendNotification);
    ratchetsSeg_.setSelectedIndex(juce::jlimit(0, engine::kMaxRatchets - 1, step.ratchets - 1),
                                  juce::dontSendNotification);
    chokeSeg_.setSelectedIndex(juce::jlimit(0, engine::kMaxChokeGroup, step.chokeGroup),
                               juce::dontSendNotification);
    reverseBtn_.setToggleState(step.reverse, juce::dontSendNotification);
}

void InspectorPanel::applyStepChange(const std::function<void(engine::StepData&)>& mutator) {
    auto& engine = processor_.engine();
    const auto before = engine.step(trackIdx_, shownPage_, stepIdx_);
    auto after = before;
    mutator(after);
    after = engine::sanitized(after);
    if (after == before)
        return;
    engine.setStep(trackIdx_, shownPage_, stepIdx_, after);
    refreshStepView();
    if (onStepsEdited)
        onStepsEdited({ { trackIdx_, shownPage_, stepIdx_, before, after } });
}

void InspectorPanel::beginStepGesture() {
    if (stepGestureOpen_)
        return;
    stepGestureOpen_ = true;
    stepBefore_ = processor_.engine().step(trackIdx_, shownPage_, stepIdx_);
}

void InspectorPanel::commitStepGesture() {
    if (!stepGestureOpen_)
        return;
    stepGestureOpen_ = false;
    const auto after = processor_.engine().step(trackIdx_, shownPage_, stepIdx_);
    refreshStepView();
    if (!(after == stepBefore_) && onStepsEdited)
        onStepsEdited({ { trackIdx_, shownPage_, stepIdx_, stepBefore_, after } });
}

void InspectorPanel::paint(juce::Graphics& g) {
    const auto card = getLocalBounds().toFloat();
    g.setColour(palette_.panel);
    g.fillRoundedRectangle(card, 8.0f);
    g.setColour(palette_.panelEdge);
    g.drawRoundedRectangle(card.reduced(0.5f), 8.0f, 1.0f);

    if (trackPage_.isVisible()) {
        const auto drawWell = [&](const juce::Component& target, juce::Colour edge) {
            const auto well = target.getBoundsInParent().translated(trackPage_.getX(), trackPage_.getY()).toFloat();
            g.setColour(palette_.surfaceWell);
            g.fillRoundedRectangle(well, 5.0f);
            g.setColour(edge);
            g.drawRoundedRectangle(well.reduced(0.5f), 5.0f, 1.0f);
        };
        const bool sampleMissing = trackWaveform_.isMissing();
        drawWell(trackIndexBadge_, palette_.panelEdge);
        drawWell(trackSampleLabel_, sampleMissing ? palette_.danger : palette_.panelEdge);
        if (midiOctaveLabel_.isVisible()) {
            const bool isMidiInput = processor_.midiCc().valueFor(
                params::trackId(params::TrackParam::Mode, trackIdx_)) > 0.5f;
            const bool hasOctave = engine::kTrackMidiOctaves[static_cast<size_t>(trackIdx_)] != engine::kNoMidiOctave;
            const bool highlight = isMidiInput && hasOctave;
            drawWell(midiOctaveLabel_, highlight ? palette_.accentPrimary.withAlpha(0.55f) : palette_.panelEdge);
        }
    }
}

void InspectorPanel::paintOverChildren(juce::Graphics& g) {
    if (!fileDragHover_)
        return;
    g.setColour(palette_.accentPrimary);
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 8.0f, 2.0f);
}

bool InspectorPanel::isInterestedInFileDrag(const juce::StringArray& files) {
    return std::ranges::any_of(files, [](const juce::String& path) {
        return engine::isSupportedAudioFile(path.toStdString());
    });
}

void InspectorPanel::fileDragEnter(const juce::StringArray&, int, int) {
    fileDragHover_ = true;
    repaint();
}

void InspectorPanel::fileDragExit(const juce::StringArray&) {
    fileDragHover_ = false;
    repaint();
}

void InspectorPanel::filesDropped(const juce::StringArray& files, int, int) {
    fileDragHover_ = false;
    repaint();
    const auto it = std::ranges::find_if(files, [](const juce::String& path) {
        return engine::isSupportedAudioFile(path.toStdString());
    });
    if (it == files.end())
        return;
    if (!processor_.loadSampleFile(trackIdx_, juce::File(*it)))
        return;
    refreshFromState();
    if (onSampleLoaded)
        onSampleLoaded();
}

void InspectorPanel::resized() {
    auto area = getLocalBounds().reduced(10, 10);
    tabSeg_.setBounds(area.removeFromTop(28));
    area.removeFromTop(8);

    trackPage_.setBounds(area);
    stepPage_.setBounds(area);

    // Track tab layout: distribute waveform and 4x3 knob grid evenly across inspector height.
    {
        auto tArea = trackPage_.getLocalBounds();
        const bool compact = tArea.getHeight() < 460;
        const int ctrlH = compact ? 24 : 26;
        const int rowPad = compact ? 4 : 5;
        auto hdr = tArea.removeFromTop(compact ? 26 : 28);
        trackIndexBadge_.setBounds(hdr.removeFromLeft(26).reduced(0, 2));
        hdr.removeFromLeft(6);
        prevSampleBtn_.setBounds(hdr.removeFromLeft(24));
        hdr.removeFromLeft(3);
        browseBtn_.setBounds(hdr.removeFromRight(74));
        hdr.removeFromRight(5);
        nextSampleBtn_.setBounds(hdr.removeFromRight(24));
        hdr.removeFromRight(3);
        trackSampleLabel_.setBounds(hdr);

        tArea.removeFromTop(rowPad);
        const int controlsBlockH = ctrlH * 4 + rowPad * 4 + 6;
        const int minKnobGridH = 196;
        const int maxWaveForFit = std::max(36, tArea.getHeight() - controlsBlockH - minKnobGridH);
        const int waveH = juce::jlimit(36, 136, juce::jmin((tArea.getHeight() - 80) / 4, maxWaveForFit));
        trackWaveform_.setBounds(tArea.removeFromTop(waveH));

        tArea.removeFromTop(rowPad);
        auto modeRow = tArea.removeFromTop(ctrlH);
        modeLabel_.setBounds(modeRow.removeFromLeft(30));
        tempoMatchBtn_.setBounds(modeRow.removeFromRight(62));
        modeRow.removeFromRight(6);
        modeSeg_.setBounds(modeRow);

        tArea.removeFromTop(rowPad);
        auto routeRow = tArea.removeFromTop(ctrlH);
        midiChLabel_.setBounds(routeRow.removeFromLeft(34));
        const auto midiSlot = routeRow.removeFromLeft(102);
        midiChBox_.setBounds(midiSlot);
        midiOctaveLabel_.setBounds(midiSlot);
        routeRow.removeFromLeft(8);
        stepRateSeg_.setBounds(routeRow);

        tArea.removeFromTop(rowPad);
        auto tuneRow = tArea.removeFromTop(ctrlH);
        keyLabel_.setBounds(tuneRow.removeFromLeft(34));
        keyBox_.setBounds(tuneRow.removeFromLeft(86));
        tuneRow.removeFromLeft(8);
        rootLabel_.setBounds(tuneRow.removeFromLeft(42));
        rootBox_.setBounds(tuneRow);

        tArea.removeFromTop(rowPad);
        auto tuneModeRow = tArea.removeFromTop(ctrlH);
        tuneModeLabel_.setBounds(tuneModeRow.removeFromLeft(34));
        loopBtn_.setBounds(tuneModeRow.removeFromRight(52));
        tuneModeRow.removeFromRight(4);
        tempoMultBtn_.setBounds(tuneModeRow.removeFromRight(40));
        tuneModeRow.removeFromRight(5);
        tuneModeSeg_.setBounds(tuneModeRow);

        tArea.removeFromTop(6);
        const int colW = (tArea.getWidth() - 6) / 4;
        const int availH = juce::jmax(176, tArea.getHeight());
        const int rowGap = juce::jlimit(2, 20, (availH - 192) / 6);
        const int rowH = juce::jlimit(56, 108, (availH - rowGap * 2) / 3);
        const int finalGap = juce::jlimit(2, 24, (availH - rowH * 3) / 2);
        for (size_t i = 0; i < trackKnobs_.size(); ++i) {
            const int col = static_cast<int>(i % 4);
            const int row = static_cast<int>(i / 4);
            trackKnobs_[i]->setBounds(col * (colW + 2), tArea.getY() + row * (rowH + finalGap), colW, rowH);
        }
    }

    // Step tab layout: compact cohesive grouping with proportional waveform and controls.
    {
        auto sArea = stepPage_.getLocalBounds();
        auto hdr = sArea.removeFromTop(28);
        stepActiveBtn_.setBounds(hdr.removeFromRight(54));
        hdr.removeFromRight(8);
        stepHeaderLabel_.setBounds(hdr);

        sArea.removeFromTop(8);
        const int waveH = juce::jlimit(74, 146, sArea.getHeight() / 4);
        stepWaveform_.setBounds(sArea.removeFromTop(waveH));

        const int extra = juce::jmax(0, sArea.getHeight() - 250);
        const int gap = juce::jlimit(8, 18, 8 + extra / 10);

        sArea.removeFromTop(gap);
        const int colW = (sArea.getWidth() - 6) / 4;
        const int knobRowH = juce::jlimit(70, 96, 70 + extra / 6);
        auto knobRow = sArea.removeFromTop(knobRowH);
        const std::array<std::pair<juce::Label*, juce::Slider*>, 4> stepKnobs {{
            { &velLabel_, &velSlider_ },
            { &probLabel_, &probSlider_ },
            { &pitchLabel_, &pitchSlider_ },
            { &timingLabel_, &timingSlider_ },
        }};
        for (int c = 0; c < 4; ++c) {
            auto cell = juce::Rectangle<int>(knobRow.getX() + c * (colW + 2), knobRow.getY(), colW, knobRowH);
            stepKnobs[static_cast<size_t>(c)].first->setBounds(cell.removeFromTop(13));
            stepKnobs[static_cast<size_t>(c)].second->setTextBoxStyle(juce::Slider::TextBoxBelow, false, colW, 13);
            stepKnobs[static_cast<size_t>(c)].second->setBounds(cell);
        }

        sArea.removeFromTop(gap);
        ratchetsLabel_.setBounds(sArea.removeFromTop(15));
        sArea.removeFromTop(2);
        ratchetsSeg_.setBounds(sArea.removeFromTop(28));

        sArea.removeFromTop(gap);
        chokeLabel_.setBounds(sArea.removeFromTop(15));
        sArea.removeFromTop(2);
        chokeSeg_.setBounds(sArea.removeFromTop(28));

        sArea.removeFromTop(gap + 2);
        auto bottomRow = sArea.removeFromTop(30);
        const int halfW = (bottomRow.getWidth() - 8) / 2;
        reverseBtn_.setBounds(bottomRow.removeFromLeft(halfW));
        bottomRow.removeFromLeft(8);
        resetStepBtn_.setBounds(bottomRow);
    }
}

} // namespace openfruit::editor
