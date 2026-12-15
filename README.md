# openFruit

A 16-track drum sampler and step sequencer plugin with four 16-step pattern pages, song arrangement mode, and a pitch-analyzed sample browser.

[Download latest release](https://github.com/alanmarcero/openFruit-releases/releases/latest) | [Install with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager-releases/releases/latest) | [All plugins](https://alanmarcero.com/plugins)

![openFruit](docs/screenshots/preview.png)

## Features

openFruit sequences up to 16 drum or sample tracks across four 16-step pattern pages (`A`, `B`, `C`, `D`). Press `Play` to arm host transport sync or run on the internal clock in standalone mode. Track count switches between 4, 8, 12, and 16 lanes, and a `Mix` toggle swaps the step pads for per-track level and pan controls.

Song mode arranges four sections (`Section 1` to `Section 4`), each assigned to a pattern page and a length of 1 to 32 bars. Enabling `Fill` plays page `D` during the final bar of that section, and `Follow` tracks the currently playing pattern on the grid.

Each track runs 4-voice polyphony with a Kaiser-windowed polyphase sinc resampler and an octave mip-map pyramid for pitched playback in forward or reverse. Per-voice processing includes 12 dB/oct zero-delay-feedback state-variable high-pass and low-pass filters, drive, and an ADSR amplitude envelope, summed into a master stage with an output limiter. Audio output is stereo with 0 samples of reported latency.

The built-in Citrus kit provides 16 synthesized percussion and bass one-shots (kick, snare, clap, closed and open hats, rim, two toms, shaker, sub bass, bell, chord stab, wood pluck, metal hit, zap, and ride) alongside 5 factory presets (`Citrus`, `Blank`, `Syncopated Hats`, `Halftime`, `Tom Fill`). The sample browser reads WAV/BWF, AIFF/AIFC, MP3, FLAC, Ogg Vorbis, and OS-supported audio formats, runs background pitch and duration estimation, and supports folder drops, search, sorting, Autoplay, and Preview. Saved DAW sessions embed loaded user samples as deduplicated FLAC data.

Workflow tools include Undo/Redo (`Cmd/Ctrl+Z`, `Shift+Cmd/Ctrl+Z`), A/B slots (`A>B`, `B>A`), four dark editor themes (`Cyberpunk Neon`, `Fruity Classic`, `Synthwave Outrun`, `Acid Matrix`), searchable user presets with favorites under `Documents/Alan Marcero/openFruit/Presets`, right-click `Lock Param`, and right-click MIDI CC (0-127) mapping saved per instance.

## Controls

| Section | Controls | Range / options |
| --- | --- | --- |
| Global transport | Pattern page, Track count, Song mode, Theme | Pages `A`-`D`, 4 / 8 / 12 / 16 tracks, 4 themes |
| Groove and output | Swing, Accent, Accent every, Humanize, Master, Output | Swing 0-50%, Accent 0-100% every 2-16 steps, Humanize 0-100%, Output -24.0 to +12.0 dB |
| Song sections (x4) | Page, Bars, Fill | Pages `A`-`D`, 1-32 bars, Fill on/off |
| Per-track voice (x16) | MIDI channel, Step rate, Pitch, Level, Pan, Drive, Nudge, Groove, Mute, Solo | Channels 1-16, `1/16` / `1/32` / `1/64`, -24 to +24 st, Drive 0-100%, Nudge -50% to +50%, Groove 0-50% |
| Per-track filter & env | High-pass, Low-pass, Attack, Decay, Sustain, Release | HPF 20 Hz-2 kHz, LPF 20 Hz-20 kHz, Attack/Decay 0-10 s, Sustain 0-100%, Release 0-20 s |
| Per-step (right-click / drag) | Velocity, Pitch, Probability, Ratchets, Timing offset, Sample start/end, Reverse, Choke group | Pitch -24 to +24 st, 1-8 ratchets, reverse on/off |

## Screenshots

Song mode arrangement bar with four sections and pattern fill controls:

![openFruit Song mode](assets/openFruit-song-mode-screenshot.png)

Per-track voice settings panel showing MIDI channel, step rate, mix, drive, filters, and ADSR controls:

![openFruit voice settings](assets/openFruit-track-settings-screenshot.png)

Sample library browser with pitch estimation, duration readout, search, and live auditioning:

![openFruit sample library](assets/openFruit-browser-screenshot.png)

## Formats and platforms

`CMakeLists.txt` configures the plugin for `VST3`, `AU`, `LV2`, and `Standalone` targets (with `AU` built on macOS).

All plugins in this collection are in beta. Prebuilt GitHub releases currently ship Windows x64 binaries (`openFruit-Windows.zip`), while macOS and Linux release builds are not yet kept up to date.

## Build from source

Requires CMake 3.22 or newer and a C++20 compiler. CMake fetches JUCE 8.0.9 and Catch2 v3.9.1 automatically via `FetchContent` (or reuses local checkouts if present in `../openClapper/build/_deps/`).

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build --output-on-failure
```

On multi-config generators such as Visual Studio or Xcode, pass `-C Release` to `ctest`.

## License

GNU Affero General Public License v3.0 (AGPL-3.0). See [LICENSE](LICENSE). JUCE remains under its own license.
