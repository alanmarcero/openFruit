#include "FruitLookAndFeel.h"

namespace openfruit::editor {

namespace {

class SliderTextBoxLabel final : public juce::Label {
public:
    void mouseDown(const juce::MouseEvent& event) override {
        if (event.mods.isPopupMenu() || event.mods.isAltDown())
            return;
        juce::Label::mouseDown(event);
    }

    void mouseUp(const juce::MouseEvent& event) override {
        if (event.mods.isPopupMenu() || event.mods.isAltDown())
            return;
        juce::Label::mouseUp(event);
    }
};

} // namespace

FruitLookAndFeel::FruitLookAndFeel() : palette_(getPalette(engine::Theme::CyberpunkNeon)) {
    setPalette(palette_);
}

void FruitLookAndFeel::setPalette(const Palette& palette) {
    palette_ = palette;
    setColourScheme(getDarkColourScheme());

    setColour(juce::ResizableWindow::backgroundColourId, palette.background);
    setColour(juce::Label::textColourId, palette.text);
    setColour(juce::TextButton::buttonColourId, palette.panel);
    setColour(juce::TextButton::buttonOnColourId, palette.accentPrimary);
    setColour(juce::TextButton::textColourOffId, palette.text);
    setColour(juce::TextButton::textColourOnId, palette.background);

    setColour(juce::Slider::thumbColourId, palette.accentPrimary);
    setColour(juce::Slider::rotarySliderFillColourId, palette.accentPrimary);
    setColour(juce::Slider::rotarySliderOutlineColourId, palette.panelEdge);
    setColour(juce::Slider::textBoxTextColourId, palette.text);
    setColour(juce::Slider::textBoxBackgroundColourId, palette.surfaceWell);
    setColour(juce::Slider::textBoxOutlineColourId, palette.panelEdge);
    setColour(juce::Slider::textBoxHighlightColourId, palette.accentPrimary.withAlpha(0.35f));

    setColour(juce::TextEditor::backgroundColourId, palette.surfaceWell);
    setColour(juce::TextEditor::textColourId, palette.text);
    setColour(juce::TextEditor::outlineColourId, palette.panelEdge);
    setColour(juce::TextEditor::focusedOutlineColourId, palette.accentPrimary);
    setColour(juce::TextEditor::highlightColourId, palette.accentPrimary.withAlpha(0.35f));
    setColour(juce::CaretComponent::caretColourId, palette.accentPrimary);

    setColour(juce::ComboBox::backgroundColourId, palette.panel);
    setColour(juce::ComboBox::textColourId, palette.text);
    setColour(juce::ComboBox::outlineColourId, palette.panelEdge);
    setColour(juce::ComboBox::arrowColourId, palette.textDim);

    setColour(juce::ListBox::backgroundColourId, palette.surfaceDark);
    setColour(juce::ListBox::outlineColourId, palette.panelEdge);
    setColour(juce::TableListBox::backgroundColourId, palette.surfaceDark);

    setColour(juce::PopupMenu::backgroundColourId, palette.panel);
    setColour(juce::PopupMenu::textColourId, palette.text);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, palette.accentPrimary);
    setColour(juce::PopupMenu::highlightedTextColourId, palette.background);

    setColour(juce::TooltipWindow::backgroundColourId, palette.panel);
    setColour(juce::TooltipWindow::textColourId, palette.text);
    setColour(juce::TooltipWindow::outlineColourId, palette.accentPrimary);

    setColour(juce::AlertWindow::backgroundColourId, palette.panel);
    setColour(juce::AlertWindow::textColourId, palette.text);
    setColour(juce::AlertWindow::outlineColourId, palette.panelEdge);

    setColour(juce::TabbedComponent::backgroundColourId, palette.background);
    setColour(juce::TabbedComponent::outlineColourId, palette.panelEdge);
    setColour(juce::TabbedButtonBar::tabOutlineColourId, palette.panelEdge);
    setColour(juce::TabbedButtonBar::tabTextColourId, palette.textDim);
    setColour(juce::TabbedButtonBar::frontOutlineColourId, palette.accentPrimary);
    setColour(juce::TabbedButtonBar::frontTextColourId, palette.text);

    setColour(juce::ScrollBar::thumbColourId, palette.panelEdge.brighter(0.25f));
    setColour(juce::ScrollBar::trackColourId, palette.surfaceDark);
}

juce::Typeface::Ptr FruitLookAndFeel::getTypefaceForFont(const juce::Font& font) {
    if (font.getTypefacePtr() != nullptr)
        return font.getTypefacePtr();
    if (font.getTypefaceName().containsIgnoreCase("mono"))
        return fonts_->monoMedium;
    if (font.isBold())
        return fonts_->jostBold;
    if (font.getTypefaceStyle().containsIgnoreCase("semibold"))
        return fonts_->jostSemiBold;
    return fonts_->jostMedium;
}

juce::Font FruitLookAndFeel::getTextButtonFont(juce::TextButton& button, int buttonHeight) {
    const bool mono = static_cast<bool>(button.getProperties().getWithDefault(prop::kMonoFont, false));
    const bool small = static_cast<bool>(button.getProperties().getWithDefault(prop::kSmallButton, false));
    const float targetHeight = small ? 11.5f : 13.0f;
    const float capped = juce::jmin(targetHeight, static_cast<float>(buttonHeight) * 0.56f);
    if (mono)
        return fonts_->mono(capped);
    return fonts_->label(capped);
}

juce::Font FruitLookAndFeel::getLabelFont(juce::Label& label) {
    if (dynamic_cast<juce::Slider*>(label.getParentComponent()) != nullptr)
        return fonts_->mono(11.0f);
    if (static_cast<bool>(label.getProperties().getWithDefault(prop::kMonoFont, false)))
        return fonts_->mono(label.getFont().getHeight());
    return juce::Font(juce::FontOptions(getTypefaceForFont(label.getFont())).withHeight(label.getFont().getHeight()));
}

juce::Font FruitLookAndFeel::getComboBoxFont(juce::ComboBox& box) {
    const float height = juce::jmin(13.0f, static_cast<float>(box.getHeight()) * 0.55f);
    return fonts_->label(height);
}

juce::Font FruitLookAndFeel::getPopupMenuFont() {
    return fonts_->label(13.0f);
}

void FruitLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button,
                                            const juce::Colour& backgroundColour,
                                            bool hover, bool down) {
    const int segKind = static_cast<int>(button.getProperties().getWithDefault(prop::kSegmentGroup, 0));
    const bool isDanger = static_cast<bool>(button.getProperties().getWithDefault(prop::kDangerButton, false));
    const float alpha = button.isEnabled() ? 1.0f : 0.42f;
    const auto bounds = button.getLocalBounds().toFloat().reduced(segKind > 0 ? 0.5f : 1.0f);

    juce::Colour fill = backgroundColour;
    if (button.getToggleState())
        fill = button.findColour(juce::TextButton::buttonOnColourId);
    if (!button.getToggleState() && down)
        fill = backgroundColour.brighter(0.18f);
    if (!button.getToggleState() && !down && hover)
        fill = backgroundColour.brighter(0.09f);

    juce::Path shape;
    if (segKind <= 0) {
        shape.addRoundedRectangle(bounds, 5.0f);
    }
    if (segKind > 0) {
        const bool roundLeft = segKind == 1;
        const bool roundRight = segKind == 3;
        shape.addRoundedRectangle(bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight(),
                                  5.0f, 5.0f, roundLeft, roundRight, roundLeft, roundRight);
    }
    g.setColour(fill.withMultipliedAlpha(alpha));
    g.fillPath(shape);

    juce::Colour edge = palette_.panelEdge;
    if (button.getToggleState())
        edge = fill.brighter(0.22f);
    if (isDanger && (hover || down))
        edge = palette_.danger;
    if (!isDanger && (hover || button.hasKeyboardFocus(false)))
        edge = palette_.accentSecondary;

    g.setColour(edge.withMultipliedAlpha(alpha));
    g.strokePath(shape, juce::PathStrokeType(1.0f));
}

void FruitLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool, bool) {
    const float alpha = button.isEnabled() ? 1.0f : 0.45f;
    const auto textColourId = button.getToggleState() ? juce::TextButton::textColourOnId
                                                      : juce::TextButton::textColourOffId;
    const auto textColour = button.findColour(textColourId);
    g.setFont(getTextButtonFont(button, button.getHeight()));
    g.setColour(textColour.withMultipliedAlpha(alpha));
    g.drawFittedText(button.getButtonText(), button.getLocalBounds().reduced(4, 1),
                     juce::Justification::centred, 1, 0.85f);
}

void FruitLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button, bool hover, bool down) {
    drawButtonBackground(g, button, palette_.panel, hover, down);
    const float alpha = button.isEnabled() ? 1.0f : 0.45f;
    const auto textColour = button.getToggleState() ? palette_.background : palette_.text;
    g.setColour(textColour.withMultipliedAlpha(alpha));
    g.setFont(fonts_->label(juce::jmin(12.5f, static_cast<float>(button.getHeight()) * 0.54f)));
    g.drawFittedText(button.getButtonText(), button.getLocalBounds().reduced(4, 1),
                     juce::Justification::centred, 1, 0.85f);
}

void FruitLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                        float sliderPos, float startAngle, float endAngle,
                                        juce::Slider& slider) {
    const float alpha = slider.isEnabled() ? 1.0f : 0.4f;
    const auto area = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                             static_cast<float>(width), static_cast<float>(height)).reduced(1.0f);
    const float diameter = juce::jmin(area.getWidth(), area.getHeight());
    const float radius = diameter * 0.5f;
    const auto centre = area.getCentre();
    const float arcRadius = juce::jmax(4.0f, radius - 2.0f);
    const float angle = startAngle + sliderPos * (endAngle - startAngle);
    const float strokeWidth = diameter < 32.0f ? 2.4f : 3.0f;

    juce::Path trackArc;
    trackArc.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
    g.setColour(palette_.panelEdge.brighter(0.22f).withMultipliedAlpha(alpha));
    g.strokePath(trackArc, juce::PathStrokeType(strokeWidth, juce::PathStrokeType::curved,
                                                 juce::PathStrokeType::rounded));

    const bool bipolar = static_cast<bool>(slider.getProperties().getWithDefault(prop::kBipolarKnob, false));
    if (bipolar) {
        const float midAngle = 0.5f * (startAngle + endAngle);
        const float tx = centre.x + std::sin(midAngle) * (arcRadius + 1.5f);
        const float ty = centre.y - std::cos(midAngle) * (arcRadius + 1.5f);
        g.setColour(palette_.textDim.withMultipliedAlpha(0.8f * alpha));
        g.fillEllipse(tx - 1.2f, ty - 1.2f, 2.4f, 2.4f);
    }
    const float originAngle = bipolar ? 0.5f * (startAngle + endAngle) : startAngle;
    const float arcFrom = juce::jmin(originAngle, angle);
    const float arcTo = juce::jmax(originAngle, angle);
    if (arcTo - arcFrom > 0.005f) {
        juce::Path valueArc;
        valueArc.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f, arcFrom, arcTo, true);
        const auto accent = slider.findColour(juce::Slider::rotarySliderFillColourId);
        g.setColour(accent.withMultipliedAlpha(alpha));
        g.strokePath(valueArc, juce::PathStrokeType(strokeWidth, juce::PathStrokeType::curved,
                                                     juce::PathStrokeType::rounded));
    }

    const float capRadius = juce::jmax(3.0f, arcRadius - strokeWidth - 1.5f);
    const auto capBounds = juce::Rectangle<float>(capRadius * 2.0f, capRadius * 2.0f).withCentre(centre);
    g.setColour(palette_.surfaceDark.withMultipliedAlpha(alpha));
    g.fillEllipse(capBounds);

    const bool hot = slider.isMouseOverOrDragging() || slider.hasKeyboardFocus(false);
    const auto rimColour = hot ? palette_.accentSecondary : palette_.panelEdge;
    g.setColour(rimColour.withMultipliedAlpha(alpha));
    g.drawEllipse(capBounds, 1.0f);

    const float sinA = std::sin(angle);
    const float cosA = -std::cos(angle);
    const float innerR = capRadius * 0.25f;
    const float outerR = capRadius * 0.85f;
    g.setColour(palette_.text.withMultipliedAlpha(alpha));
    g.drawLine(centre.x + sinA * innerR, centre.y + cosA * innerR,
               centre.x + sinA * outerR, centre.y + cosA * outerR, diameter < 34.0f ? 1.6f : 2.0f);
}

void FruitLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                                        float pos, float, float, juce::Slider::SliderStyle style,
                                        juce::Slider& slider) {
    const float alpha = slider.isEnabled() ? 1.0f : 0.4f;
    if (style == juce::Slider::LinearBar) {
        const auto bar = juce::Rectangle<int>(x, y, width, height).toFloat().reduced(0.5f);
        g.setColour(palette_.surfaceWell.withMultipliedAlpha(alpha));
        g.fillRoundedRectangle(bar, 5.0f);

        const float span = std::max(1.0f, static_cast<float>(width));
        const float proportion = juce::jlimit(0.0f, 1.0f, (pos - static_cast<float>(x)) / span);
        if (proportion > 0.0f) {
            const auto meter = bar.reduced(4.0f, 3.0f).removeFromBottom(2.5f);
            g.setColour(palette_.accentPrimary.withAlpha(0.8f * alpha));
            g.fillRoundedRectangle(meter.withWidth(meter.getWidth() * proportion), 1.25f);
        }

        const bool hot = slider.isMouseOverOrDragging() || slider.hasKeyboardFocus(false);
        const auto border = hot ? palette_.accentSecondary : palette_.panelEdge;
        g.setColour(border.withMultipliedAlpha(alpha));
        g.drawRoundedRectangle(bar, 5.0f, 1.0f);
        return;
    }

    const float middle = static_cast<float>(y) + 0.5f * static_cast<float>(height);
    const auto track = juce::Rectangle<float>(static_cast<float>(x), middle - 2.0f, static_cast<float>(width), 4.0f);
    g.setColour(palette_.panelEdge.brighter(0.25f).withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(track, 2.0f);
    g.setColour(palette_.accentPrimary.withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(track.withRight(juce::jlimit(track.getX(), track.getRight(), pos)), 2.0f);

    const auto thumbColour = slider.hasKeyboardFocus(true) ? palette_.accentSecondary : palette_.text;
    g.setColour(palette_.background.withMultipliedAlpha(alpha));
    g.fillEllipse(pos - 6.0f, middle - 6.0f, 12.0f, 12.0f);
    g.setColour(thumbColour.withMultipliedAlpha(alpha));
    g.fillEllipse(pos - 5.0f, middle - 5.0f, 10.0f, 10.0f);
}

juce::Slider::SliderLayout FruitLookAndFeel::getSliderLayout(juce::Slider& slider) {
    if (slider.getTextBoxPosition() != juce::Slider::TextBoxBelow)
        return juce::LookAndFeel_V4::getSliderLayout(slider);

    const auto bounds = slider.getLocalBounds();
    const int textH = juce::jmin(slider.getTextBoxHeight(), std::max(14, bounds.getHeight() / 3));
    const int textW = juce::jmin(slider.getTextBoxWidth(), bounds.getWidth());
    juce::Slider::SliderLayout layout;
    layout.textBoxBounds = bounds.withTop(bounds.getBottom() - textH).withSizeKeepingCentre(textW, textH);
    layout.sliderBounds = bounds.withBottom(bounds.getBottom() - textH);
    return layout;
}

juce::Label* FruitLookAndFeel::createSliderTextBox(juce::Slider& slider) {
    auto* label = new SliderTextBoxLabel();
    label->setJustificationType(juce::Justification::centred);
    label->setKeyboardType(juce::TextInputTarget::decimalKeyboard);
    label->setColour(juce::Label::textColourId, slider.findColour(juce::Slider::textBoxTextColourId));
    label->setColour(juce::Label::backgroundColourId, slider.findColour(juce::Slider::textBoxBackgroundColourId));
    label->setColour(juce::Label::outlineColourId, slider.findColour(juce::Slider::textBoxOutlineColourId));
    label->setColour(juce::TextEditor::textColourId, slider.findColour(juce::Slider::textBoxTextColourId));
    label->setColour(juce::TextEditor::backgroundColourId, slider.findColour(juce::Slider::textBoxBackgroundColourId));
    label->setColour(juce::TextEditor::highlightColourId, slider.findColour(juce::Slider::textBoxHighlightColourId));
    label->setBorderSize(juce::BorderSize<int>(0, 2, 0, 2));
    return label;
}

void FruitLookAndFeel::drawLabel(juce::Graphics& g, juce::Label& label) {
    const auto bounds = label.getLocalBounds().toFloat();
    const auto* parentSlider = dynamic_cast<juce::Slider*>(label.getParentComponent());
    const bool isRotaryBox = parentSlider != nullptr && parentSlider->getTextBoxPosition() == juce::Slider::TextBoxBelow;
    const auto bg = label.findColour(juce::Label::backgroundColourId);

    if (!bg.isTransparent() && !isRotaryBox) {
        g.setColour(bg);
        if (parentSlider != nullptr)
            g.fillRoundedRectangle(bounds.reduced(0.5f), 4.0f);
        if (parentSlider == nullptr)
            g.fillRect(bounds);
    }

    if (!label.isBeingEdited()) {
        const float alpha = label.isEnabled() ? 1.0f : 0.45f;
        const auto font = getLabelFont(label);
        auto textCol = label.findColour(juce::Label::textColourId);
        if (isRotaryBox)
            textCol = palette_.textDim;
        g.setColour(textCol.withMultipliedAlpha(alpha));
        g.setFont(font);
        const auto textArea = getLabelBorderSize(label).subtractedFrom(label.getLocalBounds());
        g.drawFittedText(label.getText(), textArea, label.getJustificationType(),
                         juce::jmax(1, static_cast<int>(static_cast<float>(textArea.getHeight()) / font.getHeight())),
                         0.85f);
    }

    const auto outline = label.findColour(juce::Label::outlineColourId);
    if (!outline.isTransparent() && !isRotaryBox) {
        const float alpha = label.isEnabled() ? 1.0f : 0.45f;
        g.setColour(outline.withMultipliedAlpha(alpha));
        if (parentSlider != nullptr)
            g.drawRoundedRectangle(bounds.reduced(0.5f), 4.0f, 1.0f);
        if (parentSlider == nullptr)
            g.drawRect(label.getLocalBounds());
    }
}

void FruitLookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool,
                                    int, int, int, int, juce::ComboBox& box) {
    const auto rect = box.getLocalBounds().toFloat().reduced(1.0f);
    const float alpha = box.isEnabled() ? 1.0f : 0.4f;
    g.setColour(palette_.panel.withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(rect, 5.0f);

    const bool hot = box.hasKeyboardFocus(true) || box.isMouseOver();
    const auto edge = hot ? palette_.accentSecondary : palette_.panelEdge;
    g.setColour(edge.withMultipliedAlpha(alpha));
    g.drawRoundedRectangle(rect, 5.0f, 1.0f);

    const float cx = static_cast<float>(width) - 12.0f;
    const float cy = static_cast<float>(height) * 0.5f;
    juce::Path arrow;
    arrow.startNewSubPath(cx - 3.5f, cy - 1.5f);
    arrow.lineTo(cx, cy + 2.0f);
    arrow.lineTo(cx + 3.5f, cy - 1.5f);
    g.setColour(palette_.textDim.withMultipliedAlpha(alpha));
    g.strokePath(arrow, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void FruitLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label) {
    label.setBounds(7, 1, box.getWidth() - 24, box.getHeight() - 2);
    label.setColour(juce::Label::textColourId, palette_.text);
    label.setFont(getComboBoxFont(box));
}

void FruitLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height) {
    const auto bounds = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
    g.fillAll(palette_.panel);
    g.setColour(palette_.panelEdge);
    g.drawRect(bounds.reduced(0.5f), 1.0f);
}

void FruitLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                                         bool isSeparator, bool isActive, bool isHighlighted, bool isTicked,
                                         bool hasSubMenu, const juce::String& text,
                                         const juce::String& shortcutKeyText, const juce::Drawable*,
                                         const juce::Colour*) {
    if (isSeparator) {
        auto r = area.reduced(8, 0).toFloat();
        g.setColour(palette_.panelEdge);
        g.fillRect(r.withHeight(1.0f).withCentre(r.getCentre()));
        return;
    }

    auto row = area.reduced(2, 1);
    if (isHighlighted && isActive) {
        g.setColour(palette_.accentPrimary);
        g.fillRoundedRectangle(row.toFloat(), 4.0f);
    }

    const float alpha = isActive ? 1.0f : 0.42f;
    const auto textColour = isHighlighted && isActive ? palette_.background : palette_.text;
    g.setColour(textColour.withMultipliedAlpha(alpha));
    g.setFont(getPopupMenuFont());

    auto content = row.reduced(8, 0);
    auto tickZone = content.removeFromLeft(16);
    if (isTicked) {
        const auto tickColour = isHighlighted && isActive ? palette_.background : palette_.accentPrimary;
        g.setColour(tickColour.withMultipliedAlpha(alpha));
        juce::Path check;
        const float cx = static_cast<float>(tickZone.getCentreX());
        const float cy = static_cast<float>(tickZone.getCentreY());
        check.startNewSubPath(cx - 4.0f, cy);
        check.lineTo(cx - 1.0f, cy + 3.0f);
        check.lineTo(cx + 4.5f, cy - 3.5f);
        g.strokePath(check, juce::PathStrokeType(1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour(textColour.withMultipliedAlpha(alpha));
    }

    if (hasSubMenu) {
        auto arrowZone = content.removeFromRight(12);
        const float ax = static_cast<float>(arrowZone.getCentreX());
        const float ay = static_cast<float>(arrowZone.getCentreY());
        juce::Path sub;
        sub.startNewSubPath(ax - 2.0f, ay - 3.5f);
        sub.lineTo(ax + 2.5f, ay);
        sub.lineTo(ax - 2.0f, ay + 3.5f);
        g.strokePath(sub, juce::PathStrokeType(1.5f));
    }

    if (shortcutKeyText.isNotEmpty()) {
        g.drawText(shortcutKeyText, content.removeFromRight(60), juce::Justification::centredRight, true);
    }

    g.drawFittedText(text, content, juce::Justification::centredLeft, 1, 0.85f);
}

void FruitLookAndFeel::drawTableHeaderBackground(juce::Graphics& g, juce::TableHeaderComponent& header) {
    const auto bounds = header.getLocalBounds().toFloat();
    g.setColour(palette_.surfaceDark);
    g.fillRect(bounds);
    g.setColour(palette_.panelEdge);
    g.drawLine(0.0f, bounds.getBottom() - 0.5f, bounds.getRight(), bounds.getBottom() - 0.5f, 1.0f);
}

void FruitLookAndFeel::drawTableHeaderColumn(juce::Graphics& g, juce::TableHeaderComponent& header,
                                             const juce::String& columnName, int columnId,
                                             int width, int height, bool isMouseOver, bool, int columnFlags) {
    const auto bounds = juce::Rectangle<int>(0, 0, width, height);
    if (isMouseOver) {
        g.setColour(palette_.accentPrimary.withAlpha(0.10f));
        g.fillRect(bounds);
    }

    const bool sortedForwards = (columnFlags & juce::TableHeaderComponent::sortedForwards) != 0;
    const bool sortedBackwards = (columnFlags & juce::TableHeaderComponent::sortedBackwards) != 0;
    const bool isSorted = sortedForwards || sortedBackwards;

    g.setFont(fonts_->label(12.0f));
    g.setColour(isSorted ? palette_.accentPrimary : palette_.textDim);
    g.drawText(columnName, bounds.reduced(8, 0).withTrimmedRight(isSorted ? 16 : 0),
               juce::Justification::centredLeft, true);

    if (isSorted) {
        const float cx = static_cast<float>(width) - 12.0f;
        const float cy = static_cast<float>(height) * 0.5f;
        const float dy = sortedForwards ? 2.0f : -2.0f;
        juce::Path chevron;
        chevron.startNewSubPath(cx - 3.5f, cy + dy);
        chevron.lineTo(cx, cy - dy);
        chevron.lineTo(cx + 3.5f, cy + dy);
        g.strokePath(chevron, juce::PathStrokeType(1.5f));
    }

    const int numCols = header.getNumColumns(true);
    const bool isLastCol = numCols > 0 && columnId == header.getColumnIdOfIndex(numCols - 1, true);
    if (!isLastCol) {
        g.setColour(palette_.panelEdge.withAlpha(0.45f));
        g.drawVerticalLine(width - 1, 4.0f, static_cast<float>(height - 4));
    }
}

void FruitLookAndFeel::drawScrollbar(juce::Graphics& g, juce::ScrollBar&, int x, int y, int width, int height,
                                     bool isVertical, int thumbStart, int thumbSize,
                                     bool isOver, bool isDown) {
    g.setColour(palette_.surfaceDark);
    g.fillRect(x, y, width, height);

    if (thumbSize <= 0)
        return;

    auto thumb = juce::Rectangle<float>(static_cast<float>(thumbStart), static_cast<float>(y) + 2.0f,
                                        static_cast<float>(thumbSize), static_cast<float>(height) - 4.0f);
    if (isVertical)
        thumb = juce::Rectangle<float>(static_cast<float>(x) + 2.0f, static_cast<float>(thumbStart),
                                       static_cast<float>(width) - 4.0f, static_cast<float>(thumbSize));
    float brighten = 0.15f;
    if (isOver)
        brighten = 0.30f;
    if (isDown)
        brighten = 0.45f;
    const auto base = palette_.panelEdge.brighter(brighten);
    g.setColour(base);
    g.fillRoundedRectangle(thumb, 3.0f);
}

} // namespace openfruit::editor
