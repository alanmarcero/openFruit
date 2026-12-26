#include "StepPad.h"

#include <algorithm>
#include <cmath>

namespace openfruit::editor {

namespace {

juce::String percentText(float fraction, bool showPlus) {
    const int percent = juce::roundToInt(fraction * 100.0f);
    juce::String text;
    if (showPlus && percent > 0)
        text = "+";
    text += juce::String(percent);
    text += "%";
    return text;
}

} // namespace

StepPad::StepPad(int trackIdx, int stepIdx)
    : trackIdx_(trackIdx),
      stepIdx_(stepIdx),
      palette_(getPalette(engine::Theme::CyberpunkNeon)) {
    setRepaintsOnMouseActivity(true);
    const auto name = "Track " + juce::String(trackIdx + 1) + " step " + juce::String(stepIdx + 1);
    setName(name);
    setTitle(name);
}

StepPad::~StepPad() {
    stopTimer();
}

void StepPad::setPalette(const Palette& palette) {
    palette_ = palette;
    repaint();
}

void StepPad::setStepData(const engine::StepData& data) {
    if (data_ == data)
        return;
    data_ = data;
    repaint();
}

void StepPad::setPlayheadState(bool isPlayhead, bool live) {
    if (isPlayhead_ == isPlayhead && playheadLive_ == live)
        return;
    const bool hitJustTriggered = !isPlayhead_ && isPlayhead && live && data_.active && data_.probability > 0.0f;
    isPlayhead_ = isPlayhead;
    playheadLive_ = live;
    if (hitJustTriggered)
        glowAmount_ = 1.0f;
    repaint();
}

void StepPad::setSelected(bool selected) {
    if (isSelected_ == selected)
        return;
    isSelected_ = selected;
    repaint();
}

void StepPad::setSilencedNote(const juce::String& note) {
    if (silencedNote_ == note)
        return;
    silencedNote_ = note;
    setAlpha(note.isEmpty() ? 1.0f : 0.4f);
}

void StepPad::tickGlow() {
    if (glowAmount_ <= 0.0f)
        return;
    glowAmount_ = juce::jmax(0.0f, glowAmount_ - 0.16f);
    repaint();
}

juce::String StepPad::getTooltip() {
    const juce::String help = "\nClick to toggle. Drag across to paint, or up and down for velocity. "
                              "Right-drag or Alt/Cmd+scroll to tune. Right-click to inspect step.";
    const juce::String step = "Step " + juce::String(stepIdx_ + 1) + ": ";
    if (!data_.active)
        return step + "off." + help + silencedNote_;

    juce::StringArray details { "velocity " + percentText(data_.velocity, false) };
    if (data_.probability < 1.0f)
        details.add(percentText(data_.probability, false) + " chance");
    if (data_.ratchets > 1)
        details.add(juce::String(data_.ratchets) + " ratchets");
    if (data_.semitoneOffset != 0) {
        juce::String sign;
        if (data_.semitoneOffset > 0)
            sign = "+";
        details.add(sign + juce::String(data_.semitoneOffset) + " st");
    }
    if (data_.timingOffset != 0.0f)
        details.add("offset " + percentText(data_.timingOffset, true));
    if (data_.sampleStart > 0.0f || data_.sampleEnd < 1.0f)
        details.add("plays " + percentText(data_.sampleStart, false) + " to " + percentText(data_.sampleEnd, false));
    if (data_.reverse)
        details.add("reversed");
    if (data_.chokeGroup > 0)
        details.add("choke group " + juce::String(data_.chokeGroup));
    return step + details.joinIntoString(", ") + "." + help + silencedNote_;
}

void StepPad::paint(juce::Graphics& g) {
    const auto cell = getLocalBounds().toFloat().reduced(1.5f, 2.5f);
    const auto accent = trackIdx_ % 4 < 2 ? palette_.accentPrimary : palette_.accentSecondary;
    const auto offFill = (stepIdx_ / 4) % 2 == 0 ? palette_.padInactiveBeatA : palette_.padInactiveBeatB;

    // Playhead column band spans slightly behind/around inactive pads for clear step tracking.
    if (isPlayhead_) {
        g.setColour(palette_.text.withAlpha(playheadLive_ ? 0.10f : 0.04f));
        g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f, 0.5f), 5.0f);
    }

    if (!data_.active) {
        g.setColour(offFill);
        g.fillRoundedRectangle(cell, 5.0f);
        g.setColour(palette_.borderSubtle);
        g.drawRoundedRectangle(cell, 5.0f, 1.0f);
    }

    if (data_.active) {
        const float probScale = 0.35f + 0.65f * data_.probability;
        const auto tintedBg = offFill.interpolatedWith(accent, 0.22f * probScale);
        g.setColour(tintedBg);
        g.fillRoundedRectangle(cell, 5.0f);

        const float velFrac = juce::jlimit(0.05f, 1.0f, data_.velocity);
        const float fillHeight = cell.getHeight() * velFrac;
        const float velTopY = cell.getBottom() - fillHeight;
        const auto velRect = cell.withTop(velTopY);
        const auto solidFill = accent.withMultipliedBrightness(0.76f + 0.24f * velFrac).withMultipliedAlpha(probScale);

        {
            juce::Graphics::ScopedSaveState clipState(g);
            juce::Path cellClip;
            cellClip.addRoundedRectangle(cell, 5.0f);
            g.reduceClipRegion(cellClip);

            g.setColour(solidFill);
            g.fillRect(velRect);

            if (velTopY > cell.getY() + 3.0f) {
                g.setColour(accent.brighter(0.25f).withMultipliedAlpha(probScale));
                g.fillRect(cell.getX(), velTopY, cell.getWidth(), 1.5f);
            }

            if (data_.probability < 1.0f) {
                g.setColour(palette_.background.withAlpha(0.32f));
                const float span = cell.getWidth() + cell.getHeight();
                for (float d = -cell.getHeight(); d < span; d += 6.0f) {
                    g.drawLine(cell.getX() + d, cell.getBottom(),
                               cell.getX() + d + cell.getHeight(), cell.getY(), 1.1f);
                }
            }
        }

        const auto darkInk = juce::Colour(0xff080c10);
        const auto inkForY = [&](float yPos) {
            if (yPos >= velTopY && data_.probability > 0.45f)
                return darkInk;
            return palette_.text;
        };

        auto inner = cell.reduced(3.5f, 3.0f);
        const bool compactProbPill = data_.probability < 1.0f && cell.getHeight() < 38.0f;

        if (data_.ratchets > 1) {
            const float dotY = cell.getY() + 5.0f;
            const int count = juce::jlimit(2, engine::kMaxRatchets, data_.ratchets);
            const float spacing = juce::jmin(5.0f, (inner.getWidth() - 4.0f) / static_cast<float>(count));
            const float startX = cell.getCentreX() - 0.5f * static_cast<float>(count - 1) * spacing;
            g.setColour(inkForY(dotY));
            for (int r = 0; r < count; ++r) {
                const float dx = startX + static_cast<float>(r) * spacing;
                g.fillEllipse(dx - 1.6f, dotY - 1.6f, 3.2f, 3.2f);
            }
        }

        if (data_.semitoneOffset != 0 && !compactProbPill) {
            float topTextY = inner.getY();
            if (data_.ratchets > 1)
                topTextY += 6.0f;
            const auto tuneRect = inner.withTop(topTextY).removeFromTop(12.0f);
            juce::String tuneText;
            if (data_.semitoneOffset > 0)
                tuneText = "+";
            tuneText += juce::String(data_.semitoneOffset);
            g.setColour(inkForY(tuneRect.getCentreY()));
            g.setFont(fonts_->mono(10.0f));
            g.drawText(tuneText, tuneRect.toNearestInt(), juce::Justification::topRight, false);
        }

        if (data_.timingOffset != 0.0f) {
            const float cy = cell.getCentreY();
            const bool early = data_.timingOffset < 0.0f;
            float tipX = cell.getRight() - 3.0f;
            if (early)
                tipX = cell.getX() + 3.0f;
            const float baseX = early ? tipX + 4.0f : tipX - 4.0f;
            juce::Path chevron;
            chevron.startNewSubPath(baseX, cy - 3.5f);
            chevron.lineTo(tipX, cy);
            chevron.lineTo(baseX, cy + 3.5f);
            g.setColour(inkForY(cy));
            g.strokePath(chevron, juce::PathStrokeType(1.6f));
        }

        if (data_.sampleStart > 0.0f || data_.sampleEnd < 1.0f) {
            const auto barArea = cell.reduced(4.0f, 3.0f).removeFromBottom(2.5f);
            g.setColour(inkForY(barArea.getCentreY()).withAlpha(0.32f));
            g.fillRoundedRectangle(barArea, 1.0f);
            g.setColour(inkForY(barArea.getCentreY()));
            const float len = juce::jmax(0.02f, data_.sampleEnd - data_.sampleStart);
            g.fillRoundedRectangle(barArea.withTrimmedLeft(barArea.getWidth() * data_.sampleStart)
                                          .withWidth(barArea.getWidth() * len),
                                   1.0f);
        }

        const auto bottomRow = cell.reduced(3.5f, 5.5f).removeFromBottom(12.0f);
        if (data_.reverse) {
            g.setColour(inkForY(bottomRow.getCentreY()));
            const float rx = bottomRow.getX() + 1.0f;
            const float ry = bottomRow.getCentreY();
            juce::Path revGlyph;
            revGlyph.addTriangle(rx, ry, rx + 5.0f, ry - 3.5f, rx + 5.0f, ry + 3.5f);
            g.fillPath(revGlyph);
            g.fillRect(rx - 1.0f, ry - 3.5f, 1.4f, 7.0f);
        }

        if (data_.chokeGroup > 0 && !compactProbPill) {
            g.setColour(inkForY(bottomRow.getCentreY()));
            g.setFont(fonts_->mono(10.0f));
            g.drawText("C" + juce::String(data_.chokeGroup), bottomRow.toNearestInt(),
                       juce::Justification::bottomRight, false);
        }

        if (data_.probability < 1.0f) {
            const auto probLabel = percentText(data_.probability, false);
            const auto pill = cell.withSizeKeepingCentre(juce::jmin(cell.getWidth() - 4.0f, 30.0f), 14.0f);
            g.setColour(palette_.background.withAlpha(0.84f));
            g.fillRoundedRectangle(pill, 3.0f);
            g.setColour(palette_.text);
            g.setFont(fonts_->mono(9.5f));
            g.drawText(probLabel, pill.toNearestInt(), juce::Justification::centred, false);
        }
    }

    if (glowAmount_ > 0.0f) {
        g.setColour(accent.withAlpha(0.36f * glowAmount_));
        g.fillRoundedRectangle(cell, 5.0f);
        g.setColour(palette_.text.withAlpha(0.65f * glowAmount_));
        g.drawRoundedRectangle(cell, 5.0f, 1.5f);
    }

    if (isPlayhead_) {
        g.setColour(palette_.text.withAlpha(playheadLive_ ? 0.09f : 0.03f));
        g.fillRoundedRectangle(cell, 5.0f);
        if (data_.active) {
            g.setColour(palette_.text.withAlpha(playheadLive_ ? 0.72f : 0.28f));
            g.drawRoundedRectangle(cell, 5.0f, 1.5f);
        }
        if (!data_.active) {
            g.setColour(palette_.text.withAlpha(playheadLive_ ? 0.28f : 0.12f));
            g.drawRoundedRectangle(cell, 5.0f, 1.0f);
        }
    }

    if (isSelected_) {
        g.setColour(palette_.accentSecondary);
        g.drawRoundedRectangle(cell, 5.0f, 2.0f);
    }

    if (!isSelected_ && !isPlayhead_ && (isMouseOver() || hasKeyboardFocus(false))) {
        g.setColour(palette_.text.withAlpha(0.65f));
        g.drawRoundedRectangle(cell, 5.0f, 1.5f);
    }
}

void StepPad::mouseDown(const juce::MouseEvent& event) {
    const bool contextGesture = event.mods.isPopupMenu() || event.mods.isAltDown();
    if (!contextGesture && !event.mods.isLeftButtonDown())
        return;

    if (onEditBegan)
        onEditBegan();
    if (contextGesture) {
        dragStartPos_ = event.getPosition();
        dragStartTune_ = data_.semitoneOffset;
        tuneDragged_ = false;
        tuneGesture_ = true;
        leftGesture_ = false;
        return;
    }

    dragStartPos_ = event.getPosition();
    dragStartVelocity_ = data_.velocity;
    tuneGesture_ = false;
    leftGesture_ = true;
    wasActive_ = data_.active;
    velocityDragged_ = false;
    painting_ = false;
}

void StepPad::mouseDrag(const juce::MouseEvent& event) {
    if (tuneGesture_) {
        const int deltaY = dragStartPos_.y - event.y;
        if (std::abs(deltaY) >= 4)
            tuneDragged_ = true;
        const int semitones = std::clamp(dragStartTune_ + deltaY / 4, engine::kMinTune, engine::kMaxTune);
        if (semitones != data_.semitoneOffset) {
            data_.semitoneOffset = semitones;
            repaint();
            if (onTuneChange)
                onTuneChange(semitones);
        }
        return;
    }

    if (!leftGesture_)
        return;

    if (!velocityDragged_ && (painting_ || event.x < 0 || event.x >= getWidth())) {
        if (!painting_)
            paintActive_ = !wasActive_;
        painting_ = true;
        if (onPaint && getParentComponent() != nullptr)
            onPaint(getParentComponent()->getLocalPoint(this, event.getPosition()).x, paintActive_);
        return;
    }

    if (std::abs(dragStartPos_.y - event.y) >= 3) {
        velocityDragged_ = true;
        if (!data_.active) {
            data_.active = true;
            if (onToggle)
                onToggle(true);
        }
        const float delta = static_cast<float>(dragStartPos_.y - event.y) / 60.0f;
        const float newVel = std::clamp(dragStartVelocity_ + delta * 0.5f, 0.05f, 1.0f);
        if (std::abs(newVel - data_.velocity) > 0.02f) {
            data_.velocity = newVel;
            repaint();
            if (onVelocityChange)
                onVelocityChange(newVel);
        }
    }
}

void StepPad::mouseUp(const juce::MouseEvent& event) {
    if (tuneGesture_) {
        tuneGesture_ = false;
        if (event.mouseWasClicked() && !tuneDragged_) {
            if (onEditEnded)
                onEditEnded();
            if (onSelectStep)
                onSelectStep();
            return;
        }
        if (onEditEnded)
            onEditEnded();
        return;
    }

    if (!leftGesture_)
        return;
    leftGesture_ = false;

    if (!velocityDragged_ && !painting_) {
        data_.active = !wasActive_;
        if (onToggle)
            onToggle(data_.active);
        repaint();
    }
    if (onEditEnded)
        onEditEnded();
}

void StepPad::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) {
    // Plain wheel scrolls the rack viewport vertically.
    if (!(event.mods.isAltDown() || event.mods.isCommandDown()) || wheel.deltaY == 0.0f || !data_.active) {
        juce::Component::mouseWheelMove(event, wheel);
        return;
    }
    if (!isTimerRunning() && onEditBegan)
        onEditBegan();
    const int delta = wheel.deltaY > 0.0f ? 1 : -1;
    const int newTune = std::clamp(data_.semitoneOffset + delta, engine::kMinTune, engine::kMaxTune);
    if (newTune != data_.semitoneOffset) {
        data_.semitoneOffset = newTune;
        repaint();
        if (onTuneChange)
            onTuneChange(newTune);
    }
    startTimer(500);
}

void StepPad::timerCallback() {
    stopTimer();
    if (onEditEnded)
        onEditEnded();
}

} // namespace openfruit::editor
