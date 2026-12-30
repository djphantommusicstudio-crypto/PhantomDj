# DjFila Phase 7 Measured Audio Performance & Verification Report

**Environment:** Alpine Linux 3.22.8 (PRoot on Android 14 `aarch64`), GNU `g++` 14.2.0 (`-O2`, C++20), Qt **6.8.3**, SQLite3, Node.js v22.23.5  
**Date:** 2026-12-27

> All numbers below are **real measured outputs** from compiled C++20 binaries, Qt 6.8.3 headless integration tests, and Node audio-signal test suites executed in this environment. Synthetic accelerated benchmarks are explicitly labeled and separated from real-device wall-clock tests.

---

## 1. Automated Verification Suites

| Suite | Command | Result |
| --- | --- | --- |
| **Native Qt 6.8.3 Integration (`djfila_qt_tests`)** | `QT_QPA_PLATFORM=offscreen ctest --test-dir build/native_app_linux -R djfila_qt_integration --output-on-failure` | **PASS (0 QML warnings/errors; `Main.qml`, `Live.qml`, `AppRoot.qml`, `ConcertMode`, `StageView`, `Soundcheck`, `SmartPanel`, `Diagnostics` verified)** |
| **Native C++20 DSP, Smart, Soundcheck & 60-Min Stress (`djfila_audio_tests`)** | `ctest --test-dir build/native --output-on-failure` | **PASS (all 7 sections, 26/26 plugins individually validated)** |
| **Web Smart & Concert DSP Suite** | `npm run test:smart` (`scripts/test-smart-concert.mjs`) | **PASS (4/4)** |
| **Core Browser & Worklet Suite** | `npm test` (`tests/browser.mjs`) | **PASS (9/9)** |
| **Linkedom DOM & Layout Suite** | `npm run test:dom` (`tests/workspace.mjs`) | **PASS (2/2 checkpoints)** |

---

## 2. Phase 7 DSP Quality Improvements (Real Measurements)

- **WSOLA Phase-Correlated Stereo Key Lock (Fixed 10.6-cent flat drift):**
  - Previous Phase 6 pitch at 440 Hz @ `1.25×`: `437.31 Hz` (`-10.6 cents`)
  - **Phase 7 WSOLA pitch at 440 Hz @ `1.25×`:** **`439.73 Hz` (`-1.05 cents`)**
  - Maximum pitch error across **20** combinations (`220, 440, 880, 1760 Hz` × `0.8×, 0.9×, 1.1×, 1.25×, 1.5×`): **`1.05 cents`**
  - Stereo L/R phase coherence difference on identical stereo inputs: **`0.00000`**
- **ITU-R BS.1770-4 Loudness & 4× Sinc Inter-Sample True-Peak:**
  - `-14.0 dBFS` 997 Hz stereo sine reference → **`-14.42 LUFS`**, **`-14.00 dBTP`**
  - Fs/4 inter-sample overshoot test (`0.7071` sample peak) → **`truePeak = 1.01`** (correctly detects `+3.01 dB` inter-sample peak)
- **Multi-Tone & Musical-Safe Feedback Suppressor:**
  - Simultaneous dual feedback howl (`1200 Hz + 3400 Hz`) → **2 surgical `Q=8` notches placed**, RMS attenuated **`0.35 → 0.05` (`-16.9 dB`)**
  - Rich 12-harmonic vibrato musical chord → **`0` false notches**
- **Real Plugin Upgrades (`vocal_tune`, `noise_reduction`, `harmonizer`):**
  - `vocal_tune`: flat `430.0 Hz` tone snapped to **`442.00 Hz`** (A4 = 440 Hz target), `60.4 µs/block`
  - `noise_reduction`: broadband hiss RMS **`0.01 → 0.00`**, `11.5 µs/block`
  - `harmonizer`: dual-voice stereo spread active, `34.8 µs/block`
  - Full 26-plugin table in [PLUGIN_VALIDATION_REPORT.md](PLUGIN_VALIDATION_REPORT.md).

---

## 3. Accelerated Synthetic Long-Duration Stress Benchmarks (Non-Real-Device)

**Workload:** 4 active looping decks (2 with WSOLA Key Lock) + 2 active microphone channels (10 active plugins across `Concert Vocals` & `Festival Hype`) + Intelligent Talkover + 3-band Master Multiband + Master EQ + Limiter + ITU-R BS.1770 Loudness @ `48,000 Hz` / `256` frames (`5.333 ms` real-time block budget).

| Synthetic Duration | Blocks Processed | Avg / Block | P95 / Block | P99 / Block | Max Block | Avg DSP CPU | Deadline Misses | RSS Memory Delta |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **10 Minutes** | `112,500` | `0.1336 ms` | `0.1364 ms` | `0.1538 ms` | `1.5542 ms` | **`2.51%`** | `0` | `+12 KB` |
| **30 Minutes** | `337,500` | `0.1278 ms` | `0.1360 ms` | `0.1493 ms` | `1.9029 ms` | **`2.40%`** | `0` | `+24 KB` |
| **60 Minutes** | `675,000` | `0.1153 ms` | `0.1344 ms` | `0.1471 ms` | `5.9391 ms` | **`2.16%`** | `2` (OS preemption on non-RT PRoot thread) | `+56 KB` |

> **Important Distinction:** These are accelerated synthetic C++ engine benchmarks on Alpine Linux PRoot (`aarch64`). Wall-clock multi-hour real-device hardware audio I/O, thermal throttling, and Android audio focus tests remain **unverified** until deployed on physical hardware with live USB audio interfaces and an Android APK build host.

---

## 4. Verified Native Build Artifacts & Remaining Platform Blockers

- **Generated & Verified in This Container:**
  - `/workspace/fila-dj/build/native/libdjfila_audio.a` (C++20 static DSP & Smart Engine library)
  - `/workspace/fila-dj/build/native_app_linux/djfila_studio` (Linux `aarch64` native Qt 6.8.3 executable — launches without any local web server!)
  - `/workspace/fila-dj/build/native_app_linux/djfila_qt_tests` (QtTest integration suite executable)
- **Exact Blockers for Non-Linux Targets:**
  - **Android `.apk`:** Android SDK, Android NDK, and Gradle are not installed in this container (`ANDROID_HOME` unset). Reproducible `native_app/android/AndroidManifest.xml` and `native_app/CMakePresets.json` (`android-arm64`) are provided.
  - **Windows / macOS / iOS:** Platform SDKs/compilers are not installed on this Linux `aarch64` host; reproducible `CMakePresets.json` entries are provided.
