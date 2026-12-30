#include "PluginProcessor.h"

#include "Engine/AudioDecoder.h"
#include "Engine/FactoryKits.h"
#include "FactoryPresets.h"
#include "MidiInput.h"
#include "PatternCodec.h"
#include "SampleCodec.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <ranges>

namespace {

class BatchParameterEditAction final : public juce::UndoableAction {
public:
    struct Change {
        juce::RangedAudioParameter* parameter = nullptr;
        float beforeNorm = 0.0f;
        float afterNorm = 0.0f;
    };

    explicit BatchParameterEditAction(std::vector<Change> changes)
        : changes_(std::move(changes)) {}

    bool perform() override {
        std::ranges::for_each(changes_, [](const Change& change) {
            if (change.parameter != nullptr)
                change.parameter->setValueNotifyingHost(change.afterNorm);
        });
        return true;
    }

    bool undo() override {
        std::ranges::for_each(changes_ | std::views::reverse, [](const Change& change) {
            if (change.parameter != nullptr)
                change.parameter->setValueNotifyingHost(change.beforeNorm);
        });
        return true;
    }

    int getSizeInUnits() override { return std::max(1, static_cast<int>(changes_.size())); }

private:
    std::vector<Change> changes_;
};

class PresetLoadAction final : public juce::UndoableAction {
public:
    PresetLoadAction(juce::MemoryBlock beforeState,
                     juce::MemoryBlock beforeLastLoaded,
                     juce::MemoryBlock afterState,
                     juce::String name,
                     std::function<void(const juce::MemoryBlock&, const juce::MemoryBlock&, const juce::String&, bool)> apply)
        : beforeState_(std::move(beforeState)),
          beforeLastLoaded_(std::move(beforeLastLoaded)),
          afterState_(std::move(afterState)),
          name_(std::move(name)),
          apply_(std::move(apply)) {}

    bool perform() override {
        apply_(afterState_, afterState_, name_, true);
        return true;
    }

    bool undo() override {
        apply_(beforeState_, beforeLastLoaded_, {}, false);
        return true;
    }

    // Kits can embed audio, so undo history budgets them in kilobytes.
    int getSizeInUnits() override {
        return static_cast<int>((beforeState_.getSize() + afterState_.getSize()) / 1024) + 1;
    }

private:
    juce::MemoryBlock beforeState_;
    juce::MemoryBlock beforeLastLoaded_;
    juce::MemoryBlock afterState_;
    juce::String name_;
    std::function<void(const juce::MemoryBlock&, const juce::MemoryBlock&, const juce::String&, bool)> apply_;
};

} // namespace

struct OpenFruitAudioProcessor::EncodeCacheHolder {
    openfruit::plugin::SampleEncodeCache cache;
};

OpenFruitAudioProcessor::OpenFruitAudioProcessor()
    : AudioProcessor([] {
          auto layout = BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true);
          for (int i = 0; i < openfruit::engine::kMaxTracks; ++i)
              layout = layout.withOutput("Track " + juce::String(i + 1), juce::AudioChannelSet::stereo(), false);
          return layout;
      }()),
      apvts_(*this, nullptr, "Parameters", openfruit::params::createParameterLayout()),
      encodeCache_(std::make_unique<EncodeCacheHolder>()) {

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
    midiRouting_ = raw(params::kMidiRouting);

    for (int s = 0; s < openfruit::engine::kNumSections; ++s) {
        sectionParameters_[static_cast<size_t>(s)] = {
            raw(params::sectionId(params::SectionParam::Page, s)),
            raw(params::sectionId(params::SectionParam::Bars, s)),
            raw(params::sectionId(params::SectionParam::Fill, s))
        };
    }

    for (int i = 0; i < openfruit::engine::kMaxTracks; ++i) {
        trackParameters_[static_cast<size_t>(i)] = {
            raw(params::trackId(params::TrackParam::MidiChannel, i)),
            raw(params::trackId(params::TrackParam::Volume, i)),
            raw(params::trackId(params::TrackParam::Pan, i)),
            raw(params::trackId(params::TrackParam::Tune, i)),
            raw(params::trackId(params::TrackParam::Timing, i)),
            raw(params::trackId(params::TrackParam::Nudge, i)),
            raw(params::trackId(params::TrackParam::Groove, i)),
            raw(params::trackId(params::TrackParam::Mute, i)),
            raw(params::trackId(params::TrackParam::Solo, i)),
            raw(params::trackId(params::TrackParam::LowPass, i)),
            raw(params::trackId(params::TrackParam::HighPass, i)),
            raw(params::trackId(params::TrackParam::Drive, i)),
            raw(params::trackId(params::TrackParam::Attack, i)),
            raw(params::trackId(params::TrackParam::Decay, i)),
            raw(params::trackId(params::TrackParam::Sustain, i)),
            raw(params::trackId(params::TrackParam::Release, i)),
            raw(params::trackId(params::TrackParam::TargetKey, i)),
            raw(params::trackId(params::TrackParam::RootNote, i)),
            raw(params::trackId(params::TrackParam::Mode, i)),
            raw(params::trackId(params::TrackParam::TempoMatch, i)),
            raw(params::trackId(params::TrackParam::TuneMode, i)),
            raw(params::trackId(params::TrackParam::Loop, i)),
            raw(params::trackId(params::TrackParam::TempoMult, i))
        };
    }

    analysisQueue_ = std::make_unique<openfruit::engine::AnalysisQueue>(toneCache_);
    if (wrapperType != wrapperType_Undefined) {
        toneCache_.load();
        lastObservedToneCacheSize_ = toneCache_.size();
        const auto settingsFile = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                      .getChildFile("openFruit")
                                      .getChildFile("openFruit.ui.settings");
        juce::PropertiesFile::Options options;
        options.applicationName = "openFruit";
        options.filenameSuffix = ".ui.settings";
        options.folderName = "openFruit";
        options.osxLibrarySubFolder = "Application Support";
        options.millisecondsBeforeSaving = -1;
        options.storageFormat = juce::PropertiesFile::storeAsXML;
        const juce::PropertiesFile props(settingsFile, options);
        const auto savedFolder = props.getValue("sampleFolder");
        if (savedFolder.isNotEmpty())
            sampleFolder_ = juce::File(savedFolder);
    }

    const auto& kit = openfruit::engine::citrusKit();
    for (int i = 0; i < openfruit::engine::kMaxTracks; ++i)
        engine_.setSample(i, kit[static_cast<size_t>(i)]);
    // In a plugin host the pattern runs only with the host transport. The standalone app has no host
    // transport, so its Play button runs the internal clock.
    engine_.setFollowHostTransport(wrapperType != wrapperType_Standalone && wrapperType != wrapperType_Undefined);

    (void)suite::StandaloneAudioBridge::instance();
    midiCc_.setLockCallbacks(
        [this](const juce::String& id) { return isParamLocked(id); },
        [this](const juce::String& id, bool locked) { setParamLocked(id, locked); });

    if (wrapperType != wrapperType_Undefined) {
        extSettings_.loadDefaults("openFruit");
        patchManager_.loadDatabase();
    }
    rtSettings_.publish(extSettings_.rt);

    syncParametersToEngine();
    presets_.setFactory(openfruit::plugin::buildFactoryPresets(
        engine_, apvts_, [this](const juce::String& presetName) {
            auto tree = makeStateTree();
            tree.setProperty("presetName", presetName, nullptr);
            tree.setProperty("presetEdited", false, nullptr);
            juce::MemoryBlock block;
            if (auto xml = tree.createXml())
                copyXmlToBinary(*xml, block);
            return block;
        }));
    rebuildPatchManagerBanks();

    lastLoadedBlock_ = captureInnerState();
    ab_.seed(lastLoadedBlock_);
    for (auto& history : undo_)
        history.onEdit = [this] { markEdited(); };
    undo().attach(*this);
    lastSession_.initialize();

    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
        startTimerHz(30);
}

OpenFruitAudioProcessor::~OpenFruitAudioProcessor() {
    stopTimer();
    lastSession_.shutdown();
    if (analysisQueue_ != nullptr)
        analysisQueue_->stop();
    if (wrapperType != wrapperType_Undefined)
        toneCache_.save();
}

void OpenFruitAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    monoScratchR_.assign(static_cast<size_t>(std::max(samplesPerBlock, 4096)), 0.0f);
    engine_.prepare(sampleRate, samplesPerBlock);
}

void OpenFruitAudioProcessor::releaseResources() {
    engine_.reset();
}

bool OpenFruitAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    if (layouts.getMainInputChannelSet() != juce::AudioChannelSet::disabled())
        return false;
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) {
        return false;
    }
    for (int bus = 1; bus < layouts.outputBuses.size(); ++bus) {
        const auto ch = layouts.getChannelSet(false, bus);
        if (ch != juce::AudioChannelSet::disabled() && ch != juce::AudioChannelSet::stereo())
            return false;
    }
    return true;
}

void OpenFruitAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;

    if (panicPending_.exchange(false, std::memory_order_acq_rel)) {
        engine_.panic();
        midiCc_.clearPerformance();
    }

    const auto rt = rtSettings_.read();
    const double tuningRatio = (rt.masterTuneA4Hz / 440.0) * std::pow(2.0, rt.masterTuneCents / 1200.0);
    engine_.setMasterTuningRatio(tuningRatio);
    syncParametersToEngine();

    double bpm = 120.0;
    double ppqPos = std::numeric_limits<double>::quiet_NaN();
    bool isPlaying = false;
    if (auto* playHead = getPlayHead()) {
        if (auto posOpt = playHead->getPosition()) {
            if (posOpt->getBpm().hasValue())
                bpm = *posOpt->getBpm();
            if (posOpt->getPpqPosition().hasValue())
                ppqPos = *posOpt->getPpqPosition();
            isPlaying = posOpt->getIsPlaying();
        }
    }

    buffer.clear();
    const int numSamples = buffer.getNumSamples();
    const int totalBufCh = buffer.getNumChannels();
    if (totalBufCh <= 0 || numSamples <= 0)
        return;

    const int bus0Ch = getChannelCountOfBus(false, 0);
    const int mainCh = std::min(totalBufCh, std::max(1, bus0Ch));
    const bool isMonoMain = mainCh < 2;
    float* left = buffer.getWritePointer(0);
    float* right = left;
    if (!isMonoMain)
        right = buffer.getWritePointer(1);

    openfruit::plugin::MidiBlockOptions options;
    options.midiChannelFilter = rt.midiChannelFilter;
    options.velocityCurve = rt.velocityCurve;
    options.pitchBendRangeSemitones = rt.pitchBendRangeOverride > 0
        ? static_cast<float>(rt.pitchBendRangeOverride)
        : 2.0f;
    options.sustainInverted = rt.sustainInverted;
    options.ignoreProgramChange = rt.ignoreProgramChange;
    options.scaleLockRoot = rt.scaleLockRoot;
    options.scaleLockType = rt.scaleLockType;
    if (isMonoMain && !monoScratchR_.empty()) {
        options.monoScratchRight = monoScratchR_.data();
        options.monoScratchCapacity = static_cast<int>(monoScratchR_.size());
    }

    const int numOutBuses = getBusCount(false);
    int chOff = bus0Ch;
    for (int bus = 1; bus < numOutBuses && (bus - 1) < openfruit::engine::kMaxTracks; ++bus) {
        const int busCh = getChannelCountOfBus(false, bus);
        const auto* auxBus = getBus(false, bus);
        if (auxBus != nullptr && auxBus->isEnabled() && busCh >= 2 && chOff >= 0 && chOff + 2 <= totalBufCh) {
            options.trackOutputs.left[static_cast<size_t>(bus - 1)] = buffer.getWritePointer(chOff);
            options.trackOutputs.right[static_cast<size_t>(bus - 1)] = buffer.getWritePointer(chOff + 1);
        }
        chOff += busCh;
    }

    options.context = this;
    options.isCcMapped = [](void* ctx, int cc) -> bool {
        auto& midiCc = static_cast<OpenFruitAudioProcessor*>(ctx)->midiCc_;
        return midiCc.hasMapping(cc) || (cc < 120 && midiCc.isLearning());
    };
    options.onCc = [](void* ctx, int cc, int val) {
        auto& processor = *static_cast<OpenFruitAudioProcessor*>(ctx);
        if (processor.midiCc_.applyCc(cc, val))
            processor.syncParametersToEngine();
    };
    options.onResetAllControllers = [](void* ctx) {
        auto& processor = *static_cast<OpenFruitAudioProcessor*>(ctx);
        processor.midiCc_.clearPerformance();
        processor.syncParametersToEngine();
    };
    options.onProgramChange = [](void* ctx, int program) {
        auto& processor = *static_cast<OpenFruitAudioProcessor*>(ctx);
        processor.pendingMidiProgram_.store(program, std::memory_order_release);
        processor.midiCc_.clearPerformance();
        processor.syncParametersToEngine();
    };

    openfruit::plugin::processMidiBlock(engine_, midiMessages, left, right, numSamples,
                                        bpm, ppqPos, isPlaying, getSampleRate(), options);

    auto& bridge = suite::StandaloneAudioBridge::instance();
    bridge.mixMetronomeIfEnabled(left, isMonoMain ? nullptr : right, numSamples, getSampleRate());
    const float* tapPtrs[2] = { left, right };
    bridge.tapAudioBlock(tapPtrs, isMonoMain ? 1 : 2, numSamples);
}

void OpenFruitAudioProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    // Run the engine so that a note-off during bypass still releases its voice.
    processBlock(buffer, midiMessages);
    buffer.clear();
}

int OpenFruitAudioProcessor::getNumPrograms() {
    ensureProgramCacheFresh();
    return std::max(1, static_cast<int>(cachedPrograms_.size()));
}

int OpenFruitAudioProcessor::getCurrentProgram() {
    return currentProgram_.load(std::memory_order_relaxed);
}

void OpenFruitAudioProcessor::setCurrentProgram(int index) {
    ensureProgramCacheFresh();
    if (index < 0 || index >= static_cast<int>(cachedPrograms_.size()))
        return;

    const auto& entry = cachedPrograms_[static_cast<size_t>(index)];
    juce::MemoryBlock state;
    juce::String error;
    if (!presets_.load(entry, state, error))
        return;

    restoreBlock(state);
    presetName_ = entry.name;
    presetEdited_ = false;
    currentProgram_.store(index, std::memory_order_relaxed);

    auto normalized = state;
    if (auto xml = getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()))) {
        if (xml->hasTagName(apvts_.state.getType())) {
            xml->setAttribute("presetName", entry.name);
            xml->setAttribute("presetEdited", 0);
            normalized.reset();
            copyXmlToBinary(*xml, normalized);
        }
    }
    lastLoadedBlock_ = std::move(normalized);

    updateHostDisplay(ChangeDetails().withProgramChanged(true).withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

const juce::String OpenFruitAudioProcessor::getProgramName(int index) {
    ensureProgramCacheFresh();
    if (index >= 0 && index < static_cast<int>(cachedPrograms_.size()))
        return cachedPrograms_[static_cast<size_t>(index)].name;
    return {};
}

void OpenFruitAudioProcessor::getStateInformation(juce::MemoryBlock& destData) {
    auto tree = makeStateTree();
    if (stateRestoreDepth_ == 0) {
        juce::MemoryBlock activeBlock;
        if (auto innerXml = tree.createXml())
            copyXmlToBinary(*innerXml, activeBlock);
        ab_.rememberActive(activeBlock);
    }

    tree.addChild(ab_.toTree(), -1, nullptr);

    auto session = session_.createCopy();
    session.removeProperty("sampleFolder", nullptr);
    session.removeProperty("mixView", nullptr);
    session.setProperty(openfruit::session::kHostSyncArmed, engine_.isHostSyncArmed(), nullptr);
    tree.addChild(session, -1, nullptr);

    {
        std::lock_guard<std::mutex> lock(lockMutex_);
        if (!lockedParams_.empty()) {
            juce::ValueTree lockedTree("LockedParams");
            for (const auto& id : lockedParams_) {
                juce::ValueTree item("Param");
                item.setProperty("id", id, nullptr);
                lockedTree.addChild(item, -1, nullptr);
            }
            tree.addChild(lockedTree, -1, nullptr);
        }
    }

    midiCc_.writeState(tree);
    if (auto extXml = extSettings_.toXml()) {
        if (auto prev = tree.getChildWithName("OpenAMExtendedSettings"); prev.isValid())
            tree.removeChild(prev, nullptr);
        tree.addChild(juce::ValueTree::fromXml(*extXml), -1, nullptr);
    }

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
        auto session = state.getChildWithName("Session");
        if (session.isValid())
            state.removeChild(session, nullptr);
        const auto lockedTree = state.getChildWithName("LockedParams");
        if (lockedTree.isValid())
            state.removeChild(lockedTree, nullptr);

        const bool prevLock = extSettings_.rt.lockMasterSection;
        const float prevDb = extSettings_.rt.masterVolumeDb;
        const int prevLimMode = extSettings_.rt.limiterMode;
        const float prevLimCeil = extSettings_.rt.limiterCeilingDb;

        if (!loadingSlot_) {
            pendingMidiProgram_.store(-1, std::memory_order_release);
            {
                std::lock_guard<std::mutex> lock(lockMutex_);
                lockedParams_.clear();
                if (lockedTree.isValid()) {
                    for (int i = 0; i < lockedTree.getNumChildren(); ++i) {
                        const auto id = lockedTree.getChild(i).getProperty("id").toString();
                        if (id.isNotEmpty() && apvts_.getParameter(id) != nullptr)
                            lockedParams_.insert(id);
                    }
                }
            }

            midiCc_.restoreState(state);
            if (auto extTree = state.getChildWithName("OpenAMExtendedSettings"); extTree.isValid()) {
                if (auto extXml = extTree.createXml()) {
                    suite::ExtendedSettings restored;
                    restored.fromXml(extXml.get());
                    if (prevLock) {
                        restored.rt.lockMasterSection = true;
                        restored.rt.masterVolumeDb = prevDb;
                        restored.rt.limiterMode = prevLimMode;
                        restored.rt.limiterCeilingDb = prevLimCeil;
                    }
                    extSettings_ = restored;
                    rtSettings_.publish(extSettings_.rt);
                }
            }
        }
        state.removeChild(state.getChildWithName("OpenAMExtendedSettings"), nullptr);
        state.removeChild(state.getChildWithName("MidiCcMappings"), nullptr);

        const bool useLegacyKit = static_cast<int>(state.getProperty("factoryKit", 1)) < 2;
        const auto* kit = &openfruit::engine::citrusKit();
        if (useLegacyKit)
            kit = &openfruit::engine::legacyKit();
        for (int i = 0; i < openfruit::engine::kMaxTracks; ++i)
            engine_.setSample(i, (*kit)[static_cast<size_t>(i)]);
        legacyKit_ = useLegacyKit;

        auto files = state.getChildWithName("SampleFiles");
        if (files.isValid())
            state.removeChild(files, nullptr);

        // Patch preserved values into the incoming tree before replaceState so locked values never glitch.
        if (loadingSlot_ || prevLock) {
            std::map<juce::String, float> preserved;
            for (auto* param : getParameters()) {
                auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param);
                if (ranged == nullptr)
                    continue;
                const auto id = ranged->getParameterID();
                const bool keepForLock = loadingSlot_ && isParamLocked(id);
                const bool keepForMaster = prevLock
                    && (id == openfruit::params::kMasterVol || id == openfruit::params::kOutputDb);
                if (keepForLock || keepForMaster)
                    preserved.emplace(id, apvts_.getRawParameterValue(id)->load());
            }

            for (int i = 0; i < state.getNumChildren() && !preserved.empty(); ++i) {
                auto child = state.getChild(i);
                if (!child.hasType("PARAM"))
                    continue;
                const auto id = child.getProperty("id").toString();
                if (const auto found = preserved.find(id); found != preserved.end()) {
                    child.setProperty("value", found->second, nullptr);
                    preserved.erase(found);
                }
            }

            for (const auto& [id, plainValue] : preserved) {
                juce::ValueTree paramTree { "PARAM" };
                paramTree.setProperty("id", id, nullptr);
                paramTree.setProperty("value", plainValue, nullptr);
                state.addChild(paramTree, -1, nullptr);
            }
        }

        ++stateRestoreDepth_;
        undo().suspend(true);
        apvts_.replaceState(state);
        // replaceState skips a bool whose raw value rounds to the restored value.
        std::ranges::for_each(getParameters(), [](juce::AudioProcessorParameter* parameter) {
            if (auto* toggle = dynamic_cast<juce::AudioParameterBool*>(parameter)) parameter->setValue(toggle->get() ? 1.0f : 0.0f);
        });
        syncParametersToEngine();
        if (files.isValid())
            openfruit::plugin::restoreSampleFiles(files, engine_, encodeCache_->cache);
        if (patterns.isValid())
            openfruit::plugin::restorePatternState(patterns, engine_);
        if (!patterns.isValid())
            engine_.clearPattern();
        presetName_ = state.getProperty("presetName").toString();
        presetEdited_ = static_cast<bool>(state.getProperty("presetEdited", false));
        syncCurrentProgramIndex();
        undo().suspend(false);
        --stateRestoreDepth_;

        if (!loadingSlot_) {
            if (session.isValid()) {
                session.removeProperty("sampleFolder", nullptr);
                session.removeProperty("mixView", nullptr);
                session_.copyPropertiesFrom(session, nullptr);
            }
            engine_.setHostSyncArmed(static_cast<bool>(session_.getProperty(openfruit::session::kHostSyncArmed, false)));

            for (auto& history : undo_)
                history.clearUndoHistory();
            undo().detach();

            const auto current = captureInnerState();
            lastLoadedBlock_ = current;
            if (abTree.isValid()) {
                juce::MemoryBlock other;
                const auto text = abTree.getProperty("other").toString();
                if (text.isNotEmpty()) {
                    juce::MemoryOutputStream stream(other, false);
                    juce::Base64::convertFromBase64(stream, text);
                }
                const int activeRaw = abTree.getProperty("active", 0);
                const int active = activeRaw == 1 ? 1 : 0;
                ab_.install(active, current, other);
            }
            if (!abTree.isValid())
                ab_.seed(current);

            undo().attach(*this);
        }
    }

    if (!loadingSlot_)
        lastSession_.onExternalStateRestored();
}

openfruit::engine::Engine& OpenFruitAudioProcessor::engine() noexcept { return engine_; }
openfruit::engine::ToneCache& OpenFruitAudioProcessor::toneCache() noexcept { return toneCache_; }
openfruit::engine::AnalysisQueue& OpenFruitAudioProcessor::analysisQueue() noexcept { return *analysisQueue_; }
juce::AudioProcessorValueTreeState& OpenFruitAudioProcessor::apvts() noexcept { return apvts_; }
MidiCcMapping& OpenFruitAudioProcessor::midiCc() noexcept { return midiCc_; }

void OpenFruitAudioProcessor::loadSample(int track, openfruit::engine::SamplePtr sample) {
    if (track < 0 || track >= openfruit::engine::kMaxTracks || sample == nullptr)
        return;
    engine_.clearAuditionSample(track);
    engine_.setSample(track, std::move(sample));
    markEdited();
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}

bool OpenFruitAudioProcessor::loadSampleFile(int track, const juce::File& file) {
    if (track < 0 || track >= openfruit::engine::kMaxTracks || !file.existsAsFile())
        return false;

    const auto path = file.getFullPathName().toStdString();
    if (!openfruit::engine::isSupportedAudioFile(path))
        return false;

    const auto stamp = openfruit::engine::fileStamp(path);
    std::optional<openfruit::engine::ToneAnalysis> cachedTone;
    if (stamp.has_value())
        cachedTone = toneCache_.get(path, *stamp);

    const openfruit::engine::ToneAnalysis* knownTone = nullptr;
    if (cachedTone.has_value())
        knownTone = &*cachedTone;
    const double peakCeiling = browserMemory_.levelMatch() ? openfruit::engine::kBrowsedPeakCeiling : 0.0;
    auto sample = openfruit::engine::loadSampleFile(path, knownTone, peakCeiling);
    if (sample == nullptr)
        return false;

    if (stamp.has_value() && !cachedTone.has_value())
        toneCache_.put(path, *stamp, sample->tone);

    loadSample(track, std::move(sample));
    return true;
}

bool OpenFruitAudioProcessor::stepSlotSample(int track, int delta) {
    if (track < 0 || track >= openfruit::engine::kMaxTracks || delta == 0)
        return false;
    const auto current = engine_.sample(track);
    const std::string currentPath = current != nullptr ? current->sourceLabel : std::string();
    const auto remembered = browserMemory_.lastExistingFolder();
    const auto fallback = sampleFolder_.isDirectory() ? sampleFolder_ : remembered;
    const auto next = slotBrowser_.neighbour(track, currentPath, delta, browserMemory_.sortMode(), fallback);
    if (next.existsAsFile())
        return loadSampleFile(track, next);

    const auto currentText = juce::String::fromUTF8(currentPath.c_str());
    const bool currentHasFolder = !currentPath.empty() && juce::File::isAbsolutePath(currentText)
        && juce::File(currentText).getParentDirectory().isDirectory();
    if (slotBrowser_.state(track).folder.isDirectory() || fallback.isDirectory() || currentHasFolder)
        return false;

    const auto& citrus = openfruit::engine::citrusKit();
    const auto& legacy = openfruit::engine::legacyKit();
    const auto& kit = legacyKit_ ? legacy : citrus;
    const auto found = std::ranges::find_if(kit, [&currentPath](const openfruit::engine::SamplePtr& candidate) {
        return candidate != nullptr && candidate->sourceLabel == currentPath;
    });
    const int base = found != kit.end() ? static_cast<int>(found - kit.begin()) : track;
    const int count = static_cast<int>(kit.size());
    const int nextIndex = (((base + delta) % count) + count) % count;
    loadSample(track, kit[static_cast<size_t>(nextIndex)]);
    return true;
}

juce::File OpenFruitAudioProcessor::sampleFolder() const {
    return sampleFolder_;
}

void OpenFruitAudioProcessor::setSampleFolder(const juce::File& folder) {
    sampleFolder_ = folder;
    if (wrapperType == wrapperType_Undefined)
        return;
    const auto settingsFile = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                  .getChildFile("openFruit")
                                  .getChildFile("openFruit.ui.settings");
    juce::PropertiesFile::Options options;
    options.applicationName = "openFruit";
    options.filenameSuffix = ".ui.settings";
    options.folderName = "openFruit";
    options.osxLibrarySubFolder = "Application Support";
    options.millisecondsBeforeSaving = -1;
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    juce::PropertiesFile props(settingsFile, options);
    props.setValue("sampleFolder", folder.getFullPathName());
    props.saveIfNeeded();
}

juce::ValueTree OpenFruitAudioProcessor::sessionState() noexcept {
    return session_;
}

openfruit::suite::UndoHistory& OpenFruitAudioProcessor::undo() noexcept {
    return undo_[static_cast<size_t>(ab_.active())];
}

std::array<openfruit::suite::UndoHistory, 2>& OpenFruitAudioProcessor::undoHistories() noexcept {
    return undo_;
}

openfruit::suite::AbCompare& OpenFruitAudioProcessor::ab() noexcept { return ab_; }
openfruit::suite::PresetLibrary& OpenFruitAudioProcessor::presets() noexcept { return presets_; }

void OpenFruitAudioProcessor::selectAbSlot(int index) {
    const int target = index == 1 ? 1 : 0;
    if (target == ab_.active())
        return;
    ab_.rememberActive(captureInnerState());
    undo().detach();
    ab_.setActive(target);
    restoreBlock(ab_.slot(target));
    undo().attach(*this);
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::copyAbSlot(int from, int to) {
    if (from < 0 || from > 1 || to < 0 || to > 1 || from == to)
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
    auto normalized = block;
    if (name.isNotEmpty()) {
        if (auto xml = getXmlFromBinary(block.getData(), static_cast<int>(block.getSize()))) {
            if (xml->hasTagName(apvts_.state.getType())) {
                xml->setAttribute("presetName", name);
                xml->setAttribute("presetEdited", 0);
                normalized.reset();
                copyXmlToBinary(*xml, normalized);
            }
        }
    }

    undo().beginNewTransaction();
    undo().perform(new PresetLoadAction(
        captureInnerState(),
        lastLoadedBlock_,
        normalized,
        name,
        [this](const juce::MemoryBlock& targetState, const juce::MemoryBlock& targetLoaded,
               const juce::String& loadedName, bool isPerform) {
            restoreBlock(targetState);
            lastLoadedBlock_ = targetLoaded;
            if (isPerform) {
                presetName_ = loadedName;
                presetEdited_ = false;
            }
            syncCurrentProgramIndex();
            updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
        }));
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::presetSaved(const juce::String& name) {
    presetName_ = openfruit::suite::PresetLibrary::sanitiseName(name);
    presetEdited_ = false;
    lastLoadedBlock_ = captureInnerState();
    ensureProgramCacheFresh(true);
    syncCurrentProgramIndex();
    rebuildPatchManagerBanks();
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::performEdit(juce::UndoableAction* action) {
    undo().beginNewTransaction();
    undo().perform(action);
    markEdited();
}

void OpenFruitAudioProcessor::markEdited() noexcept {
    presetEdited_ = true;
    lastSession_.markDirty();
}

const juce::String& OpenFruitAudioProcessor::presetName() const noexcept { return presetName_; }
bool OpenFruitAudioProcessor::isPresetEdited() const noexcept { return presetEdited_; }

juce::MemoryBlock OpenFruitAudioProcessor::captureInnerState() {
    juce::MemoryBlock block;
    const auto tree = makeStateTree();
    if (auto xml = tree.createXml())
        copyXmlToBinary(*xml, block);
    return block;
}

bool OpenFruitAudioProcessor::isParamLocked(const juce::String& paramId) const {
    std::lock_guard<std::mutex> lock(lockMutex_);
    return lockedParams_.count(paramId) > 0;
}

void OpenFruitAudioProcessor::setParamLocked(const juce::String& paramId, bool locked) {
    {
        std::lock_guard<std::mutex> lock(lockMutex_);
        if (locked && apvts_.getParameter(paramId) != nullptr)
            lockedParams_.insert(paramId);
        if (!locked)
            lockedParams_.erase(paramId);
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

void OpenFruitAudioProcessor::triggerPanic() noexcept {
    panicPending_.store(true, std::memory_order_release);
}

void OpenFruitAudioProcessor::servicePendingMidiProgram() {
    const int prog = pendingMidiProgram_.exchange(-1, std::memory_order_acq_rel);
    if (prog >= 0 && prog < getNumPrograms())
        setCurrentProgram(prog);
}

const suite::ExtendedSettings& OpenFruitAudioProcessor::extendedSettings() const noexcept { return extSettings_; }

void OpenFruitAudioProcessor::applyExtendedSettings(const suite::ExtendedSettings& next) {
    extSettings_ = next;
    rtSettings_.publish(extSettings_.rt);
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

suite::MtsEspClient& OpenFruitAudioProcessor::mtsClient() noexcept { return mtsEsp_; }
openfruit::suite::LastSessionState& OpenFruitAudioProcessor::lastSession() noexcept { return lastSession_; }
suite::PatchBankManager& OpenFruitAudioProcessor::patchManager() noexcept { return patchManager_; }

void OpenFruitAudioProcessor::rebuildPatchManagerBanks() {
    ensureProgramCacheFresh(true);

    std::vector<suite::BankRecord> banks;
    suite::BankRecord factory;
    factory.id = "factory";
    factory.name = "Factory";
    factory.kind = suite::BankKind::Factory;
    factory.readOnly = true;
    factory.originalIndex = 0;

    int factorySlot = 0;
    for (const auto& entry : cachedPrograms_) {
        if (!entry.factory)
            continue;
        suite::PatchRecord rec;
        rec.uri = "factory::" + entry.name;
        rec.bankId = factory.id;
        rec.bankIndex = 0;
        rec.slotIndex = factorySlot++;
        rec.name = entry.name;
        rec.nativeCategory = "Factory Kit";
        rec.stdCategory = "Kit";
        rec.readOnly = true;
        rec.contentHash = suite::fnv1a64(entry.name.toRawUTF8(), static_cast<size_t>(entry.name.getNumBytesAsUTF8()));
        factory.patches.push_back(std::move(rec));
    }
    banks.push_back(std::move(factory));

    auto scanUserBank = [&](const juce::String& bankId, const juce::String& bankName, const juce::File& folder, int idx) {
        suite::BankRecord bank;
        bank.id = bankId;
        bank.name = bankName;
        bank.kind = suite::BankKind::User;
        bank.readOnly = false;
        bank.originalIndex = idx;
        bank.folderPath = folder;
        if (folder.isDirectory()) {
            auto files = folder.findChildFiles(juce::File::findFiles, false, "*.preset;*.xml;*.fxp");
            files.sort();
            int slot = 0;
            for (const auto& f : files) {
                suite::PatchRecord rec;
                rec.uri = bankId + "::" + f.getFileNameWithoutExtension();
                rec.bankId = bankId;
                rec.bankIndex = idx;
                rec.slotIndex = slot++;
                rec.name = f.getFileNameWithoutExtension();
                rec.nativeCategory = bankName;
                rec.stdCategory = "Kit";
                rec.readOnly = false;
                rec.sourceFile = f;
                juce::MemoryBlock bytes;
                if (f.loadFileAsData(bytes) && bytes.getSize() > 0)
                    rec.contentHash = suite::fnv1a64(bytes.getData(), bytes.getSize());
                bank.patches.push_back(std::move(rec));
            }
        }
        banks.push_back(std::move(bank));
    };

    scanUserBank("user_default", "Saved Kits", presets_.directory(), 1);
    const auto userBanksRoot = presets_.directory().getSiblingFile("UserBanks");
    if (userBanksRoot.isDirectory()) {
        int idx = 2;
        for (const auto& sub : userBanksRoot.findChildFiles(juce::File::findDirectories, false))
            scanUserBank("user_" + sub.getFileName(), sub.getFileName(), sub, idx++);
    }
    patchManager_.setBanks(std::move(banks));
}

bool OpenFruitAudioProcessor::loadPatchRecord(const suite::PatchRecord& record) {
    if (record.bankId == "factory") {
        ensureProgramCacheFresh();
        const auto found = std::ranges::find_if(cachedPrograms_, [&record](const openfruit::suite::PresetEntry& entry) {
            return entry.factory && entry.name == record.name;
        });
        if (found == cachedPrograms_.end())
            return false;
        juce::MemoryBlock block;
        juce::String error;
        if (!presets_.load(*found, block, error))
            return false;
        loadPresetBlock(block, found->name);
        patchManager_.recordRecent(record.uri);
        return true;
    }

    if (!record.sourceFile.existsAsFile())
        return false;
    const bool ok = importPatchFile(record.sourceFile);
    if (ok)
        patchManager_.recordRecent(record.uri);
    return ok;
}

bool OpenFruitAudioProcessor::saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId) {
    const auto clean = openfruit::suite::PresetLibrary::sanitiseName(name);
    if (clean.isEmpty() || openfruit::plugin::isFactoryPresetName(clean))
        return false;

    auto tree = makeStateTree();
    tree.setProperty("presetName", clean, nullptr);
    tree.setProperty("presetEdited", false, nullptr);
    juce::MemoryBlock block;
    if (auto xml = tree.createXml())
        copyXmlToBinary(*xml, block);

    const auto& banks = patchManager_.banks();
    const auto bankIt = std::ranges::find_if(banks, [&bankId](const suite::BankRecord& bank) {
        return !bank.readOnly && bank.id == bankId && bank.folderPath != juce::File();
    });

    if (bankId.isEmpty() || bankId == "user_default" || bankIt == banks.end()) {
        juce::String error;
        if (!presets_.save(clean, block, error))
            return false;
        presetSaved(clean);
        return true;
    }

    if (!bankIt->folderPath.createDirectory())
        return false;
    if (!bankIt->folderPath.getChildFile(clean + ".preset").replaceWithData(block.getData(), block.getSize()))
        return false;
    presetSaved(clean);
    return true;
}

void OpenFruitAudioProcessor::revertToSavedPatch() {
    if (lastLoadedBlock_.getSize() > 0) {
        restoreBlock(lastLoadedBlock_);
        presetEdited_ = false;
        updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
        lastSession_.markDirty();
        return;
    }
    setCurrentProgram(currentProgram_.load(std::memory_order_relaxed));
}

void OpenFruitAudioProcessor::initPatch() {
    ensureProgramCacheFresh();
    if (cachedPrograms_.empty() || !cachedPrograms_.front().factory)
        return;
    juce::MemoryBlock block;
    juce::String error;
    if (!presets_.load(cachedPrograms_.front(), block, error))
        return;
    loadPresetBlock(block, cachedPrograms_.front().name);
}

void OpenFruitAudioProcessor::mutateCurrentPatch(float amount) {
    const auto shouldSkip = [](const juce::String& id) {
        namespace params = openfruit::params;
        return id == params::kPage
            || id == params::kTheme
            || id == params::kTrackCount
            || id == params::kMidiRouting
            || id == params::kSongMode
            || id == params::kMasterVol
            || id == params::kOutputDb
            || id.startsWith("track_mute_")
            || id.startsWith("track_solo_")
            || id.startsWith("track_midi_ch_")
            || id.startsWith("track_timing_")
            || id.startsWith("track_key_")
            || id.startsWith("track_root_")
            || id.startsWith("track_mode_")
            || id.startsWith("track_tempo_match_")
            || id.startsWith("track_tune_mode_")
            || id.startsWith("track_loop_")
            || id.startsWith("track_tempo_mult_");
    };

    std::vector<std::pair<juce::RangedAudioParameter*, float>> beforeValues;
    for (auto* param : getParameters()) {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param);
        if (ranged == nullptr)
            continue;
        const auto id = ranged->getParameterID();
        if (!isParamLocked(id) && !shouldSkip(id))
            beforeValues.emplace_back(ranged, ranged->getValue());
    }

    static std::atomic<uint32_t> mutateCounter { 0 };
    const uint32_t nonce = mutateCounter.fetch_add(1, std::memory_order_relaxed) + 1u;
    const uint32_t rawSeed = static_cast<uint32_t>(juce::Time::getHighResolutionTicks()) ^ (nonce * 0x9e3779b9u);
    const uint32_t seed = rawSeed != 0u ? rawSeed : 1u;

    undo().suspend(true);
    suite::PatchBankManager::mutateApvtsParameters(
        apvts_,
        amount,
        [this](const juce::String& id) { return isParamLocked(id); },
        shouldSkip,
        seed);
    undo().suspend(false);

    std::vector<BatchParameterEditAction::Change> changes;
    for (const auto& [ranged, before] : beforeValues) {
        const float after = ranged->getValue();
        if (std::abs(after - before) >= 1.0e-6f)
            changes.push_back({ ranged, before, after });
    }

    if (!changes.empty())
        performEdit(new BatchParameterEditAction(std::move(changes)));
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}

void OpenFruitAudioProcessor::copyPatchToClipboard() {
    clipboardBlock_ = captureInnerState();
}

bool OpenFruitAudioProcessor::pastePatchFromClipboard() {
    if (clipboardBlock_.getSize() == 0)
        return false;
    auto targetName = presetName_;
    if (targetName.isEmpty())
        targetName = "Pasted Kit";
    loadPresetBlock(clipboardBlock_, targetName);
    return true;
}

bool OpenFruitAudioProcessor::importPatchFile(const juce::File& file) {
    if (!file.existsAsFile())
        return false;
    const auto ext = file.getFileExtension().toLowerCase();
    if (ext == ".zip") {
        const auto dest = presets_.directory().getSiblingFile("UserBanks").getChildFile(file.getFileNameWithoutExtension());
        std::vector<juce::File> extracted;
        if (!suite::PatchBankManager::extractZipToFolder(file, dest, extracted))
            return false;
        rebuildPatchManagerBanks();
        return true;
    }
    if (ext == ".fxp") {
        juce::MemoryBlock chunk;
        juce::String patchName;
        if (!suite::PatchBankManager::readFxpChunk(file, patchName, chunk) || chunk.getSize() == 0)
            return false;
        auto loadedName = file.getFileNameWithoutExtension();
        if (patchName.isNotEmpty())
            loadedName = patchName;
        loadPresetBlock(chunk, loadedName);
        return true;
    }

    juce::MemoryBlock bytes;
    if (!file.loadFileAsData(bytes) || bytes.getSize() == 0)
        return false;
    if (const auto xml = getXmlFromBinary(bytes.getData(), static_cast<int>(bytes.getSize()))) {
        if (xml->hasTagName(apvts_.state.getType())) {
            loadPresetBlock(bytes, file.getFileNameWithoutExtension());
            return true;
        }
    }
    if (auto xml = juce::XmlDocument::parse(file)) {
        if (xml->hasTagName(apvts_.state.getType())) {
            juce::MemoryBlock bin;
            copyXmlToBinary(*xml, bin);
            loadPresetBlock(bin, file.getFileNameWithoutExtension());
            return true;
        }
    }
    return false;
}

bool OpenFruitAudioProcessor::exportPatchPackZip(const juce::File& destZip) {
    std::vector<juce::File> files;
    for (const auto& bank : patchManager_.banks()) {
        if (bank.readOnly)
            continue;
        for (const auto& patch : bank.patches) {
            if (patch.sourceFile.existsAsFile())
                files.push_back(patch.sourceFile);
        }
    }
    if (patchManager_.databaseFile().existsAsFile())
        files.push_back(patchManager_.databaseFile());
    if (files.empty()) {
        const auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("openFruit-export-" + juce::String(juce::Time::currentTimeMillis()) + ".fxp");
        suite::PatchBankManager::writeFxpChunk(tmp, 0x4F667274u, presetName_, captureInnerState());
        files.push_back(tmp);
        const bool ok = suite::PatchBankManager::exportFilesToZip(destZip, files);
        tmp.deleteFile();
        return ok;
    }
    return suite::PatchBankManager::exportFilesToZip(destZip, files);
}

bool OpenFruitAudioProcessor::createUserPatchBank(const juce::String& name) {
    const auto clean = openfruit::suite::PresetLibrary::sanitiseName(name);
    const auto userBanksRoot = presets_.directory().getSiblingFile("UserBanks");
    if (clean.isEmpty() || !userBanksRoot.createDirectory())
        return false;
    if (!userBanksRoot.getChildFile(clean).createDirectory())
        return false;
    rebuildPatchManagerBanks();
    return true;
}

bool OpenFruitAudioProcessor::renameUserPatchBank(const juce::String& bankId, const juce::String& newName) {
    const auto clean = openfruit::suite::PresetLibrary::sanitiseName(newName);
    if (clean.isEmpty() || bankId == "factory" || bankId == "user_default")
        return false;
    const auto& banks = patchManager_.banks();
    const auto it = std::ranges::find_if(banks, [&bankId](const suite::BankRecord& bank) {
        return bank.id == bankId && !bank.readOnly && bank.folderPath.isDirectory();
    });
    if (it == banks.end())
        return false;
    const auto target = it->folderPath.getSiblingFile(clean);
    if (target.exists() || !it->folderPath.moveFileTo(target))
        return false;
    rebuildPatchManagerBanks();
    return true;
}

bool OpenFruitAudioProcessor::duplicateUserPatchBank(const juce::String& bankId) {
    if (bankId == "factory")
        return false;
    const auto userBanksRoot = presets_.directory().getSiblingFile("UserBanks");
    const auto& banks = patchManager_.banks();
    const auto it = std::ranges::find_if(banks, [&bankId](const suite::BankRecord& bank) {
        return bank.id == bankId && bank.folderPath.isDirectory();
    });
    if (it == banks.end() || !userBanksRoot.createDirectory())
        return false;
    const auto target = userBanksRoot.getNonexistentChildFile(it->name + " Copy", "");
    if (!it->folderPath.copyDirectoryTo(target))
        return false;
    rebuildPatchManagerBanks();
    return true;
}

bool OpenFruitAudioProcessor::deleteUserPatchBank(const juce::String& bankId) {
    if (bankId == "factory" || bankId == "user_default")
        return false;
    const auto& banks = patchManager_.banks();
    const auto it = std::ranges::find_if(banks, [&bankId](const suite::BankRecord& bank) {
        return bank.id == bankId && !bank.readOnly && bank.folderPath.isDirectory();
    });
    if (it == banks.end() || !it->folderPath.deleteRecursively())
        return false;
    rebuildPatchManagerBanks();
    return true;
}

void OpenFruitAudioProcessor::timerCallback() {
    ensureProgramCacheFresh();
    servicePendingMidiProgram();
    engine_.collectGarbage();

    if (wrapperType == wrapperType_Undefined || analysisQueue_ == nullptr)
        return;

    if (!analysisQueue_->isIdle()) {
        analysisWasBusy_ = true;
        toneCacheSaveTicks_ = 0;
        return;
    }

    const size_t currentSize = toneCache_.size();
    if (analysisWasBusy_ || currentSize != lastObservedToneCacheSize_) {
        analysisWasBusy_ = false;
        lastObservedToneCacheSize_ = currentSize;
        toneCacheSaveTicks_ = 15;
        return;
    }

    if (toneCacheSaveTicks_ > 0 && --toneCacheSaveTicks_ == 0) {
        toneCache_.save();
        lastObservedToneCacheSize_ = toneCache_.size();
    }
}

void OpenFruitAudioProcessor::syncParametersToEngine() {
    namespace engine = openfruit::engine;
    const auto value = [this](RawParameter raw) { return midiCc_.valueFor(raw); };

    engine_.setActivePage(static_cast<engine::Page>(
        std::clamp(juce::roundToInt(value(page_)), 0, engine::kNumPages - 1)));
    const int countIndex = std::clamp(juce::roundToInt(value(trackCount_)), 0, 3);
    engine_.setTrackCount(engine::kTrackCountChoices[static_cast<size_t>(countIndex)]);
    engine_.setMidiRouting(value(midiRouting_) > 0.5f ? engine::MidiRouting::Channels : engine::MidiRouting::Octaves);
    engine_.setMasterVolume(value(masterVolume_));
    engine_.setOutputDb(value(outputDb_));
    engine_.setGroove({
        std::clamp(value(swing_), 0.0f, 0.5f),
        std::clamp(value(accentAmount_), 0.0f, 1.0f),
        std::clamp(juce::roundToInt(value(accentEvery_)), 2, 16),
        std::clamp(value(humanize_) * 0.01f, 0.0f, 1.0f)
    });
    engine_.setSongMode(value(songMode_) > 0.5f);

    for (int s = 0; s < engine::kNumSections; ++s) {
        const auto& section = sectionParameters_[static_cast<size_t>(s)];
        engine_.setSongSection(s, {
            static_cast<engine::Page>(std::clamp(juce::roundToInt(value(section.page)), 0, engine::kNumPages - 1)),
            std::clamp(juce::roundToInt(value(section.bars)), 1, 32),
            value(section.fill) > 0.5f
        });
    }

    for (int i = 0; i < engine::kMaxTracks; ++i) {
        const auto& p = trackParameters_[static_cast<size_t>(i)];
        engine::TrackSettings settings;
        settings.midiChannel = std::clamp(juce::roundToInt(value(p.channel)), 1, 16);
        settings.volume = value(p.volume);
        settings.pan = value(p.pan);
        settings.tune = std::clamp(juce::roundToInt(value(p.tune)), engine::kMinTune, engine::kMaxTune);
        settings.rate = static_cast<engine::StepRate>(std::clamp(juce::roundToInt(value(p.timing)), 0, 2));
        settings.nudge = std::clamp(value(p.nudge), -0.5f, 0.5f);
        settings.groove = std::clamp(value(p.groove), 0.0f, 0.5f);
        settings.mute = value(p.mute) > 0.5f;
        settings.solo = value(p.solo) > 0.5f;
        settings.lowPassHz = value(p.filter);
        settings.highPassHz = value(p.hpf);
        settings.drive = value(p.drive) * 0.01f;
        settings.attackSeconds = value(p.attack);
        settings.decaySeconds = value(p.decay);
        settings.sustain = value(p.sustain) * 0.01f;
        settings.releaseSeconds = value(p.release);
        settings.targetKey = std::clamp(juce::roundToInt(value(p.targetKey)) - 1, -1, 11);
        settings.rootNote = std::clamp(juce::roundToInt(value(p.rootNote)), -1, 127);
        settings.mode = value(p.mode) > 0.5f ? engine::TrackMode::MidiInput : engine::TrackMode::Sequence;
        settings.tempoMatch = value(p.tempoMatch) > 0.5f;
        settings.tuneMode = static_cast<engine::TuneMode>(
            std::clamp(juce::roundToInt(value(p.tuneMode)), 0, 2));
        settings.loop = value(p.loop) > 0.5f;
        settings.tempoMult = std::clamp(juce::roundToInt(value(p.tempoMult)), 0, 2);
        engine_.setTrackSettings(i, settings);
    }
}

void OpenFruitAudioProcessor::syncCurrentProgramIndex() {
    ensureProgramCacheFresh();
    const auto found = std::ranges::find_if(cachedPrograms_, [this](const openfruit::suite::PresetEntry& entry) {
        return entry.name == presetName_;
    });
    if (found != cachedPrograms_.end()) {
        currentProgram_.store(static_cast<int>(std::distance(cachedPrograms_.begin(), found)),
                              std::memory_order_relaxed);
    }
}

void OpenFruitAudioProcessor::ensureProgramCacheFresh(bool force) {
    const auto dir = presets_.directory();
    const auto dirUtf8 = dir.getFullPathName().toRawUTF8();
    const auto favFile = dir.getChildFile("favorites.txt");
    const auto favUtf8 = favFile.getFullPathName().toRawUTF8();
    const std::filesystem::path dirPath(reinterpret_cast<const char8_t*>(dirUtf8));
    const std::filesystem::path favPath(reinterpret_cast<const char8_t*>(favUtf8));

    std::error_code ec;
    auto dirMtime = std::filesystem::file_time_type::min();
    if (const auto dirRead = std::filesystem::last_write_time(dirPath, ec); !ec)
        dirMtime = dirRead;
    ec.clear();
    auto favMtime = std::filesystem::file_time_type::min();
    if (const auto favRead = std::filesystem::last_write_time(favPath, ec); !ec)
        favMtime = favRead;
    ec.clear();
    std::uintmax_t favSize = 0;
    if (const auto favSizeRead = std::filesystem::file_size(favPath, ec); !ec)
        favSize = favSizeRead;

    bool stale = force || dir != cachedProgramsDir_ || dirMtime != cachedDirMtime_
        || favMtime != cachedFavMtime_ || favSize != cachedFavSize_;

    // Coarse OS timestamp ticks (~15 ms on Windows) can hide back-to-back renames/deletes.
    if (!stale && dirMtime != std::filesystem::file_time_type::min()) {
        const auto age = std::filesystem::file_time_type::clock::now() - dirMtime;
        if (age < std::chrono::milliseconds(50)) {
            std::vector<juce::String> diskNames;
            if (dir.isDirectory()) {
                auto files = dir.findChildFiles(juce::File::findFiles, false, "*.preset");
                files.sort();
                for (const auto& f : files) {
                    if (const auto name = f.getFileNameWithoutExtension(); name.isNotEmpty())
                        diskNames.push_back(name);
                }
            }
            std::vector<juce::String> cachedUserNames;
            for (const auto& entry : cachedPrograms_) {
                if (!entry.factory)
                    cachedUserNames.push_back(entry.name);
            }
            stale = (diskNames != cachedUserNames);
        }
    }

    if (!stale)
        return;

    cachedProgramsDir_ = dir;
    cachedDirMtime_ = dirMtime;
    cachedFavMtime_ = favMtime;
    cachedFavSize_ = favSize;
    cachedPrograms_ = presets_.programList();
}

void OpenFruitAudioProcessor::restoreBlock(const juce::MemoryBlock& block) {
    const juce::ScopedValueSetter<bool> loadingSlot(loadingSlot_, true);
    setStateInformation(block.getData(), static_cast<int>(block.getSize()));
}

juce::ValueTree OpenFruitAudioProcessor::makeStateTree() {
    auto state = apvts_.copyState();
    for (const char* childName : {
             "StepPatterns", "SampleFiles", "AbSlots", "Session",
             "LockedParams", "MidiCcMappings", "OpenAMExtendedSettings" }) {
        if (auto child = state.getChildWithName(childName); child.isValid())
            state.removeChild(child, nullptr);
    }
    state.setProperty("factoryKit", legacyKit_ ? 1 : 2, nullptr);
    state.setProperty("presetName", presetName_, nullptr);
    state.setProperty("presetEdited", presetEdited_, nullptr);
    state.addChild(openfruit::plugin::makeSampleFiles(engine_, encodeCache_->cache), -1, nullptr);
    state.addChild(openfruit::plugin::makePatternState(engine_), -1, nullptr);
    return state;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new OpenFruitAudioProcessor();
}
