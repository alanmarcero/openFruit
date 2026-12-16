#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "FruitEngine.h"
#include "ToneCache.h"
#include "AnalysisQueue.h"
#include "Parameters.h"
#include "suite/AbCompare.h"
#include "suite/ExtendedSettings.h"
#include "suite/LastSessionState.h"
#include "suite/LockFreeQueue.h"
#include "suite/MidiCcMapping.h"
#include "suite/PatchBankManager.h"
#include "suite/PresetLibrary.h"
#include "suite/StandaloneAudioBridge.h"
#include "suite/UndoHistory.h"
#include <atomic>
#include <mutex>
#include <set>

class OpenFruitAudioProcessor : public juce::AudioProcessor, private juce::Timer {
public:
    OpenFruitAudioProcessor();
    ~OpenFruitAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "openFruit"; }

    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override { return currentProgram_.load(std::memory_order_relaxed); }
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void triggerPanic() noexcept;
    void servicePendingMidiProgram();
    [[nodiscard]] const suite::ExtendedSettings& extendedSettings() const noexcept { return extSettings_; }
    void applyExtendedSettings(const suite::ExtendedSettings& next);
    [[nodiscard]] suite::MtsEspClient& mtsClient() noexcept { return mtsEsp_; }
    [[nodiscard]] suite::PatchBankManager& patchManager() noexcept { return patchManager_; }
    void rebuildPatchManagerBanks();
    bool loadPatchRecord(const suite::PatchRecord& rec);
    bool saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId);
    void revertToSavedPatch();
    void initPatch();
    void mutateCurrentPatch(float amount);
    void copyPatchToClipboard();
    bool pastePatchFromClipboard();
    bool importPatchFile(const juce::File& file);
    bool exportPatchPackZip(const juce::File& destZip);
    bool createUserPatchBank(const juce::String& name);
    bool renameUserPatchBank(const juce::String& bankId, const juce::String& newName);
    bool duplicateUserPatchBank(const juce::String& bankId);
    bool deleteUserPatchBank(const juce::String& bankId);

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    openfruit::core::FruitEngine& getEngine() noexcept { return engine_; }
    openfruit::core::ToneCache& getToneCache() noexcept { return toneCache_; }
    openfruit::core::AnalysisQueue& getAnalysisQueue() noexcept { return *analysisQueue_; }
    juce::AudioProcessorValueTreeState& getAPVTS() noexcept { return apvts_; }
    MidiCcMapping& midiCc() noexcept { return midiCc_; }
    openfruit::suite::UndoHistory& getUndo() noexcept { return undo_[static_cast<size_t>(ab_.active())]; }
    std::array<openfruit::suite::UndoHistory, 2>& getUndoHistories() noexcept { return undo_; }
    openfruit::suite::AbCompare& getAb() noexcept { return ab_; }
    openfruit::suite::PresetLibrary& getPresets() noexcept { return presets_; }
    openfruit::suite::LastSessionState& getLastSession() noexcept { return lastSession_; }
    // Editor and view settings saved with the session, not with A/B slots or kits.
    juce::ValueTree getSessionState() noexcept { return session_; }

    void selectAbSlot(int index);
    void copyAbSlot(int from, int to);
    void loadPresetBlock(const juce::MemoryBlock& block, const juce::String& name);
    void presetSaved(const juce::String& name);
    void performEdit(juce::UndoableAction* action);
    void markEdited() noexcept {
        presetEdited_ = true;
        lastSession_.markDirty();
    }
    [[nodiscard]] const juce::String& getPresetName() const noexcept { return presetName_; }
    [[nodiscard]] bool isPresetEdited() const noexcept { return presetEdited_; }
    [[nodiscard]] juce::MemoryBlock captureInnerState();

    [[nodiscard]] bool isParamLocked(const juce::String& paramId) const;
    void setParamLocked(const juce::String& paramId, bool locked);
    void unlockAllParams();
    [[nodiscard]] bool hasAnyLockedParam() const;

private:
    openfruit::core::FruitEngine engine_;
    openfruit::core::ToneCache toneCache_;
    std::unique_ptr<openfruit::core::AnalysisQueue> analysisQueue_;
    using RawParameter = const std::atomic<float>*;
    juce::AudioProcessorValueTreeState apvts_;
    MidiCcMapping midiCc_{ apvts_ };
    struct TrackParameters {
        RawParameter channel, volume, pan, tune, timing, nudge, groove, mute, solo;
        RawParameter filter, hpf, drive, attack, decay, sustain, release;
    };
    struct SectionParameters {
        RawParameter page, bars, fill;
    };
    std::array<TrackParameters, openfruit::core::kMaxTracks> trackParameters_;
    std::array<SectionParameters, openfruit::core::kNumPages> sectionParameters_;
    RawParameter page_, trackCount_, masterVolume_, outputDb_, swing_, accentAmount_, accentEvery_, humanize_, songMode_;
    openfruit::suite::AbCompare ab_;
    std::array<openfruit::suite::UndoHistory, 2> undo_;
    openfruit::suite::PresetLibrary presets_ { "openFruit" };
    juce::ValueTree session_ { "Session" };

    juce::String presetName_ { "Citrus" };
    bool presetEdited_ = false;
    bool legacyKit_ = false;
    int stateRestoreDepth_ = 0;
    bool loadingSlot_ = false;
    void loadFactoryKit(bool legacy);
    void syncParametersToEngine();
    void buildFactoryPresets();
    [[nodiscard]] juce::ValueTree makeStateTree();
    [[nodiscard]] juce::MemoryBlock treeToBlock(const juce::ValueTree& tree);
    void restoreBlock(const juce::MemoryBlock& block);
    class PresetLoadAction;

    void timerCallback() override;
    void syncCurrentProgramIndex();

    mutable std::mutex lockMutex_;
    std::set<juce::String> lockedParams_;
    [[nodiscard]] juce::ValueTree makeLockedParamsTree() const;
    void restoreLockedParamsTree(const juce::ValueTree& tree);

    std::atomic<int> currentProgram_{ 0 };
    std::atomic<int> pendingMidiProgram_{ -1 };
    std::atomic<bool> panicPending_{ false };
    int bankMsb_ = 0;
    int bankLsb_ = 0;
    suite::ExtendedSettings extSettings_;
    mutable suite::TripleBuffer<suite::RtSettings> rtSettings_;
    suite::MtsEspClient mtsEsp_;
    suite::PatchBankManager patchManager_{ "openFruit" };
    juce::File userBanksRoot_;
    juce::MemoryBlock lastLoadedBlock_;
    juce::MemoryBlock clipboardBlock_;
    std::vector<float> monoScratchR_{ std::size_t{ 4096 }, 0.0f };

    openfruit::suite::LastSessionState lastSession_{ *this, "openFruit" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenFruitAudioProcessor)
};
