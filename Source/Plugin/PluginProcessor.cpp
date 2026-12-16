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
    : AudioProcessor(BusesProperties()
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)
          .withOutput("Track 1", juce::AudioChannelSet::stereo(), false)
          .withOutput("Track 2", juce::AudioChannelSet::stereo(), false)
          .withOutput("Track 3", juce::AudioChannelSet::stereo(), false)
          .withOutput("Track 4", juce::AudioChannelSet::stereo(), false)
          .withOutput("Track 5", juce::AudioChannelSet::stereo(), false)
          .withOutput("Track 6", juce::AudioChannelSet::stereo(), false)
          .withOutput("Track 7", juce::AudioChannelSet::stereo(), false)
          .withOutput("Track 8", juce::AudioChannelSet::stereo(), false)),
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

    (void)suite::StandaloneAudioBridge::instance();
    userBanksRoot_ = presets_.directory().getSiblingFile("UserBanks");
    midiCc_.setLockCallbacks(
        [this](const juce::String& id) { return isParamLocked(id); },
        [this](const juce::String& id, bool locked) { setParamLocked(id, locked); });
    if (wrapperType != wrapperType_Undefined) {
        extSettings_.loadDefaults("openFruit");
        patchManager_.loadDatabase();
    }
    rtSettings_.publish(extSettings_.rt);

    syncParametersToEngine();
    buildFactoryPresets();
    rebuildPatchManagerBanks();
    lastLoadedBlock_ = treeToBlock(makeStateTree());
    ab_.seed(lastLoadedBlock_);
    for (auto& history : undo_)
        history.onEdit = [this] { markEdited(); };
    getUndo().attach(*this);
    lastSession_.initialize();
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
        startTimerHz(30);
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
    stopTimer();
    lastSession_.shutdown();
    if (wrapperType != wrapperType_Undefined)
        toneCache_.saveToFile(openfruit::core::ToneCache::getDefaultCachePath());
    if (analysisQueue_) {
        analysisQueue_->stop();
    }
}

void OpenFruitAudioProcessor::timerCallback() {
    servicePendingMidiProgram();
}

void OpenFruitAudioProcessor::triggerPanic() noexcept {
    panicPending_.store(true, std::memory_order_release);
}

void OpenFruitAudioProcessor::servicePendingMidiProgram() {
    const int prog = pendingMidiProgram_.exchange(-1, std::memory_order_acq_rel);
    if (prog >= 0 && prog < getNumPrograms())
        setCurrentProgram(prog);
}

int OpenFruitAudioProcessor::getNumPrograms() {
    return std::max(1, static_cast<int>(presets_.programList().size()));
}

const juce::String OpenFruitAudioProcessor::getProgramName(int index) {
    const auto list = presets_.programList();
    if (index >= 0 && index < static_cast<int>(list.size()))
        return list[static_cast<size_t>(index)].name;
    return {};
}

void OpenFruitAudioProcessor::setCurrentProgram(int index) {
    const auto list = presets_.programList();
    if (index < 0 || index >= static_cast<int>(list.size()))
        return;
    juce::MemoryBlock state;
    juce::String error;
    if (!presets_.load(list[static_cast<size_t>(index)], state, error))
        return;
    restoreBlock(state);
    presetName_ = list[static_cast<size_t>(index)].name;
    presetEdited_ = false;
    currentProgram_.store(index, std::memory_order_relaxed);
    lastLoadedBlock_ = state;
    updateHostDisplay(ChangeDetails().withProgramChanged(true).withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::syncCurrentProgramIndex() {
    const auto list = presets_.programList();
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        if (list[static_cast<size_t>(i)].name == presetName_) {
            currentProgram_.store(i, std::memory_order_relaxed);
            return;
        }
    }
}

void OpenFruitAudioProcessor::applyExtendedSettings(const suite::ExtendedSettings& next) {
    extSettings_ = next;
    rtSettings_.publish(extSettings_.rt);
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::rebuildPatchManagerBanks() {
    std::vector<suite::BankRecord> banks;
    suite::BankRecord factory;
    factory.id = "factory";
    factory.name = "Factory";
    factory.kind = suite::BankKind::Factory;
    factory.readOnly = true;
    factory.originalIndex = 0;

    const auto progs = presets_.programList();
    int factorySlot = 0;
    for (const auto& entry : progs) {
        if (!entry.factory) continue;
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
    if (userBanksRoot_.isDirectory()) {
        int idx = 2;
        for (const auto& sub : userBanksRoot_.findChildFiles(juce::File::findDirectories, false))
            scanUserBank("user_" + sub.getFileName(), sub.getFileName(), sub, idx++);
    }
    patchManager_.setBanks(std::move(banks));
}

bool OpenFruitAudioProcessor::loadPatchRecord(const suite::PatchRecord& rec) {
    if (rec.bankId == "factory") {
        setCurrentProgram(rec.slotIndex);
        patchManager_.recordRecent(rec.uri);
        return true;
    }
    if (!rec.sourceFile.existsAsFile())
        return false;
    const bool ok = importPatchFile(rec.sourceFile);
    if (ok)
        patchManager_.recordRecent(rec.uri);
    return ok;
}

bool OpenFruitAudioProcessor::saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId) {
    const auto clean = openfruit::suite::PresetLibrary::sanitiseName(name);
    if (clean.isEmpty())
        return false;
    if (bankId.isEmpty() || bankId == "user_default") {
        juce::String err;
        const bool ok = presets_.save(clean, captureInnerState(), err);
        if (ok) {
            presetSaved(clean);
            lastLoadedBlock_ = captureInnerState();
            rebuildPatchManagerBanks();
        }
        return ok;
    }
    juce::File folder = presets_.directory();
    for (const auto& b : patchManager_.banks()) {
        if (!b.readOnly && b.id == bankId && b.folderPath != juce::File()) {
            folder = b.folderPath;
            break;
        }
    }
    if (!folder.createDirectory())
        return false;
    const auto block = captureInnerState();
    if (!folder.getChildFile(clean + ".preset").replaceWithData(block.getData(), block.getSize()))
        return false;
    presetSaved(clean);
    lastLoadedBlock_ = block;
    rebuildPatchManagerBanks();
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
    setCurrentProgram(0);
}

void OpenFruitAudioProcessor::mutateCurrentPatch(float amount) {
    suite::PatchBankManager::mutateApvtsParameters(
        apvts_,
        amount,
        [this](const juce::String& id) { return isParamLocked(id); },
        [](const juce::String& id) {
            return id == openfruit::params::kMasterVol
                || id == openfruit::params::kOutputDb
                || id == openfruit::params::kTrackCount
                || id == openfruit::params::kSongMode;
        },
        static_cast<uint32_t>(juce::Time::getHighResolutionTicks()));
    markEdited();
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}

void OpenFruitAudioProcessor::copyPatchToClipboard() {
    clipboardBlock_ = captureInnerState();
}

bool OpenFruitAudioProcessor::pastePatchFromClipboard() {
    if (clipboardBlock_.getSize() == 0)
        return false;
    loadPresetBlock(clipboardBlock_, presetName_.isNotEmpty() ? presetName_ : "Pasted Kit");
    return true;
}

bool OpenFruitAudioProcessor::importPatchFile(const juce::File& file) {
    if (!file.existsAsFile())
        return false;
    const auto ext = file.getFileExtension().toLowerCase();
    if (ext == ".zip") {
        const auto dest = userBanksRoot_.getChildFile(file.getFileNameWithoutExtension());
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
        loadPresetBlock(chunk, patchName.isNotEmpty() ? patchName : file.getFileNameWithoutExtension());
        lastLoadedBlock_ = chunk;
        return true;
    }
    juce::MemoryBlock bytes;
    if (!file.loadFileAsData(bytes) || bytes.getSize() == 0)
        return false;
    if (getXmlFromBinary(bytes.getData(), static_cast<int>(bytes.getSize())) != nullptr) {
        loadPresetBlock(bytes, file.getFileNameWithoutExtension());
        lastLoadedBlock_ = bytes;
        return true;
    }
    if (auto xml = juce::XmlDocument::parse(file)) {
        juce::MemoryBlock bin;
        copyXmlToBinary(*xml, bin);
        loadPresetBlock(bin, file.getFileNameWithoutExtension());
        lastLoadedBlock_ = bin;
        return true;
    }
    return false;
}

bool OpenFruitAudioProcessor::exportPatchPackZip(const juce::File& destZip) {
    std::vector<juce::File> files;
    for (const auto& b : patchManager_.banks()) {
        if (b.readOnly) continue;
        for (const auto& p : b.patches)
            if (p.sourceFile.existsAsFile()) files.push_back(p.sourceFile);
    }
    if (patchManager_.databaseFile().existsAsFile())
        files.push_back(patchManager_.databaseFile());
    if (files.empty()) {
        const auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("openFruit-export-" + juce::String(juce::Time::currentTimeMillis()) + ".fxp");
        suite::PatchBankManager::writeFxpChunk(tmp, 0x4F667274u /* Ofrt */, presetName_, captureInnerState());
        files.push_back(tmp);
        const bool ok = suite::PatchBankManager::exportFilesToZip(destZip, files);
        tmp.deleteFile();
        return ok;
    }
    return suite::PatchBankManager::exportFilesToZip(destZip, files);
}

bool OpenFruitAudioProcessor::createUserPatchBank(const juce::String& name) {
    const auto clean = openfruit::suite::PresetLibrary::sanitiseName(name);
    if (clean.isEmpty() || !userBanksRoot_.createDirectory())
        return false;
    if (!userBanksRoot_.getChildFile(clean).createDirectory())
        return false;
    rebuildPatchManagerBanks();
    return true;
}

bool OpenFruitAudioProcessor::renameUserPatchBank(const juce::String& bankId, const juce::String& newName) {
    const auto clean = openfruit::suite::PresetLibrary::sanitiseName(newName);
    if (clean.isEmpty() || bankId == "factory" || bankId == "user_default")
        return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || b.readOnly || !b.folderPath.isDirectory()) continue;
        const auto target = b.folderPath.getSiblingFile(clean);
        if (target.exists() || !b.folderPath.moveFileTo(target)) return false;
        rebuildPatchManagerBanks();
        return true;
    }
    return false;
}

bool OpenFruitAudioProcessor::duplicateUserPatchBank(const juce::String& bankId) {
    if (bankId == "factory")
        return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || !b.folderPath.isDirectory()) continue;
        if (!userBanksRoot_.createDirectory()) return false;
        const auto target = userBanksRoot_.getNonexistentChildFile(b.name + " Copy", "");
        if (!b.folderPath.copyDirectoryTo(target)) return false;
        rebuildPatchManagerBanks();
        return true;
    }
    return false;
}

bool OpenFruitAudioProcessor::deleteUserPatchBank(const juce::String& bankId) {
    if (bankId == "factory" || bankId == "user_default")
        return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || b.readOnly || !b.folderPath.isDirectory()) continue;
        if (!b.folderPath.deleteRecursively()) return false;
        rebuildPatchManagerBanks();
        return true;
    }
    return false;
}

void OpenFruitAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    monoScratchR_.assign(static_cast<std::size_t>(std::max(samplesPerBlock, 4096)), 0.0f);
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

    if (panicPending_.exchange(false, std::memory_order_acq_rel)) {
        engine_.panic();
        midiCc_.clearPerformance();
    }

    const auto rt = rtSettings_.read();
    const double tuningRatio = (rt.masterTuneA4Hz / 440.0) * std::pow(2.0, rt.masterTuneCents / 1200.0);
    engine_.setMasterTuningRatio(tuningRatio);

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
    const int totalBufCh = buffer.getNumChannels();
    if (totalBufCh <= 0 || numSamples <= 0)
        return;

    // Bounds-checked directly against buffer.getNumChannels() so mono/partial buffers never read OOB.
    const int bus0Ch = getChannelCountOfBus(false, 0);
    const int mainCh = std::min(totalBufCh, std::max(1, bus0Ch));
    const bool isMonoMain = (mainCh < 2);
    if (isMonoMain && static_cast<std::size_t>(numSamples) > monoScratchR_.size())
        return;
    float* left = buffer.getWritePointer(0);
    float* right = isMonoMain ? monoScratchR_.data() : buffer.getWritePointer(1);
    if (isMonoMain)
        std::fill_n(monoScratchR_.data(), static_cast<std::size_t>(numSamples), 0.0f);

    openfruit::plugin::MidiBlockOptions options;
    options.midiChannelFilter = rt.midiChannelFilter;
    options.velocityCurve = rt.velocityCurve;
    options.pitchBendRangeSemitones = rt.pitchBendRangeOverride > 0 ? static_cast<float>(rt.pitchBendRangeOverride) : 2.0f;
    options.sustainInverted = rt.sustainInverted;
    options.ignoreProgramChange = rt.ignoreProgramChange;
    options.scaleLockRoot = rt.scaleLockRoot;
    options.scaleLockType = rt.scaleLockType;
    const int numOutBuses = getBusCount(false);
    int chOff = bus0Ch;
    for (int bus = 1; bus < numOutBuses && (bus - 1) < openfruit::core::kMaxTracks; ++bus) {
        const int busCh = getChannelCountOfBus(false, bus);
        if (getBus(false, bus)->isEnabled() && busCh >= 2 && chOff >= 0 && chOff + 2 <= totalBufCh) {
            options.trackOutputs.left[static_cast<size_t>(bus - 1)] = buffer.getWritePointer(chOff);
            options.trackOutputs.right[static_cast<size_t>(bus - 1)] = buffer.getWritePointer(chOff + 1);
        }
        chOff += busCh;
    }
    options.isCcMapped = [](void* ctx, int cc) -> bool {
        auto& p = *static_cast<OpenFruitAudioProcessor*>(ctx);
        return p.midiCc_.hasMapping(cc);
    };
    options.onResetAllControllers = [](void* ctx) {
        auto& p = *static_cast<OpenFruitAudioProcessor*>(ctx);
        p.midiCc_.clearPerformance();
        p.syncParametersToEngine();
    };
    options.onProgramChange = [](void* ctx, int program) {
        auto& p = *static_cast<OpenFruitAudioProcessor*>(ctx);
        p.pendingMidiProgram_.store(program, std::memory_order_release);
        p.midiCc_.clearPerformance();
        p.syncParametersToEngine();
    };
    options.onBankSelect = [](void* ctx, int cc, int val) {
        auto& p = *static_cast<OpenFruitAudioProcessor*>(ctx);
        if (cc == 0) p.bankMsb_ = val;
        else if (cc == 32) p.bankLsb_ = val;
    };

    // 3. Render audio alongside MIDI events at their sample offsets.
    openfruit::plugin::processMidiBlock(engine_, midiMessages, left, right, numSamples,
                                        bpm, ppqPos, isPlaying, getSampleRate(), this,
        [](void* context, int cc, int value) {
            auto& processor = *static_cast<OpenFruitAudioProcessor*>(context);
            if (processor.midiCc_.applyCc(cc, value))
                processor.syncParametersToEngine();
        }, options);

    if (isMonoMain) {
        for (int i = 0; i < numSamples; ++i)
            left[i] = 0.5f * (left[i] + monoScratchR_[static_cast<std::size_t>(i)]);
    }

    auto& bridge = suite::StandaloneAudioBridge::instance();
    bridge.mixMetronomeIfEnabled(left, isMonoMain ? nullptr : right, numSamples, getSampleRate());
    const float* tapPtrs[2] = { left, isMonoMain ? left : right };
    bridge.tapAudioBlock(tapPtrs, isMonoMain ? 1 : 2, numSamples);
}

juce::ValueTree OpenFruitAudioProcessor::makeStateTree() {
    auto state = apvts_.copyState();
    for (const char* childName : { "StepPatterns", "SampleFiles", "AbSlots", "LockedParams", "OpenAMExtendedSettings" }) {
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
    lastLoadedBlock_ = block;
    syncCurrentProgramIndex();
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenFruitAudioProcessor::presetSaved(const juce::String& name) {
    presetName_ = openfruit::suite::PresetLibrary::sanitiseName(name);
    presetEdited_ = false;
    syncCurrentProgramIndex();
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
        const auto session = state.getChildWithName("Session");
        state.removeChild(session, nullptr);
        const auto lockedTree = state.getChildWithName("LockedParams");
        if (lockedTree.isValid())
            state.removeChild(lockedTree, nullptr);

        const bool prevLock = extSettings_.rt.lockMasterSection;
        const float prevDb = extSettings_.rt.masterVolumeDb;
        const int prevLimMode = extSettings_.rt.limiterMode;
        const float prevLimCeil = extSettings_.rt.limiterCeilingDb;

        if (!loadingSlot_) {
            restoreLockedParamsTree(lockedTree);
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

        loadFactoryKit(static_cast<int>(state.getProperty("factoryKit", 1)) < 2);
        auto files = state.getChildWithName("SampleFiles");
        if (files.isValid())
            state.removeChild(files, nullptr);

        std::vector<std::pair<juce::RangedAudioParameter*, float>> preserved;
        if (loadingSlot_ || prevLock) {
            for (auto* param : getParameters()) {
                if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param)) {
                    const auto id = ranged->getParameterID();
                    const bool keepForLock = loadingSlot_ && isParamLocked(id);
                    const bool keepForMaster = prevLock && (id == openfruit::params::kMasterVol || id == openfruit::params::kOutputDb);
                    if (keepForLock || keepForMaster)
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
        syncCurrentProgramIndex();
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
