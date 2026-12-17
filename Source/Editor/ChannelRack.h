#pragma once

#include "Processor/PatternEdits.h"
#include "Processor/PluginProcessor.h"
#include "SampleBrowserModal.h"
#include "Theme.h"
#include "TrackRow.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace openfruit::editor {

class ChannelRack final : public juce::Component {
public:
    static constexpr int kHeaderHeight = 32;

    ChannelRack(OpenFruitAudioProcessor& processor, ParamRegistry& registry);
    ~ChannelRack() override = default;

    void setPalette(const Palette& palette);
    void setVisibleTrackCount(int count);
    void setShownPage(engine::Page page, bool playheadLive, bool followingSong);
    void setSelectedTrack(int trackIdx);
    void setSelectedStep(int trackIdx, int stepIdx);
    void updateFromEngine();
    void updatePlayheadAndMeters();

    SampleBrowserModal* openSampleBrowser(int trackIdx, const juce::File& folder = {});
    void closeSampleBrowser();
    [[nodiscard]] SampleBrowserModal* activeBrowser() noexcept { return activeBrowser_.get(); }

    std::function<void(int trackIdx)> onSelectTrack;
    std::function<void(int trackIdx, int stepIdx)> onSelectStep;
    std::function<void()> onSampleLoaded;
    std::function<void(std::vector<plugin::StepChange>)> onStepsEdited;
    std::function<void(juce::Component& target, engine::Page page, int trackIdx)> onRowMenu;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void layoutRows();

    OpenFruitAudioProcessor& processor_;
    ParamRegistry& registry_;
    juce::SharedResourcePointer<FruitFonts> fonts_;
    Palette palette_;

    int visibleTrackCount_ = 8;
    int selectedTrack_ = 0;
    int selectedStep_ = -1;
    engine::Page shownPage_ = engine::Page::A;
    bool playheadLive_ = true;
    bool followingSong_ = false;
    uint32_t playheadMask_ = 0;

    juce::File lastBrowsedFolder_;
    juce::Component grid_;
    juce::Viewport viewport_;
    std::array<std::unique_ptr<TrackRow>, engine::kMaxTracks> rows_;
    std::unique_ptr<SampleBrowserModal> activeBrowser_;
};

} // namespace openfruit::editor
