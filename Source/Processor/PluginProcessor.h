#pragma once

#include "Engine/AnalysisQueue.h"
#include "Engine/Engine.h"
#include "BrowserMemory.h"
#include "Engine/ToneCache.h"
#include "Parameters.h"
#include "SlotBrowser.h"
#include "suite/AbCompare.h"
#include "suite/ExtendedSettings.h"
#include "suite/LastSessionState.h"
#include "suite/LockFreeQueue.h"
#include "suite/MidiCcMapping.h"
#include "suite/PatchBankManager.h"
#include "suite/PresetLibrary.h"
#include "suite/StandaloneAudioBridge.h"
#include "suite/UndoHistory.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>

// Session-view keys stored in sessionState() and saved with the DAW session.
namespace openfruit::session {
inline constexpr const char* kEditorWidth = "editorWidth";
inline constexpr const char* kEditorHeight = "editorHeight";
inline constexpr const char* kSelectedTrack = "selectedTrack";
inline constexpr const char* kFollowSong = "followSong";
inline constexpr const char* kHostSyncArmed = "hostSyncArmed";
} // namespace openfruit::session

class OpenFruitAudioProcessor : public juce::AudioProcessor, private juce::Timer {
public:
    OpenFruitAudioProcessor();
    ~OpenFruitAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    void processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override; // defined in Editor/EditorFactory.cpp
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "openFruit"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    // AdsrEnvelope's 20 s release limit falls to -60 dB after 18.7 s. No delay or reverb rings after it.
    double getTailLengthSeconds() const override { return 19.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    [[nodiscard]] openfruit::engine::Engine& engine() noexcept;
    [[nodiscard]] openfruit::engine::ToneCache& toneCache() noexcept;
    [[nodiscard]] openfruit::BrowserMemory& browserMemory() noexcept { return browserMemory_; }
    // Per-slot browser folder and filters, shared by the browser window and rack scrolling.
    [[nodiscard]] openfruit::SlotBrowser& slotBrowser() noexcept { return slotBrowser_; }
    // Loads the next (delta > 0) or previous sample in the slot's browser list. Returns false when the
    // list has nothing to step to.
    bool stepSlotSample(int track, int delta);
    [[nodiscard]] openfruit::engine::AnalysisQueue& analysisQueue() noexcept;
    [[nodiscard]] juce::AudioProcessorValueTreeState& apvts() noexcept;
    [[nodiscard]] MidiCcMapping& midiCc() noexcept;

    // Samples [message thread]. Both mark the kit edited; neither is an undo step.
    void loadSample(int track, openfruit::engine::SamplePtr sample);
    bool loadSampleFile(int track, const juce::File& file);
    // Last sample-browser folder, kept in the app's settings file (not in sessions).
    [[nodiscard]] juce::File sampleFolder() const;
    void setSampleFolder(const juce::File& folder);

    // Editor view state saved with the session (keys in openfruit::session).
    [[nodiscard]] juce::ValueTree sessionState() noexcept;

    [[nodiscard]] openfruit::suite::UndoHistory& undo() noexcept; // active slot's history
    [[nodiscard]] std::array<openfruit::suite::UndoHistory, 2>& undoHistories() noexcept;
    [[nodiscard]] openfruit::suite::AbCompare& ab() noexcept;
    [[nodiscard]] openfruit::suite::PresetLibrary& presets() noexcept;
    void selectAbSlot(int index);
    void copyAbSlot(int from, int to);
    void loadPresetBlock(const juce::MemoryBlock& block, const juce::String& name); // one undo step
    void presetSaved(const juce::String& name);
    void performEdit(juce::UndoableAction* action); // takes ownership, marks edited
    void markEdited() noexcept;
    [[nodiscard]] const juce::String& presetName() const noexcept;
    [[nodiscard]] bool isPresetEdited() const noexcept;
    [[nodiscard]] juce::MemoryBlock captureInnerState();

    // Parameter locks (kept across kit loads, programs and A/B switches)
    [[nodiscard]] bool isParamLocked(const juce::String& paramId) const;
    void setParamLocked(const juce::String& paramId, bool locked);
    void unlockAllParams();
    [[nodiscard]] bool hasAnyLockedParam() const;

    void triggerPanic() noexcept;
    void servicePendingMidiProgram();
    [[nodiscard]] const suite::ExtendedSettings& extendedSettings() const noexcept;
    void applyExtendedSettings(const suite::ExtendedSettings& next);
    [[nodiscard]] suite::MtsEspClient& mtsClient() noexcept;
    [[nodiscard]] openfruit::suite::LastSessionState& lastSession() noexcept;

    [[nodiscard]] suite::PatchBankManager& patchManager() noexcept;
    void rebuildPatchManagerBanks();
    bool loadPatchRecord(const suite::PatchRecord& record);
    bool saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId);
    void revertToSavedPatch();
    void initPatch();
    void mutateCurrentPatch(float amount);
    void copyPatchToClipboard();
    bool pastePatchFromClipboard();
    bool importPatchFile(const juce::File& file);
    bool exportPatchPackZip(const juce::File& destination);
    bool createUserPatchBank(const juce::String& name);
    bool renameUserPatchBank(const juce::String& bankId, const juce::String& newName);
    bool duplicateUserPatchBank(const juce::String& bankId);
    bool deleteUserPatchBank(const juce::String& bankId);

private:
    void timerCallback() override;
    void syncParametersToEngine();
    void syncCurrentProgramIndex();
    void ensureProgramCacheFresh(bool force = false);
    void restoreBlock(const juce::MemoryBlock& block);
    [[nodiscard]] juce::ValueTree makeStateTree();

    openfruit::engine::Engine engine_;
    openfruit::engine::ToneCache toneCache_ { openfruit::engine::ToneCache::defaultFile() };
    std::unique_ptr<openfruit::engine::AnalysisQueue> analysisQueue_;
    // Plugin hosts share one memory file; unit tests (no wrapper) keep it in memory.
    openfruit::SlotBrowser slotBrowser_ { toneCache_ };
    openfruit::BrowserMemory browserMemory_ { wrapperType == wrapperType_Undefined ? juce::File()
                                                                                   : openfruit::BrowserMemory::defaultFile() };

    using RawParameter = const std::atomic<float>*;
    juce::AudioProcessorValueTreeState apvts_;
    MidiCcMapping midiCc_ { apvts_ };

    struct TrackParameters {
        RawParameter channel = nullptr;
        RawParameter volume = nullptr;
        RawParameter pan = nullptr;
        RawParameter tune = nullptr;
        RawParameter timing = nullptr;
        RawParameter nudge = nullptr;
        RawParameter groove = nullptr;
        RawParameter mute = nullptr;
        RawParameter solo = nullptr;
        RawParameter filter = nullptr;
        RawParameter hpf = nullptr;
        RawParameter drive = nullptr;
        RawParameter attack = nullptr;
        RawParameter decay = nullptr;
        RawParameter sustain = nullptr;
        RawParameter release = nullptr;
        RawParameter targetKey = nullptr;
        RawParameter rootNote = nullptr;
        RawParameter mode = nullptr;
        RawParameter tempoMatch = nullptr;
        RawParameter tuneMode = nullptr;
        RawParameter loop = nullptr;
        RawParameter tempoMult = nullptr;
    };
    struct SectionParameters {
        RawParameter page = nullptr;
        RawParameter bars = nullptr;
        RawParameter fill = nullptr;
    };
    std::array<TrackParameters, openfruit::engine::kMaxTracks> trackParameters_ {};
    std::array<SectionParameters, openfruit::engine::kNumSections> sectionParameters_ {};
    RawParameter page_ = nullptr;
    RawParameter trackCount_ = nullptr;
    RawParameter masterVolume_ = nullptr;
    RawParameter outputDb_ = nullptr;
    RawParameter swing_ = nullptr;
    RawParameter accentAmount_ = nullptr;
    RawParameter accentEvery_ = nullptr;
    RawParameter humanize_ = nullptr;
    RawParameter songMode_ = nullptr;
    RawParameter midiRouting_ = nullptr;

    openfruit::suite::AbCompare ab_;
    std::array<openfruit::suite::UndoHistory, 2> undo_;
    openfruit::suite::PresetLibrary presets_ { "openFruit" };
    std::vector<openfruit::suite::PresetEntry> cachedPrograms_;
    juce::File cachedProgramsDir_;
    std::filesystem::file_time_type cachedDirMtime_ {};
    std::filesystem::file_time_type cachedFavMtime_ {};
    std::uintmax_t cachedFavSize_ = 0;
    juce::ValueTree session_ { "Session" };
    juce::File sampleFolder_;

    juce::String presetName_ { "Citrus" };
    bool presetEdited_ = false;
    bool legacyKit_ = false;
    int stateRestoreDepth_ = 0;
    bool loadingSlot_ = false;

    mutable std::mutex lockMutex_;
    std::set<juce::String> lockedParams_;

    std::atomic<int> currentProgram_ { 0 };
    std::atomic<int> pendingMidiProgram_ { -1 };
    std::atomic<bool> panicPending_ { false };

    suite::ExtendedSettings extSettings_;
    mutable suite::TripleBuffer<suite::RtSettings> rtSettings_;
    suite::MtsEspClient mtsEsp_;
    suite::PatchBankManager patchManager_ { "openFruit" };
    juce::MemoryBlock lastLoadedBlock_;
    juce::MemoryBlock clipboardBlock_;
    std::vector<float> monoScratchR_ { std::size_t { 4096 }, 0.0f };
    struct EncodeCacheHolder;
    std::unique_ptr<EncodeCacheHolder> encodeCache_;

    bool analysisWasBusy_ = false;
    int toneCacheSaveTicks_ = 0;
    size_t lastObservedToneCacheSize_ = 0;

    openfruit::suite::LastSessionState lastSession_ { *this, "openFruit" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenFruitAudioProcessor)
};
