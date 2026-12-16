# Changelog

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
