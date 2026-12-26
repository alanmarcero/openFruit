#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "PresetLibrary.h"
#include "SuiteBar.h"

namespace openfruit::suite {

class PresetBrowser : public juce::Component, private juce::ListBoxModel, private juce::Timer {
public:
    PresetBrowser(PresetLibrary& library);
    ~PresetBrowser() override;
    void setColours(SuiteColours colours);
    std::function<juce::MemoryBlock()> captureState;
    std::function<void(const juce::MemoryBlock&, const juce::String& name)> restoreState;
    std::function<void(const juce::String& name)> onSaved;
    std::function<void()> onDismiss;

    void refreshList();
    void selectPreset(const juce::String& name);
    void stepPreset(const juce::String& currentName, int delta);
    bool clearSearchIfNotEmpty();
    void paint(juce::Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    class GuardedButton final : public juce::TextButton {
    public:
        using juce::TextButton::TextButton;

        void mouseDown(const juce::MouseEvent& event) override {
            popupClick_ = event.mods.isPopupMenu() || event.mods.isAltDown();
            if (popupClick_)
                return;
            juce::TextButton::mouseDown(event);
        }

        void mouseDrag(const juce::MouseEvent& event) override {
            if (popupClick_ || event.mods.isPopupMenu() || event.mods.isAltDown())
                return;
            juce::TextButton::mouseDrag(event);
        }

        void mouseUp(const juce::MouseEvent& event) override {
            const bool blocked = popupClick_ || event.mods.isPopupMenu() || event.mods.isAltDown();
            popupClick_ = false;
            if (blocked)
                return;
            juce::TextButton::mouseUp(event);
        }

        void mouseDoubleClick(const juce::MouseEvent& event) override {
            if (event.mods.isPopupMenu() || event.mods.isAltDown())
                return;
            juce::TextButton::mouseDoubleClick(event);
        }

    private:
        bool popupClick_ = false;
    };
    int getNumRows() override;
    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
    void listBoxItemClicked(int row, const juce::MouseEvent& event) override;
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent& event) override;
    void returnKeyPressed(int lastRow) override;
    void selectedRowsChanged(int lastRow) override;
    void timerCallback() override;
    void apply(const PresetEntry& entry);
    void showError(const juce::String& message);

    PresetLibrary& library_;
    SuiteColours colours_ {};
    std::vector<PresetEntry> entries_;
    juce::TextEditor search_;
    juce::TextEditor name_;
    juce::ListBox list_ { "Presets", this };
    GuardedButton save_ { "Save" };
    GuardedButton rename_ { "Rename" };
    GuardedButton remove_ { "Delete" };
    juce::Label status_;
    GuardedButton favsOnly_ { "Favs" };
    juce::Button* confirming_ = nullptr;
};

}
