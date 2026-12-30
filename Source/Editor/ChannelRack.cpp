#include "ChannelRack.h"

#include <algorithm>

namespace openfruit::editor {

ChannelRack::ChannelRack(OpenFruitAudioProcessor& processor, ParamRegistry& registry)
    : processor_(processor),
      registry_(registry),
      palette_(getPalette(engine::Theme::CyberpunkNeon)) {

    viewport_.setViewedComponent(&grid_, false);
    viewport_.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport_);

    for (int i = 0; i < engine::kMaxTracks; ++i) {
        auto row = std::make_unique<TrackRow>(i, processor_, registry_);
        row->onSelectTrack = [this](int trackIdx) {
            if (onSelectTrack)
                onSelectTrack(trackIdx);
        };
        row->onSelectStep = [this](int trackIdx, int stepIdx) {
            if (onSelectStep)
                onSelectStep(trackIdx, stepIdx);
        };
        row->onOpenBrowser = [this](int trackIdx) { openSampleBrowser(trackIdx); };
        row->onStepsEdited = [this](std::vector<plugin::StepChange> changes) {
            if (onStepsEdited)
                onStepsEdited(std::move(changes));
        };
        row->onSampleLoaded = [this] {
            if (onSampleLoaded)
                onSampleLoaded();
        };
        row->onRowMenu = [this](juce::Component& target, engine::Page page, int trackIdx) {
            if (onRowMenu)
                onRowMenu(target, page, trackIdx);
        };
        grid_.addAndMakeVisible(*row);
        rows_[static_cast<size_t>(i)] = std::move(row);
    }

    setVisibleTrackCount(visibleTrackCount_);
}

void ChannelRack::setPalette(const Palette& palette) {
    palette_ = palette;
    for (auto& row : rows_)
        row->setPalette(palette);
    if (activeBrowser_ != nullptr)
        activeBrowser_->setPalette(palette);
    repaint();
}

void ChannelRack::setVisibleTrackCount(int count) {
    visibleTrackCount_ = std::clamp(count, 4, engine::kMaxTracks);
    if (activeBrowser_ != nullptr && activeBrowser_->targetTrackIndex() >= visibleTrackCount_)
        closeSampleBrowser();

    for (int i = 0; i < engine::kMaxTracks; ++i)
        rows_[static_cast<size_t>(i)]->setVisible(i < visibleTrackCount_);

    layoutRows();
    updateFromEngine();
}

void ChannelRack::setShownPage(engine::Page page, bool playheadLive, bool followingSong) {
    const bool headerChanged = shownPage_ != page || playheadLive_ != playheadLive || followingSong_ != followingSong;
    shownPage_ = page;
    playheadLive_ = playheadLive;
    followingSong_ = followingSong;
    if (headerChanged) {
        updateFromEngine();
        repaint(0, 0, getWidth(), kHeaderHeight);
    }
}

void ChannelRack::setSelectedTrack(int trackIdx) {
    selectedTrack_ = std::clamp(trackIdx, 0, visibleTrackCount_ - 1);
    updateFromEngine();

    const int rowY = rows_[static_cast<size_t>(selectedTrack_)]->getY();
    const int rowBottom = rows_[static_cast<size_t>(selectedTrack_)]->getBottom();
    const int viewY = viewport_.getViewPositionY();
    const int viewH = viewport_.getHeight();
    if (rowY < viewY)
        viewport_.setViewPosition(0, rowY);
    if (rowBottom > viewY + viewH)
        viewport_.setViewPosition(0, juce::jmax(0, rowBottom - viewH));
}

void ChannelRack::setSelectedStep(int trackIdx, int stepIdx) {
    selectedTrack_ = std::clamp(trackIdx, 0, visibleTrackCount_ - 1);
    selectedStep_ = stepIdx;
    for (int i = 0; i < engine::kMaxTracks; ++i)
        rows_[static_cast<size_t>(i)]->setSelectedStep(i == selectedTrack_ ? selectedStep_ : -1);
    updateFromEngine();
}

void ChannelRack::updateFromEngine() {
    const auto& midiCc = processor_.midiCc();
    const bool anySolo = std::any_of(rows_.begin(), rows_.begin() + visibleTrackCount_,
        [&midiCc](const auto& row) {
            return midiCc.valueFor(params::trackId(params::TrackParam::Solo, row->trackIndex())) > 0.5f;
        });

    for (int i = 0; i < visibleTrackCount_; ++i) {
        auto& row = *rows_[static_cast<size_t>(i)];
        row.setSelectedStep(i == selectedTrack_ ? selectedStep_ : -1);
        row.updateFromState(shownPage_, i == selectedTrack_, anySolo);
    }
}

void ChannelRack::updatePlayheadAndMeters() {
    const auto& engine = processor_.engine();
    const bool playing = engine.isPlaying();
    uint32_t nextMask = 0;

    for (int i = 0; i < visibleTrackCount_; ++i) {
        int step = -1;
        if (playing && engine.trackSettings(i).mode == openfruit::engine::TrackMode::Sequence)
            step = engine.currentStep(i);
        auto& row = *rows_[static_cast<size_t>(i)];
        row.updatePlayhead(step, playheadLive_);
        row.tickPadGlows();
        row.updateMeter();
        if (step >= 0 && step < engine::kStepsPerPage)
            nextMask |= (1u << step);
    }

    if (nextMask != playheadMask_) {
        playheadMask_ = nextMask;
        repaint(0, 0, getWidth(), kHeaderHeight);
    }
}

SampleBrowserModal* ChannelRack::openSampleBrowser(int trackIdx, const juce::File& folder) {
    closeSampleBrowser();

    // Each slot reopens in its own folder with its own filters; only an explicit folder overrides that.
    if (folder.isDirectory()) {
        lastBrowsedFolder_ = folder;
        processor_.setSampleFolder(folder);
    }

    activeBrowser_ = std::make_unique<SampleBrowserModal>(trackIdx, processor_, folder);
    activeBrowser_->setPalette(palette_);
    activeBrowser_->onClose = [this] { closeSampleBrowser(); };
    activeBrowser_->onSampleLoaded = [this] {
        updateFromEngine();
        if (onSampleLoaded)
            onSampleLoaded();
    };
    activeBrowser_->onFolderChanged = [this](const juce::File& nextFolder) {
        lastBrowsedFolder_ = nextFolder;
        if (nextFolder.isDirectory())
            processor_.setSampleFolder(nextFolder);
    };

    viewport_.setVisible(false);
    addAndMakeVisible(*activeBrowser_);
    activeBrowser_->setBounds(getLocalBounds());
    activeBrowser_->grabKeyboardFocus();
    return activeBrowser_.get();
}

void ChannelRack::closeSampleBrowser() {
    if (activeBrowser_ == nullptr)
        return;
    removeChildComponent(activeBrowser_.get());
    activeBrowser_.reset();
    viewport_.setVisible(true);
    updateFromEngine();
    repaint();
}

void ChannelRack::paint(juce::Graphics& g) {
    const auto bounds = getLocalBounds().toFloat();
    g.setColour(palette_.surfaceWell);
    g.fillRoundedRectangle(bounds, 8.0f);

    if (activeBrowser_ == nullptr) {
        {
            juce::Graphics::ScopedSaveState clipState(g);
            juce::Path cardClip;
            cardClip.addRoundedRectangle(bounds, 8.0f);
            g.reduceClipRegion(cardClip);

            g.setColour(palette_.surfaceDark);
            g.fillRect(0, 0, getWidth(), kHeaderHeight);
            g.setColour(palette_.panelEdge);
            g.drawHorizontalLine(kHeaderHeight - 1, 0.0f, static_cast<float>(getWidth()));
        }

        const auto pageText = "Pattern " + juce::String(engine::kPageNames[static_cast<size_t>(shownPage_)]);
        g.setColour(palette_.text);
        g.setFont(fonts_->title(14.5f));
        g.drawText(pageText, 12, 0, 90, kHeaderHeight, juce::Justification::centredLeft, false);

        if (followingSong_) {
            const auto badge = juce::Rectangle<float>(104.0f, 7.0f, 102.0f, 18.0f);
            g.setColour(palette_.accentSecondary.withAlpha(0.16f));
            g.fillRoundedRectangle(badge, 4.0f);
            g.setColour(palette_.accentSecondary);
            g.setFont(fonts_->label(10.5f));
            g.drawText("following song", badge.toNearestInt(), juce::Justification::centred, false);
        }

        const bool isChannels = processor_.midiCc().valueFor(params::kMidiRouting) > 0.5f;
        const juce::String routingTag = isChannels ? "MIDI: Channels" : "MIDI: Octaves";
        const auto routingBadge = juce::Rectangle<float>(static_cast<float>(kTrackLaneWidth - 114), 7.0f, 104.0f, 18.0f);
        g.setColour(palette_.accentPrimary.withAlpha(0.13f));
        g.fillRoundedRectangle(routingBadge, 4.0f);
        g.setColour(palette_.accentPrimary.withAlpha(0.45f));
        g.drawRoundedRectangle(routingBadge.reduced(0.5f), 4.0f, 1.0f);
        g.setColour(palette_.accentPrimary);
        g.setFont(fonts_->label(10.5f));
        g.drawText(routingTag, routingBadge.toNearestInt(), juce::Justification::centred, false);

        const int padStartX = viewport_.getX() + kTrackLaneWidth;
        const int padTotalW = juce::jmax(16, grid_.getWidth() - kTrackLaneWidth - kPadGroupGap * 3 - 4);
        for (int s = 0; s < engine::kStepsPerPage; ++s) {
            const int groupOffset = (s / 4) * kPadGroupGap;
            const int left = padStartX + groupOffset + s * padTotalW / engine::kStepsPerPage;
            const int right = padStartX + groupOffset + (s + 1) * padTotalW / engine::kStepsPerPage;
            const auto numRect = juce::Rectangle<int>(left, 3, right - left, kHeaderHeight - 6);
            const bool isPlayingStep = ((playheadMask_ >> s) & 1u) != 0;

            if (isPlayingStep) {
                auto pillColour = palette_.text.withAlpha(0.35f);
                if (playheadLive_)
                    pillColour = palette_.accentPrimary;
                g.setColour(pillColour);
                g.fillRoundedRectangle(numRect.reduced(3, 2).toFloat(), 4.0f);
            }

            auto digitColour = s % 4 == 0 ? palette_.accentSecondary : palette_.textDim;
            if (isPlayingStep)
                digitColour = palette_.background;
            g.setColour(digitColour);
            g.setFont(fonts_->mono(11.5f));
            g.drawText(juce::String(s + 1), numRect, juce::Justification::centred, false);
        }
    }

    g.setColour(palette_.panelEdge);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 8.0f, 1.0f);
}

void ChannelRack::resized() {
    if (activeBrowser_ != nullptr)
        activeBrowser_->setBounds(getLocalBounds());
    layoutRows();
}

void ChannelRack::layoutRows() {
    auto area = getLocalBounds();
    area.removeFromTop(kHeaderHeight);
    area.reduce(1, 1);
    viewport_.setBounds(area);

    const int availH = juce::jmax(38, area.getHeight());
    const int rowHeight = std::clamp(availH / visibleTrackCount_, 38, 76);
    const int totalH = rowHeight * visibleTrackCount_;
    const bool needsScroll = totalH > area.getHeight();
    int scrollW = 0;
    if (needsScroll)
        scrollW = viewport_.getScrollBarThickness();
    const int rowW = juce::jmax(400, area.getWidth() - scrollW);

    grid_.setSize(rowW, totalH);
    for (int i = 0; i < visibleTrackCount_; ++i)
        rows_[static_cast<size_t>(i)]->setBounds(0, i * rowHeight, rowW, rowHeight);
}

} // namespace openfruit::editor
