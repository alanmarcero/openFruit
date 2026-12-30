#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "Editor/PluginEditor.h"
#include "Engine/PitchAnalyzer.h"
#include "Engine/ToneCache.h"
#include "Processor/PluginProcessor.h"

#include <algorithm>
#include <ranges>
#include <set>
#include <vector>

namespace {

using namespace openfruit::editor;

std::unique_ptr<OpenFruitAudioProcessorEditor> openEditor(OpenFruitAudioProcessor& processor) {
    auto editor = std::unique_ptr<OpenFruitAudioProcessorEditor>(
        static_cast<OpenFruitAudioProcessorEditor*>(processor.createEditor()));
    editor->refresh();
    return editor;
}

juce::Button* findButton(juce::Component& parent, const juce::String& text) {
    for (auto* child : parent.getChildren()) {
        if (!child->isVisible())
            continue;
        if (auto* button = dynamic_cast<juce::Button*>(child)) {
            if (button->getButtonText() == text || button->getTitle() == text)
                return button;
        }
        if (auto* found = findButton(*child, text))
            return found;
    }
    return nullptr;
}

template <typename Type>
Type* findVisible(juce::Component& parent, const juce::String& name = {}) {
    for (auto* child : parent.getChildren()) {
        if (!child->isVisible())
            continue;
        if (auto* match = dynamic_cast<Type*>(child)) {
            if (name.isEmpty() || child->getName() == name || child->getTitle() == name)
                return match;
        }
        if (auto* found = findVisible<Type>(*child, name))
            return found;
    }
    return nullptr;
}

juce::MouseEvent mouseAt(juce::Component& target, juce::ModifierKeys modifiers, int clicks = 1) {
    const auto position = target.getLocalBounds().getCentre().toFloat();
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), position, modifiers, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
             &target, &target, now, position, now, clicks, false };
}

void click(juce::Component& target, int clicks = 1,
           juce::ModifierKeys modifiers = juce::ModifierKeys::leftButtonModifier) {
    const auto event = mouseAt(target, modifiers, clicks);
    target.mouseDown(event);
    target.mouseUp(event);
    if (clicks == 2)
        target.mouseDoubleClick(event);
}

juce::Slider* findSliderWithTooltip(juce::Component& parent, const juce::String& prefix) {
    for (auto* child : parent.getChildren()) {
        if (!child->isVisible())
            continue;
        if (auto* slider = dynamic_cast<juce::Slider*>(child)) {
            if (slider->getTooltip().startsWith(prefix))
                return slider;
        }
        if (auto* found = findSliderWithTooltip(*child, prefix))
            return found;
    }
    return nullptr;
}

juce::String describe(juce::Component& component) {
    if (auto* button = dynamic_cast<juce::Button*>(&component)) {
        auto label = button->getButtonText();
        if (label.isEmpty())
            label = button->getTitle();
        return "button '" + label + "'";
    }
    if (component.getTitle().isNotEmpty())
        return component.getTitle();
    if (component.getName().isNotEmpty())
        return component.getName();
    return typeid(component).name();
}

void checkLayout(juce::Component& parent, juce::StringArray& problems) {
    juce::Array<juce::Component*> placed;
    for (auto* child : parent.getChildren()) {
        if (!child->isVisible())
            continue;
        if (auto* button = dynamic_cast<juce::Button*>(child)) {
            if (button->getWidth() < 24 || button->getHeight() < 24)
                problems.add(describe(*button) + " too small: " + juce::String(button->getWidth()) + "x"
                             + juce::String(button->getHeight()));
            if (button->getTooltip().isEmpty())
                problems.add(describe(*button) + " has no tooltip");
            if (button->getTitle().isEmpty())
                problems.add(describe(*button) + " has no accessibility title");
        }
        if (auto* slider = dynamic_cast<juce::Slider*>(child)) {
            if (slider->getSliderStyle() == juce::Slider::LinearHorizontal
                && slider->getWidth() - slider->getTextBoxWidth() < 48)
                problems.add(describe(*slider) + " has a short track");
            if (slider->getTooltip().isEmpty())
                problems.add(describe(*slider) + " has no tooltip");
            if (slider->getTitle().isEmpty())
                problems.add(describe(*slider) + " has no accessibility title");
        }
        if (auto* combo = dynamic_cast<juce::ComboBox*>(child)) {
            if (combo->getTooltip().isEmpty())
                problems.add(describe(*combo) + " has no tooltip");
            if (combo->getTitle().isEmpty())
                problems.add(describe(*combo) + " has no accessibility title");
        }
        const bool floatsAbove = dynamic_cast<juce::ResizableCornerComponent*>(child) != nullptr
            || dynamic_cast<juce::TooltipWindow*>(child) != nullptr
            || dynamic_cast<openfruit::suite::PresetBrowser*>(child) != nullptr;
        if (!floatsAbove) {
            if (!parent.getLocalBounds().contains(child->getBounds()))
                problems.add(describe(*child) + " clipped outside parent");
            for (auto* other : placed) {
                if (other->getBounds().intersects(child->getBounds()))
                    problems.add(describe(*child) + " overlaps " + describe(*other));
            }
            placed.add(child);
        }
        if (auto* viewport = dynamic_cast<juce::Viewport*>(child)) {
            if (auto* viewed = viewport->getViewedComponent())
                checkLayout(*viewed, problems);
            continue;
        }
        const bool ownsItsParts = dynamic_cast<juce::Button*>(child) != nullptr
            || dynamic_cast<juce::Slider*>(child) != nullptr
            || dynamic_cast<juce::ComboBox*>(child) != nullptr
            || dynamic_cast<juce::Label*>(child) != nullptr
            || dynamic_cast<juce::ListBox*>(child) != nullptr
            || dynamic_cast<juce::TextEditor*>(child) != nullptr;
        if (!ownsItsParts)
            checkLayout(*child, problems);
    }
}

void collectMenuIds(const juce::PopupMenu& menu, std::vector<int>& ids) {
    juce::PopupMenu::MenuItemIterator it(menu);
    while (it.next()) {
        const auto& item = it.getItem();
        if (item.itemID != 0 && !item.isSeparator)
            ids.push_back(item.itemID);
        if (item.subMenu != nullptr)
            collectMenuIds(*item.subMenu, ids);
    }
}

void checkControlTitles(const juce::Component& root, juce::StringArray& missing) {
    if (dynamic_cast<const juce::Slider*>(&root) != nullptr
        || dynamic_cast<const juce::ComboBox*>(&root) != nullptr
        || dynamic_cast<const juce::Button*>(&root) != nullptr) {
        if (root.getTitle().isEmpty())
            missing.add(typeid(root).name() + juce::String(": ") + root.getName());
    }
    if (dynamic_cast<const juce::Slider*>(&root) != nullptr)
        return;
    for (auto* child : root.getChildren())
        checkControlTitles(*child, missing);
}

void writeTestWav(const juce::File& file, double durationSeconds) {
    std::unique_ptr<juce::FileOutputStream> out(file.createOutputStream());
    REQUIRE(out != nullptr);
    constexpr uint32_t sampleRate = 44100;
    const uint32_t numSamples = static_cast<uint32_t>(sampleRate * durationSeconds);
    const uint32_t dataBytes = numSamples * 2;
    out->write("RIFF", 4);
    out->writeInt(static_cast<int>(36 + dataBytes));
    out->write("WAVEfmt ", 8);
    out->writeInt(16);
    out->writeShort(1);
    out->writeShort(1);
    out->writeInt(static_cast<int>(sampleRate));
    out->writeInt(static_cast<int>(sampleRate * 2));
    out->writeShort(2);
    out->writeShort(16);
    out->write("data", 4);
    out->writeInt(static_cast<int>(dataBytes));
    for (uint32_t i = 0; i < numSamples; ++i)
        out->writeShort(0);
    out->flush();
}

} // namespace

TEST_CASE("Editor controls stay apart and buttons stay large enough", "[editor][layout]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto [width, height, songMode] = GENERATE(table<int, int, bool>({
        { 1280, 800, false }, { 1100, 700, true }, { 1920, 1200, true }
    }));
    OpenFruitAudioProcessor processor;
    processor.apvts().getParameter(openfruit::params::kSongMode)->setValueNotifyingHost(songMode ? 1.0f : 0.0f);
    auto editor = openEditor(processor);
    editor->setSize(width, height);
    editor->refresh();

    juce::StringArray problems;
    checkLayout(*editor, problems);
    CHECK(problems.joinIntoString("\n").toStdString() == "");

    if (songMode) {
        auto* minusBtn = findButton(*editor, "-");
        auto* plusBtn = findButton(*editor, "+");
        REQUIRE(minusBtn != nullptr);
        REQUIRE(plusBtn != nullptr);
        CHECK(minusBtn->getWidth() >= 24);
        CHECK(minusBtn->getHeight() >= 24);
        CHECK(plusBtn->getWidth() >= 24);
        CHECK(plusBtn->getHeight() >= 24);
    }
}

TEST_CASE("Previous and next step through the kit list and wrap", "[editor][presets]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-step-kits");
    directory.deleteRecursively();
    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(directory);
    auto editor = openEditor(processor);
    const auto kits = processor.presets().list();
    REQUIRE(kits.size() >= 2);
    REQUIRE(kits[1].name == processor.presetName());

    click(*findButton(*editor, ">"));
    CHECK(processor.presetName() == kits[2].name);
    click(*findButton(*editor, "<"));
    click(*findButton(*editor, "<"));
    click(*findButton(*editor, "<"));
    CHECK(processor.presetName() == kits.back().name);
    directory.deleteRecursively();
}

TEST_CASE("A click selects a kit and a double-click loads it", "[editor][presets]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-click-kits");
    directory.deleteRecursively();
    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(directory);
    auto editor = openEditor(processor);

    click(*findButton(*editor, "Presets"));
    auto* list = findVisible<juce::ListBox>(*editor);
    REQUIRE(list != nullptr);
    auto* firstRow = list->getComponentAt(list->getRowPosition(0, true).getCentre());
    REQUIRE(firstRow != nullptr);

    click(*firstRow);
    CHECK(list->getSelectedRow() == 0);
    CHECK(processor.presetName() == "Citrus");
    click(*firstRow, 2);
    CHECK(processor.presetName() == processor.presets().list().front().name);
    directory.deleteRecursively();
}

TEST_CASE("Replacing or deleting a saved kit takes a second click", "[editor][presets]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-confirm-kits");
    directory.deleteRecursively();
    OpenFruitAudioProcessor processor;
    processor.presets().setDirectory(directory);
    auto editor = openEditor(processor);
    click(*findButton(*editor, "Presets"));

    auto* list = findVisible<juce::ListBox>(*editor);
    auto* browser = findVisible<openfruit::suite::PresetBrowser>(*editor);
    REQUIRE(browser != nullptr);
    auto* name = dynamic_cast<juce::TextEditor*>(browser->getChildComponent(1));
    REQUIRE(name != nullptr);
    name->setText("Room Kit");

    click(*findButton(*editor, "Save"));
    const auto file = directory.getChildFile("Room Kit.preset");
    REQUIRE(file.existsAsFile());
    click(*findButton(*editor, "Save"));
    REQUIRE(findButton(*editor, "Replace?") != nullptr);
    list->selectRow(0);
    CHECK(findButton(*editor, "Replace?") == nullptr);

    click(*findButton(*editor, "Save"));
    REQUIRE(findButton(*editor, "Replace?") != nullptr);
    click(*findButton(*editor, "Replace?"));
    CHECK(findButton(*editor, "Save") != nullptr);

    const int lastRow = list->getListBoxModel()->getNumRows() - 1;
    click(*list->getComponentAt(list->getRowPosition(lastRow, true).getCentre()));
    click(*findButton(*editor, "Delete"));
    REQUIRE(findButton(*editor, "Delete?") != nullptr);
    list->selectRow(0);
    CHECK(findButton(*editor, "Delete?") == nullptr);

    click(*list->getComponentAt(list->getRowPosition(lastRow, true).getCentre()));
    click(*findButton(*editor, "Delete"));
    CHECK(file.existsAsFile());
    click(*findButton(*editor, "Delete?"));
    CHECK_FALSE(file.existsAsFile());
    directory.deleteRecursively();
}

TEST_CASE("The wheel scrolls the grid unless Alt or Cmd is held", "[editor][wheel]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto* tracks = processor.apvts().getParameter(openfruit::params::kTrackCount);
    tracks->setValueNotifyingHost(tracks->convertTo0to1(3.0f));
    auto editor = openEditor(processor);
    editor->setSize(1280, 700);
    editor->refresh();
    auto* viewport = findVisible<juce::Viewport>(*editor);
    auto* pad = findVisible<StepPad>(*editor);
    REQUIRE(viewport != nullptr);
    REQUIRE(pad != nullptr);
    const auto before = processor.engine().step(0, openfruit::engine::Page::A, 0);
    REQUIRE(before.active);

    pad->mouseWheelMove(mouseAt(*pad, {}), { 0.0f, -0.5f, false, false, false });
    CHECK(viewport->getViewPositionY() > 0);
    CHECK(processor.engine().step(0, openfruit::engine::Page::A, 0) == before);

    pad->mouseWheelMove(mouseAt(*pad, juce::ModifierKeys::altModifier), { 0.0f, 0.5f, false, false, false });
    CHECK(processor.engine().step(0, openfruit::engine::Page::A, 0).semitoneOffset == 1);
}

TEST_CASE("The editor reopens at its saved size", "[editor][session]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    openEditor(processor)->setSize(1400, 900);
    juce::MemoryBlock session;
    processor.getStateInformation(session);

    OpenFruitAudioProcessor restored;
    restored.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    auto editor = openEditor(restored);
    CHECK(editor->getWidth() == 1400);
    CHECK(editor->getHeight() == 900);
}

TEST_CASE("Envelope sliders give short times more travel", "[editor][layout]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    auto* inspector = findVisible<InspectorPanel>(*editor);
    REQUIRE(inspector != nullptr);

    auto* attackKnob = findSliderWithTooltip(*inspector, "Attack");
    REQUIRE(attackKnob != nullptr);

    juce::Slider linearAttack;
    juce::AudioProcessorValueTreeState::SliderAttachment attachment(
        processor.apvts(), openfruit::params::trackId(openfruit::params::TrackParam::Attack, 0), linearAttack);
    CHECK(attackKnob->valueToProportionOfLength(0.2) > 0.3);
    CHECK(linearAttack.valueToProportionOfLength(0.2) < 0.05);
}

TEST_CASE("Dragging across a row paints pads as one undo step", "[editor][paint]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    auto* pad = findVisible<StepPad>(*editor, "Track 3 step 1");
    REQUIRE(pad != nullptr);
    const auto down = mouseAt(*pad, juce::ModifierKeys::leftButtonModifier);
    const auto across = down.withNewPosition(juce::Point<float>(static_cast<float>(pad->getWidth()) * 3.8f, down.position.y));

    pad->mouseDown(down);
    pad->mouseDrag(across);
    pad->mouseUp(across);
    const auto& engine = processor.engine();
    CHECK(engine.step(2, openfruit::engine::Page::A, 0).active);
    CHECK(engine.step(2, openfruit::engine::Page::A, 3).active);
    CHECK_FALSE(engine.step(2, openfruit::engine::Page::A, 4).active);

    processor.undo().undo();
    CHECK_FALSE(engine.step(2, openfruit::engine::Page::A, 0).active);
    CHECK_FALSE(engine.step(2, openfruit::engine::Page::A, 3).active);
}

TEST_CASE("Each pad describes and draws its own step settings", "[editor][pads]") {
    juce::ScopedJuceInitialiser_GUI gui;
    StepPad pad(0, 4);
    pad.setSize(48, 60);
    openfruit::engine::StepData full;
    full.active = true;
    pad.setStepData(full);
    const auto fullImage = pad.createComponentSnapshot(pad.getLocalBounds());

    openfruit::engine::StepData never = full;
    never.probability = 0.0f;
    never.ratchets = 3;
    never.reverse = true;
    pad.setStepData(never);
    const auto neverImage = pad.createComponentSnapshot(pad.getLocalBounds());

    CHECK(pad.getTooltip().startsWith("Step 5: velocity 85%, 0% chance, 3 ratchets, reversed."));
    CHECK(neverImage.getPixelAt(10, 30) != fullImage.getPixelAt(10, 30));
}

TEST_CASE("Muted and solo-silenced rows dim their pads", "[editor][mute]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    auto& state = processor.apvts();
    const auto padAlpha = [&](int track) {
        editor->refresh();
        return findVisible<StepPad>(*editor, "Track " + juce::String(track) + " step 1")->getAlpha();
    };
    REQUIRE(padAlpha(1) < 0.5f);
    state.getParameter(openfruit::params::trackId(openfruit::params::TrackParam::Mode, 0))->setValueNotifyingHost(0.0f);
    state.getParameter(openfruit::params::trackId(openfruit::params::TrackParam::Mode, 1))->setValueNotifyingHost(0.0f);
    REQUIRE(padAlpha(1) == 1.0f);

    state.getParameter(openfruit::params::trackId(openfruit::params::TrackParam::Mute, 0))->setValueNotifyingHost(1.0f);
    CHECK(padAlpha(1) < 0.5f);
    state.getParameter(openfruit::params::trackId(openfruit::params::TrackParam::Mute, 0))->setValueNotifyingHost(0.0f);
    state.getParameter(openfruit::params::trackId(openfruit::params::TrackParam::Solo, 1))->setValueNotifyingHost(1.0f);
    CHECK(padAlpha(1) < 0.5f);
    CHECK(padAlpha(2) == 1.0f);
}

TEST_CASE("Follow shows the playing page and the playhead dims elsewhere", "[editor][song]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto& state = processor.apvts();
    state.getParameter(openfruit::params::kSongMode)->setValueNotifyingHost(1.0f);
    auto* firstPage = state.getParameter(openfruit::params::sectionId(openfruit::params::SectionParam::Page, 0));
    firstPage->setValueNotifyingHost(firstPage->convertTo0to1(2.0f));
    auto& engine = processor.engine();
    engine.prepare(48000.0, 480);
    engine.setPlaying(true);
    std::vector<float> left(480), right(480);
    engine.process(left.data(), right.data(), 480, { 120.0, 0.5, true });

    auto editor = openEditor(processor);
    auto* transport = findVisible<TransportStrip>(*editor);
    REQUIRE(transport != nullptr);
    CHECK(transport->shownPage() == openfruit::engine::Page::A);
    CHECK_FALSE(transport->playheadLive());

    processor.sessionState().setProperty(openfruit::session::kFollowSong, true, nullptr);
    editor->refresh();
    CHECK(transport->shownPage() == openfruit::engine::Page::C);
    CHECK(transport->playheadLive());
}

TEST_CASE("Sample browser sorts unanalysed files last and filters by search", "[editor][browser]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-browser-sort");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());
    const auto kickWav = dir.getChildFile("kick_short.wav");
    const auto snareWav = dir.getChildFile("snare_unanalysed.wav");
    writeTestWav(kickWav, 0.1);
    writeTestWav(snareWav, 0.3);

    OpenFruitAudioProcessor processor;
    const auto previousFolder = processor.sampleFolder();
    const auto stamp = openfruit::engine::fileStamp(kickWav.getFullPathName().toStdString());
    REQUIRE(stamp.has_value());
    openfruit::engine::ToneAnalysis cachedTone;
    cachedTone.durationSeconds = 0.1;
    cachedTone.hasClearTone = true;
    cachedTone.midiNote = 36;
    cachedTone.noteName = "C2";
    processor.toneCache().put(kickWav.getFullPathName().toStdString(), *stamp, cachedTone);

    auto editor = openEditor(processor);
    editor->openSampleBrowser(0, dir);
    auto* browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);
    REQUIRE(browser->getNumRows() == 2);

    auto* table = findVisible<juce::TableListBox>(*browser);
    REQUIRE(table != nullptr);
    table->selectRow(0);
    REQUIRE(processor.engine().auditionSample(0) != nullptr);
    CHECK(processor.engine().auditionSample(0)->name == "kick_short");

    auto* search = findVisible<juce::TextEditor>(*browser);
    REQUIRE(search != nullptr);
    search->setText("snare", false);
    if (search->onTextChange)
        search->onTextChange();
    CHECK(browser->getNumRows() == 1);

    processor.setSampleFolder(previousFolder);
    dir.deleteRecursively();
}

TEST_CASE("Sample browser filters by root tone in any octave", "[editor][browser]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-browser-tone");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());

    OpenFruitAudioProcessor processor;
    const auto previousFolder = processor.sampleFolder();
    const auto cacheTone = [&](const juce::String& fileName, int midiNote, bool clear) {
        const auto wav = dir.getChildFile(fileName);
        writeTestWav(wav, 0.1);
        const auto stamp = openfruit::engine::fileStamp(wav.getFullPathName().toStdString());
        REQUIRE(stamp.has_value());
        openfruit::engine::ToneAnalysis tone;
        tone.durationSeconds = 0.1;
        tone.hasClearTone = clear;
        tone.midiNote = midiNote;
        tone.noteName = openfruit::engine::midiNoteName(midiNote);
        processor.toneCache().put(wav.getFullPathName().toStdString(), *stamp, tone);
    };
    cacheTone("bass_e1.wav", 28, true);
    cacheTone("lead_e4.wav", 64, false);
    cacheTone("kick_c2.wav", 36, true);
    writeTestWav(dir.getChildFile("snare_unanalysed.wav"), 0.1);

    auto editor = openEditor(processor);
    editor->openSampleBrowser(0, dir);
    auto* browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);
    REQUIRE(browser->getNumRows() == 4);

    auto* toneBox = findVisible<juce::ComboBox>(*browser, "Tone filter");
    REQUIRE(toneBox != nullptr);
    CHECK(toneBox->getItemText(5) == "E");
    toneBox->setSelectedId(6, juce::sendNotificationSync);
    CHECK(browser->getNumRows() == 2);

    auto* search = findVisible<juce::TextEditor>(*browser);
    REQUIRE(search != nullptr);
    search->setText("lead", false);
    if (search->onTextChange)
        search->onTextChange();
    CHECK(browser->getNumRows() == 1);

    toneBox->setSelectedId(1, juce::sendNotificationSync);
    CHECK(browser->getNumRows() == 1);
    search->setText({}, false);
    if (search->onTextChange)
        search->onTextChange();
    CHECK(browser->getNumRows() == 4);

    processor.setSampleFolder(previousFolder);
    dir.deleteRecursively();
}

TEST_CASE("Sample browser closes on Esc without replacing the track sample", "[editor][browser]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-browser-esc");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());
    writeTestWav(dir.getChildFile("kick_short.wav"), 0.1);

    OpenFruitAudioProcessor processor;
    const auto previousFolder = processor.sampleFolder();
    auto editor = openEditor(processor);
    editor->openSampleBrowser(0, dir);
    auto* browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);

    const auto originalSample = processor.engine().sample(0);
    CHECK(browser->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    CHECK(findVisible<SampleBrowserModal>(*editor) == nullptr);
    CHECK(processor.engine().sample(0) == originalSample);

    processor.setSampleFolder(previousFolder);
    dir.deleteRecursively();
}

TEST_CASE("Sample browser remembers its folder and loads on Enter", "[editor][browser]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-browser-enter");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());
    const auto kickWav = dir.getChildFile("kick_short.wav");
    writeTestWav(kickWav, 0.1);

    OpenFruitAudioProcessor processor;
    const auto previousFolder = processor.sampleFolder();
    if (const auto stamp = openfruit::engine::fileStamp(kickWav.getFullPathName().toStdString())) {
        openfruit::engine::ToneAnalysis cachedTone;
        cachedTone.durationSeconds = 0.1;
        processor.toneCache().put(kickWav.getFullPathName().toStdString(), *stamp, cachedTone);
    }

    openEditor(processor)->openSampleBrowser(0, dir);

    auto editor = openEditor(processor);
    editor->openSampleBrowser(0);
    auto* browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);
    REQUIRE(browser->getNumRows() == 1);

    auto* table = findVisible<juce::TableListBox>(*browser);
    REQUIRE(table != nullptr);
    table->selectRow(0);
    CHECK(browser->keyPressed(juce::KeyPress(juce::KeyPress::returnKey)));
    CHECK(findVisible<SampleBrowserModal>(*editor) == nullptr);
    const auto loaded = processor.engine().sample(0);
    REQUIRE(loaded != nullptr);
    CHECK(loaded->name == "kick_short");
    CHECK(processor.isPresetEdited());

    processor.setSampleFolder(previousFolder);
    dir.deleteRecursively();
}

TEST_CASE("Follow and page changes keep sample browser open", "[editor][browser][fix10]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-browser-stay");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());

    OpenFruitAudioProcessor processor;
    const auto previousFolder = processor.sampleFolder();
    auto editor = openEditor(processor);
    editor->openSampleBrowser(0, dir);
    REQUIRE(findVisible<SampleBrowserModal>(*editor) != nullptr);

    click(*findButton(*editor, "Pattern B"));
    editor->refresh();
    CHECK(findVisible<SampleBrowserModal>(*editor) != nullptr);

    processor.apvts().getParameter(openfruit::params::kSongMode)->setValueNotifyingHost(1.0f);
    processor.sessionState().setProperty(openfruit::session::kFollowSong, true, nullptr);
    editor->refresh();
    CHECK(findVisible<SampleBrowserModal>(*editor) != nullptr);

    processor.setSampleFolder(previousFolder);
    dir.deleteRecursively();
}

TEST_CASE("Track lanes accept dropped audio files", "[editor][dnd]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-dnd-test");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());
    const auto wav = dir.getChildFile("dropped_hat.wav");
    writeTestWav(wav, 0.15);

    OpenFruitAudioProcessor processor;
    REQUIRE_FALSE(processor.isPresetEdited());
    auto editor = openEditor(processor);
    auto* row = findVisible<TrackRow>(*editor);
    REQUIRE(row != nullptr);

    CHECK_FALSE(row->isInterestedInFileDrag(juce::StringArray { dir.getChildFile("notes.txt").getFullPathName() }));
    CHECK(row->isInterestedInFileDrag(juce::StringArray { wav.getFullPathName() }));
    row->filesDropped(juce::StringArray { wav.getFullPathName() }, 10, 10);

    const auto loaded = processor.engine().sample(row->trackIndex());
    REQUIRE(loaded != nullptr);
    CHECK(loaded->name == "dropped_hat");
    CHECK(processor.isPresetEdited());
    dir.deleteRecursively();
}

TEST_CASE("Every slider, combo box, and button sets a screen-reader title", "[editor][a11y]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);

    juce::StringArray missing;
    checkControlTitles(*editor, missing);

    click(*findButton(*editor, "STEP"));
    checkControlTitles(*editor, missing);
    click(*findButton(*editor, "TRACK"));

    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-a11y-test");
    dir.createDirectory();
    const auto previousFolder = processor.sampleFolder();
    editor->openSampleBrowser(0, dir);
    checkControlTitles(*editor, missing);
    processor.setSampleFolder(previousFolder);
    dir.deleteRecursively();

    CHECK(missing.joinIntoString("\n").toStdString() == "");
}

TEST_CASE("Right-click selects a step and opens the Step tab", "[editor][inspector]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    auto* inspector = findVisible<InspectorPanel>(*editor);
    REQUIRE(inspector != nullptr);
    REQUIRE(inspector->activeTab() == InspectorPanel::Tab::Track);

    auto* pad = findVisible<StepPad>(*editor, "Track 3 step 5");
    REQUIRE(pad != nullptr);
    click(*pad, 1, juce::ModifierKeys::rightButtonModifier);

    CHECK(inspector->activeTab() == InspectorPanel::Tab::Step);
    CHECK(inspector->selectedTrack() == 2);
    CHECK(inspector->selectedStep() == 4);
}

TEST_CASE("Step inspector edits undo", "[editor][inspector][undo]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    auto* pad = findVisible<StepPad>(*editor, "Track 2 step 3");
    REQUIRE(pad != nullptr);
    click(*pad, 1, juce::ModifierKeys::rightButtonModifier);

    const auto before = processor.engine().step(1, openfruit::engine::Page::A, 2);
    REQUIRE_FALSE(before.reverse);
    auto* undoBtn = findButton(*editor, "Undo");
    auto* redoBtn = findButton(*editor, "Redo");
    REQUIRE(undoBtn != nullptr);
    REQUIRE(redoBtn != nullptr);
    CHECK_FALSE(undoBtn->isEnabled());
    CHECK_FALSE(redoBtn->isEnabled());

    auto* revBtn = findButton(*editor, "Reverse");
    REQUIRE(revBtn != nullptr);
    click(*revBtn);
    CHECK(processor.engine().step(1, openfruit::engine::Page::A, 2).reverse);
    CHECK(undoBtn->isEnabled());
    CHECK_FALSE(redoBtn->isEnabled());

    click(*undoBtn);
    CHECK_FALSE(processor.engine().step(1, openfruit::engine::Page::A, 2).reverse);
    CHECK_FALSE(undoBtn->isEnabled());
    CHECK(redoBtn->isEnabled());

    click(*redoBtn);
    CHECK(processor.engine().step(1, openfruit::engine::Page::A, 2).reverse);
    CHECK(undoBtn->isEnabled());
    CHECK_FALSE(redoBtn->isEnabled());
}

TEST_CASE("Parameter menu has three top-level items", "[editor][menus]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;

    juce::PopupMenu menu;
    std::vector<float> paramValues;
    addThreeItemParamMenu(menu, processor, openfruit::params::kSwing, paramValues, false);
    CHECK(menu.getNumItems() == 4);
    bool hasLearn = false;
    juce::PopupMenu::MenuItemIterator it(menu);
    while (it.next()) { if (it.getItem().text == "MIDI Learn") hasLearn = true; }
    CHECK(hasLearn);
}

TEST_CASE("Pattern and parameter menu ids never collide", "[editor][menus]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;

    juce::PopupMenu menu;
    menu.addItem(1, "Copy pattern");
    menu.addItem(2, "Paste pattern");
    menu.addItem(3, "Clear pattern");
    menu.addItem(4, "Shift left");
    menu.addItem(5, "Shift right");
    menu.addSeparator();
    std::vector<float> values;
    addThreeItemParamMenu(menu, processor, openfruit::params::kPage, values, false);

    CHECK(menu.getNumItems() == 9);
    std::vector<int> ids;
    collectMenuIds(menu, ids);
    const std::set<int> uniqueIds(ids.begin(), ids.end());
    CHECK(ids.size() == uniqueIds.size());
}

TEST_CASE("Space toggles playback", "[editor][keyboard]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    REQUIRE_FALSE(processor.engine().isPlaying());

    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)));
    CHECK(processor.engine().isPlaying());
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)));
    CHECK_FALSE(processor.engine().isPlaying());
}

TEST_CASE("Up and Down keys move selected track", "[editor][keyboard]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    auto* inspector = findVisible<InspectorPanel>(*editor);
    REQUIRE(inspector != nullptr);
    CHECK(inspector->selectedTrack() == 0);

    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    CHECK(inspector->selectedTrack() == 1);
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
    CHECK(inspector->selectedTrack() == 0);
}

TEST_CASE("Esc closes open overlays", "[editor][keyboard][overlays]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);

    click(*findButton(*editor, "Presets"));
    REQUIRE(findVisible<openfruit::suite::PresetBrowser>(*editor) != nullptr);
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    CHECK(findVisible<openfruit::suite::PresetBrowser>(*editor) == nullptr);

    click(*findButton(*editor, "Library"));
    REQUIRE(findVisible<::suite::PatchBrowserComponent>(*editor) != nullptr);
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    CHECK(findVisible<::suite::PatchBrowserComponent>(*editor) == nullptr);

    click(*findButton(*editor, "Setup"));
    REQUIRE(findVisible<::suite::ExtendedSettingsDialog>(*editor) != nullptr);
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    CHECK(findVisible<::suite::ExtendedSettingsDialog>(*editor) == nullptr);
}

TEST_CASE("Sixteen tracks in song mode fit at minimum editor size", "[editor][layout]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    processor.apvts().getParameter(openfruit::params::kSongMode)->setValueNotifyingHost(1.0f);
    auto* tracks = processor.apvts().getParameter(openfruit::params::kTrackCount);
    tracks->setValueNotifyingHost(tracks->convertTo0to1(3.0f));

    auto editor = openEditor(processor);
    editor->setSize(1100, 700);
    editor->refresh();

    juce::StringArray problems;
    checkLayout(*editor, problems);
    CHECK(problems.joinIntoString("\n").toStdString() == "");

    auto* viewport = findVisible<juce::Viewport>(*editor);
    REQUIRE(viewport != nullptr);
    CHECK(viewport->getVerticalScrollBar().isVisible());
}

TEST_CASE("Track inspector Key and Root controls bind per track", "[editor][inspector][pitch]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);

    auto* keyBox = findVisible<juce::ComboBox>(*editor, "Target key");
    auto* rootBox = findVisible<juce::ComboBox>(*editor, "Root note");
    REQUIRE(keyBox != nullptr);
    REQUIRE(rootBox != nullptr);
    CHECK(keyBox->getText() == "Off");
    CHECK(rootBox->getText() == "Auto");

    keyBox->setSelectedId(7, juce::sendNotificationSync); // F
    rootBox->setSelectedId(62, juce::sendNotificationSync); // C4 (id = midiNote + 2)
    CHECK(processor.apvts().getRawParameterValue(openfruit::params::trackId(openfruit::params::TrackParam::TargetKey, 0))->load() == 6.0f);
    CHECK(processor.apvts().getRawParameterValue(openfruit::params::trackId(openfruit::params::TrackParam::RootNote, 0))->load() == 60.0f);

    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    CHECK(keyBox->getText() == "Off");
    CHECK(rootBox->getText() == "Auto");

    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
    CHECK(keyBox->getText() == "F");
    CHECK(rootBox->getText() == "C4");
}

TEST_CASE("Extended Settings hides buttons that have no callback", "[suite][settings]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto visibleButtons = [](const ::suite::ExtendedSettingsDialog::Callbacks& callbacks) {
        ::suite::ExtendedSettingsDialog dialog({}, nullptr, nullptr, {}, callbacks);
        juce::StringArray texts;
        const auto visit = [&texts](auto&& self, juce::Component& parent) -> void {
            for (auto* child : parent.getChildren()) {
                if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr && button->isVisible())
                    texts.add(button->getButtonText());
                self(self, *child);
            }
        };
        for (auto* child : dialog.getChildren())
            if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(child))
                for (int index = 0; index < tabs->getNumTabs(); ++index) visit(visit, *tabs->getTabContentComponent(index));
        return texts;
    };
    const auto none = visibleButtons({});
    for (const char* text : { "Load Scala (.scl)...", "Load Keyboard Map (.kbm)...", "Load AnaMark (.tun)...",
                              "Reset to 12-TET", "Save CC Profile", "Load CC Profile" }) {
        CAPTURE(text);
        CHECK_FALSE(none.contains(text));
    }
    ::suite::ExtendedSettingsDialog::Callbacks callbacks;
    callbacks.onResetTuning = [] {};
    callbacks.onLoadCcProfile = [](const juce::File&) {};
    const auto some = visibleButtons(callbacks);
    CHECK(some.contains("Reset to 12-TET"));
    CHECK(some.contains("Load CC Profile"));
}

TEST_CASE("The Guide tab names only file types the editor accepts", "[suite][settings]") {
    juce::ScopedJuceInitialiser_GUI gui;
    ::suite::ExtendedSettingsDialog dialog({}, nullptr, nullptr, {}, {});
    juce::String guide;
    for (auto* child : dialog.getChildren())
        if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(child))
            for (auto* text : tabs->getTabContentComponent(tabs->getNumTabs() - 1)->getChildren())
                if (auto* box = dynamic_cast<juce::TextEditor*>(text)) guide = box->getText();
    REQUIRE(guide.contains("Drag & Drop"));
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    auto* target = dynamic_cast<juce::FileDragAndDropTarget*>(editor.get());
    REQUIRE(target != nullptr);
    juce::StringArray words;
    words.addTokens(guide, " ,\n", "");
    int types = 0;
    for (const auto& word : words) {
        if (!word.startsWithChar('.') || word.length() < 2) continue;
        CAPTURE(word);
        CHECK(target->isInterestedInFileDrag({ "/tmp/sound" + word }));
        ++types;
    }
    CHECK(types >= 3);
}

TEST_CASE("Extended Settings shows only the settings openFruit reads", "[suite][settings]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    auto* bar = findVisible<UtilityBar>(*editor);
    REQUIRE(bar != nullptr);
    bar->onShowSettings();
    auto* dialog = findVisible<::suite::ExtendedSettingsDialog>(*editor);
    REQUIRE(dialog != nullptr);
    juce::StringArray shown;
    for (auto* child : dialog->getChildren())
        if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(child)) {
            shown.addArray(tabs->getTabNames());
            for (int tab = 0; tab < tabs->getNumTabs(); ++tab)
                for (auto* control : tabs->getTabContentComponent(tab)->getChildren()) {
                    if (!control->isVisible()) continue;
                    if (auto* button = dynamic_cast<juce::Button*>(control)) shown.add(button->getButtonText());
                    if (auto* label = dynamic_cast<juce::Label*>(control)) shown.add(label->getText());
                }
        }
    REQUIRE(shown.contains("Velocity Curve:"));
    REQUIRE(shown.contains("Show Docked Bottom Hover Parameter Bar"));
    for (const char* unread : {
             "Zero-Latency Mode (0-sample lookahead)",
             "Realtime Quality:",
             "Offline Render Quality:",
             "HW Safety Buffer:",
             "Turbo MIDI (vs Authentic 31.25 kbps UART)",
             "CPU Multicore Processing",
             "OpenGL UI Acceleration (restart editor)",
             "Aftertouch Curve:",
             "Enable MPE (Per-Note Bend / Slide CC74 / Pressure)",
             "Assignable Macros (1-8):",
             "Polyphony Limit (0=Def):",
             "Vintage Drift:",
             "Voice Steal Priority:",
             "Mono Note Priority:",
             "Stereo Voice Spread:",
             "Authentic Hardware DAC Character",
             "Capture QWERTY Computer Keyboard (off by default in DAW)",
             "Enable Mouse Scroll-Wheel on Knobs",
             "Show Tooltips",
             "Show On-Screen Keyboard",
             "Post-FX" }) {
        CAPTURE(unread);
        CHECK_FALSE(shown.contains(unread));
    }
}

TEST_CASE("Missing samples show MISSING badges in the rack and inspector", "[editor][samples][missing]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    processor.loadSample(0, openfruit::engine::makeMissingSample("/nonexistent/lost_kick.wav"));
    auto editor = openEditor(processor);

    auto* row = findVisible<TrackRow>(*editor);
    REQUIRE(row != nullptr);
    auto* padBtn = findVisible<SamplePadButton>(*row);
    REQUIRE(padBtn != nullptr);
    CHECK(padBtn->isMissing());
    CHECK(padBtn->noteBadge() == "MISSING");

    auto* inspector = findVisible<InspectorPanel>(*editor);
    REQUIRE(inspector != nullptr);
    auto* wave = findVisible<WaveformView>(*inspector, "Track waveform");
    REQUIRE(wave != nullptr);
    CHECK(wave->isMissing());
    CHECK(wave->overlayBadge() == "MISSING");
}

TEST_CASE("Inspector panel loads audio files dropped onto the selected track", "[editor][inspector][dnd]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-inspector-dnd");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());
    const auto wav = dir.getChildFile("dropped_clap.wav");
    writeTestWav(wav, 0.12);

    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    editor->selectTrack(2);
    auto* inspector = findVisible<InspectorPanel>(*editor);
    REQUIRE(inspector != nullptr);

    CHECK_FALSE(inspector->isInterestedInFileDrag({ dir.getChildFile("readme.txt").getFullPathName() }));
    CHECK(inspector->isInterestedInFileDrag({ wav.getFullPathName() }));
    inspector->filesDropped({ wav.getFullPathName() }, 20, 20);

    const auto loaded = processor.engine().sample(2);
    REQUIRE(loaded != nullptr);
    CHECK(loaded->isLoaded);
    CHECK(loaded->name == "dropped_clap");
    dir.deleteRecursively();
}

TEST_CASE("Sample browser Esc clears search before closing and file drops clear active filters", "[editor][browser]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-browser-filter-esc");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());
    const auto kick = dir.getChildFile("alpha_kick.wav");
    const auto snare = dir.getChildFile("beta_snare.wav");
    writeTestWav(kick, 0.10);
    writeTestWav(snare, 0.12);

    OpenFruitAudioProcessor processor;
    const auto previousFolder = processor.sampleFolder();
    auto editor = openEditor(processor);
    auto* modal = editor->openSampleBrowser(0, dir);
    REQUIRE(modal != nullptr);
    REQUIRE(modal->getNumRows() == 2);

    auto* search = findVisible<juce::TextEditor>(*modal, "Search samples");
    REQUIRE(search != nullptr);
    search->setText("zzz", false);
    if (search->onTextChange)
        search->onTextChange();
    CHECK(modal->getNumRows() == 0);

    modal->filesDropped({ dir.getChildFile("notes.txt").getFullPathName(), snare.getFullPathName() }, 10, 10);
    CHECK(search->getText().isEmpty());
    CHECK(modal->getNumRows() == 2);

    search->setText("alpha", false);
    if (search->onTextChange)
        search->onTextChange();
    CHECK(modal->getNumRows() == 1);
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    CHECK(findVisible<SampleBrowserModal>(*editor) != nullptr);
    CHECK(search->getText().isEmpty());
    CHECK(modal->getNumRows() == 2);

    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    CHECK(findVisible<SampleBrowserModal>(*editor) == nullptr);

    processor.setSampleFolder(previousFolder);
    dir.deleteRecursively();
}

TEST_CASE("Alt-click inspects a step without toggling and middle-click leaves steps unchanged", "[editor][steps]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    auto* pad = findVisible<StepPad>(*editor, "Track 2 step 2");
    REQUIRE(pad != nullptr);
    const bool initialActive = processor.engine().step(1, openfruit::engine::Page::A, 1).active;

    click(*pad, 1, juce::ModifierKeys::middleButtonModifier);
    CHECK(processor.engine().step(1, openfruit::engine::Page::A, 1).active == initialActive);

    click(*pad, 1, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier);
    CHECK(processor.engine().step(1, openfruit::engine::Page::A, 1).active == initialActive);
    auto* inspector = findVisible<InspectorPanel>(*editor);
    REQUIRE(inspector != nullptr);
    CHECK(inspector->activeTab() == InspectorPanel::Tab::Step);
    CHECK(inspector->selectedTrack() == 1);
    CHECK(inspector->selectedStep() == 1);
}

TEST_CASE("Right-click and Alt-click never activate toolbar buttons or unbound Patch Library actions", "[editor][mouse]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);

    auto* playBtn = findButton(*editor, "Play");
    auto* libBtn = findButton(*editor, "Library");
    REQUIRE(playBtn != nullptr);
    REQUIRE(libBtn != nullptr);

    click(*playBtn, 1, juce::ModifierKeys::rightButtonModifier);
    click(*playBtn, 1, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier);
    CHECK_FALSE(processor.engine().isPlaying());

    click(*libBtn, 1, juce::ModifierKeys::rightButtonModifier);
    CHECK(findVisible<::suite::PatchBrowserComponent>(*editor) == nullptr);

    click(*libBtn, 1, juce::ModifierKeys::leftButtonModifier);
    auto* patchBrowser = findVisible<::suite::PatchBrowserComponent>(*editor);
    REQUIRE(patchBrowser != nullptr);
    CHECK(findButton(*patchBrowser, "Exp .syx") == nullptr);

    juce::StringArray missingTitles;
    checkControlTitles(*patchBrowser, missingTitles);
    CHECK(missingTitles.isEmpty());
}

TEST_CASE("Output gain value menu includes 0.0 dB and theme changes update child LookAndFeel colours", "[editor][themes][menus]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    juce::PopupMenu menu;
    std::vector<float> values;
    processor.midiCc().addValueMenuItems(menu, openfruit::params::kOutputDb, values);
    juce::StringArray labels;
    juce::PopupMenu::MenuItemIterator it(menu);
    while (it.next())
        labels.add(it.getItem().text);
    CHECK(labels.contains("0.0 dB"));

    processor.apvts().getParameter(openfruit::params::kSongMode)->setValueNotifyingHost(1.0f);
    auto editor = openEditor(processor);
    auto* themeBox = findVisible<juce::ComboBox>(*editor, "Theme");
    REQUIRE(themeBox != nullptr);
    themeBox->setSelectedId(3, juce::sendNotificationSync); // Minimal Light
    editor->refresh();
    const auto lightPalette = getPalette(static_cast<openfruit::engine::Theme>(2));
    CHECK(editor->getLookAndFeel().findColour(juce::AlertWindow::backgroundColourId) == lightPalette.panel);
}

TEST_CASE("Global keyboard shortcuts stay inert while an inline label or text editor is active", "[editor][keyboard]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);

    auto* swingParam = processor.apvts().getParameter(openfruit::params::kSwing);
    REQUIRE(swingParam != nullptr);
    swingParam->beginChangeGesture();
    swingParam->setValueNotifyingHost(swingParam->convertTo0to1(0.25f));
    swingParam->endChangeGesture();
    REQUIRE(processor.undo().canUndo());

    juce::Label* editableLabel = nullptr;
    const auto findEditable = [&](const auto& self, juce::Component& parent) -> void {
        if (editableLabel != nullptr)
            return;
        std::ranges::for_each(parent.getChildren(), [&](juce::Component* child) {
            if (editableLabel != nullptr || !child->isVisible())
                return;
            if (auto* label = dynamic_cast<juce::Label*>(child); label != nullptr && label->isEditable()) {
                editableLabel = label;
                return;
            }
            self(self, *child);
        });
    };
    findEditable(findEditable, *editor);

    juce::Label fallbackLabel;
    if (editableLabel == nullptr) {
        fallbackLabel.setEditable(true);
        fallbackLabel.setBounds(0, 0, 40, 20);
        editor->addAndMakeVisible(fallbackLabel);
        editableLabel = &fallbackLabel;
    }

    editableLabel->showEditor();
    REQUIRE(editableLabel->isBeingEdited());

    auto* inspector = findVisible<InspectorPanel>(*editor);
    REQUIRE(inspector != nullptr);
    CHECK_FALSE(editor->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)));
    CHECK_FALSE(processor.engine().isPlaying());
    CHECK_FALSE(editor->keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    CHECK(inspector->selectedTrack() == 0);
    CHECK_FALSE(editor->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 0)));
    CHECK_THAT(swingParam->convertFrom0to1(swingParam->getValue()), Catch::Matchers::WithinAbs(0.25f, 1.0e-3f));

    editableLabel->hideEditor(true);
    REQUIRE_FALSE(editableLabel->isBeingEdited());
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    CHECK(inspector->selectedTrack() == 1);

    auto* outParam = processor.apvts().getParameter(openfruit::params::kOutputDb);
    REQUIRE(outParam != nullptr);
    outParam->setValueNotifyingHost(outParam->getDefaultValue());
    const float defaultOutDb = outParam->convertFrom0to1(outParam->getDefaultValue());
    processor.midiCc().assignCc(openfruit::params::kOutputDb, 21);
    REQUIRE(processor.midiCc().applyCc(21, 127));
    REQUIRE(processor.midiCc().overrideFor(openfruit::params::kOutputDb).has_value());
    REQUIRE(processor.midiCc().resetParamToDefault(openfruit::params::kOutputDb));
    CHECK_FALSE(processor.midiCc().overrideFor(openfruit::params::kOutputDb).has_value());
    CHECK(juce::approximatelyEqual(processor.midiCc().valueFor(openfruit::params::kOutputDb), defaultOutDb));

    LockableSlider* outSlider = nullptr;
    const auto findOutSlider = [&](const auto& self, juce::Component& parent) -> void {
        if (outSlider != nullptr) return;
        std::ranges::for_each(parent.getChildren(), [&](juce::Component* child) {
            if (outSlider != nullptr) return;
            if (auto* s = dynamic_cast<LockableSlider*>(child);
                s != nullptr && s->getComponentID() == openfruit::params::kOutputDb) {
                outSlider = s;
                return;
            }
            self(self, *child);
        });
    };
    findOutSlider(findOutSlider, *editor);
    REQUIRE(outSlider != nullptr);
    REQUIRE(processor.midiCc().applyCc(21, 127));
    editor->refresh();
    REQUIRE(processor.midiCc().overrideFor(openfruit::params::kOutputDb).has_value());
    outSlider->setValue(static_cast<double>(defaultOutDb), juce::sendNotificationSync);
    CHECK_FALSE(processor.midiCc().overrideFor(openfruit::params::kOutputDb).has_value());
    editor->refresh();
    CHECK(juce::approximatelyEqual(static_cast<float>(outSlider->getValue()), defaultOutDb));
}

TEST_CASE("HoverInfoBar defaults to plugin version and renders clear of hover text and resize grip", "[suite][hover]") {
    juce::ScopedJuceInitialiser_GUI gui;
    ::suite::HoverInfoBar bar;
    CHECK(bar.versionText() == juce::String("v" JucePlugin_VersionString));

    bar.setSize(600, ::suite::HoverInfoBar::kBarHeight);
    const auto bg = ::suite::ToolbarTheme{}.bg;
    const auto idleWithVersion = bar.createComponentSnapshot(bar.getLocalBounds());

    bar.setInfo("Output", "+0.0 dB", 21, false, false, juce::String::repeatedString("desc ", 40));
    const auto hoveredWithVersion = bar.createComponentSnapshot(bar.getLocalBounds());

    bar.clearInfo();
    bar.setVersionText({});
    CHECK(bar.versionText().isEmpty());
    const auto idleWithoutVersion = bar.createComponentSnapshot(bar.getLocalBounds());

    const auto hasPaintedPixels = [&](const juce::Image& image, int startX, int endX) {
        return std::ranges::any_of(std::views::iota(1, ::suite::HoverInfoBar::kBarHeight), [&](int y) {
            return std::ranges::any_of(std::views::iota(startX, endX), [&](int x) {
                return image.getPixelAt(x, y) != bg;
            });
        });
    };

    const int verStart = bar.getWidth() - 78;
    const int verEnd = bar.getWidth() - 26;
    const int gripStart = bar.getWidth() - 18;
    CHECK(hasPaintedPixels(idleWithVersion, verStart, verEnd));
    CHECK_FALSE(hasPaintedPixels(idleWithoutVersion, verStart, verEnd));
    CHECK_FALSE(hasPaintedPixels(hoveredWithVersion, gripStart, bar.getWidth()));

    const bool versionPreservedUnderLongHover = std::ranges::all_of(
        std::views::iota(1, ::suite::HoverInfoBar::kBarHeight), [&](int y) {
            return std::ranges::all_of(std::views::iota(verStart, verEnd), [&](int x) {
                return idleWithVersion.getPixelAt(x, y) == hoveredWithVersion.getPixelAt(x, y);
            });
        });
    CHECK(versionPreservedUnderLongHover);
}

TEST_CASE("Capture Wave 2 high-resolution renders across views, themes, and sizes", "[editor][screenshots]") {
    const auto dirPath = juce::SystemStats::getEnvironmentVariable("OPENFRUIT_WAVE2_RENDERS", {});
    if (dirPath.isEmpty())
        SKIP("Set OPENFRUIT_WAVE2_RENDERS to capture high-res snapshots");

    juce::ScopedJuceInitialiser_GUI gui;
    const juce::File outDir(dirPath);
    REQUIRE(outDir.createDirectory().wasOk());

    OpenFruitAudioProcessor processor;
    processor.setRateAndBufferSizeDetails(48000, 480);
    processor.prepareToPlay(48000, 480);
    auto editor = openEditor(processor);

    const auto save = [&](const juce::String& filename) {
        editor->refresh();
        juce::StringArray problems;
        checkLayout(*editor, problems);
        INFO(filename << ": " << problems.joinIntoString("; "));
        CHECK(problems.isEmpty());
        const auto snapshot = editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f);
        REQUIRE(snapshot.isValid());
        const auto dest = outDir.getChildFile(filename);
        dest.deleteFile();
        juce::FileOutputStream stream(dest);
        REQUIRE(stream.openedOk());
        REQUIRE(juce::PNGImageFormat().writeImageToStream(snapshot, stream));
    };

    const auto runAudio = [&](int blocks) {
        juce::AudioBuffer<float> buffer(2, 480);
        juce::MidiBuffer midi;
        std::ranges::for_each(std::views::iota(0, blocks), [&](int) {
            buffer.clear();
            midi.clear();
            processor.processBlock(buffer, midi);
        });
    };

    processor.engine().setPlaying(true);
    runAudio(62);

    auto* themeBox = findVisible<juce::ComboBox>(*editor, "Theme");
    REQUIRE(themeBox != nullptr);
    const std::array<const char*, 4> themeSlugs { "theme0-cyberpunk", "theme1-classic", "theme2-outrun", "theme3-acid" };

    editor->setSize(1280, 800);
    std::ranges::for_each(std::views::iota(0, 4), [&](int idx) {
        themeBox->setSelectedId(idx + 1, juce::sendNotificationSync);
        save("default-1280x800-rack-" + juce::String(themeSlugs[static_cast<size_t>(idx)]) + ".png");
    });
    themeBox->setSelectedId(1, juce::sendNotificationSync);

    auto stepData = processor.engine().step(1, openfruit::engine::Page::A, 3);
    stepData.active = true;
    stepData.ratchets = 3;
    stepData.probability = 0.75f;
    stepData.sampleStart = 0.1f;
    stepData.sampleEnd = 0.85f;
    stepData.semitoneOffset = 5;
    stepData.chokeGroup = 2;
    processor.engine().setStep(1, openfruit::engine::Page::A, 3, stepData);
    editor->refresh();
    auto* pad = findVisible<StepPad>(*editor, "Track 2 step 4");
    REQUIRE(pad != nullptr);
    click(*pad, 1, juce::ModifierKeys::rightButtonModifier);
    save("default-1280x800-step-inspector.png");

    click(*findButton(*editor, "16"));
    click(*findButton(*editor, "Song"));
    auto* sec2Bars = processor.apvts().getParameter(openfruit::params::sectionId(openfruit::params::SectionParam::Bars, 1));
    auto* sec1Fill = processor.apvts().getParameter(openfruit::params::sectionId(openfruit::params::SectionParam::Fill, 0));
    sec2Bars->setValueNotifyingHost(sec2Bars->convertTo0to1(4.0f));
    sec1Fill->setValueNotifyingHost(1.0f);
    runAudio(240);
    save("default-1280x800-song-arranger-16tracks.png");

    editor->setSize(1100, 700);
    save("min-1100x700-song-arranger-16tracks.png");

    click(*findButton(*editor, "Song"));
    click(*findButton(*editor, "8"));
    click(*findButton(*editor, "TRACK"));
    std::ranges::for_each(std::views::iota(0, 4), [&](int idx) {
        themeBox->setSelectedId(idx + 1, juce::sendNotificationSync);
        save("min-1100x700-rack-" + juce::String(themeSlugs[static_cast<size_t>(idx)]) + ".png");
    });
    themeBox->setSelectedId(1, juce::sendNotificationSync);

    const auto previousFolder = processor.sampleFolder();
    const auto sampleDir = outDir.getChildFile("tmp-samples");
    sampleDir.deleteRecursively();
    sampleDir.createDirectory();
    const auto addSample = [&](const juce::String& fileName, int midiNote, double freq, double secs, bool clear) {
        const auto wav = sampleDir.getChildFile(fileName);
        writeTestWav(wav, secs);
        const auto stamp = openfruit::engine::fileStamp(wav.getFullPathName().toStdString());
        REQUIRE(stamp.has_value());
        openfruit::engine::ToneAnalysis tone;
        tone.durationSeconds = secs;
        tone.dominantFrequencyHz = freq;
        tone.hasClearTone = clear;
        tone.midiNote = midiNote;
        tone.noteName = openfruit::engine::midiNoteName(midiNote);
        processor.toneCache().put(wav.getFullPathName().toStdString(), *stamp, tone);
    };
    addSample("kick_sub_F1.wav", 29, 43.65, 0.35, true);
    addSample("snare_body_D2.wav", 38, 73.42, 0.25, true);
    addSample("hat_closed_tight.wav", 66, 369.99, 0.08, false);
    addSample("lead_stab_C4.wav", 60, 261.63, 0.30, true);
    editor->openSampleBrowser(0, sampleDir);
    save("min-1100x700-sample-browser.png");

    editor->setSize(1280, 800);
    save("default-1280x800-sample-browser.png");
    processor.setSampleFolder(previousFolder);
    sampleDir.deleteRecursively();
}

namespace {

void writeToneWav(const juce::File& file, double durationSeconds) {
    std::unique_ptr<juce::FileOutputStream> out(file.createOutputStream());
    REQUIRE(out != nullptr);
    constexpr uint32_t sampleRate = 44100;
    const uint32_t numSamples = static_cast<uint32_t>(sampleRate * durationSeconds);
    const uint32_t dataBytes = numSamples * 2;
    out->write("RIFF", 4);
    out->writeInt(static_cast<int>(36 + dataBytes));
    out->write("WAVEfmt ", 8);
    out->writeInt(16);
    out->writeShort(1);
    out->writeShort(1);
    out->writeInt(static_cast<int>(sampleRate));
    out->writeInt(static_cast<int>(sampleRate * 2));
    out->writeShort(2);
    out->writeShort(16);
    out->write("data", 4);
    out->writeInt(static_cast<int>(dataBytes));
    for (uint32_t i = 0; i < numSamples; ++i)
        out->writeShort(static_cast<short>(20000.0 * std::sin(6.283185307 * 220.0 * i / sampleRate)));
    out->flush();
}

float renderPeak(OpenFruitAudioProcessor& processor, int frames) {
    std::vector<float> left(static_cast<size_t>(frames), 0.0f);
    std::vector<float> right(static_cast<size_t>(frames), 0.0f);
    processor.engine().process(left.data(), right.data(), frames, { 120.0, 0.0, false });
    float peak = 0.0f;
    for (const float value : left)
        peak = std::max(peak, std::abs(value));
    return peak;
}

} // namespace

TEST_CASE("Each slot reopens its browser in its own folder with its own filters", "[editor][browser][slots]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-browser-slots");
    root.deleteRecursively();
    const auto drums = root.getChildFile("drums");
    const auto hats = root.getChildFile("hats");
    REQUIRE(drums.createDirectory());
    REQUIRE(hats.createDirectory());
    writeTestWav(drums.getChildFile("kick_a.wav"), 0.1);
    writeTestWav(drums.getChildFile("snare_b.wav"), 0.1);
    writeTestWav(hats.getChildFile("hat_a.wav"), 0.1);

    OpenFruitAudioProcessor processor;
    const auto previousFolder = processor.sampleFolder();
    auto editor = openEditor(processor);

    editor->openSampleBrowser(0, drums);
    auto* browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);
    REQUIRE(browser->getNumRows() == 2);
    auto* search = findVisible<juce::TextEditor>(*browser);
    REQUIRE(search != nullptr);
    search->setText("kick", false);
    if (search->onTextChange)
        search->onTextChange();
    REQUIRE(browser->getNumRows() == 1);
    browser->onClose();

    editor->openSampleBrowser(1, hats);
    browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);
    CHECK(browser->getNumRows() == 1);
    browser->onClose();

    // Slot 0 comes back to the drums folder with the "kick" search still applied.
    editor->openSampleBrowser(0);
    browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);
    CHECK(browser->getNumRows() == 1);
    search = findVisible<juce::TextEditor>(*browser);
    REQUIRE(search != nullptr);
    CHECK(search->getText() == "kick");
    CHECK(processor.slotBrowser().state(0).folder == drums);
    CHECK(processor.slotBrowser().state(1).folder == hats);
    CHECK(processor.slotBrowser().state(1).query.isEmpty());
    browser->onClose();

    processor.setSampleFolder(previousFolder);
    root.deleteRecursively();
}

TEST_CASE("Sample browser goes up and back, and remembers recent and pinned folders", "[editor][browser][folders]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-browser-nav");
    root.deleteRecursively();
    const auto child = root.getChildFile("child");
    REQUIRE(child.createDirectory());
    writeTestWav(child.getChildFile("kick.wav"), 0.1);
    writeTestWav(root.getChildFile("top.wav"), 0.1);

    OpenFruitAudioProcessor processor;
    const auto previousFolder = processor.sampleFolder();
    auto editor = openEditor(processor);
    editor->openSampleBrowser(0, child);
    auto* browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);
    CHECK(processor.browserMemory().recent().front() == child.getFullPathName());

    auto* up = findButton(*browser, "Up");
    auto* back = findButton(*browser, "Back");
    auto* pin = findButton(*browser, "Pin");
    REQUIRE(up != nullptr);
    REQUIRE(back != nullptr);
    REQUIRE(pin != nullptr);
    CHECK_FALSE(back->isEnabled());

    up->onClick();
    CHECK(processor.browserMemory().recent().front() == root.getFullPathName());
    CHECK(processor.slotBrowser().state(0).folder == root);
    CHECK(browser->getNumRows() == 2); // top.wav and child/kick.wav
    CHECK(back->isEnabled());

    back->onClick();
    CHECK(processor.slotBrowser().state(0).folder == child);
    CHECK(browser->getNumRows() == 1);
    CHECK_FALSE(back->isEnabled());

    pin->onClick();
    CHECK(processor.browserMemory().isPinned(child));
    CHECK(pin->getButtonText() == "Unpin");
    pin->onClick();
    CHECK_FALSE(processor.browserMemory().isPinned(child));

    // A new browser for another slot starts from the most recent folder.
    browser->onClose();
    editor->openSampleBrowser(3);
    browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);
    CHECK(browser->getNumRows() == 1);

    processor.setSampleFolder(previousFolder);
    root.deleteRecursively();
}

TEST_CASE("Sample browser stops the audition when the selection changes or focus is lost", "[editor][browser][audition]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-browser-stop");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());
    writeToneWav(dir.getChildFile("a_tone.wav"), 2.0);
    writeToneWav(dir.getChildFile("b_tone.wav"), 2.0);

    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(44100.0, 512);
    processor.browserMemory().setAutoplay(false);
    const auto previousFolder = processor.sampleFolder();
    auto editor = openEditor(processor);
    editor->openSampleBrowser(0, dir);
    auto* browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);
    auto* table = findVisible<juce::TableListBox>(*browser);
    auto* preview = findButton(*browser, "Preview");
    REQUIRE(table != nullptr);
    REQUIRE(preview != nullptr);

    table->selectRow(0);
    preview->onClick();
    CHECK(renderPeak(processor, 512) > 0.01f);

    table->selectRow(1); // changing the selection ends the sample that is playing
    renderPeak(processor, 512);
    CHECK(renderPeak(processor, 512) < 1e-4f);

    preview->onClick();
    CHECK(renderPeak(processor, 512) > 0.01f);
    browser->focusOfChildComponentChanged(juce::Component::focusChangedDirectly); // nothing in the browser has focus
    renderPeak(processor, 512);
    CHECK(renderPeak(processor, 512) < 1e-4f);

    // The audition follows Autoplay: on, it plays as soon as a row is selected.
    auto* autoplay = findButton(*browser, "Autoplay");
    REQUIRE(autoplay != nullptr);
    autoplay->setToggleState(true, juce::sendNotificationSync);
    CHECK(processor.browserMemory().autoplay());
    table->selectRow(0);
    CHECK(renderPeak(processor, 512) > 0.01f);

    processor.setSampleFolder(previousFolder);
    dir.deleteRecursively();
}

TEST_CASE("Stepping a slot loads the next sample in its folder with its filters", "[editor][browser][slots]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-slot-step");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());
    writeToneWav(dir.getChildFile("kick_a.wav"), 0.2);
    writeToneWav(dir.getChildFile("kick_b.wav"), 0.2);
    writeToneWav(dir.getChildFile("snare_c.wav"), 0.2);

    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(44100.0, 512);
    const auto previousFolder = processor.sampleFolder();
    auto& slot = processor.slotBrowser().state(0);
    slot.folder = dir;
    slot.sortMode = static_cast<int>(openfruit::SampleSort::Name);
    REQUIRE(processor.loadSampleFile(0, dir.getChildFile("kick_a.wav")));

    REQUIRE(processor.stepSlotSample(0, 1));
    CHECK(processor.engine().sample(0)->name == "kick_b");
    REQUIRE(processor.stepSlotSample(0, 1));
    CHECK(processor.engine().sample(0)->name == "snare_c");
    REQUIRE(processor.stepSlotSample(0, 1)); // wraps around
    CHECK(processor.engine().sample(0)->name == "kick_a");
    REQUIRE(processor.stepSlotSample(0, -1));
    CHECK(processor.engine().sample(0)->name == "snare_c");

    slot.query = "kick";
    REQUIRE(processor.stepSlotSample(0, 1)); // snare_c is outside the filter, so the first match
    CHECK(processor.engine().sample(0)->name == "kick_a");
    REQUIRE(processor.stepSlotSample(0, -1));
    CHECK(processor.engine().sample(0)->name == "kick_b");

    // Another slot is not affected by slot 0's filter.
    REQUIRE(processor.loadSampleFile(1, dir.getChildFile("snare_c.wav")));
    processor.slotBrowser().state(1).folder = dir;
    processor.slotBrowser().state(1).sortMode = static_cast<int>(openfruit::SampleSort::Name);
    REQUIRE(processor.stepSlotSample(1, 1));
    CHECK(processor.engine().sample(1)->name == "kick_a");

    // The mouse wheel over a slot's sample pad steps it the same way.
    auto editor = openEditor(processor);
    auto* pad = dynamic_cast<SamplePadButton*>(findVisible<juce::Button>(*editor, "Track 1 sample"));
    REQUIRE(pad != nullptr);
    juce::MouseWheelDetails wheel;
    wheel.deltaY = -0.5f; // one notch down = next
    pad->mouseWheelMove(mouseAt(*pad, juce::ModifierKeys()), wheel);
    CHECK(processor.engine().sample(0)->name == "kick_a");
    wheel.deltaY = 0.5f; // one notch up = previous
    pad->mouseWheelMove(mouseAt(*pad, juce::ModifierKeys()), wheel);
    CHECK(processor.engine().sample(0)->name == "kick_b");

    processor.setSampleFolder(previousFolder);
    dir.deleteRecursively();
}

TEST_CASE("Inspector Play mode defaults to MIDI Input with 4 visible tracks and switches to Auto/Sequence", "[editor][mode]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    editor->setSize(1280, 800);
    editor->refresh();

    auto* transport = findVisible<TransportStrip>(*editor);
    REQUIRE(transport != nullptr);
    CHECK(transport->trackCount() == 4);
    CHECK(findVisible<StepPad>(*editor, "Track 4 step 1") != nullptr);
    CHECK(findVisible<StepPad>(*editor, "Track 5 step 1") == nullptr);

    const auto* mode = processor.apvts().getRawParameterValue(
        openfruit::params::trackId(openfruit::params::TrackParam::Mode, 0));
    REQUIRE(mode->load() == 1.0f);

    auto* sequenceButton = findButton(*editor, "Auto/Sequence");
    REQUIRE(sequenceButton != nullptr);
    click(*sequenceButton);
    CHECK(mode->load() == 0.0f);

    auto* midiButton = findButton(*editor, "MIDI Input");
    REQUIRE(midiButton != nullptr);
    click(*midiButton);
    CHECK(mode->load() == 1.0f);
}

TEST_CASE("Main-view sample arrow buttons and Left/Right keys step through samples", "[editor][samples][arrows]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openfruit-main-arrows");
    dir.deleteRecursively();
    REQUIRE(dir.createDirectory());
    writeToneWav(dir.getChildFile("01_kick.wav"), 0.15);
    writeToneWav(dir.getChildFile("02_snare.wav"), 0.15);
    writeToneWav(dir.getChildFile("03_clap.wav"), 0.15);

    OpenFruitAudioProcessor processor;
    processor.prepareToPlay(44100.0, 512);
    const auto previousFolder = processor.sampleFolder();
    processor.setSampleFolder(juce::File());
    auto editor = openEditor(processor);

    auto* rowNext = findButton(*editor, "Track 1 next sample");
    auto* rowPrev = findButton(*editor, "Track 1 previous sample");
    auto* inspNext = findButton(*editor, "Next sample");
    auto* inspPrev = findButton(*editor, "Previous sample");
    REQUIRE(rowNext != nullptr);
    REQUIRE(rowPrev != nullptr);
    REQUIRE(inspNext != nullptr);
    REQUIRE(inspPrev != nullptr);

    // Without a folder configured, arrows cycle the built-in Citrus samples and audition them.
    REQUIRE(processor.engine().sample(0)->name == "Navel kick");
    click(*rowNext);
    CHECK(processor.engine().sample(0)->name == "Rind snare");
    CHECK(renderPeak(processor, 512) > 0.01f);
    click(*inspPrev);
    CHECK(processor.engine().sample(0)->name == "Navel kick");

    // Once a slot has a folder, rack arrows, inspector arrows, and Left/Right keys step that folder.
    auto& slot = processor.slotBrowser().state(0);
    slot.folder = dir;
    slot.sortMode = static_cast<int>(openfruit::SampleSort::Name);
    REQUIRE(processor.loadSampleFile(0, dir.getChildFile("01_kick.wav")));
    editor->refresh();

    click(*rowNext);
    CHECK(processor.engine().sample(0)->name == "02_snare");
    click(*inspNext);
    CHECK(processor.engine().sample(0)->name == "03_clap");
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::rightKey)));
    CHECK(processor.engine().sample(0)->name == "01_kick");
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::leftKey)));
    CHECK(processor.engine().sample(0)->name == "03_clap");
    click(*rowPrev);
    CHECK(processor.engine().sample(0)->name == "02_snare");
    click(*inspPrev);
    CHECK(processor.engine().sample(0)->name == "01_kick");

    processor.setSampleFolder(previousFolder);
    dir.deleteRecursively();
}

TEST_CASE("Transport MIDI mode toggles Octaves/Channels and tracks display their octave and tempo match", "[editor][midi][tempo]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenFruitAudioProcessor processor;
    auto editor = openEditor(processor);
    editor->setSize(1280, 800);
    editor->refresh();

    auto* octavesBtn = findButton(*editor, "Octaves");
    auto* channelsBtn = findButton(*editor, "Channels");
    REQUIRE(octavesBtn != nullptr);
    REQUIRE(channelsBtn != nullptr);
    CHECK(octavesBtn->getToggleState());
    CHECK_FALSE(channelsBtn->getToggleState());

    auto* row0 = findVisible<TrackRow>(*editor);
    REQUIRE(row0 != nullptr);
    CHECK(row0->midiBadge() == "Oct 3");

    // Inspector shows the track's MIDI octave readout in Octaves mode and hides the channel combo.
    auto* octaveLabel = findVisible<juce::Label>(*editor, "MIDI octave");
    REQUIRE(octaveLabel != nullptr);
    CHECK(octaveLabel->getText() == "Oct 3 (C3-B3)");
    CHECK(findVisible<juce::ComboBox>(*editor, "MIDI input") == nullptr);

    // Selecting track 2 updates the octave readout to Oct 2 (C2-B2).
    editor->selectTrack(1);
    editor->refresh();
    CHECK(octaveLabel->getText() == "Oct 2 (C2-B2)");

    // Clicking Channels switches track badges to Ch N, shows the MIDI channel dropdown, and keeps Nat badge.
    click(*channelsBtn);
    editor->refresh();
    CHECK(row0->midiBadge() == "Ch 1");
    CHECK(findVisible<juce::ComboBox>(*editor, "MIDI input") != nullptr);
    CHECK(findVisible<juce::Label>(*editor, "MIDI octave") == nullptr);
    auto* waveView = findVisible<WaveformView>(*editor, "Track waveform");
    REQUIRE(waveView != nullptr);
    CHECK(waveView->overlayBadge().contains("Nat "));

    // Clicking Octaves switches back cleanly.
    click(*octavesBtn);
    editor->refresh();
    CHECK(row0->midiBadge() == "Oct 3");
    CHECK(waveView->overlayBadge().contains("Nat "));

    // Live MIDI note playback populates the waveform live key/action badge and panic clears it.
    editor->selectTrack(0);
    processor.prepareToPlay(48000.0, 256);
    processor.engine().noteOn(1, 60, 0.9f); // C3 on Track 1 (Oct 3)
    juce::AudioBuffer<float> liveBuf(2, 256);
    juce::MidiBuffer emptyMidi;
    processor.processBlock(liveBuf, emptyMidi);
    editor->refresh();
    CHECK(waveView->liveBadge().startsWith("C3 | "));
    processor.engine().panic();
    editor->refresh();
    CHECK(waveView->liveBadge().isEmpty());

    // Clicking the Track waveform auditions the selected track directly.
    waveView->mouseDown(juce::MouseEvent(
        juce::Desktop::getInstance().getMainMouseSource(),
        waveView->getLocalBounds().getCentre().toFloat(),
        juce::ModifierKeys::leftButtonModifier,
        1.0f, 0.0f, 0.0f, 0.0f, 0.0f, waveView, waveView, juce::Time::getCurrentTime(),
        waveView->getLocalBounds().getCentre().toFloat(), juce::Time::getCurrentTime(), 1, false));
    liveBuf.clear();
    processor.processBlock(liveBuf, emptyMidi);
    CHECK(processor.engine().trackPlayhead(0) >= 0.0f);
    processor.engine().panic();

    // Tempo match buttons on the track row and inspector stay in sync with track_tempo_match_0.
    editor->selectTrack(0);
    editor->refresh();
    const auto* tempoRaw = processor.apvts().getRawParameterValue(
        openfruit::params::trackId(openfruit::params::TrackParam::TempoMatch, 0));
    REQUIRE(tempoRaw->load() == 0.0f);

    auto* rowTempo = findButton(*row0, "T");
    auto* inspTempo = findButton(*editor, "Tempo");
    REQUIRE(rowTempo != nullptr);
    REQUIRE(inspTempo != nullptr);
    click(*rowTempo);
    editor->refresh();
    CHECK(tempoRaw->load() == 1.0f);
    CHECK(inspTempo->getToggleState());

    click(*inspTempo);
    editor->refresh();
    CHECK(tempoRaw->load() == 0.0f);
    CHECK_FALSE(rowTempo->getToggleState());

    // Tune Mode segmented control (Auto / Lock / Shift) binds to track_tune_mode_0.
    const auto* tuneModeRaw = processor.apvts().getRawParameterValue(
        openfruit::params::trackId(openfruit::params::TrackParam::TuneMode, 0));
    REQUIRE(tuneModeRaw->load() == 0.0f);
    auto* lockBtn = findButton(*editor, "Lock");
    auto* shiftBtn = findButton(*editor, "Shift");
    REQUIRE(lockBtn != nullptr);
    REQUIRE(shiftBtn != nullptr);
    click(*shiftBtn);
    editor->refresh();
    CHECK(tuneModeRaw->load() == 2.0f);
    click(*lockBtn);
    editor->refresh();
    CHECK(tuneModeRaw->load() == 1.0f);

    // Loop toggle button binds cleanly to track_loop_0.
    const auto* loopRaw = processor.apvts().getRawParameterValue(
        openfruit::params::trackId(openfruit::params::TrackParam::Loop, 0));
    REQUIRE(loopRaw->load() == 0.0f);
    auto* loopBtn = findButton(*editor, "Loop");
    REQUIRE(loopBtn != nullptr);
    click(*loopBtn);
    editor->refresh();
    CHECK(loopRaw->load() == 1.0f);
    click(*loopBtn);
    editor->refresh();
    CHECK(loopRaw->load() == 0.0f);

    // Tempo speed multiplier button cycles 1x -> 2x -> 1/2x -> 1x on track_tempo_mult_0.
    const auto* multRaw = processor.apvts().getRawParameterValue(
        openfruit::params::trackId(openfruit::params::TrackParam::TempoMult, 0));
    REQUIRE(multRaw->load() == 1.0f);
    auto* multBtn = findButton(*editor, "1x");
    REQUIRE(multBtn != nullptr);
    click(*multBtn);
    editor->refresh();
    CHECK(multRaw->load() == 2.0f);
    CHECK(multBtn->getButtonText() == "2x");
    click(*multBtn);
    editor->refresh();
    CHECK(multRaw->load() == 0.0f);
    CHECK(multBtn->getButtonText() == "1/2x");
    click(*multBtn);
    editor->refresh();
    CHECK(multRaw->load() == 1.0f);
    CHECK(multBtn->getButtonText() == "1x");

    // Pressing Escape while MIDI Learn is active cancels learning immediately.
    processor.midiCc().startLearn(openfruit::params::trackId(openfruit::params::TrackParam::Volume, 0));
    REQUIRE(processor.midiCc().isLearning());
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    CHECK_FALSE(processor.midiCc().isLearning());

    // Sample browser displays active Octaves MIDI hint by default and switches to Channels hint.
    editor->openSampleBrowser(0);
    auto* browser = findVisible<SampleBrowserModal>(*editor);
    REQUIRE(browser != nullptr);
    bool sawOctaveHint = false;
    std::function<void(juce::Component&)> scanLabels = [&](juce::Component& parent) {
        if (auto* lbl = dynamic_cast<juce::Label*>(&parent)) {
            if (lbl->getText().contains("MIDI Octave 3 (C3-B3)"))
                sawOctaveHint = true;
        }
        for (int i = 0; i < parent.getNumChildComponents(); ++i)
            scanLabels(*parent.getChildComponent(i));
    };
    scanLabels(*browser);
    CHECK(sawOctaveHint);
    browser->onClose();
}
