#include "PluginEditor.h"

#include <algorithm>
#include <array>

namespace openfruit::editor {

namespace {

::suite::ToolbarTheme makeToolbarTheme(const Palette& palette) {
    ::suite::ToolbarTheme theme;
    theme.bg = palette.background;
    theme.border = palette.panelEdge;
    theme.surface = palette.panel;
    theme.ink = palette.text;
    theme.muted = palette.textDim;
    theme.accent = palette.accentPrimary;
    theme.ok = palette.accentSecondary;
    theme.warn = palette.accentSecondary;
    theme.clip = palette.danger;
    return theme;
}

bool hasActiveTextEditor(const juce::Component& root) {
    if (const auto* focused = juce::Component::getCurrentlyFocusedComponent();
        focused != nullptr && (focused == &root || root.isParentOf(focused))) {
        if (dynamic_cast<const juce::TextEditor*>(focused) != nullptr
            || focused->findParentComponentOfClass<juce::TextEditor>() != nullptr)
            return true;
    }
    const auto hasEditingLabel = [](const auto& self, const juce::Component& parent) -> bool {
        return std::ranges::any_of(parent.getChildren(), [&](const juce::Component* child) {
            if (!child->isVisible())
                return false;
            if (const auto* label = dynamic_cast<const juce::Label*>(child); label != nullptr && label->isBeingEdited())
                return true;
            return self(self, *child);
        });
    };
    return hasEditingLabel(hasEditingLabel, root);
}

} // namespace

OpenFruitAudioProcessorEditor::OpenFruitAudioProcessorEditor(OpenFruitAudioProcessor& ownerProcessor)
    : AudioProcessorEditor(&ownerProcessor),
      processor_(ownerProcessor),
      utilityBar_(ownerProcessor, registry_),
      transportStrip_(ownerProcessor, registry_),
      songStrip_(ownerProcessor, registry_),
      channelRack_(ownerProcessor, registry_),
      inspectorPanel_(ownerProcessor, registry_),
      presetBrowser_(ownerProcessor.presets()) {

    setLookAndFeel(&lookAndFeel_);
    setWantsKeyboardFocus(true);

    const int themeIdx = juce::jlimit(0, 3, juce::roundToInt(processor_.midiCc().valueFor(params::kTheme)));
    currentTheme_ = static_cast<engine::Theme>(themeIdx);

    addAndMakeVisible(utilityBar_);
    addAndMakeVisible(transportStrip_);
    addChildComponent(songStrip_);
    addAndMakeVisible(channelRack_);
    addAndMakeVisible(inspectorPanel_);
    addAndMakeVisible(hoverInfoBar_);
    hoverInfoBar_.setVisible(processor_.extendedSettings().hoverBarEnabled);
    addChildComponent(presetBrowser_);

    utilityBar_.onSelectSlot = [this](int slot) {
        processor_.selectAbSlot(slot);
        syncUiAfterStateChange();
    };
    utilityBar_.onCopySlot = [this](int from, int to) {
        processor_.copyAbSlot(from, to);
        syncUiAfterStateChange();
    };
    utilityBar_.onShowPresets = [this] { togglePresetsPopover(); };
    utilityBar_.onShowLibrary = [this] { togglePatchLibrary(); };
    utilityBar_.onShowSettings = [this] { toggleExtendedSettings(); };
    utilityBar_.onPanic = [this] { processor_.triggerPanic(); };
    utilityBar_.onStepPreset = [this](int delta) {
        presetBrowser_.stepPreset(processor_.presetName(), delta);
    };
    utilityBar_.onUndoRedo = [this] { syncUiAfterStateChange(); };
    utilityBar_.onThemeChanged = [this](engine::Theme theme) { applyTheme(theme); };

    transportStrip_.onTrackCountChanged = [this] {
        const int count = transportStrip_.trackCount();
        channelRack_.setVisibleTrackCount(count);
        if (selectedTrack_ >= count)
            selectTrack(count - 1);
        inspectorPanel_.setTarget(selectedTrack_, transportStrip_.shownPage(), selectedStep_, count);
    };
    transportStrip_.onMidiRoutingChanged = [this] {
        channelRack_.updateFromEngine();
        channelRack_.repaint();
        inspectorPanel_.refreshFromState();
    };
    transportStrip_.onShownPageChanged = [this] {
        const auto page = transportStrip_.shownPage();
        const bool live = transportStrip_.playheadLive();
        const bool follow = transportStrip_.isSongMode() && processor_.engine().isPlaying()
            && static_cast<bool>(processor_.sessionState().getProperty(session::kFollowSong, false));
        channelRack_.setShownPage(page, live, follow);
        inspectorPanel_.setTarget(selectedTrack_, page, selectedStep_, transportStrip_.trackCount());
    };
    transportStrip_.onSongModeChanged = [this] {
        songStrip_.setVisible(transportStrip_.isSongMode());
        resized();
    };
    transportStrip_.onPatternMenu = [this](juce::Component& target, engine::Page page) {
        showPatternMenu(target, page, 0, engine::kMaxTracks);
    };

    channelRack_.onSelectTrack = [this](int trackIdx) { selectTrack(trackIdx); };
    channelRack_.onSelectStep = [this](int trackIdx, int stepIdx) { selectStep(trackIdx, stepIdx); };
    channelRack_.onStepsEdited = [this](std::vector<plugin::StepChange> changes) {
        processor_.performEdit(new plugin::StepEditAction(processor_.engine(), std::move(changes)));
        channelRack_.updateFromEngine();
        inspectorPanel_.refreshFromState();
        utilityBar_.updateFromEngine();
    };
    channelRack_.onSampleLoaded = [this] {
        channelRack_.updateFromEngine();
        inspectorPanel_.refreshFromState();
        utilityBar_.updateFromEngine();
    };
    channelRack_.onRowMenu = [this](juce::Component& target, engine::Page page, int trackIdx) {
        showPatternMenu(target, page, trackIdx, 1);
    };

    inspectorPanel_.onStepSample = [this](int trackIdx, int delta) { stepTrackSample(trackIdx, delta); };
    inspectorPanel_.onBrowseTrack = [this](int trackIdx) { channelRack_.openSampleBrowser(trackIdx); };
    inspectorPanel_.onSampleLoaded = channelRack_.onSampleLoaded;
    inspectorPanel_.onTabChanged = [this](InspectorPanel::Tab tab) {
        channelRack_.setSelectedStep(selectedTrack_, tab == InspectorPanel::Tab::Step ? selectedStep_ : -1);
    };
    inspectorPanel_.onStepsEdited = [this](std::vector<plugin::StepChange> changes) {
        processor_.performEdit(new plugin::StepEditAction(processor_.engine(), std::move(changes)));
        channelRack_.updateFromEngine();
        inspectorPanel_.refreshFromState();
        utilityBar_.updateFromEngine();
    };

    presetBrowser_.onDismiss = [this] {
        processor_.rebuildPatchManagerBanks();
        if (!presetBrowser_.isVisible())
            return;
        presetBrowser_.setVisible(false);
        utilityBar_.setPresetPopupOpen(false);
        resized();
    };
    presetBrowser_.captureState = [this] { return processor_.captureInnerState(); };
    presetBrowser_.restoreState = [this](const juce::MemoryBlock& state, const juce::String& name) {
        processor_.loadPresetBlock(state, name);
        syncUiAfterStateChange();
    };
    presetBrowser_.onSaved = [this](const juce::String& name) {
        processor_.presetSaved(name);
        processor_.rebuildPatchManagerBanks();
        utilityBar_.setPreset(processor_.presetName(), processor_.isPresetEdited());
    };

    applyTheme(currentTheme_);

    const auto session = processor_.sessionState();
    selectedTrack_ = std::clamp(static_cast<int>(session.getProperty(session::kSelectedTrack, 0)),
                                0, transportStrip_.trackCount() - 1);
    songStrip_.setVisible(transportStrip_.isSongMode());
    channelRack_.setVisibleTrackCount(transportStrip_.trackCount());
    channelRack_.setSelectedTrack(selectedTrack_);
    inspectorPanel_.setTarget(selectedTrack_, transportStrip_.shownPage(), selectedStep_,
                              transportStrip_.trackCount());

    // Read persisted dimensions before setResizable/setSize because resized() writes them back.
    const int width = std::clamp(static_cast<int>(session.getProperty(session::kEditorWidth, 1280)), 1100, 1920);
    const int height = std::clamp(static_cast<int>(session.getProperty(session::kEditorHeight, 800)), 700, 1200);
    setResizable(true, true);
    setResizeLimits(1100, 700, 1920, 1200);
    setSize(width, height);

    timerCallback();
    startTimerHz(30);
}

OpenFruitAudioProcessorEditor::~OpenFruitAudioProcessorEditor() {
    stopTimer();
    juce::PopupMenu::dismissAllActiveMenus();
    setLookAndFeel(nullptr);
}

void OpenFruitAudioProcessorEditor::applyTheme(engine::Theme theme) {
    currentTheme_ = theme;
    const auto palette = getPalette(theme);
    lookAndFeel_.setPalette(palette);
    sendLookAndFeelChange();

    utilityBar_.setPalette(palette);
    transportStrip_.setPalette(palette);
    songStrip_.setPalette(palette);
    channelRack_.setPalette(palette);
    inspectorPanel_.setPalette(palette);
    presetBrowser_.setColours({ palette.background, palette.panel, palette.panelEdge,
                                palette.text, palette.textDim, palette.accentPrimary });

    const auto toolbarTheme = makeToolbarTheme(palette);
    hoverInfoBar_.setTheme(toolbarTheme);
    if (patchBrowser_ != nullptr)
        patchBrowser_->setTheme(toolbarTheme);
    if (settingsDialog_ != nullptr)
        settingsDialog_->setTheme(toolbarTheme);
    repaint();
}

void OpenFruitAudioProcessorEditor::selectTrack(int trackIdx) {
    const int count = transportStrip_.trackCount();
    selectedTrack_ = std::clamp(trackIdx, 0, count - 1);
    processor_.sessionState().setProperty(session::kSelectedTrack, selectedTrack_, nullptr);
    channelRack_.setSelectedTrack(selectedTrack_);
    inspectorPanel_.setTarget(selectedTrack_, transportStrip_.shownPage(), selectedStep_, count);
}

void OpenFruitAudioProcessorEditor::stepTrackSample(int trackIdx, int delta) {
    selectTrack(trackIdx);
    if (!processor_.stepSlotSample(selectedTrack_, delta))
        return;
    processor_.engine().stopTrack(selectedTrack_);
    processor_.engine().triggerTrack(selectedTrack_);
    channelRack_.updateFromEngine();
    inspectorPanel_.refreshFromState();
    utilityBar_.updateFromEngine();
}

void OpenFruitAudioProcessorEditor::selectStep(int trackIdx, int stepIdx) {
    const int count = transportStrip_.trackCount();
    selectedTrack_ = std::clamp(trackIdx, 0, count - 1);
    selectedStep_ = std::clamp(stepIdx, 0, engine::kStepsPerPage - 1);
    processor_.sessionState().setProperty(session::kSelectedTrack, selectedTrack_, nullptr);
    channelRack_.setSelectedStep(selectedTrack_, selectedStep_);
    inspectorPanel_.setTarget(selectedTrack_, transportStrip_.shownPage(), selectedStep_, count);
    inspectorPanel_.setTab(InspectorPanel::Tab::Step);
}

void OpenFruitAudioProcessorEditor::syncUiAfterStateChange() {
    const int themeIdx = juce::jlimit(0, 3, juce::roundToInt(processor_.midiCc().valueFor(params::kTheme)));
    const auto nextTheme = static_cast<engine::Theme>(themeIdx);
    if (nextTheme != currentTheme_)
        applyTheme(nextTheme);

    transportStrip_.updateFromParameters();
    songStrip_.updateFromEngine();
    const bool follow = transportStrip_.isSongMode() && processor_.engine().isPlaying()
        && static_cast<bool>(processor_.sessionState().getProperty(session::kFollowSong, false));
    channelRack_.setShownPage(transportStrip_.shownPage(), transportStrip_.playheadLive(), follow);
    channelRack_.setVisibleTrackCount(transportStrip_.trackCount());
    channelRack_.updateFromEngine();
    inspectorPanel_.setTarget(selectedTrack_, transportStrip_.shownPage(), selectedStep_,
                              transportStrip_.trackCount());
    utilityBar_.updateFromEngine();
}

void OpenFruitAudioProcessorEditor::timerCallback() {
    processor_.servicePendingMidiProgram();
    updateHoverInfo();

    const int themeIdx = juce::jlimit(0, 3, juce::roundToInt(processor_.midiCc().valueFor(params::kTheme)));
    const auto nextTheme = static_cast<engine::Theme>(themeIdx);
    if (nextTheme != currentTheme_)
        applyTheme(nextTheme);

    transportStrip_.updateFromParameters();
    songStrip_.updateFromEngine();
    registry_.refreshAll(processor_.apvts(), processor_.midiCc());
    utilityBar_.updateFromEngine();

    const bool follow = transportStrip_.isSongMode() && processor_.engine().isPlaying()
        && static_cast<bool>(processor_.sessionState().getProperty(session::kFollowSong, false));
    channelRack_.setShownPage(transportStrip_.shownPage(), transportStrip_.playheadLive(), follow);
    channelRack_.updateFromEngine();
    channelRack_.updatePlayheadAndMeters();
    inspectorPanel_.refreshFromState();
}

void OpenFruitAudioProcessorEditor::paint(juce::Graphics& g) {
    const auto& palette = lookAndFeel_.palette();
    g.fillAll(palette.background);
    g.setColour(palette.panelEdge);
    g.drawRect(getLocalBounds().toFloat(), 1.0f);
}

void OpenFruitAudioProcessorEditor::showPatternMenu(juce::Component& target, engine::Page page,
                                                    int firstTrack, int count) {
    const bool isRow = count == 1;
    juce::PopupMenu menu;
    menu.addItem(1, isRow ? "Copy row" : "Copy pattern");
    menu.addItem(2, isRow ? "Paste row" : "Paste pattern", static_cast<int>(clipboard_.size()) == count);
    menu.addItem(3, isRow ? "Clear row" : "Clear pattern");
    menu.addItem(4, "Shift left");
    menu.addItem(5, "Shift right");

    const bool isPageButton = !isRow;
    std::vector<float> pageValues;
    if (isPageButton) {
        menu.addSeparator();
        addThreeItemParamMenu(menu, processor_, params::kPage, pageValues, registry_.hasCopiedValue);
    }

    menu.setLookAndFeel(&lookAndFeel_);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target),
        [safeThis = juce::Component::SafePointer<OpenFruitAudioProcessorEditor>(this),
         safeTarget = juce::Component::SafePointer<juce::Component>(&target),
         page, firstTrack, count, isPageButton, values = std::move(pageValues)](int result) {
            if (safeThis == nullptr || result == 0)
                return;

            if (result == 1) {
                safeThis->clipboard_ = plugin::copyRows(safeThis->processor_.engine(), page, firstTrack, count);
                return;
            }

            if (result >= 2 && result <= 5) {
                constexpr std::array<plugin::RowsCommand, 4> commands {
                    plugin::RowsCommand::Paste,
                    plugin::RowsCommand::Clear,
                    plugin::RowsCommand::ShiftLeft,
                    plugin::RowsCommand::ShiftRight,
                };
                auto& engine = safeThis->processor_.engine();
                auto changes = plugin::rowsCommandChanges(engine, page, firstTrack, count,
                                                          commands[static_cast<size_t>(result - 2)],
                                                          safeThis->clipboard_);
                if (!changes.empty()) {
                    safeThis->processor_.performEdit(new plugin::StepEditAction(engine, std::move(changes)));
                    safeThis->channelRack_.updateFromEngine();
                    safeThis->inspectorPanel_.refreshFromState();
                    safeThis->utilityBar_.updateFromEngine();
                }
                return;
            }

            if (isPageButton && safeTarget != nullptr) {
                handleParamMenuResult(*safeTarget, safeThis->processor_, params::kPage,
                                      result, values, safeThis->registry_.hasCopiedValue);
            }
        });
}

void OpenFruitAudioProcessorEditor::togglePresetsPopover() {
    if (patchBrowser_ != nullptr)
        patchBrowser_->setVisible(false);
    if (settingsDialog_ != nullptr)
        settingsDialog_->setVisible(false);

    const bool show = !presetBrowser_.isVisible();
    presetBrowser_.setVisible(show);
    utilityBar_.setPresetPopupOpen(show);
    if (show) {
        presetBrowser_.refreshList();
        presetBrowser_.selectPreset(processor_.presetName());
        presetBrowser_.toFront(true);
    }
    resized();
}

void OpenFruitAudioProcessorEditor::togglePatchLibrary() {
    presetBrowser_.setVisible(false);
    utilityBar_.setPresetPopupOpen(false);
    if (settingsDialog_ != nullptr)
        settingsDialog_->setVisible(false);

    if (patchBrowser_ == nullptr) {
        ::suite::PatchBrowserComponent::Callbacks cb;
        cb.onLoadPatch = [this](const ::suite::PatchRecord& record) {
            processor_.loadPatchRecord(record);
            syncUiAfterStateChange();
            if (patchBrowser_ != nullptr)
                patchBrowser_->setCurrentPatchUri(record.uri, processor_.isPresetEdited());
        };
        cb.onAutoAudition = [this] { processor_.engine().triggerTrack(0, 0.9f, 0); };
        cb.onSavePatch = [this](const juce::String& name, const juce::String& bankId) {
            processor_.saveCurrentPatchToUserBank(name, bankId);
            utilityBar_.setPreset(processor_.presetName(), processor_.isPresetEdited());
            if (patchBrowser_ != nullptr)
                patchBrowser_->reload();
        };
        cb.onSavePatchAs = cb.onSavePatch;
        cb.onRevertPatch = [this] {
            processor_.revertToSavedPatch();
            syncUiAfterStateChange();
        };
        cb.onInitPatch = [this] {
            processor_.initPatch();
            syncUiAfterStateChange();
        };
        cb.onMutatePatch = [this](float amount) {
            processor_.mutateCurrentPatch(amount);
            syncUiAfterStateChange();
        };
        cb.onCopyPatch = [this] { processor_.copyPatchToClipboard(); };
        cb.onPastePatch = [this] {
            processor_.pastePatchFromClipboard();
            syncUiAfterStateChange();
        };
        cb.onImportFiles = [this] {
            fileChooser_ = std::make_unique<juce::FileChooser>(
                "Import openFruit Kits / Pack", juce::File(), "*.preset;*.xml;*.fxp;*.zip");
            const juce::Component::SafePointer<OpenFruitAudioProcessorEditor> safeThis(this);
            fileChooser_->launchAsync(
                juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                    | juce::FileBrowserComponent::canSelectMultipleItems,
                [safeThis](const juce::FileChooser& chooser) {
                    if (safeThis == nullptr)
                        return;
                    std::ranges::for_each(chooser.getResults(), [safeThis](const juce::File& file) {
                        safeThis->processor_.importPatchFile(file);
                    });
                    safeThis->syncUiAfterStateChange();
                    if (safeThis->patchBrowser_ != nullptr)
                        safeThis->patchBrowser_->reload();
                });
        };
        cb.onExportZip = [this] {
            fileChooser_ = std::make_unique<juce::FileChooser>(
                "Export openFruit Kit Pack (.zip)", juce::File(), "*.zip");
            const juce::Component::SafePointer<OpenFruitAudioProcessorEditor> safeThis(this);
            fileChooser_->launchAsync(
                juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [safeThis](const juce::FileChooser& chooser) {
                    if (safeThis == nullptr)
                        return;
                    const auto dest = chooser.getResult();
                    if (dest != juce::File())
                        safeThis->processor_.exportPatchPackZip(dest);
                });
        };
        cb.onCreateUserBank = [this](const juce::String& name) {
            processor_.createUserPatchBank(name);
            if (patchBrowser_ != nullptr)
                patchBrowser_->reload();
        };
        cb.onRenameUserBank = [this](const juce::String& id, const juce::String& name) {
            processor_.renameUserPatchBank(id, name);
            if (patchBrowser_ != nullptr)
                patchBrowser_->reload();
        };
        cb.onDuplicateUserBank = [this](const juce::String& id) {
            processor_.duplicateUserPatchBank(id);
            if (patchBrowser_ != nullptr)
                patchBrowser_->reload();
        };
        cb.onDeleteUserBank = [this](const juce::String& id) {
            processor_.deleteUserPatchBank(id);
            if (patchBrowser_ != nullptr)
                patchBrowser_->reload();
        };
        cb.onClose = [this] { resized(); };

        patchBrowser_ = std::make_unique<::suite::PatchBrowserComponent>(processor_.patchManager(), std::move(cb));
        patchBrowser_->setTheme(makeToolbarTheme(lookAndFeel_.palette()));
        addChildComponent(*patchBrowser_);
    }

    const bool show = !patchBrowser_->isVisible();
    if (show) {
        processor_.rebuildPatchManagerBanks();
        patchBrowser_->reload();
        patchBrowser_->setTheme(makeToolbarTheme(lookAndFeel_.palette()));
    }
    patchBrowser_->setVisible(show);
    if (show)
        patchBrowser_->toFront(true);
    resized();
}

void OpenFruitAudioProcessorEditor::toggleExtendedSettings() {
    presetBrowser_.setVisible(false);
    utilityBar_.setPresetPopupOpen(false);
    if (patchBrowser_ != nullptr)
        patchBrowser_->setVisible(false);

    if (settingsDialog_ == nullptr) {
        ::suite::HardwareRomInfo hw;
        hw.isHardwareEmulator = false;
        ::suite::ExtendedSettingsDialog::Callbacks cb;
        cb.onSettingsChanged = [this](const ::suite::ExtendedSettings& next) {
            processor_.applyExtendedSettings(next);
            hoverInfoBar_.setVisible(next.hoverBarEnabled);
            resized();
        };
        cb.onSaveCcProfile = [this](const juce::File& file) { processor_.midiCc().saveProfile(file); };
        cb.onLoadCcProfile = [this](const juce::File& file) { processor_.midiCc().loadProfile(file); };
        cb.onSaveDefaults = [this] { processor_.extendedSettings().saveDefaults("openFruit"); };
        cb.onClose = [this] { resized(); };

        // Hide the controls whose settings openFruit does not read.
        const ::suite::ExtendedSettingsCapabilities caps{ .showZeroLatency = false, .showQuality = false,
            .showSafetyBuffer = false, .showTurboMidi = false, .showMulticore = false, .showOpenGl = false,
            .showAftertouch = false, .showMpe = false, .showMacros = false, .showVoiceControls = false,
            .showVoiceSpread = false, .showAuthenticDac = false, .showQwerty = false, .showScrollWheel = false,
            .showTooltips = false, .showKeyboard = false, .showPostFxTab = false };
        settingsDialog_ = std::make_unique<::suite::ExtendedSettingsDialog>(
            processor_.extendedSettings(), &processor_.midiCc(), &processor_.mtsClient(),
            hw, std::move(cb), "openFruit", caps);
        settingsDialog_->setTheme(makeToolbarTheme(lookAndFeel_.palette()));
        addChildComponent(*settingsDialog_);
    }

    const bool show = !settingsDialog_->isVisible();
    if (show)
        settingsDialog_->setTheme(makeToolbarTheme(lookAndFeel_.palette()));
    settingsDialog_->setVisible(show);
    if (show)
        settingsDialog_->toFront(true);
    resized();
}

void OpenFruitAudioProcessorEditor::updateHoverInfo() {
    if (!hoverInfoBar_.isVisible())
        return;

    if (processor_.midiCc().isLearning()) {
        hoverInfoBar_.setInfo(processor_.midiCc().learningDisplayName(), {}, -1, false, true,
                              "Listening for incoming MIDI CC (Esc or click banner to cancel)");
        return;
    }

    auto* under = juce::Desktop::getInstance().getMainMouseSource().getComponentUnderMouse();
    if (under == nullptr || !isParentOf(under)) {
        hoverInfoBar_.clearInfo();
        return;
    }

    juce::String tip;
    if (auto* directTip = dynamic_cast<juce::SettableTooltipClient*>(under))
        tip = directTip->getTooltip();

    for (auto* comp = under; comp != nullptr && comp != this; comp = comp->getParentComponent()) {
        if (tip.isEmpty()) {
            if (auto* tc = dynamic_cast<juce::SettableTooltipClient*>(comp))
                tip = tc->getTooltip();
        }

        const auto id = comp->getComponentID();
        if (id.isNotEmpty()) {
            if (auto* param = processor_.apvts().getParameter(id)) {
                const float val = processor_.midiCc().valueFor(id);
                const auto formatted = param->getText(param->convertTo0to1(val), 48);
                const int cc = processor_.midiCc().assignment(id);
                const bool locked = processor_.isParamLocked(id);
                const bool learning = processor_.midiCc().isLearning(id);
                hoverInfoBar_.setInfo(param->getName(64), formatted, cc, locked, learning, tip);
                return;
            }
        }

        if (tip.isNotEmpty()) {
            auto title = comp->getTitle();
            if (title.isEmpty())
                title = comp->getName();
            hoverInfoBar_.setInfo(title, {}, -1, false, false, tip);
            return;
        }
    }

    hoverInfoBar_.clearInfo();
}

bool OpenFruitAudioProcessorEditor::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        if (processor_.midiCc().isLearning()) {
            processor_.midiCc().cancelLearn();
            return true;
        }
        if (auto* browser = channelRack_.activeBrowser(); browser != nullptr && browser->clearSearchIfNotEmpty())
            return true;
        if (presetBrowser_.isVisible() && presetBrowser_.clearSearchIfNotEmpty())
            return true;
        if (patchBrowser_ != nullptr && patchBrowser_->isVisible() && patchBrowser_->clearSearchIfNotEmpty())
            return true;

        bool closed = false;
        if (presetBrowser_.isVisible()) {
            presetBrowser_.setVisible(false);
            utilityBar_.setPresetPopupOpen(false);
            closed = true;
        }
        if (patchBrowser_ != nullptr && patchBrowser_->isVisible()) {
            patchBrowser_->setVisible(false);
            closed = true;
        }
        if (settingsDialog_ != nullptr && settingsDialog_->isVisible()) {
            settingsDialog_->setVisible(false);
            closed = true;
        }
        if (channelRack_.activeBrowser() != nullptr) {
            channelRack_.closeSampleBrowser();
            closed = true;
        }
        if (closed) {
            resized();
            return true;
        }
    }

    if (hasActiveTextEditor(*this))
        return false;

    if (key == juce::KeyPress::spaceKey) {
        processor_.engine().togglePlaying();
        transportStrip_.updateFromParameters();
        return true;
    }

    if (key.isKeyCode(juce::KeyPress::upKey)) {
        selectTrack(selectedTrack_ - 1);
        return true;
    }

    if (key.isKeyCode(juce::KeyPress::downKey)) {
        selectTrack(selectedTrack_ + 1);
        return true;
    }

    const bool overlayOpen = channelRack_.activeBrowser() != nullptr || presetBrowser_.isVisible()
        || (patchBrowser_ != nullptr && patchBrowser_->isVisible())
        || (settingsDialog_ != nullptr && settingsDialog_->isVisible());
    if (!overlayOpen && !key.getModifiers().isAnyModifierKeyDown()) {
        if (key.isKeyCode(juce::KeyPress::leftKey)) {
            stepTrackSample(selectedTrack_, -1);
            return true;
        }
        if (key.isKeyCode(juce::KeyPress::rightKey)) {
            stepTrackSample(selectedTrack_, 1);
            return true;
        }
    }

    if (processor_.undo().keyPressed(key)) {
        syncUiAfterStateChange();
        return true;
    }

    return false;
}

bool OpenFruitAudioProcessorEditor::isInterestedInFileDrag(const juce::StringArray& files) {
    return std::ranges::any_of(files, [](const juce::String& path) {
        const auto ext = juce::File(path).getFileExtension().toLowerCase();
        return ext == ".preset" || ext == ".xml" || ext == ".fxp" || ext == ".zip";
    });
}

void OpenFruitAudioProcessorEditor::filesDropped(const juce::StringArray& files, int, int) {
    for (const auto& path : files) {
        if (processor_.importPatchFile(juce::File(path))) {
            syncUiAfterStateChange();
            if (patchBrowser_ != nullptr)
                patchBrowser_->reload();
        }
    }
}

void OpenFruitAudioProcessorEditor::resized() {
    auto session = processor_.sessionState();
    session.setProperty(session::kEditorWidth, getWidth(), nullptr);
    session.setProperty(session::kEditorHeight, getHeight(), nullptr);

    auto area = getLocalBounds();
    utilityBar_.setBounds(area.removeFromTop(UtilityBar::kHeight));

    if (hoverInfoBar_.isVisible())
        hoverInfoBar_.setBounds(area.removeFromBottom(::suite::HoverInfoBar::kBarHeight));

    auto content = area.reduced(10, 6);
    transportStrip_.setBounds(content.removeFromTop(TransportStrip::kHeight));
    content.removeFromTop(6);

    if (songStrip_.isVisible()) {
        songStrip_.setBounds(content.removeFromTop(SongStrip::kHeight));
        content.removeFromTop(6);
    }

    inspectorPanel_.setBounds(content.removeFromRight(InspectorPanel::kWidth));
    content.removeFromRight(8);
    channelRack_.setBounds(content);

    if (presetBrowser_.isVisible()) {
        constexpr int popW = 340;
        constexpr int popH = 330;
        const auto anchor = utilityBar_.presetSelectorBounds();
        const int popX = std::clamp(anchor.getCentreX() - popW / 2, 10, getWidth() - popW - 10);
        const int popY = utilityBar_.getBottom() + 4;
        presetBrowser_.setBounds(popX, popY, popW, std::min(popH, getHeight() - popY - 10));
        presetBrowser_.toFront(false);
    }

    if (patchBrowser_ != nullptr && patchBrowser_->isVisible()) {
        patchBrowser_->setBounds(getLocalBounds().withTrimmedTop(utilityBar_.getBottom()).reduced(12));
        patchBrowser_->toFront(false);
    }

    if (settingsDialog_ != nullptr && settingsDialog_->isVisible()) {
        settingsDialog_->setBounds(getLocalBounds().withTrimmedTop(utilityBar_.getBottom()).reduced(16));
        settingsDialog_->toFront(false);
    }
}

} // namespace openfruit::editor
