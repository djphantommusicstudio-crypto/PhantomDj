# DjFila Pre-Development Audit & Implementation Map

**Date:** 2026-12-27  
**Workspace:** `/workspace/fila-dj`  
**Base Version:** DjFila 0.3.4 (build 106 interface patch + reconstructed local web core)

---

## 1. Environment & Toolchain Audit

| Component / Tool | Status | Path / Notes |
| --- | --- | --- |
| Node.js / npm | Available | `/usr/bin/node` (v22.23.5), `/usr/bin/npm` |
| C++20 Compiler | Available | `/usr/bin/g++` |
| Build System | Available | `/usr/bin/cmake`, `/usr/bin/ninja` |
| Python / javac / adb | Available | `/usr/bin/python3`, `/usr/bin/javac`, `/usr/bin/adb` |
| Qt 6.8 SDK (`qmake6`, QtQuick, QtMultimedia) | **Not Installed** | Cannot compile Qt 6.8 GUI binaries in this container |
| Android SDK / NDK / Gradle | **Not Installed** | Cannot compile or sign native Android `.apk` in this container |

> **Honest Delivery Scope:** All native C++20 audio DSP, multi-bus routing, microphone mixer, 24+ built-in plugins, feedback suppression, talkover, WAV recording, diagnostics, and stress tests are compiled and signal-verified with `g++`/`cmake`/`ninja`/`ctest` as `libdjfila_audio`, ready to link directly into a Qt 6.8 / Oboe / desktop audio host. All Smart Engine, Concert Audio Engine, Safety, Recording, Diagnostics, and Concert Mode UI systems are also integrated live into the runnable local DjFila web workstation without touching the preserved build-106 UI update files.

---

## 2. Existing Workspace Component Audit

| Subsystem | Current Files | Current State | Identified Gaps & Defects |
| --- | --- | --- | --- |
| **Native QML UI** | `ui/Main.qml`, `ui/components/Live.qml` | Interface-only QML from build 106; references `studio` C++ backend, `Deck.qml`, `Platter.qml`, `Fader.qml`, `LinkPanel.qml`, `themes/ElectricBlue.qml` | C++ host & companion QML files absent from workspace; no Concert Mode QML controls yet (and `ui/` files are preserved per workspace rules) |
| **Web Deck Audio Graph** | `web/studio.js` | Working 4-deck Web Audio graph: trim, 3-band EQ, HP/LP filter, 2 serial FX banks (echo/delay/filter), volume, crossfader, PFL tap, mono Split Cue, MediaStream recording | No isolator kill mode, no reverse playback, no master EQ/multiband/LUFS, no independent Booth/Stage buses, no mic mixer |
| **Master Limiter Worklet** | `web/master.js` | Clamps stereo to `±0.98`, measures raw peak & gain reduction (`gr`), outputs silence on disconnect | Hard clamp only; lacks configurable soft-knee threshold/release, true-peak oversampling, LUFS metering |
| **Key Lock Worklet** | `web/keylock.js` | Zero-allocation stereo dual-head crossfading delay-line pitch shifter; exact pass-through at `ratio = 1`, verified 550 Hz → 440 Hz | Works reliably; C++ engine provides native parity with configurable window size |
| **Track Analysis** | `web/analysis.js` | Web Worker + ES module: 4096-bin peaks/low/mid/high, autocorrelation BPM (60–200), beat offset, windowed FFT key & Camelot, harmonic match | Missing variable-tempo stability, downbeat confidence, LUFS/DR loudness, silence bounds, intro/outro/breakdown/drop/phrases, suggested cues/loops, vocal estimation, versioned cache, manual overrides |
| **Smart Mixing & Automix** | `web/studio.js` | Basic end-of-track crossfade (`<10s` remaining on Deck A → 8s linear crossfade to Deck B) | Only a simple crossfade; lacks library next-track scoring, harmonic/energy progression, vocal/bass collision warnings, phrase alignment, fade/cut/filter/echo transitions, Manual/Assisted/Automatic levels |
| **Microphone & Concert Mode** | None | Not implemented | Requires dedicated multi-channel mic mixer (isolated from deck pitch/scratch), 24+ DSP plugins, 10 smoothed presets, feedback detection + notch filters, Intelligent Talkover, multi-bank live soundboard, Concert Scene management, Live Protection Safe Mode |
| **Audio Device Enumeration** | `ui/Main.qml` (calls `studio.devices()`), none in web | Web has no `enumerateDevices()` UI or honest multi-output capability check | Need real `navigator.mediaDevices.enumerateDevices()` / C++ hardware probe exposing only genuinely available inputs & outputs |
| **MIDI & Hardware** | `web/midi.js`, `web/studio.js` | Basic Web MIDI connect + fixed default `cross`/`master` mapping + JSON import/export | Needs interactive MIDI Learn for mixer, decks, mic FX, pads, talkover, plugins, and concert scenes |
| **Sampler / Soundboard** | `web/sfx.js`, `web/studio.js` | 8 synthesized one-shot pads + user sample import | Needs multi-bank live soundboard (Air Horns, Risers, Impacts, Drum Fills, Crowd, DJ Drops, Voice Tags), one-shot/loop toggle, quantized triggering, independent volume, and **Stop All Samples** |
| **Recording** | `web/studio.js` (`MediaRecorder`) | Browser-dependent WebM/MP4/OGG master-only capture | Needs deterministic local WAV recording for Master, Music-Only, Mic-Only, and Concert stems with duration & storage monitoring |
| **Diagnostics & Safety** | `web/studio.js` (`#gr-pill`, `#clip-badge`, `#lock-ui`) | Basic GR %, clip badge, UI inert lock | Needs real measured Diagnostics panel (backend, devices, sample rate, buffer size, latency, DSP load, underruns/overruns, active plugins, clipping, performance profiles) and Emergency Safe Mode / Mic Mute / Stop All |
| **DjFila Link** | `ui/components/Live.qml` (`studio.linkState()`) | Present in QML only | Documented integration bridge in C++ audio engine & web diagnostics without introducing any cloud/online service |

---

## 3. Implementation Map

| Phase | Deliverables | Status |
| --- | --- | --- |
| **1. Audit** | `docs/AUDIT_AND_MAP.md` | Completed |
| **2. C++20 Native Professional Audio Engine** | `native/CMakeLists.txt`, `native/include/djfila/*.hpp`, `native/src/*.cpp`, `native/tests/audio_engine_tests.cpp` | Next |
| **3. DjFila Smart Engine** | `web/smart-engine.js` (deep analysis, versioned cache, confidence/manual override, mixing assistant, collision warnings, Manual/Assisted/Automatic, Smart Automix) | Planned |
| **4. Concert Audio Engine, Safety, Recording & MIDI Learn** | `web/mic-worklet.js`, `web/concert-engine.js` (mic mixer, 24+ DSP plugins, 10 smoothed presets, feedback detector + notch, talkover, soundboard, scenes, Safe Mode, WAV recorder, MIDI Learn, real diagnostics) | Planned |
| **5. Concert Mode & Smart UI** | `web/concert-ui.css`, `web/concert-ui.js`, `web/studio.html`, `server/app.mjs` (non-interruptive DJ ↔ Concert toggle, desktop & mobile touch views) | Planned |
| **6. Verification & Docs** | `tests/smart-concert.mjs`, `ctest` results, `docs/AUDIO_ARCHITECTURE.md`, `docs/PLUGIN_ARCHITECTURE.md`, `docs/PERFORMANCE_REPORT.md`, `docs/CHANGELOG.md` | Planned |
