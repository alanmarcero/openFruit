#include "PluginProcessor.h"
#include "DefaultKit.h"
#include "MidiEventProcessor.h"
#include "PatternState.h"
#include "SampleState.h"
#include <optional>

// One kit load is one undo step. Both states belong to the active A/B slot.
class OpenFruitAudioProcessor::PresetLoadAction : public juce::UndoableAction {
public:
    PresetLoadAction(OpenFruitAudioProcessor& owner, juce::MemoryBlock before, juce::MemoryBlock after, juce::String name)
        : owner_(owner), before_(std::move(before)), after_(std::move(after)), name_(std::move(name)) {}

    bool perform() override {
        owner_.restoreBlock(after_);
        owner_.presetName_ = name_;
        owner_.presetEdited_ = false;
        return true;
    }

    bool undo() override {
        owner_.restoreBlock(before_);
        return true;
    }

    // Kits can embed audio, so the history counts them in kilobytes.
    int getSizeInUnits() override { return static_cast<int>((before_.getSize() + after_.getSize()) / 1024) + 1; }

private:
    OpenFruitAudioProcessor& owner_;
    juce::MemoryBlock before_;
    juce::MemoryBlock after_;
    juce::String name_;
};

OpenFruitAudioProcessor::OpenFruitAudioProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts_(*this, nullptr, "Parameters", openfruit::params::createParameterLayout()) {

    namespace params = openfruit::params;
    const auto raw = [this](juce::StringRef id) { return apvts_.getRawParameterValue(id); };
    page_ = raw(params::kPage);
    trackCount_ = raw(params::kTrackCount);
    masterVolume_ = raw(params::kMasterVol);
    outputDb_ = raw(params::kOutputDb);
    swing_ = raw(params::kSwing);
    accentAmount_ = raw(params::kAccentAmount);
    accentEvery_ = raw(params::kAccentEvery);
    humanize_ = raw(params::kHumanize);
    songMode_ = raw(params::kSongMode);
    for (int i = 0; i < openfruit::core::kNumPages; ++i)
        sectionParameters_[static_cast<size_t>(i)] = { raw(params::songSectionPageId(i)),
                                                      raw(params::songSectionBarsId(i)), raw(params::songSectionFillId(i)) };
    for (int i = 0; i < openfruit::core::kMaxTracks; ++i) {
        trackParameters_[static_cast<size_t>(i)] = {
            raw(params::trackMidiChId(i)), raw(params::trackVolId(i)), raw(params::trackPanId(i)),
            raw(params::trackTuneId(i)), raw(params::trackTimingId(i)), raw(params::trackNudgeId(i)),
            raw(params::trackGrooveId(i)), raw(params::trackMuteId(i)), raw(params::trackSoloId(i)),
            raw(params::trackFilterId(i)), raw(params::trackHpfId(i)), raw(params::trackDriveId(i)),
            raw(params::trackAttackId(i)), raw(params::trackDecayId(i)), raw(params::trackSustainId(i)),
            raw(params::trackReleaseId(i))
        };
    }

    analysisQueue_ = std::make_unique<openfruit::core::AnalysisQueue>(toneCache_, 5);
    if (wrapperType != wrapperType_Undefined)
        toneCache_.loadFromFile(openfruit::core::ToneCache::getDefaultCachePath());

    loadFactoryKit(false);
    // Four related phrases: straight floor, syncopated hats, halftime, and a tom fill.
    constexpr uint16_t patterns[4][8] = {
        {0x1111, 0x1010, 0x1000, 0x5555, 0x4444, 0x0080, 0x0000, 0x0000},
        {0x1511, 0x1010, 0x0010, 0x55d5, 0x4044, 0x2080, 0x0800, 0x0000},
        {0x0401, 0x0100, 0x0100, 0x5151, 0x0040, 0x2008, 0x0020, 0x8000},
        {0x1111, 0x9010, 0x1000, 0x1555, 0x0444, 0x0080, 0x5000, 0xa000}
    };
    engine_.beginPatternBatch();
    for (int page = 0; page < 4; ++page)
        for (int track = 0; track < 8; ++track)
            for (int index = 0; index < 16; ++index) {
                if ((patterns[page][track] & (1u << index)) == 0) continue;
                openfruit::core::StepData step;
                step.active = true;
                step.velocity = track == 0 ? .94f : (index % 4 == 0 ? .80f : (index % 2 == 0 ? .72f : .49f));
                if (track == 3 || track == 4) step.chokeGroup = 1;
                if (page == 3 && track == 1 && index == 15) step.ratchets = 2;
                engine_.setStepData(track, static_cast<openfruit::core::PageIndex>(page), index, step);
            }
    engine_.endPatternBatch();

    syncParametersToEngine();
    buildFactoryPresets();
    ab_.seed(treeToBlock(makeStateTree()));
    for (auto& history : undo_)
        history.onEdit = [this] { markEdited(); };
    getUndo().attach(*this);
    lastSession_.initialize();
}

void OpenFruitAudioProcessor::loadFactoryKit(bool legacy) {
    // Factory buffers are immutable and shared between instances.
    static const auto current = openfruit::kit::createDefaultKit();
    const auto& kit = [&]() -> const auto& {
        if (!legacy) return current;
        static const auto previous = openfruit::kit::createDefaultKit(44100.0, true);
        return previous;
    }();
    for (size_t i = 0; i < kit.size(); ++i) engine_.loadSampleForTrack(static_cast<int>(i), kit[i]);
    legacyKit_ = legacy;
}

OpenFruitAudioProcessor::~OpenFruitAudioProcessor() {
    lastSession_.shutdown();
    if (wrapperType != wrapperType_Undefined)
        toneCache_.saveToFile(openfruit::core::ToneCache::getDefaultCachePath());
    if (analysisQueue_) {
        analysisQueue_->stop();
    }
}

void OpenFruitAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    engine_.prepare(sampleRate, samplesPerBlock);
}

void OpenFruitAudioProcessor::releaseResources() {
    engine_.reset();
}

bool OpenFruitAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) {
        return false;
    }
    return true;
}

void OpenFruitAudioProcessor::syncParametersToEngine() {
    namespace core = openfruit::core;
    const auto value = [this](RawParameter raw) { return midiCc_.valueFor(raw); };
    engine_.setActivePage(static_cast<core::PageIndex>(static_cast<int>(value(page_))));
    constexpr std::array counts { core::TrackCountMode::Tracks4, core::TrackCountMode::Tracks8,
                                  core::TrackCountMode::Tracks12, core::TrackCountMode::Tracks16 };
    engine_.setTrackCountMode(counts[static_cast<size_t>(std::clamp(static_cast<int>(value(trackCount_)), 0, 3))]);
    engine_.setMasterVolume(value(masterVolume_));
    engine_.setOutputDb(value(outputDb_));
    engine_.setSwing(value(swing_));
    engine_.setAccentuator(value(accentAmount_), static_cast<int>(value(accentEvery_)));
    engine_.setHumanize(value(humanize_) * 0.01f);
    engine_.setSongMode(value(songMode_) > 0.5f);
    for (int i = 0; i < core::kNumPages; ++i) {
        const auto& section = sectionParameters_[static_cast<size_t>(i)];
        engine_.setSongSection(i, { static_cast<core::PageIndex>(static_cast<int>(value(section.page))),
                                   static_cast<int>(value(section.bars)), value(section.fill) > 0.5f });
    }
    for (int i = 0; i < core::kMaxTracks; ++i) {
        const auto& p = trackParameters_[static_cast<size_t>(i)];
        auto& track = engine_.getTrack(i);
        track.midiChannel = std::clamp(static_cast<int>(value(p.channel)), 1, 16);
        track.volume = value(p.volume);
        track.pan = value(p.pan);
        track.baseTune = static_cast<int>(value(p.tune));
        track.timing = static_cast<core::StepTiming>(static_cast<int>(value(p.timing)));
        engine_.setTrackNudge(i, value(p.nudge));
        engine_.setTrackGroove(i, value(p.groove));
        track.mute = value(p.mute) > 0.5f;
        track.solo = value(p.solo) > 0.5f;
        track.filterCutoffHz = value(p.filter);
        track.highPassCutoffHz = value(p.hpf);
        track.drive = value(p.drive) * 0.01f;
        track.amplitudeAttackSeconds = value(p.attack);
        track.amplitudeDecaySeconds = value(p.decay);
        track.amplitudeSustain = value(p.sustain) * 0.01f;
        track.amplitudeReleaseSeconds = value(p.release);
    }
}

void OpenFruitAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;

    syncParametersToEngine();

    // 1. Query PlayHead
    double bpm = 120.0;
    double ppqPos = std::numeric_limits<double>::quiet_NaN();
    bool isPlaying = false;

    if (auto* playHead = getPlayHead()) {
        if (auto posOpt = playHead->getPosition()) {
            if (posOpt->getBpm().hasValue()) {
                bpm = *posOpt->getBpm();
            }
            if (posOpt->getPpqPosition().hasValue()) {
                ppqPos = *posOpt->getPpqPosition();
            }
            isPlaying = posOpt->getIsPlaying();
        }
    }

    // Clear output buffer
    buffer.clear();

    const int numSamples = buffer.getNumSamples();
    float* left = buffer.getWritePointer(0);
    float* right = (buffer.getNumChannels() > 1) ? buffer.getWritePointer(1) : left;

    // 3. Render audio alongside MIDI events at their sample offsets.
    openfruit::plugin::processMidiBlock(engine_, midiMessages, left, right, numSamples,
                                        bpm, ppqPos, isPlaying, getSampleRate(), this,
        [](void* context, int cc, int value) {
            auto& processor = *static_cast<OpenFruitAudioProcessor*>(context);
            if (processor.midiCc_.applyCc(cc, value))
                processor.syncParametersToEngine();
        });
}

juce::ValueTree OpenFruitAudioProcessor::makeStateTree() {
    auto state = apvts_.copyState();
    for (const char* childName : { "StepPatterns", "SampleFiles", "AbSlots", "LockedParams" }) {
        auto child = state.getChildWithName(childName);
        if (child.isValid())
            state.removeChild(child, nullptr);
    }
    state.setProperty("factoryKit", legacyKit_ ? 1 : 2, nullptr);
    state.setProperty("presetName", presetName_, nullptr);
    state.setProperty("presetEdited", presetEdited_, nullptr);
    state.addChild(openfruit::plugin::makeSampleFiles(engine_), -1, nullptr);
    state.addChild(openfruit::plugin::makePatternState(engine_), -1, nullptr);
    return state;
}

juce::MemoryBlock OpenFruitAudioProcessor::treeToBlock(const juce::ValueTree& tree) {
    juce::MemoryBlock block;
    if (auto xml = tree.createXml())
        copyXmlToBinary(*xml, block);
    return block;
}

juce::MemoryBlock OpenFruitAudioProcessor::captureInnerState() {
    return treeToBlock(makeStateTree());
}

void OpenFruitAudioProcessor::restoreBlock(const juce::MemoryBlock& block) {
    const juce::ScopedValueSetter<bool> loadingSlot(loadingSlot_, true);
    setStateInformation(block.getData(), static_cast<int>(block.getSize()));
}

void OpenFruitAudioProcessor::buildFactoryPresets() {
    const auto citrus = treeToBlock(makeStateTree());
    const auto patterns = openfruit::plugin::makePatternState(engine_);
    engine_.clearStepPatterns();
    const auto blank = treeToBlock(makeStateTree());
    openfruit::plugin::restorePatternState(patterns, engine_);

    auto withPage = [this](int page) {
        if (auto* parameter = apvts_.getParameter(openfruit::params::kPage))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(static_cast<float>(page)));
        auto block = treeToBlock(makeStateTree());
        if (auto* parameter = apvts_.getParameter(openfruit::params::kPage))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(0.0f));
        return block;
    };

    presets_.setFactory({
        { "Citrus", citrus },
        { "Blank", blank },
        { "Syncopated Hats", withPage(1) },
        { "Halftime", withPage(2) },
        { "Tom Fill", withPage(3) }
    });
}

void OpenFruitAudioProcessor::selectAbSlot(int index) {
    if (index == ab_.active())
        return;
    ab_.rememberActive(captureInnerState());
    getUndo().detach();
    ab_.setActive(index);
    restoreBlock(ab_.slot(index));
    getUndo().attach(*this);
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::copyAbSlot(int from, int to) {
    if (from == to)
        return;
    ab_.rememberActive(captureInnerState());
    ab_.copy(from, to);
    undo_[static_cast<size_t>(to)].clearUndoHistory();
    if (ab_.active() == to)
        restoreBlock(ab_.slot(to));
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::loadPresetBlock(const juce::MemoryBlock& block, const juce::String& name) {
    getUndo().beginNewTransaction();
    getUndo().perform(new PresetLoadAction(*this, captureInnerState(), block, name));
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::presetSaved(const juce::String& name) {
    presetName_ = openfruit::suite::PresetLibrary::sanitiseName(name);
    presetEdited_ = false;
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::performEdit(juce::UndoableAction* action) {
    getUndo().beginNewTransaction();
    getUndo().perform(action);
    markEdited();
}

bool OpenFruitAudioProcessor::isParamLocked(const juce::String& paramId) const {
    std::lock_guard<std::mutex> lock(lockMutex_);
    return lockedParams_.count(paramId) > 0;
}

void OpenFruitAudioProcessor::setParamLocked(const juce::String& paramId, bool locked) {
    {
        std::lock_guard<std::mutex> lock(lockMutex_);
        if (locked) {
            if (apvts_.getParameter(paramId) != nullptr)
                lockedParams_.insert(paramId);
        } else {
            lockedParams_.erase(paramId);
        }
    }
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::unlockAllParams() {
    {
        std::lock_guard<std::mutex> lock(lockMutex_);
        lockedParams_.clear();
    }
    lastSession_.markDirty();
}

bool OpenFruitAudioProcessor::hasAnyLockedParam() const {
    std::lock_guard<std::mutex> lock(lockMutex_);
    return !lockedParams_.empty();
}

juce::ValueTree OpenFruitAudioProcessor::makeLockedParamsTree() const {
    std::lock_guard<std::mutex> lock(lockMutex_);
    if (lockedParams_.empty())
        return {};
    juce::ValueTree tree("LockedParams");
    for (const auto& id : lockedParams_) {
        juce::ValueTree item("Param");
        item.setProperty("id", id, nullptr);
        tree.addChild(item, -1, nullptr);
    }
    return tree;
}

void OpenFruitAudioProcessor::restoreLockedParamsTree(const juce::ValueTree& tree) {
    std::lock_guard<std::mutex> lock(lockMutex_);
    lockedParams_.clear();
    if (!tree.isValid())
        return;
    for (int i = 0; i < tree.getNumChildren(); ++i) {
        const auto id = tree.getChild(i).getProperty("id").toString();
        if (id.isNotEmpty() && apvts_.getParameter(id) != nullptr)
            lockedParams_.insert(id);
    }
}

void OpenFruitAudioProcessor::getStateInformation(juce::MemoryBlock& destData) {
    auto tree = makeStateTree();
    if (stateRestoreDepth_ == 0)
        ab_.rememberActive(treeToBlock(tree));
    tree.addChild(ab_.toTree(), -1, nullptr);
    auto session = session_.createCopy();
    session.setProperty("hostSyncArmed", engine_.isHostSyncArmed(), nullptr);
    tree.addChild(session, -1, nullptr);
    if (auto locked = makeLockedParamsTree(); locked.isValid())
        tree.addChild(locked, -1, nullptr);
    midiCc_.writeState(tree);
    if (auto xml = tree.createXml())
        copyXmlToBinary(*xml, destData);
}

void OpenFruitAudioProcessor::setStateInformation(const void* data, int sizeInBytes) {
    if (!loadingSlot_ && lastSession_.shouldIgnoreIncomingState())
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName(apvts_.state.getType()))
        return;

    {
        std::optional<openfruit::suite::LastSessionState::ScopedSuppression> suppressDirty;
        if (!loadingSlot_)
            suppressDirty.emplace(lastSession_.suppressMarkingDirty());

        auto state = juce::ValueTree::fromXml(*xmlState);
        auto patterns = state.getChildWithName("StepPatterns");
        if (patterns.isValid())
            state.removeChild(patterns, nullptr);
        auto abTree = state.getChildWithName("AbSlots");
        if (abTree.isValid())
            state.removeChild(abTree, nullptr);
        const auto session = state.getChildWithName("Session");
        state.removeChild(session, nullptr);
        const auto lockedTree = state.getChildWithName("LockedParams");
        if (lockedTree.isValid())
            state.removeChild(lockedTree, nullptr);

        if (!loadingSlot_) {
            restoreLockedParamsTree(lockedTree);
            midiCc_.restoreState(state);
        }
        state.removeChild(state.getChildWithName("MidiCcMappings"), nullptr);

        loadFactoryKit(static_cast<int>(state.getProperty("factoryKit", 1)) < 2);
        auto files = state.getChildWithName("SampleFiles");
        if (files.isValid())
            state.removeChild(files, nullptr);

        std::vector<std::pair<juce::RangedAudioParameter*, float>> preserved;
        if (loadingSlot_) {
            for (auto* param : getParameters()) {
                if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param)) {
                    if (isParamLocked(ranged->getParameterID()))
                        preserved.emplace_back(ranged, ranged->getValue());
                }
            }
        }

        ++stateRestoreDepth_;
        getUndo().suspend(true);
        apvts_.replaceState(state);
        for (const auto& [ranged, value] : preserved)
            ranged->setValueNotifyingHost(value);
        syncParametersToEngine();
        if (files.isValid())
            openfruit::plugin::restoreSampleFiles(files, engine_);
        openfruit::plugin::restorePatternStateIfPresent(patterns, engine_);
        presetName_ = state.getProperty("presetName").toString();
        presetEdited_ = state.getProperty("presetEdited", false);
        getUndo().suspend(false);
        --stateRestoreDepth_;

        if (!loadingSlot_) {
            session_.copyPropertiesFrom(session, nullptr);
            engine_.setHostSyncArmed(session_.getProperty("hostSyncArmed", false));
            for (auto& history : undo_)
                history.clearUndoHistory();
            getUndo().detach();
            const auto current = treeToBlock(makeStateTree());
            if (abTree.isValid()) {
                juce::MemoryBlock other;
                const auto text = abTree.getProperty("other").toString();
                if (text.isNotEmpty()) {
                    juce::MemoryOutputStream stream(other, false);
                    juce::Base64::convertFromBase64(stream, text);
                }
                const int active = static_cast<int>(abTree.getProperty("active", 0)) == 1 ? 1 : 0;
                ab_.install(active, current, other);
            } else {
                ab_.seed(current);
            }
            getUndo().attach(*this);
        }
    }

    if (!loadingSlot_)
        lastSession_.onExternalStateRestored();
}

// Juce plugin entry point
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new OpenFruitAudioProcessor();
}
