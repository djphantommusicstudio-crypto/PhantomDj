# DjFila Plugin Rack Architecture

## 1. Overview
`DjFila Plugin Rack` (`native/include/djfila/plugin_rack.hpp`, `native/src/plugin_rack.cpp`, mirrored in `web/concert-engine.js`) provides a modular, reorderable local DSP plugin framework with built-in native plugins as the primary execution path.

## 2. Built-In Native DSP Plugins (26 Total)
- **Vocal Processing (9):** `vocal_eq`, `noise_gate`, `noise_reduction`, `compressor`, `de_esser`, `vocal_enhancer`, `expander`, `limiter`, `agc`.
- **Creative Effects (16):** `studio_reverb`, `hall_reverb`, `room_reverb`, `echo`, `tempo_delay`, `doubler`, `chorus`, `flanger`, `pitch_shift`, `vocal_tune`, `harmonizer`, `robot_voice`, `telephone`, `megaphone`, `deep_voice`, `radio_announcer`.
- **Live Sound Protection (1):** `feedback_suppressor` (32-band Goertzel resonant howl detector with parabolic frequency interpolation + 4 automatic `Q=6` notch filters).

## 3. Stability, Fault Isolation & Latency
- **Per-Slot NaN/Inf Guard:** Before each plugin executes in `PluginRack::process()`, the stereo block is copied to preallocated scratch buffers (`backupL_`, `backupR_`). If any output sample is non-finite or exceeds `1e4`, the rack immediately restores the clean audio, marks the slot faulted/bypassed, increments `crashRecoveryCount()`, and blacklists the plugin ID so it cannot disrupt the live set.
- **Safe Mode & Safe Startup:** `PluginRack::setSafeMode(true)` bypasses all slots instantaneously with zero audio dropouts. Third-party plugins are never required at startup.
- **Latency Reporting:** Each plugin exposes `PluginInfo::latencySamples`; `PluginRack::totalLatencySamples()` aggregates active non-bypassed slot latency for diagnostics and delay compensation.

## 4. External Plugin Hosting Status (Honest Scope)
`probeExternalPluginHost()` reports platform capability honestly:
- **Current Container / Web Build:** Built-in DjFila native DSP rack is active; VST3, CLAP, Audio Units, and LV2 binary hosts are **not linked** in this Alpine Linux PRoot build environment and are not claimed as active.
- **Desktop Integration Path:** When linked into a desktop host build, external VST3/CLAP/AU/LV2 plugins should run through an out-of-process scanner with a persistent blacklist before loading into `IAudioPlugin` adapters.
- **Android Path:** Built-in native C++20 DSP modules compiled via NDK (`libdjfila_audio`) without third-party desktop binary plugins.
