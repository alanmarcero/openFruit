#pragma once

#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace openfruit::editor {

// Component properties respected by FruitLookAndFeel for unified styling without subclass proliferation.
namespace prop {
inline constexpr const char* kSegmentGroup = "ofSegment";       // 0=none, 1=left, 2=mid, 3=right
inline constexpr const char* kBipolarKnob = "ofBipolar";        // bool: arc originates at 12 o'clock
inline constexpr const char* kDangerButton = "ofDanger";        // bool: subtle danger hover/border
inline constexpr const char* kMonoFont = "ofMono";              // bool: render button/label in mono font
inline constexpr const char* kSmallButton = "ofSmall";          // bool: 12 pt button text
} // namespace prop

class FruitLookAndFeel : public juce::LookAndFeel_V4 {
public:
    FruitLookAndFeel();
    ~FruitLookAndFeel() override = default;

    void setPalette(const Palette& palette);
    [[nodiscard]] const Palette& palette() const noexcept { return palette_; }
    [[nodiscard]] const FruitFonts& fonts() const noexcept { return *fonts_; }

    juce::Typeface::Ptr getTypefaceForFont(const juce::Font& font) override;
    juce::Font getTextButtonFont(juce::TextButton& button, int buttonHeight) override;
    juce::Font getLabelFont(juce::Label& label) override;
    juce::Font getComboBoxFont(juce::ComboBox& box) override;
    juce::Font getPopupMenuFont() override;

    void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                              bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void drawButtonText(juce::Graphics& g, juce::TextButton& button, bool shouldDrawButtonAsHighlighted,
                        bool shouldDrawButtonAsDown) override;
    void drawToggleButton(juce::Graphics& g, juce::ToggleButton& button,
                          bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle, float rotaryEndAngle,
                          juce::Slider& slider) override;
    void drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float minSliderPos, float maxSliderPos,
                          juce::Slider::SliderStyle style, juce::Slider& slider) override;
    juce::Slider::SliderLayout getSliderLayout(juce::Slider& slider) override;
    juce::Label* createSliderTextBox(juce::Slider& slider) override;
    void drawLabel(juce::Graphics& g, juce::Label& label) override;

    void drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown,
                      int buttonX, int buttonY, int buttonW, int buttonH, juce::ComboBox& box) override;
    void positionComboBoxText(juce::ComboBox& box, juce::Label& label) override;

    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
    void drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                           bool isSeparator, bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                           const juce::String& text, const juce::String& shortcutKeyText,
                           const juce::Drawable* icon, const juce::Colour* textColour) override;

    void drawTableHeaderBackground(juce::Graphics& g, juce::TableHeaderComponent& header) override;
    void drawTableHeaderColumn(juce::Graphics& g, juce::TableHeaderComponent& header,
                               const juce::String& columnName, int columnId,
                               int width, int height, bool isMouseOver, bool isMouseDown,
                               int columnFlags) override;

    void drawScrollbar(juce::Graphics& g, juce::ScrollBar& scrollbar, int x, int y, int width, int height,
                       bool isScrollbarVertical, int thumbStartPosition, int thumbSize,
                       bool isMouseOver, bool isMouseDown) override;

private:
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;
};

} // namespace openfruit::editor
