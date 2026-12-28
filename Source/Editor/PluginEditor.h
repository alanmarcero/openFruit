#pragma once

#include "ChannelRack.h"
#include "FruitLookAndFeel.h"
#include "InspectorPanel.h"
#include "ParamBinding.h"
#include "Processor/PatternEdits.h"
#include "Processor/PluginProcessor.h"
#include "SongStrip.h"
#include "Theme.h"
#include "TransportStrip.h"
#include "UtilityBar.h"
#include "suite/ExtendedSettingsDialog.h"
#include "suite/PatchBrowserComponent.h"
#include "suite/PresetBrowser.h"
#include "suite/SuiteToolbar.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

namespace openfruit::editor {

class OpenFruitAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                            public juce::FileDragAndDropTarget,
                                            private juce::Timer {
public:
    explicit OpenFruitAudioProcessorEditor(OpenFruitAudioProcessor& ownerProcessor);
    ~OpenFruitAudioProcessorEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    void refresh() { timerCallback(); }
    SampleBrowserModal* openSampleBrowser(int trackIdx, const juce::File& folder = {}) {
        return channelRack_.openSampleBrowser(trackIdx, folder);
    }
    void selectTrack(int trackIdx);
    void selectStep(int trackIdx, int stepIdx);

private:
    void timerCallback() override;
    void applyTheme(engine::Theme theme);
    void showPatternMenu(juce::Component& target, engine::Page page, int firstTrack, int count);
    void togglePresetsPopover();
    void togglePatchLibrary();
    void toggleExtendedSettings();
    void updateHoverInfo();
    void syncUiAfterStateChange();
    void stepTrackSample(int trackIdx, int delta);

    OpenFruitAudioProcessor& processor_;
    ParamRegistry registry_;
    FruitLookAndFeel lookAndFeel_;
    engine::Theme currentTheme_ = engine::Theme::CyberpunkNeon;

    UtilityBar utilityBar_;
    TransportStrip transportStrip_;
    SongStrip songStrip_;
    ChannelRack channelRack_;
    InspectorPanel inspectorPanel_;
    ::suite::HoverInfoBar hoverInfoBar_;
    openfruit::suite::PresetBrowser presetBrowser_;
    std::unique_ptr<::suite::PatchBrowserComponent> patchBrowser_;
    std::unique_ptr<::suite::ExtendedSettingsDialog> settingsDialog_;
    std::unique_ptr<juce::FileChooser> fileChooser_;

    juce::TooltipWindow tooltips_ { this, 550 };
    plugin::RowClipboard clipboard_;
    int selectedTrack_ = 0;
    int selectedStep_ = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenFruitAudioProcessorEditor)
};

} // namespace openfruit::editor
