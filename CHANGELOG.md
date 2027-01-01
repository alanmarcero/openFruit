# Changelog

## v2.4.2

- Replaced floating-point `std::to_chars` serialization in `ToneCache` on Apple `libc++` with C-locale `snprintf_l` formatting and lowered the macOS Universal deployment target from `13.3` to `11.0` (Big Sur and later).

## v2.4.1

- Added per-track `Loop` mode (`Loop` toggle in the Track inspector, `track_loop_<n>` parameters) for seamless continuous repeat of loops while MIDI notes are held, with edge-clamped sinc boundary handling, zero-drift leaky discontinuity cancellation at non-zero loop seams, and clickless release on note-off or DAW stop.
- Added per-track Tempo Match speed multiplier (`1/2x` / `1x` / `2x` cycle button beside `Loop`, `track_tempo_mult_<n>` parameters) for instant live half-time and double-time loop stretching without changing pitch.
- Added automatic tonic detection for polyphonic/melodic loops when `ROOT` is set to `Auto`, parsing explicit filename key tags (`Gm`, `G_scale`, `G_chords`, `F#min`, `Bb`, `Key_C`, `D3`, etc.) and falling back to the loop's beat-1 sustained pitch class for untagged melodic riffs.
- Upgraded `AutoTuner` WSOLA with correlation-compensated overlap-add (CC-OLA) constant-power window normalization to eliminate -3 dB grain tremolo on chords, melodic loops, snares, and drum breaks, plus smooth unity convergence on pitch-bend release, live time-preserving Track `PITCH` engagement on unaltered playing loops, WAV `acid` one-shot flag filtering, and embedded loop BPM persistence across FLAC session save/restore.
- Added a live sample playhead indicator on both the Track and Step inspector waveforms, click-to-audition on the Track waveform, an active MIDI key/action readout (`Unaltered` / `Lock` / `Shift` / `Sync`), `Nat <key>` natural-key badges in both `Octaves` and `Channels` MIDI modes, estimated BPM labels for loop-length files in the sample browser, and `Esc` cancellation for active `MIDI Learn`.

## v2.4.0

- Rebuilt pitch and MIDI tuning with per-track `TUNE` modes (`Auto`, `Lock`, `Shift`, `track_tune_mode_<n>` parameters):
  - `Auto` inspects each sample's harmonicity, pitch stability, and polyphony on load—choosing monophonic `Pitch Lock` for single-note tonal samples and polyphonic `Transpose` for chords, multi-note melody loops, and unpitched percussion.
  - `Lock` tracks frame-by-frame pitch contours to pull drifting/detuned notes onto exact target pitches without changing duration, paired with an adaptive harmonic comb filter scaled by measured off-harmonic energy (rolled off above 1 kHz for clean cymbals/hats) and full unaltered transparent bypass when already cleanly in tune on the natural root.
  - `Shift` transposes chords and multi-note melodic loops uniformly (for example, `G -> A -> E` played on `C` becomes `C -> D -> A`) with transient-locked stereo WSOLA while preserving duration and simultaneous Tempo Match.
- Added `MIDI INPUT` routing mode (`Octaves` / `Channels`, `midi_routing` parameter) beside `TRACKS` in the transport strip, defaulting to `Octaves`: Track 1 listens to Octave 3 (`C3-B3`), Track 2 to Octave 2 (`C2-B2`), Track 3 to Octave 1 (`C1-B1`), Track 4 to Octave 0 (`C0-B0`), Track 5 to Octave 4 (`C4-B4`), continuing through Oct 8, Oct -1, and Oct -2 on any channel. Each track plays monotonically across its octave with its natural pitch class (`Nat` badge on the waveform, or `C` for atonal samples) playing unaltered, lower keys tuning down, and higher keys tuning up. `Channels` mode restores per-track MIDI channel routing (Ch 1-16).
- Added per-track `Tempo Match` (`T` toggle on each track row, `Tempo` button in the Track inspector, `track_tempo_match_<n>` parameters) with transient-barrier anti-flamming WSOLA, live DAW tempo tracking, and clickless mid-playback engagement, detecting loop tempo from filename BPM tags, WAV `acid` chunks (float tempo and beat count), FLAC/MP3/Ogg metadata, and bar-aligned duration + reverb-tail onset periodicity.
- Added interactive right-click `MIDI Learn` and `MIDI Unlearn` with a live learning banner and status readout across all automatable controls.

## v2.3.2

- Add portable C-locale floating-point TSV parsing in `ToneCache` on Apple `libc++` and publish cross-platform Windows, macOS Universal, and Linux release archives.

## v2.3.1

- Cut real-time audio CPU demand by roughly 4x in multi-track grooves and over 5x under 64-voice polyphonic load at 64-sample ASIO buffer sizes: replaced runtime `sin`/`besselI0` sinc resampling with precomputed Kaiser polyphase tables and SSE2 16/32-tap dot products, added a unity-pitch sample read fast path, bypassed inactive voice filters and duplicate right-channel processing on mono samples, replaced per-sample `cosh`/`log`/`tanh` saturation with a 512-knot cubic Taylor `LogCoshTable` and 2-lane SSE2 halfband oversampling, and added a linear master-bus fast path below the limiter knee.
- Enabled `ClangCL` `-O3` release optimization on Windows builds.

## v2.3.0

- openFruit now defaults to 4 visible tracks and `MIDI Input` mode on all 16 tracks (`track_count` defaults to `4 Tracks`; `track_mode_<n>` defaults to `MIDI Input`).
- Dedicated `<` and `>` sample buttons now flank each track's sample pad in the channel rack and the selected sample well in the Track inspector, replacing the hidden hover-only pad edge zones and the inspector's track-stepping arrows.
- Pressing the Left and Right arrow keys from the main view steps and auditions the selected track's previous or next sample (using the slot's folder and filters, or cycling the built-in kit samples when no folder is set).

## v2.2.0

- openFruit stops sounding when the DAW stops. Samples that were playing fade out over 3 ms instead of playing to their end. Pausing with openFruit's Play button does the same.
- In a DAW, the pattern plays only while the DAW transport plays. openFruit's Play button (and Space) arms or disarms the sequencer and no longer runs a free clock while the DAW is stopped. The standalone app keeps its own clock.
- Each track has a Play mode in the inspector's Track tab (also the 	rack_mode_<n> parameter). Auto/Sequence (the default) plays the step pattern and ignores MIDI notes. MIDI Input plays the sample from MIDI notes on the track's MIDI channel and ignores the steps, which are dimmed in the rack. Sessions that played tracks from MIDI notes need those tracks set to MIDI Input.

## v2.1.0

- The sample browser remembers where you were. A Folders menu lists pinned and recent folders, the subfolders of the current folder and common places, Up and Back buttons (Alt+Up, Alt+Left) move between folders, and the sort order, Autoplay and the new Level match setting persist between sessions. The folder bar shows the end of a long path and how many samples match.
- Every track slot has its own browser folder, search, tone filter and sort. Scrolling the mouse wheel over a slot's sample pad, or clicking the arrows that appear at its ends, loads the previous or next sample in that folder with the slot's filters applied, and plays it.
- The browser's Up and Down keys move through the list while the search box has focus, Ctrl/Cmd+F focuses the search box, and Backspace goes to the parent folder.
- Autoplay stops the previous sample when you select another and when the browser loses focus. A sample no longer keeps sounding after you cancel or load.
- Level match (on by default) lowers loud samples to -8 dBFS peak when they load. Browsed samples used to play at full scale, far above the Citrus kit.
- Level, Pan, Drive and Pitch changes apply to a sample that is already playing, with level and pan smoothed over 5 ms. They used to apply from the next hit.
- Auto root now places a sample's natural pitch in octave 3. A clear tone keeps its note name (a D7 hat plays naturally on D3) and an unclear tone plays naturally on C3. It used to use the detected octave or C4, so many samples needed a high key. Root note overrides are unchanged.

## v2.0.4

- Moved the version readout from the top-left utility bar to the bottom-right of the docked hover info bar, clear of the window resize grip.
- Excluded `python`, `python3*`, and `pythonw` helper processes from writing the last-session state file.
- Verified non-empty Windows VST3 bundle binaries in CI before `pluginval` validation and refreshed screenshots.

## v2.0.3

- Added `MISSING` sample badges, borders, and tooltips on rack pads and the inspector waveform, direct audio file drag-and-drop onto `InspectorPanel`, and full pitch/duration waveform readouts.
- Fixed decimal-preserving `tune` and `rootNote` text parsing (`-6.5 st`, `L40`/`R40`, `Auto`), prevented 16-track compact step-badge overlap, and propagated all four colour themes live.
- Added two-stage `Esc` search clearing in modals, macOS `Ctrl+click`/`Alt+click` step inspection, `TrackRow` drag page pinning during Song-Follow, and refreshed README screenshots.

## v2.0.2

- The README screenshots show the current editor.
- Notes released while the host bypasses openFruit stop. A long sample kept sounding after bypass ended.
- pluginval, auval and the VST3 test host no longer write the last-session file.
- Accent adds up to 6 dB on top of the step velocity. Above 17.6% it added no more level, and a step at full velocity got no accent. Sessions with Accent above 0 play their accented steps louder.
- Extended Settings hides the tuning file and Reset to 12-TET buttons, which did nothing in openFruit.
- Standalone crash recovery reads the settings file the app writes.
- Switch parameters restore as fully on or off when a session loads.
- The Settings Guide lists the file types that drag and drop imports (.preset, .xml, .fxp, .zip) and Esc as a close key. It named .syx and .mid files and a drag-out button that openFruit does not have.
- The plugin reports a 19 s tail, which covers the longest release, so offline bounces keep the whole release. It reported no tail.
- Extended Settings hides the controls that openFruit does not use, and the Post-FX tab.

## v2.0.1

- Adds Key and Root selectors to the Track tab. With a Key set, sequenced and auditioned hits shift by -6 to +5 semitones to the nearest octave of that note. Root sets the sample's root note; on Auto, the detected root is used, its fine detune is cancelled, and a sample with an unclear tone is not shifted.
- MIDI notes play each sample relative to its root (Root, or the detected root on Auto) across +/-48 semitones; a sample with an unclear tone and Root on Auto plays from MIDI note 60.
- Adds a tone filter next to the sample browser's search field. It shows only samples whose detected root is the chosen note, in any octave, and unclear tones (shown with ~) match on their detected note.

## v2.0.0

- Rewrites the engine, sample analysis, processor and editor from scratch with the same features. Parameter IDs, sessions, presets and factory kits stay compatible with v1, so existing projects and `.preset` files open unchanged.
- New single-window layout: a utility bar, a transport strip with a bar/beat LCD and the groove, track-count and gain controls, an optional song strip, a channel rack with inline mute, solo, level and pan per track, and a docked inspector with Track and Step tabs.
- Step settings (velocity, probability, pitch, timing, ratchets, choke group, reverse, sample start and end with draggable handles) are edited in the Step tab; right-click a pad to select it.
- Embedded Jost and JetBrains Mono fonts. Keyboard: Space plays or pauses, Up/Down select a track, Ctrl/Cmd+Z undoes.
- Multi-out now has 16 aux buses, and a track routed to its aux bus leaves the main mix.
- Muted and solo-silenced tracks no longer trigger or choke, and playing voices keep moving while silent.
- MIDI note-off with Release 0 fades over 3 ms instead of clicking.
- The master chain applies the output gain before the limiter, so the output never exceeds 0 dBFS, and the clipper stays transparent below -1 dBFS.
- The audio thread no longer locks, allocates or frees memory when samples or patterns change.
- The tone cache moves to the app data folder and merges with other instances; the sample-browser folder moves from the session to the app settings.
- Library saves can no longer overwrite factory kit names, Revert returns to the last saved kit, Mutate is one undo step and leaves page, theme, routing and mute/solo alone, and every kit load from the Library is undoable.
- The host program list and favourites are cached instead of re-read from disk on every query, and autosave reuses each sample's encoded FLAC.

## v1.11.0

- Upgrades with program exposure, multi-out buses, shared MIDI/suite library, and CLAP plugin format.
- Guards multi-bus mono buffer bounds with zero-allocation oversized mono block chunking, preserves locked master section across state/preset recall, and fixes temp WAV overwrite and Linux standalone config path.

## v1.10.7

- Unifies parameter locking across all parameters under a single Right/Alt-click `Lock Param` menu item (checked when enabled) and removes separate lock icons and section locks.
- Adds a Value submenu alongside MIDI CC in knob/control right-click menus.

## v1.10.6

- Adds right-click MIDI CC parameter assignments saved with the session.

## v1.10.5

- Update `render_ui_snapshot` sample restoration check to expect redacted basename-only `filePath` values.

## v1.10.4

- Stops auto-loading or re-embedding arbitrary local filesystem paths from untrusted session XML without embedded FLAC blobs and strips full directory paths from saved sample metadata.
- Caps embedded FLAC decoding size and detaches the preset browser list model on destruction.

## v1.10.3

- Polishes padlock badges, controls, overlays, and preset browsing.
- Aligns the JUCE 8 license and hardens CI.

## v1.10.2

- **Parameter Locking:** Add per-parameter locking across every plugin parameter, persisted in session state and preserved across preset loads and randomization.

## v1.10.1

- **UI & Suite Fixes:** UI polish, sample browser search/persistence/Enter/drop, Mix view, row-paint and step markers, unit formatting and typed-value entry, per-slot A/B undo, inline confirms, and screen-reader titles.

## v1.10.0

Core DSP engine upgrades across resampling, filtering, dynamics, and timing:

- **Kaiser-windowed polyphase sinc resampler:** Suppresses downward imaging and upward sidelobe aliasing during pitch-shifted playback.
- **Octave mip-map pyramid:** Pre-computed anti-aliased octave mip levels in `WavReader`/`AudioSampleBuffer` with automatic octave selection in `SampleVoice`.
- **12 dB/oct ZDF TPT SVF:** Per-voice zero-delay-feedback state-variable filters with resonance, pitch tracking, and live tail updates.
- **ADAA saturation:** Antiderivative antialiased `tanh` saturation per voice to suppress high-frequency harmonic foldover.
- **Exponential RC ADSR envelope:** Convex attack and concave decay/release curves modeled on analog RC behavior.
- **Click-free choke & voice stealing:** Cosine crossfade tails on voice choke and stealing.
- **Trim-boundary micro-fades:** Raised-cosine micro-fades and clamped interpolation at non-zero sample trim boundaries.
- **Key-normalized pitch mode:** Automatic tuning compensation using `SonicAnalyzer` root-note offset and `detuneCents`.
- **Sub-sample ratchets & Gaussian humanize:** Sub-sample fractional ratchet interpolation and Gaussian micro-timing and micro-cent pitch jitter.
- **Sample-smoothed master volume & 4x oversampled limiter:** Per-sample `masterVolume` smoothing and 2 ms lookahead 4x-oversampled master bus limiting.
