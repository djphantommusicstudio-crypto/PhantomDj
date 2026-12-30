# PHANTOM DJ — System Architecture

**PHANTOM** (*Command the Sound*) is a native, offline-first DJ and live performance workstation (`0.7.0`, Build `109`). Primary production target: **Windows 10/11 x64**; secondary targets: **Android arm64-v8a**, **Linux**, and **macOS**.

## 1. Core Architectural Principle: Offline-First & Single Authoritative Engine

- Zero cloud infrastructure: no Cloudflare, Supabase, Firebase, Render, mandatory online accounts, or external AI APIs.
- All audio processing, track analysis, SQLite library storage, MIDI mapping, recording, and Phantom Link local networking execute locally.
- The browser preview (`server/app.mjs` + `web/`) is strictly a local development/preview aid; the native desktop/mobile binary has **zero** dependency on Node.js or a browser.

## 2. Layered Component Map

```text
+-----------------------------------------------------------------------+
|  Qt 6.8 QML UI (Embedded QRC qrc:/phantom/)                           |
|  AppRoot.qml, PhantomPerformance.qml, FourDeckView.qml, ConcertMode,  |
|  Soundcheck.qml, SmartPanel.qml, Diagnostics.qml, PhantomLink.qml     |
+-----------------------------------+-----------------------------------+
                                    | Q_INVOKABLE / Signals (UI Thread)
+-----------------------------------v-----------------------------------+
|  StudioBackend (native_app/src/studio_backend.cpp)                    |
|  - QAudioSink / QAudioSource (Qt6Multimedia -> WASAPI on Windows)     |
|  - FFmpeg libavformat/libavcodec/swresample streaming decoder         |
|  - SQLite3 local library & analysis cache                             |
|  - PhantomLinkService (dedicated network thread, LAN/Wi-Fi only)      |
+-----------------------------------+-----------------------------------+
                                    | Lock-free SPSC rings & atomics
+-----------------------------------v-----------------------------------+
|  Phantom Core — libdjfila_audio (C++20 static library in native/)     |
|  - AudioEngine (32-bit float, 4 decks, WSOLA Key Lock, 3-band EQ,     |
|    HPF/LPF, crossfader curves, PFL/Split Cue, ITU-R BS.1770-4 meter)  |
|  - Quantum DSP PluginRack (26 built-in native plugins, atomic params) |
|  - SoundboardEngine (8 lock-free pads, quantized trigger)             |
|  - SmartEngine (BPM, beat-grid, Camelot key, phrases, AutoMix)        |
|  - MultitrackWavRecorder (background writer, PCM16/Float32 rollover)  |
|  - MidiControllerManager (Windows winmm I/O, Learn, Jog/Pad/LED JSON) |
|  - PhantomLinkCrypto (OpenSSL 3 Ed25519/X25519/HKDF/AES-256-GCM + QR) |
+-----------------------------------------------------------------------+
```

## 3. Native Audio Signal Path

`Music File (MP3/WAV/FLAC/AAC/M4A/OGG/OPUS/AIFF)` -> `FFmpeg Streaming Decoder (background)` -> `Deck Ring Buffer` -> `Deck DSP (Gain/Trim, WSOLA Key Lock, Scratch/Slip, 3-band EQ, Filter, Fader)` -> `Channel Mixer & Crossfader` + `SoundboardEngine` + `Mic Channel + 26-Plugin Rack + Talkover Ducking` -> `Master Bus (EQ, Balance, True-Peak Limiter, BS.1770-4 Meter)` -> `Output Routing Matrix (Master, PFL Headphone/Split Cue, Booth, Stage Monitor, Multitrack Recorder)` -> `EngineAudioIoDevice::readData()` -> `Qt6Multimedia QAudioSink (WASAPI shared on Windows)`.

## 4. Real-Time Threading Boundaries

- **Audio callback (`EngineAudioIoDevice::readData`):** No blocking mutexes, no disk I/O, no network calls, no dynamic heap allocations; communicates via `LockFreeSpsc` rings and `std::atomic<float>` parameters.
- **Background threads:** FFmpeg decoding, Smart Engine track analysis, SQLite persistence, multitrack WAV disk writing, and `PhantomLinkService` UDP/TCP networking.
- **MIDI thread:** Windows `winmm` callback dispatches normalized/relative control events and LED feedback off the audio thread.
