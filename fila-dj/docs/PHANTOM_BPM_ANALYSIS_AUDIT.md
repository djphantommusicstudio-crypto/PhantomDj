# PHANTOM BPM analysis and truthful unknown-grid audit

Base: 400578fcec485f0e6a87726286c1255ade43e7ff. Physical Android build 163 reported all loaded tracks at 120 BPM while playback and tempo adjustment worked.

## Verified source causes

- StudioBackend analyzed only the first eight decoded seconds. An unmetered/quiet intro legitimately produced no detected BPM. Both StudioBackend and AudioEngine used 120 as safe internal transport fallback; StudioBackend then exposed that fallback to the deck UI, beat grid and Link irrespective of analysis evidence. The library held the raw analysis instead, creating inconsistent metadata.
- Old integer-hop onset autocorrelation preferred exactly aligned octave harmonics: original eight-second fixtures detected 128 as 64, 132 as ~66, 174 as ~87, and 188 as ~94. On steady unmetered tones, RMS window alias could produce a false 200 or 120 BPM.
- Version 3 results could cache those unknown/incorrect opening estimates indefinitely.

## Changes

Separate internal render fallback from public analysis: known BPM requires credible rhythm confidence or explicit manual grid; unknown displays dash/zero sentinel, not counterfeit 120. Public deck, Link snapshot/delta and library agree. Sync, new beat loops/jumps, half/double and grid nudging do not use an unknown fallback. Manual BPM entry remains available; no render queue, DSP, device routing or transport speed change.

Use overlapping 50 ms RMS, minimum relative onset modulation and smoothed fractional-hop autocorrelation with harmonic selection. Beat phase comes from original unsmoothed RMS edges. Distinct later rhythm windows recover long intros: a low-priority existing index worker reads at most three 12-second windows on its own decoder, selecting credible agreement and marking variation when windows differ. Initial playback loading remains unchanged; never seek on the playing Media source. Retain the Media shared pointer to protect local snapshot lifetime, gate by loaded generation and stable deck identity, pause/retry when audio pressure requires, and preserve manual edits. Cache version 4 re-analyzes old automatic estimates while retaining matching v2/v3 manual grids. Conditional cache refinement refuses changes to an already-manual or replaced signature.

Local checks used generated synthetic signals only. The actual updated SmartEngine source linked with installed SQLite runtime and an isolated test-only C ABI declaration shim (system dev header unavailable). The two existing native SmartEngine regression methods plus the new tempo refinement method passed. A standalone exact detector experiment covered 18 tested BPMs 65–200 across four rhythmic variants; old half-tempo failures were corrected within 1 BPM. Steady 55–1000 Hz tones and 20 deterministic noise fixtures returned unknown. New Qt regression exercises actual 44.1 kHz WAV loading, long silent intro, 128 BPM refinement during active transport, true 120, unknown silent deck, retained manual correction and reload.

## Remaining gate

Windows full Qt/media/native and Android arm64 APK CI must pass; physical Android tracks, meter, UI and responsiveness still require retest. Do not claim every genre/ambiguous tempo automatically has a correct grid. If confidence is insufficient, display unknown and allow manual correction. The separate Android library-discovery branch must pass stable catalog ID/signature into initial analysis; the refinement path already uses opening.trackId/signature and retained source->path for the independent local decoder.
