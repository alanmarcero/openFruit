#include "ParamBinding.h"
#include "FruitLookAndFeel.h"
#include "suite/MidiCcControls.h"

#include <algorithm>
#include <cmath>

namespace openfruit::editor {

namespace {

constexpr int kLockMenuId = 100;
constexpr int kLearnMenuId = 101;
constexpr int kUnlearnMenuId = 102;
constexpr int kCcMenuBaseId = 10000;
constexpr int kValueListBaseId = 20000;
constexpr int kResetDefaultId = 30001;
constexpr int kEnterValueId = 30002;
constexpr int kCopyValueId = 30003;
constexpr int kPasteValueId = 30004;

} // namespace

void ParamRegistry::registerControl(juce::Component& control, const juce::String& paramId,
                                    std::function<void(float)> mirrorCallback) {
    std::erase_if(entries_, [&control](const Entry& entry) {
        return entry.control == nullptr || entry.control == &control;
    });
    entries_.push_back({ juce::Component::SafePointer<juce::Component>(&control), paramId, std::move(mirrorCallback) });
}

void ParamRegistry::unregisterControl(const juce::Component* control) {
    std::erase_if(entries_, [control](const Entry& entry) {
        return entry.control == nullptr || entry.control == control;
    });
}

void ParamRegistry::refreshAll(const juce::AudioProcessorValueTreeState& apvts, const MidiCcMapping& midiCc) {
    std::erase_if(entries_, [](const Entry& entry) { return entry.control == nullptr; });
    const juce::Identifier mirrorProperty("midiCcMirror");

    for (auto& entry : entries_) {
        if (entry.control == nullptr || !entry.control->isVisible())
            continue;

        if (!entry.mirrorCallback) {
            refreshMidiCcControl(*entry.control, entry.paramId, apvts, midiCc);
            continue;
        }

        const auto* raw = apvts.getRawParameterValue(entry.paramId);
        if (raw == nullptr || entry.control->isMouseButtonDown(true))
            continue;

        const float host = raw->load(std::memory_order_relaxed);
        const float effective = midiCc.valueFor(raw);
        const bool showingMidi = !juce::approximatelyEqual(host, effective);
        auto& properties = entry.control->getProperties();
        if (!showingMidi && !properties.contains(mirrorProperty))
            continue;

        entry.mirrorCallback(effective);
        if (showingMidi)
            properties.set(mirrorProperty, true);
        if (!showingMidi)
            properties.remove(mirrorProperty);
    }
}

void addThreeItemParamMenu(juce::PopupMenu& menu, OpenFruitAudioProcessor& processor,
                           const juce::String& paramId, std::vector<float>& valueItems,
                           bool hasCopied) {
    if (processor.apvts().getParameter(paramId) == nullptr)
        return;

    auto& midiCc = processor.midiCc();
    midiCc.addLockMenuItem(menu, paramId, kLockMenuId);

    const bool learning = midiCc.isLearning(paramId);
    const int assigned = midiCc.assignment(paramId);
    menu.addItem(kLearnMenuId, learning ? "Cancel MIDI Learn" : "MIDI Learn", true, learning);
    if (assigned >= 0)
        menu.addItem(kUnlearnMenuId, "MIDI Unlearn (CC " + juce::String(assigned) + ")");

    juce::PopupMenu ccSub;
    midiCc.addMenuItems(ccSub, paramId, kCcMenuBaseId);
    menu.addSubMenu("MIDI CC", ccSub);

    juce::PopupMenu valSub;
    valSub.addItem(kResetDefaultId, "Default");
    valSub.addItem(kEnterValueId, "Enter Value...");
    valSub.addItem(kCopyValueId, "Copy");
    valSub.addItem(kPasteValueId, "Paste", hasCopied);
    valSub.addSeparator();
    midiCc.addValueMenuItems(valSub, paramId, valueItems, kValueListBaseId);
    menu.addSubMenu("Value", valSub);
}

void handleParamMenuResult(juce::Component& target, OpenFruitAudioProcessor& processor,
                           const juce::String& paramId, int result,
                           const std::vector<float>& valueItems, bool& hasCopied) {
    auto& midiCc = processor.midiCc();
    if (midiCc.applyLockMenuItem(paramId, result, kLockMenuId))
        return;
    if (result == kLearnMenuId) {
        if (midiCc.isLearning(paramId)) { midiCc.cancelLearn(); return; }
        midiCc.startLearn(paramId, &target);
        return;
    }
    if (result == kUnlearnMenuId) {
        if (midiCc.assignment(paramId) != -1) {
            midiCc.assignCc(paramId, -1);
            processor.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
        }
        return;
    }
    if (midiCc.applyMenuItem(paramId, result, kCcMenuBaseId, &target))
        return;
    if (midiCc.applyValueMenuItem(paramId, result, valueItems, kValueListBaseId))
        return;
    if (result == kResetDefaultId) {
        midiCc.resetParamToDefault(paramId);
        return;
    }
    if (result == kEnterValueId) {
        midiCc.promptDirectValueEntry(paramId, target);
        return;
    }
    if (result == kCopyValueId) {
        if (midiCc.copyParamValue(paramId))
            hasCopied = true;
        return;
    }
    if (result == kPasteValueId && hasCopied)
        midiCc.pasteParamValue(paramId);
}

void showThreeItemParamMenu(juce::Component& target, OpenFruitAudioProcessor& processor,
                            const juce::String& paramId, ParamRegistry* registry) {
    juce::PopupMenu menu;
    std::vector<float> valueItems;
    const bool hasCopied = registry != nullptr && registry->hasCopiedValue;
    addThreeItemParamMenu(menu, processor, paramId, valueItems, hasCopied);
    if (menu.getNumItems() == 0)
        return;

    menu.setLookAndFeel(&target.getLookAndFeel());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target),
        [safeTarget = juce::Component::SafePointer<juce::Component>(&target),
         &processor, paramId, registry, items = std::move(valueItems)](int result) {
            if (safeTarget == nullptr || result == 0)
                return;
            bool fallbackCopied = true;
            bool& copiedRef = registry != nullptr ? registry->hasCopiedValue : fallbackCopied;
            handleParamMenuResult(*safeTarget, processor, paramId, result, items, copiedRef);
        });
}

void bindSliderControl(LockableSlider& slider, OpenFruitAudioProcessor& processor,
                       const juce::String& paramId, ParamRegistry* registry) {
    slider.setComponentID(paramId);
    slider.setMouseDragSensitivity(180);
    slider.setVelocityModeParameters(0.35, 1, 0.0, true, juce::ModifierKeys::shiftModifier);

    if (auto* param = processor.apvts().getParameter(paramId))
        slider.setDoubleClickReturnValue(true, static_cast<double>(param->convertFrom0to1(param->getDefaultValue())));

    auto previous = std::move(slider.onValueChange);
    slider.onValueChange = [&slider, &processor, paramId, prev = std::move(previous)] {
        if (slider.getProperties().contains("midiCcMirror"))
            processor.midiCc().clearOverride(paramId);
        if (prev)
            prev();
    };

    slider.onPopupMenu = [&slider, &processor, paramId, registry] {
        showThreeItemParamMenu(slider, processor, paramId, registry);
    };

    if (registry != nullptr)
        registry->registerControl(slider, paramId);
}

void bindToggleControl(LockableToggleButton& button, OpenFruitAudioProcessor& processor,
                       const juce::String& paramId, ParamRegistry* registry) {
    button.setComponentID(paramId);
    button.onPopupMenu = [&button, &processor, paramId, registry] {
        showThreeItemParamMenu(button, processor, paramId, registry);
    };
    auto previous = std::move(button.onClick);
    button.onClick = [&processor, paramId, prev = std::move(previous)] {
        processor.midiCc().clearOverride(paramId);
        if (prev)
            prev();
    };
    if (registry != nullptr)
        registry->registerControl(button, paramId);
}

void bindComboControl(LockableComboBox& combo, OpenFruitAudioProcessor& processor,
                      const juce::String& paramId, ParamRegistry* registry) {
    combo.setComponentID(paramId);
    combo.onPopupMenu = [&combo, &processor, paramId, registry] {
        showThreeItemParamMenu(combo, processor, paramId, registry);
    };
    auto previous = std::move(combo.onChange);
    combo.onChange = [&processor, paramId, prev = std::move(previous)] {
        processor.midiCc().clearOverride(paramId);
        if (prev)
            prev();
    };
    if (registry != nullptr)
        registry->registerControl(combo, paramId);
}

FruitKnob::FruitKnob(const juce::String& label, const juce::String& title,
                     const juce::String& tooltip, bool bipolar) {
    label_.setText(label, juce::dontSendNotification);
    label_.setJustificationType(juce::Justification::centred);
    label_.setBorderSize(juce::BorderSize<int>(0));
    addAndMakeVisible(label_);

    slider_.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    slider_.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 70, 15);
    slider_.setTitle(title);
    slider_.setTooltip(tooltip);
    slider_.getProperties().set(prop::kBipolarKnob, bipolar);
    addAndMakeVisible(slider_);
}

FruitKnob::~FruitKnob() {
    if (registry_ != nullptr)
        registry_->unregisterControl(&slider_);
}

void FruitKnob::bindParameter(OpenFruitAudioProcessor& processor, const juce::String& paramId,
                              ParamRegistry* registry, double skewCentre) {
    registry_ = registry;
    attachment_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor.apvts(), paramId, slider_);

    if (skewCentre > 0.0 && slider_.getMaximum() > slider_.getMinimum()) {
        juce::NormalisableRange<double> travel(slider_.getMinimum(), slider_.getMaximum(), slider_.getInterval());
        travel.setSkewForCentre(skewCentre);
        slider_.setNormalisableRange(travel);
    }

    bindSliderControl(slider_, processor, paramId, registry);
}

void FruitKnob::setAccentColour(juce::Colour colour) {
    slider_.setColour(juce::Slider::rotarySliderFillColourId, colour);
    slider_.repaint();
}

void FruitKnob::setPalette(const Palette& palette) {
    label_.setColour(juce::Label::textColourId, palette.textDim);
    const auto* lnf = dynamic_cast<FruitLookAndFeel*>(&getLookAndFeel());
    if (lnf != nullptr)
        label_.setFont(lnf->fonts().label(11.0f).withExtraKerningFactor(0.07f));
    repaint();
}

void FruitKnob::resized() {
    auto area = getLocalBounds();
    label_.setBounds(area.removeFromTop(13));
    slider_.setTextBoxStyle(juce::Slider::TextBoxBelow, false, area.getWidth(), 13);
    slider_.setBounds(area);
}

SegmentedControl::~SegmentedControl() {
    if (registry_ != nullptr)
        registry_->unregisterControl(this);
}

void SegmentedControl::configure(const juce::StringArray& labels, const juce::StringArray& titles,
                                 const juce::StringArray& tooltips, bool monoText) {
    buttons_.clear();
    const int count = labels.size();
    for (int i = 0; i < count; ++i) {
        auto button = std::make_unique<MenuTextButton>();
        button->setButtonText(labels[i]);
        auto titleText = labels[i];
        if (i < titles.size())
            titleText = titles[i];
        button->setTitle(titleText);
        if (i < tooltips.size())
            button->setTooltip(tooltips[i]);
        button->setClickingTogglesState(false);

        int segKind = 2;
        if (count <= 1)
            segKind = 0;
        if (count > 1 && i == 0)
            segKind = 1;
        if (count > 1 && i == count - 1)
            segKind = 3;
        button->getProperties().set(prop::kSegmentGroup, segKind);
        button->getProperties().set(prop::kMonoFont, monoText);
        button->getProperties().set(prop::kSmallButton, true);

        button->onClick = [this, i] {
            if (processor_ != nullptr && paramId_.isNotEmpty()) {
                processor_->midiCc().clearOverride(paramId_);
                if (auto* param = processor_->apvts().getParameter(paramId_)) {
                    param->beginChangeGesture();
                    param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(i)));
                    param->endChangeGesture();
                }
            }
            setSelectedIndex(i, juce::sendNotificationSync);
        };
        auto* rawBtn = button.get();
        button->onPopupMenu = [this, rawBtn, i] {
            if (onSegmentPopup) {
                onSegmentPopup(*rawBtn, i);
                return;
            }
            if (processor_ != nullptr && paramId_.isNotEmpty())
                showThreeItemParamMenu(*rawBtn, *processor_, paramId_, registry_);
        };

        addAndMakeVisible(*button);
        buttons_.push_back(std::move(button));
    }
    setSelectedIndex(selectedIndex_, juce::dontSendNotification);
    resized();
}

void SegmentedControl::bindChoiceParameter(OpenFruitAudioProcessor& processor, const juce::String& paramId,
                                           ParamRegistry* registry, bool useCustomPopup) {
    processor_ = &processor;
    registry_ = registry;
    paramId_ = paramId;
    setComponentID(paramId);

    if (!useCustomPopup)
        onSegmentPopup = {};

    if (registry != nullptr) {
        registry->registerControl(*this, paramId, [this](float effectiveValue) {
            setSelectedIndex(juce::roundToInt(effectiveValue), juce::dontSendNotification);
        });
    }
}

void SegmentedControl::setSelectedIndex(int index, juce::NotificationType notification) {
    selectedIndex_ = juce::jlimit(0, juce::jmax(0, static_cast<int>(buttons_.size()) - 1), index);
    for (size_t i = 0; i < buttons_.size(); ++i)
        buttons_[i]->setToggleState(static_cast<int>(i) == selectedIndex_, juce::dontSendNotification);
    if (notification != juce::dontSendNotification && onSelect)
        onSelect(selectedIndex_);
}

void SegmentedControl::setSegmentTooltip(int index, const juce::String& tooltip) {
    if (index >= 0 && index < static_cast<int>(buttons_.size()))
        buttons_[static_cast<size_t>(index)]->setTooltip(tooltip);
}

void SegmentedControl::setAccentColour(juce::Colour colour) {
    for (auto& button : buttons_)
        button->setColour(juce::TextButton::buttonOnColourId, colour);
}

void SegmentedControl::resized() {
    if (buttons_.empty())
        return;
    const int count = static_cast<int>(buttons_.size());
    const int width = getWidth();
    const int height = getHeight();
    for (int i = 0; i < count; ++i) {
        const int left = i * width / count;
        const int right = (i + 1) * width / count;
        buttons_[static_cast<size_t>(i)]->setBounds(left, 0, right - left, height);
    }
}

WaveformView::WaveformView() : palette_(getPalette(engine::Theme::CyberpunkNeon)) {
    setTitle("Waveform");
    setTooltip("Sample waveform");
}

void WaveformView::setPalette(const Palette& palette) {
    palette_ = palette;
    repaint();
}

void WaveformView::setSample(engine::SamplePtr sample) {
    if (sample_ == sample)
        return;
    sample_ = std::move(sample);
    rebuildWaveformPath();
    repaint();
}

void WaveformView::setMissing(bool missing) {
    if (isMissing_ == missing)
        return;
    isMissing_ = missing;
    repaint();
}

void WaveformView::setOverlayBadge(const juce::String& badge) {
    if (overlayBadge_ == badge)
        return;
    overlayBadge_ = badge;
    repaint();
}

void WaveformView::setLiveBadge(const juce::String& badge) {
    if (liveBadge_ == badge)
        return;
    liveBadge_ = badge;
    repaint();
}

void WaveformView::setTrimEditable(bool editable) {
    if (trimEditable_ == editable)
        return;
    trimEditable_ = editable;
    repaint();
}

void WaveformView::setTrimRegion(float start, float end, bool reversed) {
    const float clampedStart = juce::jlimit(0.0f, 0.99f, start);
    const float clampedEnd = juce::jlimit(clampedStart + 0.01f, 1.0f, end);
    if (std::abs(trimStart_ - clampedStart) < 1e-4f && std::abs(trimEnd_ - clampedEnd) < 1e-4f
        && reversed_ == reversed)
        return;
    trimStart_ = clampedStart;
    trimEnd_ = clampedEnd;
    reversed_ = reversed;
    repaint();
}

void WaveformView::setPlayhead(float normalizedPos) {
    const float next = (normalizedPos >= 0.0f && normalizedPos <= 1.0f) ? normalizedPos : -1.0f;
    if (std::abs(next - playhead_) < 0.002f)
        return;
    playhead_ = next;
    repaint();
}

void WaveformView::rebuildWaveformPath() {
    waveformPath_.clear();
    if (sample_ == nullptr || sample_->channels.empty())
        return;

    const auto& channel = sample_->channels.front();
    const size_t total = channel.size();
    if (total == 0)
        return;

    int targetWidth = getWidth();
    if (targetWidth <= 0)
        targetWidth = 260;
    const int bins = juce::jmax(32, juce::jmin(280, targetWidth));
    std::vector<std::pair<float, float>> extrema(static_cast<size_t>(bins));
    for (int i = 0; i < bins; ++i) {
        const size_t start = static_cast<size_t>(i) * total / static_cast<size_t>(bins);
        const size_t end = juce::jmax(start + 1, static_cast<size_t>(i + 1) * total / static_cast<size_t>(bins));
        float lo = 0.0f;
        float hi = 0.0f;
        for (size_t s = start; s < end && s < total; ++s) {
            const float sample = channel[s];
            lo = juce::jmin(lo, sample);
            hi = juce::jmax(hi, sample);
        }
        extrema[static_cast<size_t>(i)] = { juce::jmax(-1.0f, lo), juce::jmin(1.0f, hi) };
    }

    waveformPath_.preallocateSpace(bins * 2 + 4);
    for (int i = 0; i < bins; ++i) {
        const float x = (static_cast<float>(i) + 0.5f) / static_cast<float>(bins);
        const float y = 0.5f - 0.44f * extrema[static_cast<size_t>(i)].second;
        if (i == 0)
            waveformPath_.startNewSubPath(x, y);
        if (i > 0)
            waveformPath_.lineTo(x, y);
    }

    for (int i = bins - 1; i >= 0; --i) {
        const float x = (static_cast<float>(i) + 0.5f) / static_cast<float>(bins);
        const float y = 0.5f - 0.44f * extrema[static_cast<size_t>(i)].first;
        waveformPath_.lineTo(x, y);
    }
    waveformPath_.closeSubPath();
}

void WaveformView::resized() {
    rebuildWaveformPath();
}

void WaveformView::paint(juce::Graphics& g) {
    const auto bounds = getLocalBounds().toFloat();
    g.setColour(palette_.surfaceWell);
    g.fillRoundedRectangle(bounds, 6.0f);

    const auto inner = bounds.reduced(3.0f);
    g.setColour(palette_.panelEdge.withAlpha(0.45f));
    g.drawHorizontalLine(juce::roundToInt(inner.getCentreY()), inner.getX(), inner.getRight());

    if (!waveformPath_.isEmpty()) {
        const auto transform = juce::AffineTransform::scale(inner.getWidth(), inner.getHeight())
                                   .translated(inner.getX(), inner.getY());
        auto scaled = waveformPath_;
        scaled.applyTransform(transform);

        if (!trimEditable_) {
            g.setColour(palette_.accentPrimary.withAlpha(0.55f));
            g.fillPath(scaled);
            g.setColour(palette_.accentPrimary.withAlpha(0.85f));
            g.strokePath(scaled, juce::PathStrokeType(1.0f));
        }
        if (trimEditable_) {
            g.setColour(palette_.textDim.withAlpha(0.28f));
            g.fillPath(scaled);

            const float sx = inner.getX() + trimStart_ * inner.getWidth();
            const float ex = inner.getX() + trimEnd_ * inner.getWidth();
            const auto activeRect = inner.withX(sx).withRight(ex);
            {
                juce::Graphics::ScopedSaveState clipState(g);
                g.reduceClipRegion(activeRect.toNearestInt());
                g.setColour(palette_.accentPrimary.withAlpha(0.58f));
                g.fillPath(scaled);
                g.setColour(palette_.accentPrimary);
                g.strokePath(scaled, juce::PathStrokeType(1.0f));
            }

            g.setColour(palette_.surfaceWell.withAlpha(0.55f));
            if (trimStart_ > 0.0f)
                g.fillRect(inner.withRight(sx));
            if (trimEnd_ < 1.0f)
                g.fillRect(inner.withX(ex));

            const auto drawHandle = [&](float hx, juce::Colour colour, bool leftAligned) {
                g.setColour(colour);
                g.fillRect(hx - 1.0f, inner.getY(), 2.0f, inner.getHeight());
                const float tabX = leftAligned ? hx : hx - 8.0f;
                g.fillRoundedRectangle(tabX, inner.getY(), 8.0f, 11.0f, 2.0f);
            };
            drawHandle(sx, palette_.accentSecondary, true);
            drawHandle(ex, palette_.accentSecondary, false);

            if (reversed_) {
                g.setColour(palette_.accentSecondary);
                g.setFont(fonts_->mono(10.5f));
                g.drawText("REV <<", activeRect.reduced(6, 4).toNearestInt(), juce::Justification::bottomLeft, false);
            }
        }
    }

    if (isMissing_) {
        g.setColour(palette_.danger);
        g.setFont(fonts_->label(11.5f));
        g.drawFittedText("Missing sample — drop audio or click Browse",
                         inner.reduced(8.0f, 4.0f).toNearestInt(),
                         juce::Justification::centred, 2);
    }

    if (playhead_ >= 0.0f && !isMissing_) {
        const float px = inner.getX() + playhead_ * inner.getWidth();
        g.setColour(palette_.accentSecondary.withAlpha(0.28f));
        g.fillRect(px - 2.0f, inner.getY(), 5.0f, inner.getHeight());
        g.setColour(palette_.accentSecondary);
        g.fillRect(px - 0.75f, inner.getY(), 1.5f, inner.getHeight());
    }

    if (liveBadge_.isNotEmpty() && !isMissing_) {
        const auto font = fonts_->mono(10.0f);
        const int textW = juce::jmin(juce::roundToInt(inner.getWidth()) - 8,
                                     juce::roundToInt(juce::TextLayout::getStringWidth(font, liveBadge_)) + 12);
        const auto pill = juce::Rectangle<float>(inner.getX() + 4.0f,
                                                 inner.getY() + 4.0f,
                                                 static_cast<float>(textW), 16.0f);
        g.setColour(palette_.background.withAlpha(0.90f));
        g.fillRoundedRectangle(pill, 4.0f);
        g.setColour(palette_.accentPrimary.withAlpha(0.70f));
        g.drawRoundedRectangle(pill, 4.0f, 1.0f);
        g.setColour(palette_.accentPrimary);
        g.setFont(font);
        g.drawText(liveBadge_, pill.toNearestInt(), juce::Justification::centred, true);
    }

    if (overlayBadge_.isNotEmpty()) {
        const auto font = fonts_->mono(10.5f);
        const int textW = juce::jmin(juce::roundToInt(inner.getWidth()) - 8,
                                     juce::roundToInt(juce::TextLayout::getStringWidth(font, overlayBadge_)) + 12);
        const auto pill = juce::Rectangle<float>(inner.getRight() - static_cast<float>(textW) - 4.0f,
                                                 inner.getBottom() - 20.0f,
                                                 static_cast<float>(textW), 16.0f);
        g.setColour(palette_.background.withAlpha(0.88f));
        g.fillRoundedRectangle(pill, 4.0f);
        if (isMissing_) {
            g.setColour(palette_.danger.withAlpha(0.75f));
            g.drawRoundedRectangle(pill, 4.0f, 1.0f);
        }
        g.setColour(isMissing_ ? palette_.danger : palette_.text);
        g.setFont(font);
        g.drawText(overlayBadge_, pill.toNearestInt(), juce::Justification::centred, true);
    }

    g.setColour(isMissing_ ? palette_.danger : palette_.panelEdge);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 6.0f, isMissing_ ? 1.25f : 1.0f);
}

void WaveformView::mouseDown(const juce::MouseEvent& event) {
    if (event.mods.isPopupMenu() || event.mods.isAltDown())
        return;
    if (!trimEditable_) {
        if (onClick)
            onClick();
        return;
    }
    const auto inner = getLocalBounds().toFloat().reduced(3.0f);
    const float sx = inner.getX() + trimStart_ * inner.getWidth();
    const float ex = inner.getX() + trimEnd_ * inner.getWidth();
    const float distStart = std::abs(event.position.x - sx);
    const float distEnd = std::abs(event.position.x - ex);
    dragging_ = distStart <= distEnd ? Handle::Start : Handle::End;
    if (onTrimBegan)
        onTrimBegan();
    mouseDrag(event);
}

void WaveformView::mouseDrag(const juce::MouseEvent& event) {
    if (!trimEditable_ || dragging_ == Handle::None)
        return;
    const auto inner = getLocalBounds().toFloat().reduced(3.0f);
    const float norm = juce::jlimit(0.0f, 1.0f, (event.position.x - inner.getX()) / juce::jmax(1.0f, inner.getWidth()));
    if (dragging_ == Handle::Start)
        trimStart_ = juce::jlimit(0.0f, juce::jmax(0.0f, trimEnd_ - 0.01f), norm);
    if (dragging_ == Handle::End)
        trimEnd_ = juce::jlimit(juce::jmin(1.0f, trimStart_ + 0.01f), 1.0f, norm);
    repaint();
    if (onTrimChanged)
        onTrimChanged(trimStart_, trimEnd_);
}

void WaveformView::mouseUp(const juce::MouseEvent&) {
    if (!trimEditable_ || dragging_ == Handle::None)
        return;
    dragging_ = Handle::None;
    if (onTrimEnded)
        onTrimEnded();
}

void WaveformView::mouseDoubleClick(const juce::MouseEvent& event) {
    if (!trimEditable_ || event.mods.isPopupMenu() || event.mods.isAltDown())
        return;
    const auto inner = getLocalBounds().toFloat().reduced(3.0f);
    const float sx = inner.getX() + trimStart_ * inner.getWidth();
    const float ex = inner.getX() + trimEnd_ * inner.getWidth();
    if (onTrimBegan)
        onTrimBegan();
    if (std::abs(event.position.x - sx) <= std::abs(event.position.x - ex))
        trimStart_ = 0.0f;
    if (std::abs(event.position.x - sx) > std::abs(event.position.x - ex))
        trimEnd_ = 1.0f;
    repaint();
    if (onTrimChanged)
        onTrimChanged(trimStart_, trimEnd_);
    if (onTrimEnded)
        onTrimEnded();
}

} // namespace openfruit::editor
