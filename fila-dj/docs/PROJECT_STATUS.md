# PHANTOM DJ — Project Status & Source Code Audit (Phase 0)

- **Product:** PHANTOM (`0.7.0`, Build `109`) — *Command the Sound*
- **Baseline Local Commit SHA:** `757687b` (pre-Phase 0 commit; updated commit SHA reported at delivery)
- **Primary Target:** Windows 10/11 x64 (`MSVC 2022` + `Qt 6.8` + `WASAPI` + `winmm`)
- **Secondary Targets:** Android `arm64-v8a`, Linux, macOS (all preserved)

## 1. Subsystem Verification Matrix

| Subsystem | Implementation Files | Classification | Honest Evidence & Gaps |
|---|---|---|---|
| **C++20 Audio Engine (4 Decks, EQ, Filters, Crossfader, WSOLA Key Lock, BS.1770-4, PFL/Split Cue)** | `native/src/audio_engine.cpp`, `native/include/djfila/audio_engine.hpp` | **Verified (Linux Automated)** / **Windows Hardware Testing Required** | Passes `djfila_audio_signal_suite` (WSOLA `-1.05 cents`, 675,000-block synthetic stress). Real Windows WASAPI speaker/headphone playback not yet tested on Windows hardware. |
| **Quantum DSP (26 Native Plugins + Feedback Suppressor)** | `native/src/plugin_rack.cpp` | **Verified (Linux Automated)** | All 26 plugins tested with real impulse/sine/speech-like signals; atomic parameter smoothing; 32-band notch feedback suppressor. |
| **Soundboard (8 Lock-Free Pads)** | `native/src/soundboard.cpp` | **Verified (Linux Automated)** | Zero-allocation audio-thread playback & quantized triggering verified in `djfila_audio_tests`. |
| **Smart Engine & Phantom Sense (BPM, Key, Phrases, AutoMix, SQLite Cache)** | `native/src/smart_engine.cpp`, `native_app/src/automix.cpp`, `native_app/qml/PhantomPerformance.qml` | **Verified (Linux Automated)** | Offline BPM/key/phrase/recommendations, Tempo/Beat/Phrase sync separation, and headphone transition preview verified offscreen. |
| **FFmpeg Local Streaming Decoder & Overview** | `native_app/src/local_decoder.cpp`, `native_app/src/media.cpp`, `native_app/src/overview.cpp` | **Verified (Linux Automated)** | `djfila_media` decodes 8 codecs (MP3, WAV, FLAC, AAC/M4A, OGG, Opus, AIFF) on Linux. Needs Windows vcpkg FFmpeg build validation. |
| **Qt 6.8 QML Desktop & Mobile UI (Embedded QRC)** | `native_app/qml/*.qml`, `native_app/CMakeLists.txt` | **Verified (Linux Offscreen)** / **Windows Hardware Testing Required** | `djfila_qt_integration` (11/11) and `--check-startup` pass offscreen. Windows HiDPI scaling, window resizing, and GPU rendering require Windows desktop verification. |
| **Multitrack WAV Recorder & Soundcheck** | `native/src/multitrack_recorder.cpp`, `native/src/soundcheck.cpp` | **Verified (Linux Automated)** | PCM16/Float32 rollover and Soundcheck venue calibration verified in `djfila_audio_tests`. |
| **Phantom Link (LAN Discovery, OpenSSL 3 Crypto, QR, Jog Sync)** | `native/src/phantom_link_crypto.cpp`, `native_app/src/phantom_link.cpp`, `native_app/qml/PhantomLink.qml` | **Simulated / Loopback Verified** / **Physical Cross-Device Testing Required** | 6/6 loopback tests pass (`2.9–3.0 ms` median). Physical Windows PC <-> Android phone Wi-Fi/hotspot testing pending. |
| **Native MIDI Controller Manager (Windows `winmm`, Learn, Jog, Pads, LED, JSON Profiles + QML Drawer)** | `native/include/djfila/midi_controller.hpp`, `native/src/midi_controller.cpp`, `native_app/src/midi_backend.cpp`, `native_app/qml/MidiPanel.qml` | **Verified (C++20 + Qt Integration on Linux)** / **Compiled-Untested on Windows (`winmm`)** | Mapping, Learn, relative JogWheel, Deck/Mixer/Safety dispatch, LED output, JSON persistence, and `MidiPanel.qml` verified in `djfila_audio_tests` + `djfila_qt_integration`. Physical Windows USB MIDI controller I/O requires Windows hardware testing. |
| **Local Web Preview** | `server/app.mjs`, `web/*` | **Verified (Local Dev Preview Only)** | `npm test` (9/9), `test:dom` (2/2), `test:smart` (4/4), `test-preview-parity` (4/4). Strictly a dev tool; native app has zero dependency on it. |
| **Direct WASAPI Exclusive Mode & ASIO** | *(not yet implemented)* | **Missing** | Current Windows audio uses Qt6Multimedia (`QAudioSink`/`QAudioSource` -> WASAPI Shared Mode). |
| **Native Stem Separation** | *(intentionally disabled)* | **Missing (Honest Unavailable State)** | Kept disabled until a genuine licensed local model is integrated; never faked with EQ. |
| **Android ARM64 APK Build** | `native_app/android/*` | **Blocked on Current Host** | Alpine ARM64 PRoot lacks Qt 6.8 Android kit, Android SDK/NDK, and Gradle toolchain. |

## 2. Known Bugs, Gaps & Technical Debt

1. **No physical Windows audio test yet:** Previous Windows audio issues (buffer underruns, device switch recovery, exclusive latency, split-cue routing on multi-channel USB interfaces) cannot be reproduced on Alpine ARM64 and must be diagnosed directly on Windows 10/11 hardware.
2. **Physical MIDI controller profile pending:** `MidiControllerManager`, `StudioBackend` MIDI dispatch, and `MidiPanel.qml` are wired and verified via automated tests; hardware-specific controller mapping profiles will be added once the target physical DJ controller model is provided.
3. **GitHub remote unlinked in PolyDev:** See [`REPOSITORY_SYNC_REPORT.md`](REPOSITORY_SYNC_REPORT.md) for safe synchronization with `https://github.com/brady347-lang/djprogram`.
