#include "Editor/PluginEditor.h"
#include "Engine/AudioDecoder.h"
#include "Engine/PitchAnalyzer.h"
#include "Engine/ToneCache.h"
#include "Processor/Parameters.h"
#include "Processor/PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <ranges>
#include <stdexcept>
#include <vector>

namespace {

using namespace openfruit::editor;

void check(bool condition, const juce::String& message) {
    if (!condition)
        throw std::runtime_error(message.toStdString());
}

void writeSimpleWav(const juce::File& file, const std::vector<float>& samples, int sampleRate) {
    file.deleteFile();
    juce::FileOutputStream out(file);
    check(out.openedOk(), "Could not open WAV for writing: " + file.getFullPathName());
    const int numSamples = static_cast<int>(samples.size());
    const int dataSize = numSamples * 2;
    const int fileSize = 36 + dataSize;

    out.write("RIFF", 4);
    out.writeInt(fileSize);
    out.write("WAVEfmt ", 8);
    out.writeInt(16);
    out.writeShort(1);
    out.writeShort(1);
    out.writeInt(sampleRate);
    out.writeInt(sampleRate * 2);
    out.writeShort(2);
    out.writeShort(16);
    out.write("data", 4);
    out.writeInt(dataSize);

    for (float s : samples) {
        const auto clamped = std::clamp(s, -1.0f, 1.0f);
        out.writeShort(static_cast<int16_t>(clamped * 32767.0f));
    }
}

void populateSampleFolder(const juce::File& folder, openfruit::engine::ToneCache& cache) {
    folder.createDirectory();
    constexpr int sr = 44100;
    constexpr double kPi = 3.14159265358979323846;

    struct SampleSpec {
        std::string name;
        double freq;
        double duration;
        bool isSine;
    };

    const std::vector<SampleSpec> specs {
        { "kick_deep_sub_A1.wav", 55.0, 0.45, true },
        { "kick_punch_F1.wav", 43.65, 0.32, true },
        { "snare_acoustic_D2.wav", 73.4, 0.22, true },
        { "hat_closed_tight.wav", 0.0, 0.06, false },
        { "hat_open_sizzle.wav", 0.0, 0.35, false },
        { "synth_lead_stab_C3.wav", 130.81, 0.28, true },
        { "tom_electronic_A2.wav", 110.0, 0.30, true },
        { "clap_vintage_808.wav", 0.0, 0.20, false },
    };

    uint32_t rng = 0x12345678u;
    for (const auto& sp : specs) {
        const juce::File file = folder.getChildFile(sp.name);
        const int numFrames = static_cast<int>(sp.duration * sr);
        std::vector<float> data(static_cast<size_t>(numFrames));

        float prev = 0.0f;
        const bool isHat = sp.name.find("hat_") != std::string::npos;
        for (int i = 0; i < numFrames; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(sr);
            const float env = static_cast<float>(std::exp(-5.0 * t / sp.duration));
            if (sp.isSine) {
                data[static_cast<size_t>(i)] = static_cast<float>(std::sin(2.0 * kPi * sp.freq * t)) * env;
                continue;
            }
            rng = rng * 1664525u + 1013904223u;
            const float noise = static_cast<float>(static_cast<int32_t>(rng >> 16) % 2000 - 1000) / 1000.0f;
            const float sample = isHat ? (noise - prev * 0.85f) : noise;
            prev = noise;
            data[static_cast<size_t>(i)] = sample * env;
        }

        writeSimpleWav(file, data, sr);
        const auto tone = openfruit::engine::analyzeTone(data.data(), numFrames, sr);
        if (const auto stamp = openfruit::engine::fileStamp(file.getFullPathName().toStdString()))
            cache.put(file.getFullPathName().toStdString(), *stamp, tone);
    }
}

bool saveSnapshot(juce::Component* comp, const juce::File& file) {
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    const juce::Image snapshot = comp->createComponentSnapshot(comp->getLocalBounds(), false, 1.0f);
    juce::FileOutputStream stream(file);
    if (!stream.openedOk())
        return false;
    juce::PNGImageFormat png;
    return png.writeImageToStream(snapshot, stream);
}

template <typename T>
T* findControl(juce::Component& parent, const juce::String& name = {}) {
    for (auto* component : parent.getChildren()) {
        if (!component->isVisible())
            continue;
        if (auto* control = dynamic_cast<T*>(component)) {
            auto* button = dynamic_cast<juce::Button*>(component);
            if (name.isEmpty() || component->getName() == name || component->getTitle() == name
                || (button != nullptr && button->getButtonText() == name))
                return control;
        }
        if (auto* child = findControl<T>(*component, name))
            return child;
    }
    return nullptr;
}

void dispatchClick(juce::Component& target, juce::ModifierKeys modifiers) {
    const auto pos = target.getLocalBounds().getCentre().toFloat();
    const auto now = juce::Time::getCurrentTime();
    juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(), pos, modifiers,
                           1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &target, &target, now, pos, now, 1, false);
    target.mouseDown(event);
    target.mouseUp(event);
}

void clickButton(juce::Component& editor, const juce::String& name) {
    auto* button = findControl<juce::Button>(editor, name);
    check(button != nullptr && button->isEnabled(), "Missing or disabled button " + name);
    dispatchClick(*button, juce::ModifierKeys::leftButtonModifier);
}

void checkLayout(juce::Component& component) {
    juce::Array<juce::Component*> placed;
    for (auto* child : component.getChildren()) {
        if (!child->isVisible())
            continue;

        if (auto* button = dynamic_cast<juce::Button*>(child)) {
            check(button->getWidth() >= 24 && button->getHeight() >= 24,
                  "Small button: " + button->getTitle() + " (" + juce::String(button->getWidth()) + "x"
                      + juce::String(button->getHeight()) + ")");
            check(button->getTooltip().isNotEmpty(), "Missing tooltip on button: " + button->getTitle());
            check(button->getTitle().isNotEmpty(), "Missing title on button: " + button->getButtonText());

            const auto btnText = button->getButtonText();
            if (btnText.isNotEmpty()
                && (dynamic_cast<juce::TextButton*>(button) != nullptr
                    || dynamic_cast<juce::ToggleButton*>(button) != nullptr)) {
                auto font = juce::Font(juce::FontOptions(12.5f));
                if (auto* tb = dynamic_cast<juce::TextButton*>(button))
                    font = button->getLookAndFeel().getTextButtonFont(*tb, button->getHeight());
                const float textW = juce::TextLayout::getStringWidth(font, btnText);
                check(textW * 0.85f <= static_cast<float>(button->getWidth() - 4),
                      "Clipped button text: " + btnText);
            }
        }

        if (auto* slider = dynamic_cast<juce::Slider*>(child)) {
            check(slider->getTooltip().isNotEmpty(), "Missing tooltip on slider: " + slider->getTitle());
            check(slider->getTitle().isNotEmpty(), "Missing title on slider: " + slider->getName());
            if (slider->getSliderStyle() == juce::Slider::LinearHorizontal) {
                check(slider->getWidth() - slider->getTextBoxWidth() >= 48,
                      "Short linear slider track: " + slider->getTitle());
            }
        }

        if (auto* combo = dynamic_cast<juce::ComboBox*>(child)) {
            check(combo->getTooltip().isNotEmpty(), "Missing tooltip on combo: " + combo->getTitle());
            check(combo->getTitle().isNotEmpty(), "Missing title on combo: " + combo->getName());
        }

        const bool floatsAbove = dynamic_cast<juce::ResizableCornerComponent*>(child) != nullptr
            || dynamic_cast<juce::TooltipWindow*>(child) != nullptr
            || dynamic_cast<openfruit::suite::PresetBrowser*>(child) != nullptr;
        if (!floatsAbove) {
            check(component.getLocalBounds().contains(child->getBounds()),
                  "Child outside parent bounds: " + child->getTitle() + " / " + child->getName());
            for (auto* other : placed) {
                check(!other->getBounds().intersects(child->getBounds()),
                      "Overlapping siblings: " + child->getTitle() + " and " + other->getTitle());
            }
            placed.add(child);
        }

        if (auto* viewport = dynamic_cast<juce::Viewport*>(child)) {
            if (auto* viewed = viewport->getViewedComponent())
                checkLayout(*viewed);
            continue;
        }
        const bool ownsItsParts = dynamic_cast<juce::Button*>(child) != nullptr
            || dynamic_cast<juce::Slider*>(child) != nullptr
            || dynamic_cast<juce::ComboBox*>(child) != nullptr
            || dynamic_cast<juce::Label*>(child) != nullptr
            || dynamic_cast<juce::ListBox*>(child) != nullptr
            || dynamic_cast<juce::TextEditor*>(child) != nullptr;
        if (!ownsItsParts)
            checkLayout(*child);
    }
}

void runBlocks(OpenFruitAudioProcessor& processor, int numBlocks) {
    juce::AudioBuffer<float> buffer(2, 480);
    juce::MidiBuffer midi;
    for (int i = 0; i < numBlocks; ++i) {
        buffer.clear();
        midi.clear();
        processor.processBlock(buffer, midi);
    }
}

} // namespace

int main() try {
    juce::ScopedJuceInitialiser_GUI guiInit;

    OpenFruitAudioProcessor processor;
    processor.setRateAndBufferSizeDetails(48000, 480);
    processor.prepareToPlay(48000, 480);

    std::unique_ptr<OpenFruitAudioProcessorEditor> editor(
        static_cast<OpenFruitAudioProcessorEditor*>(processor.createEditor()));
    editor->setSize(1280, 800);

    const auto base = juce::File::getCurrentWorkingDirectory();
    auto& engine = processor.engine();
    auto& state = processor.apvts();

    const auto capture = [&](const juce::String& path) {
        editor->refresh();
        checkLayout(*editor);
        const auto file = base.getChildFile(path);
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        const juce::Image snapshot = editor->createComponentSnapshot(editor->getLocalBounds(), false, 1.0f);
        juce::FileOutputStream stream(file);
        check(stream.openedOk(), "Failed opening " + path);
        juce::PNGImageFormat png;
        check(png.writeImageToStream(snapshot, stream), "Failed writing " + path);
    };

    engine.setPlaying(true);
    runBlocks(processor, 62);
    capture("assets/openFruit-screenshot.png");

    const auto logoA = editor->createComponentSnapshot({ 12, 6, 32, 32 });
    runBlocks(processor, 45);
    editor->refresh();
    const auto logoB = editor->createComponentSnapshot({ 12, 6, 32, 32 });
    int changedPixels = 0;
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            if (logoA.getPixelAt(x, y) != logoB.getPixelAt(x, y))
                ++changedPixels;
        }
    }
    check(changedPixels > 80, "Host beat rotates the citrus logo");

    auto* themeBox = findControl<juce::ComboBox>(*editor, "Theme");
    check(themeBox != nullptr, "Missing Theme combo");
    for (int t = 0; t < 4; ++t) {
        themeBox->setSelectedId(t + 1, juce::sendNotificationSync);
        capture("assets/openFruit-theme-" + juce::String(t) + ".png");
    }
    themeBox->setSelectedId(1, juce::sendNotificationSync);
    editor->refresh();

    for (const auto* count : { "8", "12", "16", "4" }) {
        clickButton(*editor, count);
        runBlocks(processor, 1);
        check(engine.trackCount() == juce::String(count).getIntValue(), "Track count sync");
        editor->refresh();
        checkLayout(*editor);
    }
    clickButton(*editor, "Mute");
    runBlocks(processor, 1);
    check(engine.trackSettings(0).mute, "Mute sync");
    clickButton(*editor, "Mute");
    clickButton(*editor, "Solo");
    runBlocks(processor, 1);
    check(engine.trackSettings(0).solo, "Solo sync");
    clickButton(*editor, "Solo");
    runBlocks(processor, 1);

    const auto setAllTrackModes = [&](float modeNorm) {
        std::ranges::for_each(std::views::iota(0, openfruit::engine::kMaxTracks), [&](int t) {
            if (auto* modeParam = state.getParameter(openfruit::params::trackId(openfruit::params::TrackParam::Mode, t)))
                modeParam->setValueNotifyingHost(modeNorm);
        });
    };

    setAllTrackModes(0.0f);
    clickButton(*editor, "8");
    clickButton(*editor, "Song");
    clickButton(*editor, "Pattern B");
    auto* sec2Bars = state.getParameter(openfruit::params::sectionId(openfruit::params::SectionParam::Bars, 1));
    sec2Bars->setValueNotifyingHost(sec2Bars->convertTo0to1(4.0f));
    auto* sec1Fill = state.getParameter(openfruit::params::sectionId(openfruit::params::SectionParam::Fill, 0));
    sec1Fill->setValueNotifyingHost(1.0f);
    engine.reset();
    engine.setPlaying(true);
    runBlocks(processor, 460); // ~9.2 beats -> Section 2 bar 2 of 4
    capture("assets/openFruit-song-mode-screenshot.png");

    clickButton(*editor, "Song");
    clickButton(*editor, "Pattern D");
    runBlocks(processor, 1);
    auto trimmed = engine.step(1, openfruit::engine::Page::D, 15);
    trimmed.active = true;
    trimmed.ratchets = 3;
    trimmed.sampleStart = 0.08f;
    trimmed.sampleEnd = 0.86f;
    trimmed.semitoneOffset = 4;
    engine.setStep(1, openfruit::engine::Page::D, 15, trimmed);
    editor->refresh();
    auto* stepPad = findControl<StepPad>(*editor, "Track 2 step 16");
    check(stepPad != nullptr, "Missing Track 2 step 16 pad");
    dispatchClick(*stepPad, juce::ModifierKeys::rightButtonModifier);
    capture("assets/openFruit-step-editor-screenshot.png");

    // Restore Citrus Page D step 16 default ratchets = 2 and default 4-track MIDI Input state.
    trimmed.ratchets = 2;
    trimmed.sampleStart = 0.0f;
    trimmed.sampleEnd = 1.0f;
    trimmed.semitoneOffset = 0;
    engine.setStep(1, openfruit::engine::Page::D, 15, trimmed);
    setAllTrackModes(1.0f);
    clickButton(*editor, "4");
    clickButton(*editor, "Pattern A");
    clickButton(*editor, "TRACK");
    clickButton(*editor, "Navel kick");

    const auto previousFolder = processor.sampleFolder();
    clickButton(*editor, "Browse");
    auto* browser = findControl<SampleBrowserModal>(*editor);
    check(browser != nullptr, "Missing SampleBrowserModal");
    const auto library = base.getChildFile("build/sample_library");
    populateSampleFolder(library, processor.toneCache());
    browser->setFolder(library);
    auto* table = findControl<juce::TableListBox>(*browser);
    check(table != nullptr && table->getNumRows() == 8, "Expected 8 library files");
    table->selectRow(2);
    const auto selected = engine.auditionSample(0);
    check(selected != nullptr, "Missing audition selection");
    auto* sortBox = findControl<juce::ComboBox>(*browser, "Sort");
    check(sortBox != nullptr, "Missing Sort combo");
    sortBox->setSelectedId(3, juce::sendNotificationSync);
    clickButton(*editor, "Preview");
    check(engine.auditionSample(0)->sourceLabel == selected->sourceLabel, "Sort kept selected file");
    capture("assets/openFruit-browser-screenshot.png");
    clickButton(*editor, "Load sample");
    check(engine.sample(0)->sourceLabel == selected->sourceLabel, "Committed sample to track 0");

    juce::MemoryBlock session;
    processor.getStateInformation(session);
    OpenFruitAudioProcessor recalled;
    recalled.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    const auto recalledSample = recalled.engine().sample(0);
    check(recalledSample != nullptr && recalledSample->isLoaded
              && recalledSample->sourceLabel == juce::File(selected->sourceLabel).getFileName().toStdString()
              && recalledSample->name == selected->name,
          "External sample restored across session");
    check(recalled.engine().step(1, openfruit::engine::Page::D, 15).ratchets == 2,
          "Page D Track 2 step 16 ratchets restored");

    auto legacyXml = juce::AudioProcessor::getXmlFromBinary(session.getData(), static_cast<int>(session.getSize()));
    check(legacyXml != nullptr, "Parsed session XML");
    legacyXml->removeAttribute("factoryKit");
    legacyXml->deleteAllChildElementsWithTagName("SampleFiles");
    legacyXml->deleteAllChildElementsWithTagName("StepPatterns");
    juce::AudioProcessor::copyXmlToBinary(*legacyXml, session);
    recalled.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    check(recalled.engine().sample(0)->name == "808 kick", "Legacy kit restored");
    check(!recalled.engine().step(0, openfruit::engine::Page::A, 0).active, "Legacy empty pattern");

    processor.setSampleFolder(previousFolder);

    OpenFruitAudioProcessor factory;
    const auto audioDir = base.getChildFile("build/citrus-audio");
    audioDir.createDirectory();
    for (int i = 0; i < 16; ++i) {
        const auto sample = factory.engine().sample(i);
        check(sample != nullptr && !sample->channels.empty(), "Missing factory sample");
        const auto& pcm = sample->channels.front();
        const float peak = *std::max_element(pcm.begin(), pcm.end(),
                                             [](float a, float b) { return std::abs(a) < std::abs(b); });
        check(std::isfinite(peak) && std::abs(peak) >= 0.5f && std::abs(peak) < 1.0f, "Factory peak out of range");
        writeSimpleWav(audioDir.getChildFile(sample->name + ".wav"), pcm, static_cast<int>(sample->sampleRate));
    }

    for (const int rate : { 32000, 48000, 96000 }) {
        auto& synth = factory.engine();
        synth.setTrackCount(8);
        std::ranges::for_each(std::views::iota(0, 8), [&](int t) {
            auto cfg = synth.trackSettings(t);
            cfg.mode = openfruit::engine::TrackMode::Sequence;
            synth.setTrackSettings(t, cfg);
        });
        synth.prepare(rate, 480);
        synth.setPlaying(true);
        std::vector<float> song;
        constexpr int blockSize = 480;
        std::array<float, 480> left {}, right {};
        for (int page = 0; page < 4; ++page) {
            synth.setActivePage(static_cast<openfruit::engine::Page>(page));
            double energy = 0.0;
            for (int offset = 0; offset < rate * 2; offset += blockSize) {
                const int frames = std::min(blockSize, rate * 2 - offset);
                left.fill(0.0f);
                right.fill(0.0f);
                synth.process(left.data(), right.data(), frames,
                              { 120.0, page * 4.0 + 2.0 * offset / rate, true });
                for (int j = 0; j < frames; ++j) {
                    const float sample = 0.5f * (left[static_cast<size_t>(j)] + right[static_cast<size_t>(j)]);
                    check(std::isfinite(sample) && std::abs(sample) <= 1.01f, "Factory mix headroom exceeded");
                    song.push_back(sample);
                    energy += static_cast<double>(sample) * static_cast<double>(sample);
                }
            }
            check(std::sqrt(energy / (rate * 2)) > 0.025, "Starter page audio silent");
        }
        writeSimpleWav(audioDir.getChildFile("four-pages-" + juce::String(rate) + ".wav"), song, rate);
    }

    std::cout << "Native layout, controls, file restore, legacy kit and audio renders passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
