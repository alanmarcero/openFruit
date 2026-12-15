#include "PluginEditor.h"
#include "suite/MidiCcControls.h"
#include "StepEditAction.h"

namespace {

openfruit::suite::SuiteColours suiteColours(const openfruit::theme::Palette& palette) {
    return { palette.background, palette.panel, palette.panelEdge, palette.text, palette.textDim, palette.accentPrimary };
}

} // namespace

juce::AudioProcessorEditor* OpenFruitAudioProcessor::createEditor() {
    return new OpenFruitAudioProcessorEditor(*this);
}

OpenFruitAudioProcessorEditor::OpenFruitAudioProcessorEditor(OpenFruitAudioProcessor& ownerProcessor)
    : AudioProcessorEditor(&ownerProcessor),
      processorRef_(ownerProcessor),
      headerPanel_(ownerProcessor.getEngine(), ownerProcessor.getAPVTS(), ownerProcessor.getSessionState()),
      suiteBar_(ownerProcessor.getUndoHistories(), ownerProcessor.getAb()),
      presetBrowser_(ownerProcessor.getPresets()),
      trackerPanel_(ownerProcessor.getEngine(), ownerProcessor.getToneCache(), ownerProcessor.getAnalysisQueue(),
                    &ownerProcessor.getAPVTS(), ownerProcessor.getSessionState()) {

    const auto theme = processorRef_.getEngine().getColorTheme();
    const auto palette = openfruit::theme::getPalette(theme);
    cyberLookAndFeel_.setPalette(palette);
    setLookAndFeel(&cyberLookAndFeel_);

    headerPanel_.onArrangementChanged = [this] { resized(); };
    headerPanel_.setTheme(palette);
    suiteBar_.setColours(suiteColours(palette));
    presetBrowser_.setColours(suiteColours(palette));
    trackerPanel_.setTheme(palette);
    headerPanel_.onTrackCountChanged = [this] {
        trackerPanel_.setVisibleTrackCount(processorRef_.getEngine().getActiveTrackCount());
    };
    headerPanel_.onPageChanged = [this] {
        trackerPanel_.setShownPage(headerPanel_.shownPage(), headerPanel_.playheadLive());
    };

    headerPanel_.onThemeChanged = [this] {
        const auto newTheme = processorRef_.getEngine().getColorTheme();
        const auto newPalette = openfruit::theme::getPalette(newTheme);
        cyberLookAndFeel_.setPalette(newPalette);
        headerPanel_.setTheme(newPalette);
        suiteBar_.setColours(suiteColours(newPalette));
        presetBrowser_.setColours(suiteColours(newPalette));
        trackerPanel_.setTheme(newPalette);
        repaint();
    };

    addAndMakeVisible(headerPanel_);
    addAndMakeVisible(suiteBar_);
    addAndMakeVisible(presetBrowser_);
    presetBrowser_.setVisible(false);
    addAndMakeVisible(trackerPanel_);
    addAndMakeVisible(hoverInfoBar_);
    hoverInfoBar_.setVisible(processorRef_.extendedSettings().hoverBarEnabled);

    suiteBar_.onSelectSlot = [this](int slot) { processorRef_.selectAbSlot(slot); };
    suiteBar_.onCopySlot = [this](int from, int to) { processorRef_.copyAbSlot(from, to); };
    suiteBar_.onShowLibrary = [this] { togglePatchLibrary(); };
    suiteBar_.onShowSettings = [this] { toggleExtendedSettings(); };
    suiteBar_.onPanic = [this] { processorRef_.triggerPanic(); };
    suiteBar_.onShowPresets = [this] {
        if (patchBrowser_ != nullptr) patchBrowser_->setVisible(false);
        if (settingsDialog_ != nullptr) settingsDialog_->setVisible(false);
        presetBrowser_.setVisible(!presetBrowser_.isVisible());
        if (presetBrowser_.isVisible()) {
            presetBrowser_.refreshList();
            presetBrowser_.selectPreset(processorRef_.getPresetName());
            presetBrowser_.toFront(false);
        }
        resized();
    };
    presetBrowser_.onDismiss = [this] {
        if (!presetBrowser_.isVisible()) return;
        presetBrowser_.setVisible(false);
        resized();
    };
    presetBrowser_.captureState = [this] { return processorRef_.captureInnerState(); };
    presetBrowser_.restoreState = [this](const juce::MemoryBlock& state, const juce::String& name) {
        processorRef_.loadPresetBlock(state, name);
        headerPanel_.updateFromParameters();
        trackerPanel_.updateFromEngine();
    };
    presetBrowser_.onSaved = [this](const juce::String& name) { processorRef_.presetSaved(name); };
    suiteBar_.onStepPreset = [this](int delta) { presetBrowser_.stepPreset(processorRef_.getPresetName(), delta); };
    trackerPanel_.onStepsEdited = [this](std::vector<openfruit::plugin::StepChange> changes) {
        processorRef_.performEdit(new openfruit::plugin::StepEditAction(processorRef_.getEngine(), std::move(changes)));
    };
    trackerPanel_.onSampleLoaded = [this] {
        processorRef_.markEdited();
        suiteBar_.setPreset(processorRef_.getPresetName(), processorRef_.isPresetEdited());
    };
    trackerPanel_.onRowMenu = [this](juce::Component& target, openfruit::core::PageIndex page, int track) {
        showPatternMenu(target, page, track, 1);
    };
    headerPanel_.onPatternMenu = [this](juce::Component& target, openfruit::core::PageIndex page) {
        showPatternMenu(target, page, 0, openfruit::core::kMaxTracks);
    };

    setWantsKeyboardFocus(processorRef_.wrapperType == juce::AudioProcessor::wrapperType_Standalone
                          || processorRef_.extendedSettings().qwertyCaptureEnabled);

    trackerPanel_.setVisibleTrackCount(processorRef_.getEngine().getActiveTrackCount());
    timerCallback();

    // The resize limits trigger resized(), which stores the size, so read the saved size first.
    const auto session = processorRef_.getSessionState();
    const int width = session.getProperty("editorWidth", 1200);
    const int height = session.getProperty("editorHeight", 792);
    setResizable(true, true);
    setResizeLimits(1120, 680, 1920, 1200);
    setSize(width, height);

    startTimerHz(30); // 30 fps UI animation & playhead updates
}

OpenFruitAudioProcessorEditor::~OpenFruitAudioProcessorEditor() {
    stopTimer();
    setLookAndFeel(nullptr);
}

void OpenFruitAudioProcessorEditor::timerCallback() {
    processorRef_.servicePendingMidiProgram();
    updateHoverInfo();
    headerPanel_.updateFromParameters();
    const auto refresh = [this](auto&& self, juce::Component& control) -> void {
        if (!control.isVisible()) return;
        if (const auto& id = control.getComponentID(); id.isNotEmpty())
            refreshMidiCcControl(control, id, processorRef_.getAPVTS(), processorRef_.midiCc());
        for (auto* child : control.getChildren())
            self(self, *child);
    };
    refresh(refresh, *this);
    trackerPanel_.setShownPage(headerPanel_.shownPage(), headerPanel_.playheadLive());
    trackerPanel_.updateFromEngine();
    trackerPanel_.updatePlayhead();
    suiteBar_.setPreset(processorRef_.getPresetName(), processorRef_.isPresetEdited());
}

void OpenFruitAudioProcessorEditor::paint(juce::Graphics& g) {
    const auto theme = processorRef_.getEngine().getColorTheme();
    const auto palette = openfruit::theme::getPalette(theme);
    const auto bounds = getLocalBounds().toFloat();

    g.fillAll(palette.background);

    // Outer hardware bezel border
    g.setColour(palette.panelEdge);
    g.drawRect(bounds, 1.0f);
}

void OpenFruitAudioProcessorEditor::showPatternMenu(juce::Component& target, openfruit::core::PageIndex page,
                                                    int firstTrack, int count) {
    const bool row = count == 1;
    juce::PopupMenu menu;
    menu.addItem(1, row ? "Copy row" : "Copy pattern");
    menu.addItem(2, row ? "Paste row" : "Paste pattern", static_cast<int>(clipboard_.size()) == count);
    menu.addItem(3, row ? "Clear row" : "Clear pattern");
    menu.addItem(4, "Shift left");
    menu.addItem(5, "Shift right");
    const bool isPageButton = !row;
    std::vector<float> pageValues;
    if (isPageButton) {
        menu.addSeparator();
        openfruit::ui::addParamLockMenuItems(menu, processorRef_.getAPVTS(), openfruit::params::kPage, 100,
                                             &pageValues);
    }
    menu.setLookAndFeel(&cyberLookAndFeel_);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target),
        [safeThis = juce::Component::SafePointer<OpenFruitAudioProcessorEditor>(this),
         safeTarget = juce::Component::SafePointer<juce::Component>(&target),
         page, firstTrack, count, isPageButton, values = std::move(pageValues)](int result) {
            if (safeThis == nullptr || result == 0)
                return;
            if (isPageButton && (result == 100 || result >= 10000)) {
                if (safeTarget != nullptr)
                    openfruit::ui::handleParamLockMenuResult(*safeTarget, safeThis->processorRef_.getAPVTS(),
                                                             openfruit::params::kPage, result, 100, &values);
                return;
            }
            auto& engine = safeThis->processorRef_.getEngine();
            if (result == 1) {
                safeThis->clipboard_ = openfruit::plugin::copyRows(engine, page, firstTrack, count);
                return;
            }
            constexpr openfruit::plugin::RowsCommand commands[] = {
                openfruit::plugin::RowsCommand::Paste, openfruit::plugin::RowsCommand::Clear,
                openfruit::plugin::RowsCommand::ShiftLeft, openfruit::plugin::RowsCommand::ShiftRight };
            auto changes = openfruit::plugin::rowsCommandChanges(engine, page, firstTrack, count,
                                                                 commands[result - 2], safeThis->clipboard_);
            if (!changes.empty())
                safeThis->processorRef_.performEdit(new openfruit::plugin::StepEditAction(engine, std::move(changes)));
        });
}

bool OpenFruitAudioProcessorEditor::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& path : files) {
        const auto ext = juce::File(path).getFileExtension().toLowerCase();
        if (ext == ".preset" || ext == ".xml" || ext == ".fxp" || ext == ".zip")
            return true;
    }
    return false;
}

void OpenFruitAudioProcessorEditor::filesDropped(const juce::StringArray& files, int, int) {
    for (const auto& path : files) {
        if (processorRef_.importPatchFile(juce::File(path))) {
            headerPanel_.updateFromParameters();
            trackerPanel_.updateFromEngine();
            suiteBar_.setPreset(processorRef_.getPresetName(), processorRef_.isPresetEdited());
            if (patchBrowser_ != nullptr)
                patchBrowser_->reload();
        }
    }
}

void OpenFruitAudioProcessorEditor::updateHoverInfo() {
    if (!hoverInfoBar_.isVisible())
        return;
    auto* under = juce::Desktop::getInstance().getMainMouseSource().getComponentUnderMouse();
    if (under == nullptr || !isParentOf(under)) {
        hoverInfoBar_.clearInfo();
        return;
    }
    for (auto* c = under; c != nullptr && c != this; c = c->getParentComponent()) {
        const auto id = c->getComponentID();
        if (id.isNotEmpty()) {
            if (auto* param = processorRef_.getAPVTS().getParameter(id)) {
                const float val = processorRef_.midiCc().valueFor(id);
                const auto formatted = param->getText(param->convertTo0to1(val), 48);
                const int cc = processorRef_.midiCc().assignment(id);
                const bool locked = processorRef_.isParamLocked(id);
                juce::String tip;
                if (auto* tc = dynamic_cast<juce::SettableTooltipClient*>(c))
                    tip = tc->getTooltip();
                hoverInfoBar_.setInfo(param->getName(64), formatted, cc, locked, false, tip);
                return;
            }
        }
        if (auto* tc = dynamic_cast<juce::SettableTooltipClient*>(c); tc != nullptr && tc->getTooltip().isNotEmpty()) {
            const auto title = c->getTitle().isNotEmpty() ? c->getTitle() : c->getName();
            hoverInfoBar_.setInfo(title, {}, -1, false, false, tc->getTooltip());
            return;
        }
    }
    hoverInfoBar_.clearInfo();
}

void OpenFruitAudioProcessorEditor::togglePatchLibrary() {
    presetBrowser_.setVisible(false);
    if (settingsDialog_ != nullptr) settingsDialog_->setVisible(false);
    if (patchBrowser_ == nullptr) {
        suite::PatchBrowserComponent::Callbacks cb;
        cb.onLoadPatch = [this](const suite::PatchRecord& rec) {
            processorRef_.loadPatchRecord(rec);
            headerPanel_.updateFromParameters();
            trackerPanel_.updateFromEngine();
            suiteBar_.setPreset(processorRef_.getPresetName(), processorRef_.isPresetEdited());
        };
        cb.onAutoAudition = [this] { processorRef_.getEngine().triggerTrackManual(0, 0.9f, 0); };
        cb.onSavePatch = [this](const juce::String& name, const juce::String& bankId) {
            processorRef_.saveCurrentPatchToUserBank(name, bankId);
            suiteBar_.setPreset(processorRef_.getPresetName(), processorRef_.isPresetEdited());
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onSavePatchAs = cb.onSavePatch;
        cb.onRevertPatch = [this] {
            processorRef_.revertToSavedPatch();
            headerPanel_.updateFromParameters();
            trackerPanel_.updateFromEngine();
        };
        cb.onInitPatch = [this] {
            processorRef_.initPatch();
            headerPanel_.updateFromParameters();
            trackerPanel_.updateFromEngine();
        };
        cb.onMutatePatch = [this](float amt) {
            processorRef_.mutateCurrentPatch(amt);
            headerPanel_.updateFromParameters();
            trackerPanel_.updateFromEngine();
        };
        cb.onCopyPatch = [this] { processorRef_.copyPatchToClipboard(); };
        cb.onPastePatch = [this] {
            processorRef_.pastePatchFromClipboard();
            headerPanel_.updateFromParameters();
            trackerPanel_.updateFromEngine();
        };
        cb.onImportFiles = [this] {
            fileChooser_ = std::make_unique<juce::FileChooser>("Import openFruit Kits / Pack", juce::File(), "*.preset;*.xml;*.fxp;*.zip");
            fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::canSelectMultipleItems,
                [this](const juce::FileChooser& fc) {
                    for (const auto& f : fc.getResults()) processorRef_.importPatchFile(f);
                    headerPanel_.updateFromParameters();
                    trackerPanel_.updateFromEngine();
                    if (patchBrowser_ != nullptr) patchBrowser_->reload();
                });
        };
        cb.onExportZip = [this] {
            fileChooser_ = std::make_unique<juce::FileChooser>("Export openFruit Kit Pack (.zip)", juce::File(), "*.zip");
            fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [this](const juce::FileChooser& fc) {
                    const auto dest = fc.getResult();
                    if (dest != juce::File()) processorRef_.exportPatchPackZip(dest);
                });
        };
        cb.onCreateUserBank = [this](const juce::String& n) {
            processorRef_.createUserPatchBank(n);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onRenameUserBank = [this](const juce::String& id, const juce::String& n) {
            processorRef_.renameUserPatchBank(id, n);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onDuplicateUserBank = [this](const juce::String& id) {
            processorRef_.duplicateUserPatchBank(id);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onDeleteUserBank = [this](const juce::String& id) {
            processorRef_.deleteUserPatchBank(id);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onClose = [this] { resized(); };
        patchBrowser_ = std::make_unique<suite::PatchBrowserComponent>(processorRef_.patchManager(), std::move(cb));
        addChildComponent(*patchBrowser_);
    }
    const bool show = !patchBrowser_->isVisible();
    if (show) {
        processorRef_.rebuildPatchManagerBanks();
        patchBrowser_->reload();
    }
    patchBrowser_->setVisible(show);
    if (show) patchBrowser_->toFront(true);
    resized();
}

void OpenFruitAudioProcessorEditor::toggleExtendedSettings() {
    presetBrowser_.setVisible(false);
    if (patchBrowser_ != nullptr) patchBrowser_->setVisible(false);
    if (settingsDialog_ == nullptr) {
        suite::HardwareRomInfo hw;
        hw.isHardwareEmulator = false;
        suite::ExtendedSettingsDialog::Callbacks cb;
        cb.onSettingsChanged = [this](const suite::ExtendedSettings& s) {
            processorRef_.applyExtendedSettings(s);
            setWantsKeyboardFocus(processorRef_.wrapperType == juce::AudioProcessor::wrapperType_Standalone
                                  || s.qwertyCaptureEnabled);
            hoverInfoBar_.setVisible(s.hoverBarEnabled);
            resized();
        };
        cb.onSaveCcProfile = [this](const juce::File& f) { processorRef_.midiCc().saveProfile(f); };
        cb.onLoadCcProfile = [this](const juce::File& f) { processorRef_.midiCc().loadProfile(f); };
        cb.onSaveDefaults = [this] { processorRef_.extendedSettings().saveDefaults("openFruit"); };
        cb.onClose = [this] { resized(); };
        settingsDialog_ = std::make_unique<suite::ExtendedSettingsDialog>(
            processorRef_.extendedSettings(), &processorRef_.midiCc(), &processorRef_.mtsClient(), hw, std::move(cb), "openFruit");
        addChildComponent(*settingsDialog_);
    }
    const bool show = !settingsDialog_->isVisible();
    settingsDialog_->setVisible(show);
    if (show) settingsDialog_->toFront(true);
    resized();
}

bool OpenFruitAudioProcessorEditor::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        bool closed = false;
        if (presetBrowser_.isVisible()) { presetBrowser_.setVisible(false); closed = true; }
        if (patchBrowser_ != nullptr && patchBrowser_->isVisible()) { patchBrowser_->setVisible(false); closed = true; }
        if (settingsDialog_ != nullptr && settingsDialog_->isVisible()) { settingsDialog_->setVisible(false); closed = true; }
        if (closed) {
            resized();
            return true;
        }
    }
    return processorRef_.getUndo().keyPressed(key);
}

void OpenFruitAudioProcessorEditor::resized() {
    auto session = processorRef_.getSessionState();
    session.setProperty("editorWidth", getWidth(), nullptr);
    session.setProperty("editorHeight", getHeight(), nullptr);
    auto bounds = getLocalBounds();
    headerPanel_.setBounds(bounds.removeFromTop(headerPanel_.arrangementVisible() ? 206 : 142));
    suiteBar_.setBounds(bounds.removeFromTop(56).reduced(10, 4));
    if (hoverInfoBar_.isVisible())
        hoverInfoBar_.setBounds(bounds.removeFromBottom(18).reduced(10, 0));
    trackerPanel_.setBounds(bounds);
    if (presetBrowser_.isVisible())
        presetBrowser_.setBounds(getWidth() - 360, suiteBar_.getBottom() + 8, 340, 320);
    if (patchBrowser_ != nullptr && patchBrowser_->isVisible()) {
        patchBrowser_->setBounds(getLocalBounds().withTrimmedTop(suiteBar_.getBottom() + 4).reduced(16));
        patchBrowser_->toFront(false);
    }
    if (settingsDialog_ != nullptr && settingsDialog_->isVisible()) {
        settingsDialog_->setBounds(getLocalBounds().withTrimmedTop(suiteBar_.getBottom() + 4).reduced(24));
        settingsDialog_->toFront(false);
    }
}
