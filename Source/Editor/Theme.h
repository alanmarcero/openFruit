#pragma once

#include "Engine/Types.h"

#include <BinaryData.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <array>

namespace openfruit::editor {

struct Palette {
    juce::Colour background;
    juce::Colour panel;
    juce::Colour panelEdge;
    juce::Colour text;
    juce::Colour textDim;
    juce::Colour accentPrimary;
    juce::Colour accentSecondary;
    juce::Colour padInactiveBeatA;
    juce::Colour padInactiveBeatB;

    // Derived shades for surfaces, wells, hover states and alerts.
    juce::Colour surfaceDark;
    juce::Colour surfaceWell;
    juce::Colour surfaceHover;
    juce::Colour borderSubtle;
    juce::Colour danger;
};

inline Palette getPalette(engine::Theme theme) noexcept {
    const auto withDerived = [](Palette p) noexcept {
        p.surfaceDark = p.panel.interpolatedWith(p.background, 0.58f);
        p.surfaceWell = p.background.darker(0.24f);
        p.surfaceHover = p.panel.brighter(0.11f);
        p.borderSubtle = p.panelEdge.withAlpha(0.55f);
        p.danger = juce::Colour(0xffe64c58);
        return p;
    };

    switch (theme) {
        case engine::Theme::CyberpunkNeon:
            return withDerived(Palette {
                .background = juce::Colour(0xff0d1317),
                .panel = juce::Colour(0xff152026),
                .panelEdge = juce::Colour(0xff283842),
                .text = juce::Colour(0xffe6f0f5),
                .textDim = juce::Colour(0xff869ca8),
                .accentPrimary = juce::Colour(0xff48f0c8),
                .accentSecondary = juce::Colour(0xffffbe3b),
                .padInactiveBeatA = juce::Colour(0xff23333b),
                .padInactiveBeatB = juce::Colour(0xff1b282f),
                .surfaceDark = {},
                .surfaceWell = {},
                .surfaceHover = {},
                .borderSubtle = {},
                .danger = {},
            });

        case engine::Theme::FruityClassic:
            return withDerived(Palette {
                .background = juce::Colour(0xff18181a),
                .panel = juce::Colour(0xff222326),
                .panelEdge = juce::Colour(0xff35373d),
                .text = juce::Colour(0xffededed),
                .textDim = juce::Colour(0xff8a8d94),
                .accentPrimary = juce::Colour(0xffff7700),
                .accentSecondary = juce::Colour(0xff55cc22),
                .padInactiveBeatA = juce::Colour(0xff4a3a2a),
                .padInactiveBeatB = juce::Colour(0xff2e3a2e),
                .surfaceDark = {},
                .surfaceWell = {},
                .surfaceHover = {},
                .borderSubtle = {},
                .danger = {},
            });

        case engine::Theme::SynthwaveOutrun:
            return withDerived(Palette {
                .background = juce::Colour(0xff120824),
                .panel = juce::Colour(0xff1d0f36),
                .panelEdge = juce::Colour(0xff3c1b68),
                .text = juce::Colour(0xffffe6ff),
                .textDim = juce::Colour(0xffb07ecb),
                .accentPrimary = juce::Colour(0xffff2a85),
                .accentSecondary = juce::Colour(0xff05d9e8),
                .padInactiveBeatA = juce::Colour(0xff2b144d),
                .padInactiveBeatB = juce::Colour(0xff1a0b33),
                .surfaceDark = {},
                .surfaceWell = {},
                .surfaceHover = {},
                .borderSubtle = {},
                .danger = {},
            });

        case engine::Theme::AcidMatrix:
            return withDerived(Palette {
                .background = juce::Colour(0xff060c07),
                .panel = juce::Colour(0xff0a160d),
                .panelEdge = juce::Colour(0xff14331d),
                .text = juce::Colour(0xffd4ffd8),
                .textDim = juce::Colour(0xff8ab893),
                .accentPrimary = juce::Colour(0xff00ff66),
                .accentSecondary = juce::Colour(0xffffbb00),
                .padInactiveBeatA = juce::Colour(0xff102917),
                .padInactiveBeatB = juce::Colour(0xff0a1c10),
                .surfaceDark = {},
                .surfaceWell = {},
                .surfaceHover = {},
                .borderSubtle = {},
                .danger = {},
            });
    }
    return withDerived(getPalette(engine::Theme::CyberpunkNeon));
}

// Holds embedded typefaces once per GUI session so JUCE leak detection stays clean at teardown.
struct FruitFonts {
    juce::Typeface::Ptr jostMedium;
    juce::Typeface::Ptr jostSemiBold;
    juce::Typeface::Ptr jostBold;
    juce::Typeface::Ptr monoMedium;

    FruitFonts()
        : jostMedium(juce::Typeface::createSystemTypefaceFor(BinaryData::JostMedium_ttf, BinaryData::JostMedium_ttfSize)),
          jostSemiBold(
              juce::Typeface::createSystemTypefaceFor(BinaryData::JostSemiBold_ttf, BinaryData::JostSemiBold_ttfSize)),
          jostBold(juce::Typeface::createSystemTypefaceFor(BinaryData::JostBold_ttf, BinaryData::JostBold_ttfSize)),
          monoMedium(juce::Typeface::createSystemTypefaceFor(BinaryData::JetBrainsMonoMedium_ttf,
                                                             BinaryData::JetBrainsMonoMedium_ttfSize)) {}

    [[nodiscard]] juce::Font body(float height) const {
        return juce::Font(juce::FontOptions(jostMedium).withHeight(height));
    }

    [[nodiscard]] juce::Font label(float height) const {
        return juce::Font(juce::FontOptions(jostSemiBold).withHeight(height));
    }

    [[nodiscard]] juce::Font title(float height) const {
        return juce::Font(juce::FontOptions(jostBold).withHeight(height));
    }

    [[nodiscard]] juce::Font mono(float height) const {
        return juce::Font(juce::FontOptions(monoMedium).withHeight(height));
    }
};

} // namespace openfruit::editor
