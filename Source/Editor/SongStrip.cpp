#include "SongStrip.h"
#include "FruitLookAndFeel.h"

#include <algorithm>
#include <cmath>

namespace openfruit::editor {

SongStrip::SongStrip(OpenFruitAudioProcessor& processor, ParamRegistry& registry)
    : processor_(processor),
      registry_(registry),
      palette_(getPalette(engine::Theme::CyberpunkNeon)) {

    for (int i = 0; i < engine::kNumSections; ++i) {
        auto& card = cards_[static_cast<size_t>(i)];
        const juce::String sectionLabel = "Section " + juce::String(i + 1);

        card.pageBox.addItemList({ "A", "B", "C", "D" }, 1);
        card.pageBox.setTitle(sectionLabel + " pattern");
        card.pageBox.setTooltip("Pattern page for " + sectionLabel);
        const auto pageParamId = params::sectionId(params::SectionParam::Page, i);
        card.pageAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            processor_.apvts(), pageParamId, card.pageBox);
        bindComboControl(card.pageBox, processor_, pageParamId, &registry_);
        addAndMakeVisible(card.pageBox);

        const auto barsParamId = params::sectionId(params::SectionParam::Bars, i);
        card.barsSlider.setSliderStyle(juce::Slider::LinearBar);
        card.barsSlider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 44, 28);
        card.barsSlider.setTitle(sectionLabel + " bars");
        card.barsSlider.setTooltip("Number of bars in " + sectionLabel + " (drag or type)");
        card.barsAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            processor_.apvts(), barsParamId, card.barsSlider);
        bindSliderControl(card.barsSlider, processor_, barsParamId, &registry_);
        addAndMakeVisible(card.barsSlider);

        const auto stepBars = [this, barsParamId](int delta) {
            processor_.midiCc().clearOverride(barsParamId);
            if (auto* param = processor_.apvts().getParameter(barsParamId)) {
                const float cur = processor_.midiCc().valueFor(barsParamId);
                const float next = std::clamp(std::round(cur) + static_cast<float>(delta), 1.0f, 32.0f);
                param->beginChangeGesture();
                param->setValueNotifyingHost(param->convertTo0to1(next));
                param->endChangeGesture();
            }
        };

        card.minusBtn.setTitle("Decrease " + sectionLabel + " bars");
        card.minusBtn.setTooltip("Decrease bars in " + sectionLabel);
        card.minusBtn.getProperties().set(prop::kMonoFont, true);
        card.minusBtn.onClick = [stepBars] { stepBars(-1); };
        card.minusBtn.onPopupMenu = [this, &btn = card.minusBtn, barsParamId] {
            showThreeItemParamMenu(btn, processor_, barsParamId, &registry_);
        };
        addAndMakeVisible(card.minusBtn);

        card.plusBtn.setTitle("Increase " + sectionLabel + " bars");
        card.plusBtn.setTooltip("Increase bars in " + sectionLabel);
        card.plusBtn.getProperties().set(prop::kMonoFont, true);
        card.plusBtn.onClick = [stepBars] { stepBars(1); };
        card.plusBtn.onPopupMenu = [this, &btn = card.plusBtn, barsParamId] {
            showThreeItemParamMenu(btn, processor_, barsParamId, &registry_);
        };
        addAndMakeVisible(card.plusBtn);

        const auto fillParamId = params::sectionId(params::SectionParam::Fill, i);
        card.fillBtn.setTitle(sectionLabel + " fill");
        card.fillBtn.setTooltip("Use Page D as a one-bar fill at this section's end");
        card.fillBtn.getProperties().set(prop::kSmallButton, true);
        card.fillAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            processor_.apvts(), fillParamId, card.fillBtn);
        bindToggleControl(card.fillBtn, processor_, fillParamId, &registry_);
        addAndMakeVisible(card.fillBtn);
    }

    updateFromEngine();
}

SongStrip::~SongStrip() {
    for (const auto& card : cards_) {
        registry_.unregisterControl(&card.pageBox);
        registry_.unregisterControl(&card.barsSlider);
        registry_.unregisterControl(&card.fillBtn);
    }
}

void SongStrip::setPalette(const Palette& palette) {
    palette_ = palette;
    repaint();
}

void SongStrip::updateFromEngine() {
    const auto& midiCc = processor_.midiCc();
    const bool song = midiCc.valueFor(params::kSongMode) > 0.5f;
    const auto& engine = processor_.engine();
    const bool playing = engine.isPlaying();

    if (!song || !playing) {
        if (playingSection_ != -1) {
            playingSection_ = -1;
            playingProgress_ = 0.0f;
            repaint();
        }
        return;
    }

    engine::SongSections sections;
    for (int i = 0; i < engine::kNumSections; ++i) {
        const int page = juce::jlimit(
            0, engine::kNumPages - 1,
            juce::roundToInt(midiCc.valueFor(params::sectionId(params::SectionParam::Page, i))));
        const int bars = juce::jlimit(
            1, 32,
            juce::roundToInt(midiCc.valueFor(params::sectionId(params::SectionParam::Bars, i))));
        const bool fill = midiCc.valueFor(params::sectionId(params::SectionParam::Fill, i)) > 0.5f;
        sections[static_cast<size_t>(i)] = { static_cast<engine::Page>(page), bars, fill };
    }

    const double ppq = std::max(0.0, engine.displayPpq());
    const auto pos = engine::songPositionAt(sections, ppq);
    const int totalBars = sections[static_cast<size_t>(pos.section)].bars;
    const double barFrac = std::fmod(ppq / 4.0, 1.0);
    const float progress = juce::jlimit(
        0.0f, 1.0f,
        static_cast<float>((static_cast<double>(pos.bar) + barFrac) / static_cast<double>(std::max(1, totalBars))));

    if (pos.section != playingSection_ || pos.bar != playingBar_ || totalBars != playingTotalBars_
        || std::abs(progress - playingProgress_) > 0.005f) {
        playingSection_ = pos.section;
        playingBar_ = pos.bar;
        playingTotalBars_ = totalBars;
        playingProgress_ = progress;
        repaint();
    }
}

void SongStrip::paint(juce::Graphics& g) {
    for (size_t i = 0; i < cards_.size(); ++i) {
        const auto& card = cards_[i];
        const auto rect = card.bounds.toFloat();
        const bool isPlaying = static_cast<int>(i) == playingSection_;

        auto cardFill = palette_.panel;
        if (isPlaying)
            cardFill = palette_.panel.interpolatedWith(palette_.accentPrimary, 0.12f);
        g.setColour(cardFill);
        g.fillRoundedRectangle(rect, 8.0f);

        if (isPlaying) {
            juce::Graphics::ScopedSaveState clipState(g);
            juce::Path cardClip;
            cardClip.addRoundedRectangle(rect, 8.0f);
            g.reduceClipRegion(cardClip);

            const auto barArea = rect.withTop(rect.getBottom() - 3.5f);
            g.setColour(palette_.surfaceWell);
            g.fillRect(barArea);
            g.setColour(palette_.accentPrimary);
            g.fillRect(barArea.withWidth(barArea.getWidth() * playingProgress_));
        }

        const auto edgeColour = isPlaying ? palette_.accentPrimary : palette_.panelEdge;
        g.setColour(edgeColour);
        g.drawRoundedRectangle(rect.reduced(0.5f), 8.0f, isPlaying ? 1.5f : 1.0f);

        auto textZone = card.labelBounds;
        g.setColour(isPlaying ? palette_.accentPrimary : palette_.text);
        g.setFont(fonts_->label(11.5f));
        const juce::String secName = "SEC " + juce::String(static_cast<int>(i) + 1);
        if (!isPlaying) {
            g.drawText(secName, textZone, juce::Justification::centredLeft, false);
            continue;
        }

        g.drawText(secName, textZone.removeFromTop(15), juce::Justification::centredLeft, false);
        g.setColour(palette_.accentPrimary);
        g.setFont(fonts_->mono(10.0f));
        const juce::String barText = "bar " + juce::String(playingBar_ + 1) + " of " + juce::String(playingTotalBars_);
        g.drawText(barText, textZone, juce::Justification::centredLeft, false);
    }
}

void SongStrip::resized() {
    constexpr int gap = 8;
    const int width = getWidth();
    const int cardW = (width - gap * 3) / 4;

    for (int i = 0; i < engine::kNumSections; ++i) {
        auto& card = cards_[static_cast<size_t>(i)];
        const int x = i * (cardW + gap);
        const int w = i == 3 ? width - x : cardW;
        card.bounds = { x, 0, w, getHeight() };

        auto inner = card.bounds.reduced(6, 10);
        inner.removeFromBottom(2);
        const int ctrlH = juce::jlimit(24, 30, inner.getHeight());
        const int cy = inner.getY() + (inner.getHeight() - ctrlH) / 2;

        const int labelW = juce::jlimit(58, 74, inner.getWidth() - 188);
        card.labelBounds = { inner.getX(), inner.getY(), labelW, inner.getHeight() };

        int rightX = inner.getRight();
        const int fillW = 38;
        card.fillBtn.setBounds(rightX - fillW, cy, fillW, ctrlH);
        rightX -= fillW + 4;

        const int stepBtnW = 24;
        card.plusBtn.setBounds(rightX - stepBtnW, cy, stepBtnW, ctrlH);
        rightX -= stepBtnW + 2;

        const int barsW = juce::jlimit(38, 52, inner.getWidth() - labelW - 148);
        card.barsSlider.setBounds(rightX - barsW, cy, barsW, ctrlH);
        rightX -= barsW + 2;

        card.minusBtn.setBounds(rightX - stepBtnW, cy, stepBtnW, ctrlH);
        rightX -= stepBtnW + 4;

        const int pageX = inner.getX() + labelW + 4;
        const int pageW = juce::jmax(40, rightX - pageX);
        card.pageBox.setBounds(pageX, cy, pageW, ctrlH);
    }
}

} // namespace openfruit::editor
