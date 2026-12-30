#include "TransportStrip.h"
#include "FruitLookAndFeel.h"

#include <algorithm>
#include <cmath>

namespace openfruit::editor {

PlayButton::PlayButton() : PopupButton("Play"), palette_(getPalette(engine::Theme::CyberpunkNeon)) {
    setTitle("Play");
    setTooltip("Arm the sequencer: in a DAW the pattern plays while the DAW plays; standalone, start or pause it");
    setClickingTogglesState(false);
}

void PlayButton::setPalette(const Palette& palette) {
    palette_ = palette;
    repaint();
}

void PlayButton::setTransportState(bool playing, bool armed) {
    if (playing_ == playing && armed_ == armed)
        return;
    playing_ = playing;
    armed_ = armed;
    setButtonText(playing ? "Pause" : "Play");
    setToggleState(playing, juce::dontSendNotification);
    repaint();
}

void PlayButton::paintButton(juce::Graphics& g, bool hover, bool down) {
    const auto bounds = getLocalBounds().toFloat().reduced(1.5f);

    juce::Colour fill = palette_.panel;
    if (down)
        fill = palette_.panel.brighter(0.16f);
    if (!down && hover)
        fill = palette_.surfaceHover;
    if (!playing_ && armed_)
        fill = palette_.surfaceDark;
    if (playing_)
        fill = palette_.accentPrimary;

    g.setColour(fill);
    g.fillRoundedRectangle(bounds, 8.0f);

    juce::Colour border = palette_.panelEdge;
    float stroke = 1.2f;
    if (hover || hasKeyboardFocus(false))
        border = palette_.accentSecondary;
    if (armed_ && !playing_) {
        border = palette_.accentSecondary;
        stroke = 2.0f;
    }
    if (playing_)
        border = palette_.accentPrimary.brighter(0.25f);

    g.setColour(border);
    g.drawRoundedRectangle(bounds, 8.0f, stroke);

    auto iconColour = palette_.text;
    if (armed_ && !playing_)
        iconColour = palette_.accentSecondary;
    if (playing_)
        iconColour = palette_.background;

    g.setColour(iconColour);
    const float cx = bounds.getCentreX();
    const float cy = bounds.getCentreY();

    if (playing_) {
        g.fillRoundedRectangle(cx - 6.0f, cy - 7.5f, 4.2f, 15.0f, 1.2f);
        g.fillRoundedRectangle(cx + 1.8f, cy - 7.5f, 4.2f, 15.0f, 1.2f);
        return;
    }

    juce::Path triangle;
    triangle.addTriangle(cx - 5.0f, cy - 8.0f, cx - 5.0f, cy + 8.0f, cx + 8.0f, cy);
    g.fillPath(triangle);
}

TransportStrip::TransportStrip(OpenFruitAudioProcessor& processor, ParamRegistry& registry)
    : processor_(processor),
      registry_(registry),
      palette_(getPalette(engine::Theme::CyberpunkNeon)),
      swingKnob_("SWING", "Swing", "Delay alternating steps by up to half a step"),
      accentKnob_("ACCENT", "Accent", "Periodic accent amount. Stored step velocities remain unchanged."),
      everyKnob_("EVERY", "Every", "Accent every 2 to 16 steps. Raise Accent above 0% to hear it."),
      humanKnob_("HUMAN", "Human", "Subtle deterministic velocity, micro-timing (+-3 ms) and pitch (+-12 cents) humanization"),
      masterKnob_("MASTER", "Master", "Master mix level"),
      outputKnob_("OUTPUT", "Output", "Output gain in decibels", true) {

    playBtn_.onClick = [this] {
        processor_.engine().togglePlaying();
        updateFromParameters();
    };
    addAndMakeVisible(playBtn_);

    patternSeg_.configure({ "A", "B", "C", "D" },
                          { "Pattern A", "Pattern B", "Pattern C", "Pattern D" },
                          { "Pattern A", "Pattern B", "Pattern C", "Pattern D" });
    patternSeg_.bindChoiceParameter(processor_, params::kPage, &registry_, true);
    patternSeg_.onSelect = [this](int) {
        processor_.sessionState().setProperty(session::kFollowSong, false, nullptr);
        updateFromParameters();
    };
    patternSeg_.onSegmentPopup = [this](juce::Component& target, int idx) {
        if (onPatternMenu)
            onPatternMenu(target, static_cast<engine::Page>(idx));
    };
    addAndMakeVisible(patternSeg_);

    songToggle_.setTitle("Song mode");
    songToggle_.setTooltip("Chain the four sections in Song Mode");
    songToggle_.getProperties().set(prop::kSmallButton, true);
    songAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        processor_.apvts(), params::kSongMode, songToggle_);
    songToggle_.onClick = [this] { updateFromParameters(); };
    bindToggleControl(songToggle_, processor_, params::kSongMode, &registry_);
    addAndMakeVisible(songToggle_);

    followToggle_.setTitle("Follow");
    followToggle_.setTooltip("Show the pattern the song is playing. Picking a pattern turns this off.");
    followToggle_.getProperties().set(prop::kSmallButton, true);
    followToggle_.onClick = [this] {
        processor_.sessionState().setProperty(session::kFollowSong, followToggle_.getToggleState(), nullptr);
        updateFromParameters();
    };
    addAndMakeVisible(followToggle_);

    swingKnob_.bindParameter(processor_, params::kSwing, &registry_);
    accentKnob_.bindParameter(processor_, params::kAccentAmount, &registry_);
    everyKnob_.bindParameter(processor_, params::kAccentEvery, &registry_);
    humanKnob_.bindParameter(processor_, params::kHumanize, &registry_);
    addAndMakeVisible(swingKnob_);
    addAndMakeVisible(accentKnob_);
    addAndMakeVisible(everyKnob_);
    addAndMakeVisible(humanKnob_);

    tracksSeg_.configure({ "4", "8", "12", "16" },
                         { "4 tracks", "8 tracks", "12 tracks", "16 tracks" },
                         { "Show 4 tracks", "Show 8 tracks", "Show 12 tracks", "Show 16 tracks" },
                         true);
    tracksSeg_.bindChoiceParameter(processor_, params::kTrackCount, &registry_);
    tracksSeg_.onSelect = [this](int) { updateFromParameters(); };
    addAndMakeVisible(tracksSeg_);

    midiRoutingSeg_.configure(
        { "Octaves", "Channels" },
        { "Octaves MIDI mode", "Channels MIDI mode" },
        { "Octaves: each track listens to one MIDI octave on any channel (Track 1 = Oct 3, Track 2 = Oct 2, Track 3 = Oct 1, Track 4 = Oct 0, Track 5 = Oct 4...) and pitch-locks to the played note",
          "Channels: each track listens across all octaves on its assigned MIDI channel (Ch 1-16)" });
    midiRoutingSeg_.bindChoiceParameter(processor_, params::kMidiRouting, &registry_);
    midiRoutingSeg_.onSelect = [this](int) { updateFromParameters(); };
    addAndMakeVisible(midiRoutingSeg_);

    masterKnob_.bindParameter(processor_, params::kMasterVol, &registry_);
    outputKnob_.bindParameter(processor_, params::kOutputDb, &registry_);
    addAndMakeVisible(masterKnob_);
    addAndMakeVisible(outputKnob_);

    updateFromParameters();
}

TransportStrip::~TransportStrip() {
    registry_.unregisterControl(&songToggle_);
}

void TransportStrip::setPalette(const Palette& palette) {
    palette_ = palette;
    playBtn_.setPalette(palette);
    patternSeg_.setAccentColour(palette.accentPrimary);
    tracksSeg_.setAccentColour(palette.accentPrimary);
    midiRoutingSeg_.setAccentColour(palette.accentPrimary);
    for (auto* knob : { &swingKnob_, &accentKnob_, &everyKnob_, &humanKnob_, &masterKnob_, &outputKnob_ }) {
        knob->setPalette(palette);
        knob->setAccentColour(palette.accentPrimary);
    }
    repaint();
}

void TransportStrip::updateFromParameters() {
    const auto& midiCc = processor_.midiCc();
    const int page = juce::jlimit(0, engine::kNumPages - 1, juce::roundToInt(midiCc.valueFor(params::kPage)));
    const int countIdx = juce::jlimit(0, 3, juce::roundToInt(midiCc.valueFor(params::kTrackCount)));
    const int nextTrackCount = engine::kTrackCountChoices[static_cast<size_t>(countIdx)];
    const int routingIdx = midiCc.valueFor(params::kMidiRouting) > 0.5f ? 1 : 0;
    const auto nextMidiRouting = static_cast<engine::MidiRouting>(routingIdx);
    const bool song = midiCc.valueFor(params::kSongMode) > 0.5f;
    const float accentAmount = midiCc.valueFor(params::kAccentAmount);

    engine::SongSections sections;
    for (int i = 0; i < engine::kNumSections; ++i) {
        const int secPage = juce::jlimit(
            0, engine::kNumPages - 1,
            juce::roundToInt(midiCc.valueFor(params::sectionId(params::SectionParam::Page, i))));
        const int secBars = juce::jlimit(
            1, 32,
            juce::roundToInt(midiCc.valueFor(params::sectionId(params::SectionParam::Bars, i))));
        const bool secFill = midiCc.valueFor(params::sectionId(params::SectionParam::Fill, i)) > 0.5f;
        sections[static_cast<size_t>(i)] = { static_cast<engine::Page>(secPage), secBars, secFill };
    }

    const auto& engine = processor_.engine();
    const bool playing = engine.isPlaying();
    const bool armed = engine.isHostSyncArmed();
    const auto songPos = engine::songPositionAt(sections, std::max(0.0, engine.displayPpq()));
    const bool follow = static_cast<bool>(processor_.sessionState().getProperty(session::kFollowSong, false));

    followToggle_.setEnabled(song);
    followToggle_.setToggleState(follow, juce::dontSendNotification);

    const auto nextShownPage = song && playing && follow ? songPos.page : static_cast<engine::Page>(page);
    const bool nextPlayheadLive = !song || songPos.page == nextShownPage;

    patternSeg_.setSelectedIndex(static_cast<int>(nextShownPage), juce::dontSendNotification);
    for (int i = 0; i < engine::kNumPages; ++i) {
        const juce::String verb = song ? "Edit pattern " : "Edit and play pattern ";
        const juce::String note = song ? ". The song sections choose what plays." : ".";
        patternSeg_.setSegmentTooltip(
            i, verb + engine::kPageNames[static_cast<size_t>(i)] + note + " Right-click for pattern menu.");
    }

    tracksSeg_.setSelectedIndex(countIdx, juce::dontSendNotification);
    midiRoutingSeg_.setSelectedIndex(routingIdx, juce::dontSendNotification);
    everyKnob_.setAlpha(accentAmount > 0.0f ? 1.0f : 0.45f);

    playBtn_.setTransportState(playing, armed);

    const double ppq = std::max(0.0, engine.displayPpq());
    const int totalSteps = static_cast<int>(std::floor(ppq * 4.0 + 1.0e-9));
    const int bar = totalSteps / 16 + 1;
    const int beat = (totalSteps / 4) % 4 + 1;
    const int step = totalSteps % 4 + 1;
    const auto nextPosText = juce::String(bar).paddedLeft('0', 3) + "." + juce::String(beat) + "." + juce::String(step);

    int nextStatusIndex = 0;
    juce::String nextStateText = "STOPPED";
    if (!playing && armed) {
        nextStatusIndex = 1;
        nextStateText = "ARMED";
    }
    if (playing) {
        nextStatusIndex = 2;
        nextStateText = "PLAYING";
    }

    const double rawBpm = engine.displayBpm();
    const double bpm = rawBpm > 1.0 ? rawBpm : 120.0;
    const auto nextBpmText = juce::String(bpm, 1) + " BPM";

    if (nextPosText != lcdPosText_ || nextStateText != lcdStateText_
        || nextBpmText != lcdBpmText_ || nextStatusIndex != lcdStatusIndex_) {
        lcdPosText_ = nextPosText;
        lcdStateText_ = nextStateText;
        lcdBpmText_ = nextBpmText;
        lcdStatusIndex_ = nextStatusIndex;
        repaint(lcdBounds_);
    }

    const bool pageChanged = nextShownPage != shownPage_ || nextPlayheadLive != playheadLive_;
    const bool countChanged = nextTrackCount != trackCount_;
    const bool routingChanged = nextMidiRouting != midiRouting_;
    const bool songChanged = song != songMode_;
    shownPage_ = nextShownPage;
    playheadLive_ = nextPlayheadLive;
    trackCount_ = nextTrackCount;
    midiRouting_ = nextMidiRouting;
    songMode_ = song;

    if (countChanged && onTrackCountChanged)
        onTrackCountChanged();
    if (routingChanged && onMidiRoutingChanged)
        onMidiRoutingChanged();
    if (pageChanged && onShownPageChanged)
        onShownPageChanged();
    if (songChanged && onSongModeChanged)
        onSongModeChanged();
}

void TransportStrip::paint(juce::Graphics& g) {
    const auto card = getLocalBounds().toFloat();
    g.setColour(palette_.panel);
    g.fillRoundedRectangle(card, 8.0f);
    g.setColour(palette_.panelEdge);
    g.drawRoundedRectangle(card.reduced(0.5f), 8.0f, 1.0f);

    const auto lcd = lcdBounds_.toFloat();
    g.setColour(palette_.surfaceWell);
    g.fillRoundedRectangle(lcd, 6.0f);
    g.setColour(palette_.panelEdge);
    g.drawRoundedRectangle(lcd.reduced(0.5f), 6.0f, 1.0f);

    const std::array<juce::Colour, 3> stateColours {
        palette_.text, palette_.accentSecondary, palette_.accentPrimary
    };
    const auto activeColour = stateColours[static_cast<size_t>(lcdStatusIndex_)];

    auto lcdInner = lcdBounds_.reduced(10, 5);
    auto topLine = lcdInner.removeFromTop(26);
    g.setColour(activeColour);
    g.setFont(fonts_->mono(19.0f));
    g.drawText(lcdPosText_, topLine, juce::Justification::centredLeft, false);

    auto bottomLine = lcdInner;
    g.setFont(fonts_->mono(10.5f));
    g.setColour(lcdStatusIndex_ == 0 ? palette_.textDim : activeColour);
    g.drawText(lcdStateText_, bottomLine.removeFromLeft(60), juce::Justification::centredLeft, false);
    g.setColour(palette_.textDim);
    g.drawText(lcdBpmText_, bottomLine, juce::Justification::centredRight, false);

    g.setColour(palette_.borderSubtle);
    for (int x : dividerXs_)
        g.drawVerticalLine(x, 12.0f, static_cast<float>(getHeight() - 12));

    const std::array<const char*, 6> groupNames { "PATTERN", "SONG", "GROOVE", "TRACKS", "MIDI INPUT", "GAIN" };
    g.setFont(fonts_->label(11.5f).withExtraKerningFactor(0.08f));
    g.setColour(palette_.textDim);
    for (size_t i = 0; i < groupNames.size(); ++i)
        g.drawText(groupNames[i], groupLabelBounds_[i], juce::Justification::centredLeft, false);
}

void TransportStrip::resized() {
    const int width = getWidth();
    const int extra = juce::jmax(0, width - 1080);
    const int halfGap = juce::jlimit(4, 16, 4 + extra / 28);

    int x = 10;
    playBtn_.setBounds(x, (getHeight() - 52) / 2, 48, 52);
    x += 48 + 8;

    const int lcdW = juce::jlimit(150, 168, 150 + extra / 16);
    lcdBounds_ = juce::Rectangle<int>(x, (getHeight() - 54) / 2, lcdW, 54);
    x += lcdW + halfGap;

    dividerXs_[0] = x;
    x += halfGap;

    const int headerY = 4;
    const int headerH = 14;
    const int ctrlY = 24;
    const int ctrlH = 34;
    const int knobY = 17;
    const int knobH = getHeight() - knobY - 2;

    const int patternW = juce::jlimit(112, 140, 112 + extra / 16);
    groupLabelBounds_[0] = { x, headerY, patternW, headerH };
    patternSeg_.setBounds(x, ctrlY, patternW, ctrlH);
    x += patternW + 5;

    const int songW = juce::jlimit(48, 60, 48 + extra / 28);
    const int followW = juce::jlimit(52, 64, 52 + extra / 28);
    groupLabelBounds_[1] = { x, headerY, songW + 3 + followW, headerH };
    songToggle_.setBounds(x, ctrlY, songW, ctrlH);
    followToggle_.setBounds(x + songW + 3, ctrlY, followW, ctrlH);
    x += songW + 3 + followW + halfGap;

    dividerXs_[1] = x;
    x += halfGap;

    const int grooveKnobW = juce::jlimit(52, 70, 52 + extra / 18);
    groupLabelBounds_[2] = { x, headerY, grooveKnobW * 4 + 6, headerH };
    swingKnob_.setBounds(x, knobY, grooveKnobW, knobH);
    accentKnob_.setBounds(x + grooveKnobW + 2, knobY, grooveKnobW, knobH);
    everyKnob_.setBounds(x + (grooveKnobW + 2) * 2, knobY, grooveKnobW, knobH);
    humanKnob_.setBounds(x + (grooveKnobW + 2) * 3, knobY, grooveKnobW, knobH);
    x += grooveKnobW * 4 + 6 + halfGap;

    dividerXs_[2] = x;
    x += halfGap;

    const int tracksW = juce::jlimit(106, 132, 106 + extra / 18);
    groupLabelBounds_[3] = { x, headerY, tracksW, headerH };
    tracksSeg_.setBounds(x, ctrlY, tracksW, ctrlH);
    x += tracksW + 6;

    const int midiRoutingW = juce::jlimit(132, 156, 132 + extra / 18);
    groupLabelBounds_[4] = { x, headerY, midiRoutingW, headerH };
    midiRoutingSeg_.setBounds(x, ctrlY, midiRoutingW, ctrlH);
    x += midiRoutingW + halfGap;

    dividerXs_[3] = x;
    x += halfGap;

    const int masterKnobW = juce::jlimit(56, 74, (width - x - 12) / 2);
    groupLabelBounds_[5] = { x, headerY, masterKnobW * 2 + 4, headerH };
    masterKnob_.setBounds(x, knobY, masterKnobW, knobH);
    outputKnob_.setBounds(x + masterKnobW + 4, knobY, masterKnobW, knobH);
}

} // namespace openfruit::editor
