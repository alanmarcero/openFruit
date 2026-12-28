#include "UtilityBar.h"
#include "FruitLookAndFeel.h"

#include <BinaryData.h>
#include <cmath>

namespace openfruit::editor {

IconButton::IconButton(Icon icon, const juce::String& title, const juce::String& tooltip)
    : PopupButton(title), icon_(icon), palette_(getPalette(engine::Theme::CyberpunkNeon)) {
    setTitle(title);
    setTooltip(tooltip);
    setClickingTogglesState(false);
}

void IconButton::setPalette(const Palette& palette) {
    palette_ = palette;
    repaint();
}

void IconButton::paintButton(juce::Graphics& g, bool hover, bool down) {
    const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
    const float alpha = isEnabled() ? 1.0f : 0.36f;

    auto fill = palette_.panel;
    if (down)
        fill = palette_.panel.brighter(0.18f);
    if (!down && hover)
        fill = palette_.surfaceHover;
    g.setColour(fill.withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(bounds, 5.0f);

    const bool hot = hover || hasKeyboardFocus(false);
    g.setColour((hot ? palette_.accentSecondary : palette_.panelEdge).withMultipliedAlpha(alpha));
    g.drawRoundedRectangle(bounds, 5.0f, 1.0f);

    const float cx = bounds.getCentreX();
    const float cy = bounds.getCentreY();
    g.setColour((hot ? palette_.accentSecondary : palette_.text).withMultipliedAlpha(alpha));

    if (icon_ == Icon::PrevSample || icon_ == Icon::NextSample) {
        const float dir = icon_ == Icon::PrevSample ? -1.0f : 1.0f;
        juce::Path chevron;
        chevron.startNewSubPath(cx - dir * 2.2f, cy - 4.4f);
        chevron.lineTo(cx + dir * 2.4f, cy);
        chevron.lineTo(cx - dir * 2.2f, cy + 4.4f);
        g.strokePath(chevron, juce::PathStrokeType(1.75f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        return;
    }

    if (icon_ == Icon::Folder) {
        juce::Path folder;
        folder.startNewSubPath(cx - 6.5f, cy - 4.5f);
        folder.lineTo(cx - 1.5f, cy - 4.5f);
        folder.lineTo(cx + 0.5f, cy - 2.5f);
        folder.lineTo(cx + 6.5f, cy - 2.5f);
        folder.lineTo(cx + 6.5f, cy + 5.0f);
        folder.lineTo(cx - 6.5f, cy + 5.0f);
        folder.closeSubPath();
        g.strokePath(folder, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        return;
    }

    // Counter-clockwise arc from bottom-right up around top to left tip for Undo; mirrored for Redo.
    const float sign = icon_ == Icon::Undo ? -1.0f : 1.0f;
    const float tipX = cx + sign * 5.2f;
    const float tipY = cy - 0.8f;

    juce::Path arrow;
    arrow.startNewSubPath(cx - sign * 4.2f, cy + 4.2f);
    arrow.cubicTo(cx - sign * 5.2f, cy - 3.6f, cx + sign * 1.4f, cy - 5.4f, tipX, tipY);
    g.strokePath(arrow, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    juce::Path head;
    head.startNewSubPath(tipX - sign * 0.4f, tipY - 3.4f);
    head.lineTo(tipX, tipY);
    head.lineTo(tipX - sign * 3.6f, tipY + 0.8f);
    g.strokePath(head, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

PresetButton::PresetButton()
    : PopupButton("Presets"), palette_(getPalette(engine::Theme::CyberpunkNeon)) {
    setTitle("Presets");
    setTooltip("Browse factory and saved kits");
    setClickingTogglesState(false);
}

void PresetButton::setPalette(const Palette& palette) {
    palette_ = palette;
    repaint();
}

void PresetButton::setPresetDisplay(const juce::String& name, bool edited) {
    juce::String normalized = name;
    if (normalized.isEmpty())
        normalized = "Untitled";
    if (displayText_ == normalized && isEdited_ == edited)
        return;
    displayText_ = normalized;
    isEdited_ = edited;
    repaint();
}

void PresetButton::setPopupOpen(bool open) {
    if (isOpen_ == open)
        return;
    isOpen_ = open;
    repaint();
}

void PresetButton::paintButton(juce::Graphics& g, bool hover, bool down) {
    const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
    auto fill = palette_.surfaceWell;
    if (down)
        fill = palette_.panel.brighter(0.14f);
    if (!down && hover)
        fill = palette_.panel;

    g.setColour(fill);
    g.fillRoundedRectangle(bounds, 5.0f);

    auto border = palette_.panelEdge;
    if (hover || hasKeyboardFocus(false))
        border = palette_.accentSecondary;
    if (isOpen_)
        border = palette_.accentPrimary;
    g.setColour(border);
    g.drawRoundedRectangle(bounds, 5.0f, 1.0f);

    auto textArea = getLocalBounds().reduced(10, 2);
    auto chevronZone = textArea.removeFromRight(14);

    juce::String shown = displayText_;
    if (isEdited_)
        shown += " *";

    g.setColour(palette_.text);
    g.setFont(fonts_->label(13.0f));
    g.drawText(shown, textArea, juce::Justification::centred, true);

    const float ax = static_cast<float>(chevronZone.getCentreX());
    const float ay = static_cast<float>(chevronZone.getCentreY());
    juce::Path chevron;
    chevron.startNewSubPath(ax - 3.5f, ay - 1.5f);
    chevron.lineTo(ax, ay + 2.0f);
    chevron.lineTo(ax + 3.5f, ay - 1.5f);
    g.setColour(palette_.textDim);
    g.strokePath(chevron, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

UtilityBar::UtilityBar(OpenFruitAudioProcessor& processor, ParamRegistry& registry)
    : processor_(processor),
      registry_(registry),
      palette_(getPalette(engine::Theme::CyberpunkNeon)),
      citrusLogo_(juce::Drawable::createFromImageData(BinaryData::citrusclock_svg, BinaryData::citrusclock_svgSize)),
      undoBtn_(IconButton::Icon::Undo, "Undo", "Undo the last edit"),
      redoBtn_(IconButton::Icon::Redo, "Redo", "Redo the last undone edit") {

    for (auto& history : processor_.undoHistories())
        history.addChangeListener(this);
    processor_.ab().addChangeListener(this);

    undoBtn_.onClick = [this] {
        processor_.undo().undo();
        refreshAbAndUndo();
        if (onUndoRedo)
            onUndoRedo();
    };
    redoBtn_.onClick = [this] {
        processor_.undo().redo();
        refreshAbAndUndo();
        if (onUndoRedo)
            onUndoRedo();
    };
    addAndMakeVisible(undoBtn_);
    addAndMakeVisible(redoBtn_);

    abSeg_.configure({ "A", "B" },
                     { "Compare slot A", "Compare slot B" },
                     { "Hear compare slot A", "Hear compare slot B" });
    abSeg_.onSelect = [this](int slot) {
        if (onSelectSlot)
            onSelectSlot(slot);
    };
    addAndMakeVisible(abSeg_);

    copyAToB_.setTitle("Copy A to B");
    copyAToB_.setTooltip("Copy slot A into slot B");
    copyAToB_.getProperties().set(prop::kSmallButton, true);
    copyAToB_.onClick = [this] {
        if (onCopySlot)
            onCopySlot(0, 1);
    };
    addAndMakeVisible(copyAToB_);

    copyBToA_.setTitle("Copy B to A");
    copyBToA_.setTooltip("Copy slot B into slot A");
    copyBToA_.getProperties().set(prop::kSmallButton, true);
    copyBToA_.onClick = [this] {
        if (onCopySlot)
            onCopySlot(1, 0);
    };
    addAndMakeVisible(copyBToA_);

    prevPresetBtn_.setTitle("Previous preset");
    prevPresetBtn_.setTooltip("Previous preset");
    prevPresetBtn_.getProperties().set(prop::kSmallButton, true);
    prevPresetBtn_.onClick = [this] {
        if (onStepPreset)
            onStepPreset(-1);
    };
    addAndMakeVisible(prevPresetBtn_);

    presetBtn_.onClick = [this] {
        if (onShowPresets)
            onShowPresets();
    };
    addAndMakeVisible(presetBtn_);

    nextPresetBtn_.setTitle("Next preset");
    nextPresetBtn_.setTooltip("Next preset");
    nextPresetBtn_.getProperties().set(prop::kSmallButton, true);
    nextPresetBtn_.onClick = [this] {
        if (onStepPreset)
            onStepPreset(1);
    };
    addAndMakeVisible(nextPresetBtn_);

    libraryBtn_.setTitle("Patch Library");
    libraryBtn_.setTooltip("Open multi-bank Patch Library (tags, playlists, favorites, import/export)");
    libraryBtn_.getProperties().set(prop::kSmallButton, true);
    libraryBtn_.onClick = [this] {
        if (onShowLibrary)
            onShowLibrary();
    };
    addAndMakeVisible(libraryBtn_);

    setupBtn_.setTitle("Extended Settings");
    setupBtn_.setTooltip("Open Audio, MIDI, Tuning, and Interface Settings");
    setupBtn_.getProperties().set(prop::kSmallButton, true);
    setupBtn_.onClick = [this] {
        if (onShowSettings)
            onShowSettings();
    };
    addAndMakeVisible(setupBtn_);

    panicBtn_.setTitle("MIDI Panic");
    panicBtn_.setTooltip("MIDI Panic: stop all playing voices and clear performance CCs");
    panicBtn_.getProperties().set(prop::kSmallButton, true);
    panicBtn_.getProperties().set(prop::kDangerButton, true);
    panicBtn_.onClick = [this] {
        if (onPanic)
            onPanic();
    };
    addAndMakeVisible(panicBtn_);

    for (size_t i = 0; i < engine::kThemeNames.size(); ++i)
        themeBox_.addItem(engine::kThemeNames[i], static_cast<int>(i) + 1);
    themeBox_.setTitle("Theme");
    themeBox_.setTooltip("Choose a color theme for the editor");
    themeAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        processor_.apvts(), params::kTheme, themeBox_);
    themeBox_.onChange = [this] {
        const int idx = juce::jlimit(0, 3, themeBox_.getSelectedId() - 1);
        if (onThemeChanged)
            onThemeChanged(static_cast<engine::Theme>(idx));
    };
    bindComboControl(themeBox_, processor_, params::kTheme, &registry_);
    addAndMakeVisible(themeBox_);

    refreshAbAndUndo();
    setPreset(processor_.presetName(), processor_.isPresetEdited());
}

UtilityBar::~UtilityBar() {
    registry_.unregisterControl(&themeBox_);
    for (auto& history : processor_.undoHistories())
        history.removeChangeListener(this);
    processor_.ab().removeChangeListener(this);
}

void UtilityBar::setPalette(const Palette& palette) {
    palette_ = palette;
    undoBtn_.setPalette(palette);
    redoBtn_.setPalette(palette);
    presetBtn_.setPalette(palette);
    abSeg_.setAccentColour(palette.accentPrimary);
    repaint();
}

void UtilityBar::updateFromEngine() {
    const float phase = processor_.engine().displayBarPhase();
    if (std::abs(phase - lastPhase_) > 1.0e-4f) {
        lastPhase_ = phase;
        repaint(8, 2, 40, 40);
    }
    setPreset(processor_.presetName(), processor_.isPresetEdited());
    refreshAbAndUndo();
}

void UtilityBar::setPreset(const juce::String& name, bool edited) {
    presetBtn_.setPresetDisplay(name, edited);
}

void UtilityBar::setPresetPopupOpen(bool open) {
    presetBtn_.setPopupOpen(open);
}

juce::Rectangle<int> UtilityBar::presetSelectorBounds() const noexcept {
    return prevPresetBtn_.getBounds().getUnion(nextPresetBtn_.getBounds());
}

void UtilityBar::changeListenerCallback(juce::ChangeBroadcaster*) {
    refreshAbAndUndo();
}

void UtilityBar::refreshAbAndUndo() {
    const auto& activeUndo = processor_.undo();
    undoBtn_.setEnabled(activeUndo.canUndo());
    redoBtn_.setEnabled(activeUndo.canRedo());
    abSeg_.setSelectedIndex(processor_.ab().active(), juce::dontSendNotification);
}

void UtilityBar::paint(juce::Graphics& g) {
    g.fillAll(palette_.surfaceDark);
    g.setColour(palette_.panelEdge);
    g.drawHorizontalLine(getHeight() - 1, 0.0f, static_cast<float>(getWidth()));

    if (citrusLogo_) {
        juce::Graphics::ScopedSaveState state(g);
        const float phase = processor_.engine().displayBarPhase();
        g.addTransform(juce::AffineTransform::rotation(phase * juce::MathConstants<float>::twoPi, 28.0f, 22.0f));
        citrusLogo_->drawWithin(g, { 12.0f, 6.0f, 32.0f, 32.0f }, juce::RectanglePlacement::centred, 1.0f);
    }

    g.setColour(palette_.text);
    g.setFont(fonts_->title(18.0f));
    g.drawText("openFruit", 50, 0, 92, getHeight(), juce::Justification::centredLeft, false);
}

void UtilityBar::resized() {
    constexpr int btnH = 28;
    const int y = (getHeight() - btnH) / 2;

    int leftX = 152;
    undoBtn_.setBounds(leftX, y, 28, btnH);
    leftX += 30;
    redoBtn_.setBounds(leftX, y, 28, btnH);
    leftX += 38;

    abSeg_.setBounds(leftX, y, 58, btnH);
    leftX += 62;
    copyAToB_.setBounds(leftX, y, 42, btnH);
    leftX += 44;
    copyBToA_.setBounds(leftX, y, 42, btnH);
    leftX += 50;

    int rightX = getWidth() - 12;
    themeBox_.setBounds(rightX - 154, y, 154, btnH);
    rightX -= 162;
    panicBtn_.setBounds(rightX - 54, y, 54, btnH);
    rightX -= 58;
    setupBtn_.setBounds(rightX - 54, y, 54, btnH);
    rightX -= 58;
    libraryBtn_.setBounds(rightX - 62, y, 62, btnH);
    rightX -= 72;

    const int centreMaxW = rightX - leftX;
    const int selectorW = juce::jlimit(210, 296, centreMaxW - 8);
    const int selectorX = juce::jlimit(leftX + 4, rightX - selectorW - 4, (getWidth() - selectorW) / 2);
    prevPresetBtn_.setBounds(selectorX, y, 28, btnH);
    presetBtn_.setBounds(selectorX + 30, y, selectorW - 60, btnH);
    nextPresetBtn_.setBounds(selectorX + selectorW - 28, y, 28, btnH);
}

} // namespace openfruit::editor
