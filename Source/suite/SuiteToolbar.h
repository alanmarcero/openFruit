/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "ExtendedSettings.h"
#include <algorithm>
#include <juce_gui_basics/juce_gui_basics.h>

namespace suite
{

struct ToolbarTheme
{
    juce::Colour bg{0xff14161a};
    juce::Colour border{0xff2a2e36};
    juce::Colour surface{0xff1d2026};
    juce::Colour ink{0xfff1f3f5};
    juce::Colour muted{0xff949ba6};
    juce::Colour accent{0xffd9483b};
    juce::Colour ok{0xff44d482};
    juce::Colour warn{0xfff2b441};
    juce::Colour clip{0xffe63946};

    static ToolbarTheme forTheme(UiTheme t, juce::Colour brandAccent = juce::Colour(0xffd9483b))
    {
        ToolbarTheme p;
        p.accent = brandAccent;
        if (t == UiTheme::DarkGraphite) {
            p.bg = juce::Colour(0xff101114);
            p.surface = juce::Colour(0xff191b20);
            p.border = juce::Colour(0xff2c303a);
            p.ink = juce::Colour(0xffeef0f4);
            p.muted = juce::Colour(0xff8e96a4);
            return p;
        }
        if (t == UiTheme::HighContrast) {
            p.bg = juce::Colour(0xff000000);
            p.surface = juce::Colour(0xff121212);
            p.border = juce::Colour(0xffffffff);
            p.ink = juce::Colour(0xffffffff);
            p.muted = juce::Colour(0xffd0d0d0);
            p.accent = juce::Colour(0xffffdd00);
            return p;
        }
        return p;
    }
};

// Docked bottom parameter info/value bar (20 px height).
class HoverInfoBar final : public juce::Component
{
public:
    static constexpr int kBarHeight = 20;

    HoverInfoBar()
    {
        setInterceptsMouseClicks(false, false);
        setTitle("Parameter Info Bar");
        setDescription("Displays hovered control name, formatted physical value, MIDI CC assignment, and lock status");
    }

    void setTheme(const ToolbarTheme &t)
    {
        theme_ = t;
        repaint();
    }

    void setInfo(const juce::String &name, const juce::String &value, int cc = -1,
                 bool locked = false, bool learning = false, const juce::String &description = {})
    {
        if (name_ == name && value_ == value && cc_ == cc && locked_ == locked
            && learning_ == learning && desc_ == description)
            return;
        name_ = name;
        value_ = value;
        cc_ = cc;
        locked_ = locked;
        learning_ = learning;
        desc_ = description;
        repaint();
    }

    void clearInfo() { setInfo({}, {}, -1, false, false, {}); }

    void setVersionText(const juce::String &version)
    {
        if (versionText_ == version)
            return;
        versionText_ = version;
        repaint();
    }

    const juce::String &versionText() const noexcept { return versionText_; }

    void paint(juce::Graphics &g) override
    {
        g.fillAll(theme_.bg);
        g.setColour(theme_.border);
        g.drawHorizontalLine(0, 0.0f, static_cast<float>(getWidth()));

        auto area = getLocalBounds().reduced(8, 1);
        g.setFont(juce::FontOptions(11.5f));

        if (versionText_.isNotEmpty()) {
            area.removeFromRight(18);
            const int verW = std::max(44, juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), versionText_) + 6);
            const auto verRect = area.removeFromRight(verW);
            area.removeFromRight(8);
            g.setColour(theme_.ink.withAlpha(0.72f));
            g.drawText(versionText_, verRect, juce::Justification::centredRight, false);
        }

        g.setFont(juce::FontOptions(11.0f));
        if (name_.isEmpty()) {
            g.setColour(theme_.muted);
            g.drawText("Hover any control for value, MIDI CC, and right-click options (Shift: fine drag, Double-click: reset)",
                       area, juce::Justification::centredLeft, true);
            return;
        }

        g.setColour(theme_.ink);
        g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        const int nameW = std::min(190, area.getWidth() / 3);
        g.drawText(name_, area.removeFromLeft(nameW), juce::Justification::centredLeft, true);

        if (value_.isNotEmpty()) {
            g.setColour(theme_.accent);
            g.drawText(value_, area.removeFromLeft(110), juce::Justification::centredLeft, true);
        }

        if (learning_) {
            g.setColour(theme_.warn);
            g.drawText("[LEARNING CC...]", area.removeFromLeft(115), juce::Justification::centredLeft, true);
        } else if (cc_ >= 0) {
            g.setColour(theme_.ok);
            g.drawText("CC " + juce::String(cc_), area.removeFromLeft(56), juce::Justification::centredLeft, true);
        }

        if (locked_) {
            g.setColour(theme_.warn);
            g.drawText("LOCKED", area.removeFromLeft(56), juce::Justification::centredLeft, true);
        }

        if (desc_.isNotEmpty() && area.getWidth() > 40) {
            g.setColour(theme_.muted);
            g.setFont(juce::FontOptions(10.5f));
            g.drawText(desc_, area, juce::Justification::centredLeft, true);
        }
    }

private:
    ToolbarTheme theme_;
    juce::String name_;
    juce::String value_;
    juce::String desc_;
#ifdef JucePlugin_VersionString
    juce::String versionText_{"v" JucePlugin_VersionString};
#else
    juce::String versionText_;
#endif
    int cc_ = -1;
    bool locked_ = false;
    bool learning_ = false;
};

} // namespace suite
