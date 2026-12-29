# openFruit

A 16-track drum sampler and step sequencer plugin with four 16-step pattern pages, a song arranger, and a pitch-analysed sample browser.

[Download latest release](https://github.com/alanmarcero/openFruit/releases/latest) | [Install with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager/releases/latest) | [All plugins](https://alanmarcero.com/plugins)

![openFruit](docs/screenshots/preview.png)

## Features

openFruit sequences up to 16 sample tracks across four 16-step pattern pages (`A`, `B`, `C`, `D`), starting with 4 tracks and MIDI Input mode enabled on all tracks by default. In a DAW, Play (or Space) arms the sequencer and the pattern plays while the DAW transport plays. When the DAW stops, every sounding sample fades out. The standalone app has no DAW transport, so its Play button starts and pauses the internal clock. Each track has a Play mode: MIDI Input (default) plays the sample from MIDI notes on the track's MIDI channel and ignores the steps, and Auto/Sequence plays its step pattern and ignores MIDI notes. The track count switches between 4, 8, 12 and 16 lanes.

The editor is one window. A utility bar holds undo and redo, the A/B compare slots, the kit selector, the patch library, settings, MIDI panic and the colour theme. Under it, a transport strip shows the position as bar, beat and step with the tempo, and holds the pattern pages, Song and Follow, the groove controls, the track count and the master and output gain. The channel rack lists each track with mute, solo, level, pan, `<` and `>` sample buttons around its sample pad (with a waveform thumbnail and the detected note), a browse button and its 16 pads. The inspector on the right edits the selected track or step, with `<` and `>` sample buttons around the selected sample name (also driven by the Left and Right arrow keys from the main view).

Song mode arranges four sections, each assigned to a pattern page and a length of 1 to 32 bars. With Fill on, a section plays page `D` during its last bar. Follow keeps the rack on the page that is playing.

Each track plays 4-voice polyphony through a Kaiser-windowed polyphase sinc resampler with an octave mip-map for pitched playback, forward or reversed, with per-track key tuning and MIDI root note tracking for chromatic sample playing. Each voice has 12 dB/oct zero-delay-feedback high-pass and low-pass filters, oversampled drive and an ADSR envelope. The master stage applies the master and output gain, then a soft-knee limiter, so the output stays below 0 dBFS. Latency is 0 samples. Tracks can also feed 16 separate stereo outputs.

The built-in Citrus kit provides 16 synthesised one-shots (kick, snare, clap, closed and open hats, rim, two toms, shaker, sub bass, bell, chord stab, wooden pluck, metal hit, zap and ride) and 5 factory kits (`Citrus`, `Blank`, `Syncopated Hats`, `Halftime`, `Tom Fill`). The sample browser reads WAV/BWF, AIFF/AIFC, MP3, FLAC, Ogg Vorbis and other OS-supported formats, estimates each file's pitch and length in the background, and supports folder drops, search, root-tone filtering, sorting, Autoplay and Preview. You can also drop audio files straight onto a track. Saved DAW sessions embed loaded samples as deduplicated FLAC data. The browser remembers pinned and recent folders (Folders menu, Up, Back), its sort order and Autoplay between sessions. Each track slot keeps its own folder, search, tone filter and sort; clicking `<` or `>` beside a track's sample in the rack or inspector, pressing the Left or Right arrow keys from the main view, or scrolling over a sample pad steps through that slot's folder with those filters applied (or through the built-in kit samples before a folder is chosen). Autoplay stops when you change samples or leave the browser, and Level match lowers loud samples to -8 dBFS so they sit with the Citrus kit. Auto root plays a sample at its natural pitch in octave 3 (C3 when the tone is unclear). Level, Pan, Drive and Pitch changes apply to a sample that is already playing.

Workflow tools include Undo/Redo (`Ctrl/Cmd+Z`, `Shift+Ctrl/Cmd+Z`), A/B slots (`A>B`, `B>A`), four colour themes (`Cyberpunk Neon`, `Fruity Classic`, `Synthwave Outrun`, `Acid Matrix`), searchable user kits with favourites under `Documents/Alan Marcero/openFruit/Presets`, a patch library with banks and import/export, and a right-click menu on every control with `Lock Param`, MIDI CC assignment (0-127, saved per instance) and a value list.

## Pads

| Gesture | Result |
| --- | --- |
| Click | Toggle the step |
| Drag up or down | Set velocity (turns the step on) |
| Drag across the row | Paint steps on or off |
| Right-drag up or down, or Alt/Cmd+wheel | Tune the step in semitones |
| Right-click | Select the step and open it in the Step tab |
| Right-click the track number | Copy, paste, clear or shift the row |
| Right-click a page button | Copy, paste, clear or shift the whole pattern |

A pad shows its velocity as a fill height, probability as a hatch with a percentage, ratchets as dots, the pitch offset, a timing chevron, a reverse mark, the choke group and the trimmed sample region.

## Controls

| Section | Controls | Range / options |
| --- | --- | --- |
| Transport strip | Pattern page, Song, Follow, Track count | Pages `A`-`D`, 4 / 8 / 12 / 16 tracks |
| Groove and gain | Swing, Accent, Every, Human, Master, Output | Swing 0-50%, Accent 0-100% every 2-16 steps, Human 0-100%, Output -24.0 to +12.0 dB |
| Song sections (x4) | Page, Bars, Fill | Pages `A`-`D`, 1-32 bars, Fill on/off |
| Track tab (x16) | Play mode, MIDI channel, Root note, Key tuning, Step rate, Pitch, Level, Pan, Drive, Nudge, Groove | Auto/Sequence or MIDI Input, channels 1-16, root note tracking, `1/16` / `1/32` / `1/64`, -24 to +24 st, Drive 0-100%, Nudge -50% to +50%, Groove 0-50% |
| Track tab filter and envelope | High-pass, Low-pass, Attack, Decay, Sustain, Release | HPF 20 Hz-2 kHz, LPF 20 Hz-20 kHz, Attack/Decay 0-10 s, Sustain 0-100%, Release 0-20 s |
| Step tab | On, Velocity, Probability, Pitch, Timing, Ratchets, Choke group, Reverse, Start/End | Pitch -24 to +24 st, Timing -50% to +50%, 1-8 ratchets, choke groups 1-4 |

## Screenshots

Song mode with four sections and a fill on the first:

![openFruit song mode](assets/openFruit-song-mode-screenshot.png)

The Step tab editing a ratcheted, tuned and trimmed step:

![openFruit step editor](assets/openFruit-step-editor-screenshot.png)

The sample browser with pitch and length estimates:

![openFruit sample browser](assets/openFruit-browser-screenshot.png)

The four colour themes (`Cyberpunk Neon`, `Fruity Classic`, `Synthwave Outrun`, `Acid Matrix`):

![Cyberpunk Neon](assets/openFruit-theme-0.png)
![Fruity Classic](assets/openFruit-theme-1.png)
![Synthwave Outrun](assets/openFruit-theme-2.png)
![Acid Matrix](assets/openFruit-theme-3.png)

## Installation

Install with [OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager/releases/latest) (recommended) to download and place plugin binaries automatically.

For manual installation on Windows x64, download `openFruit-Windows.zip` from the [latest GitHub Release](https://github.com/alanmarcero/openFruit/releases/latest), extract it, and copy the formats you use into standard system plugin directories:

- VST3 (`openFruit.vst3`): `C:\Program Files\Common Files\VST3`
- CLAP (`openFruit.clap`): `C:\Program Files\Common Files\CLAP`
- LV2 (`openFruit.lv2`): `C:\Program Files\Common Files\LV2`
- Standalone (`openFruit.exe`): run from any folder

If macOS or Linux release archives are published later, standard plugin folders are `/Library/Audio/Plug-Ins/VST3`, `/Library/Audio/Plug-Ins/Components` (AU), and `/Library/Audio/Plug-Ins/LV2` on macOS, and `~/.vst3` and `~/.lv2` on Linux. Rescan plugins in your DAW after copying files.

## Formats and platforms

`CMakeLists.txt` configures the plugin for `VST3`, `AU`, `LV2`, `CLAP` and `Standalone` targets (with `AU` built on macOS).

All plugins in this collection are in beta. Prebuilt GitHub releases currently ship Windows x64 binaries (`openFruit-Windows.zip`), while macOS and Linux release builds are not yet kept up to date.

## Build from source

Requires CMake 3.22 or newer and a C++20 compiler. CMake fetches JUCE 8.0.9 and Catch2 v3.9.1 automatically via `FetchContent` (or reuses local checkouts if present in `../openClapper/build/_deps/`).

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build --output-on-failure
```

On multi-config generators such as Visual Studio or Xcode, pass `-C Release` to `ctest`. Add `-DOF_BUILD_TOOLS=ON` to build `render_ui_snapshot`, which renders the screenshots above when run from the repository root.

The source is split into `Source/Engine` (DSP in plain C++, plus decoding, pitch analysis and the factory kits), `Source/Processor` (parameters, state, MIDI, kits) and `Source/Editor` (the UI). `Source/suite` is the library shared by all Alan Marcero plugins.

## License

GNU Affero General Public License v3.0 (AGPL-3.0). See [LICENSE](LICENSE) and [THIRD_PARTY.md](THIRD_PARTY.md). JUCE remains under its own license. The embedded Jost and JetBrains Mono fonts are under the SIL Open Font License ([assets/fonts](assets/fonts)).
