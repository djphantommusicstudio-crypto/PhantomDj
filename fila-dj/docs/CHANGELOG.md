# PHANTOM (formerly DjFila) Changelog

## 0.7.0 — Build 109: PHANTOM Identity, Native Phantom Link, Responsive Mobile UI & Phantom Sense

- Corrected the Android WAV fallback for mono and stereo integer PCM (8, 16, 24 and 32 bits) and IEEE float32. It locates RIFF chunks, rejects truncated or unsupported formats, and maps seeks and sample rates onto the 48 kHz engine clock using bounded reads.

- Embedded all native QML screens, themes, and Spectre assets via `qt_add_resources` (`qrc:/phantom/`) so native executables require zero desktop build-directory paths at runtime.
- Added Android Storage Access Framework (`content://`) bounded streaming resolver (`android_saf.cpp`), `PhantomBridge.java` (`AudioFocus`, `AUDIO_BECOMING_NOISY`, keep-screen-on), and reproducible `native_app/android/build.gradle` preserving `org.filadj.studio`.
- Fixed `AudioEngine` PFL to true Pre-Fader Listen, added `cuePreviewOnly` hard master-isolated headphone transition preview, enforced authoritative deck readiness (unloaded decks cannot report `playing`), and removed `tryEdit()` blocking from `tickAutomix()`.
- Added [PhantomPerformance.qml](file:///workspace/fila-dj/native_app/qml/PhantomPerformance.qml) responsive native portrait/landscape/desktop mixing interface with narrow-phone focused-deck mode, persistent crossfader & dark master meter, contextual Mixer Drawer, Empty/Suggested/Saved hot cues, honest Stems-unavailable state, and the contextual **Phantom Sense** assistant sheet (`Tempo`/`Beat`/`Phrase` sync separation, `½×`/`2×`/downbeat/nudge grid correction, top-3 dismissible recommendations, private headphone transition preview, and deduplicated actionable alerts).
- Completed full preview visual parity (`sw.js` `phantom-studio-v11`, dynamic `/api/meta` version, Spectre SVG obsidian platters, dark `<meter>` troughs, fixed top gap & `LEVEL` label). See [PHANTOM_SENSE_AND_READINESS.md](file:///workspace/fila-dj/docs/PHANTOM_SENSE_AND_READINESS.md).
- Officially rebranded user-facing UI, manifests, and deliverables to **PHANTOM — Command the Sound.** (`Phantom Core`, `Quantum DSP`, `Phantom FX`, `Phantom Link`, `Phantom Mobile`) with an electric-violet dark theme (`#8b5cf6` / `#a855f7`), while preserving `org.filadj.studio`, `djfila_smart.sqlite`, and `QSettings("DjFila", "Studio")` for seamless data migration.
- Implemented **Phantom Link** native cryptographic core (`native/src/phantom_link_crypto.cpp`) backed by **OpenSSL 3.5 (`libcrypto`)**: persistent Ed25519 device identities, ephemeral X25519 ECDH, HKDF-SHA256 session key derivation, AES-256-GCM authenticated TCP/UDP framing, strict TCP & 64-packet UDP anti-replay windows, 5-attempt PIN lockout rate limiter, RFC 3550 latency/jitter stats, and ISO/IEC 18004 QR code matrix generator.
- Implemented embedded local **Phantom Link** networking service (`native_app/src/phantom_link.cpp`) on a dedicated `QThread`: RFC 6762/6763 mDNS/DNS-SD (`_phantomlink._tcp.local`) + LAN broadcast discovery, QR & manual IP pairing, explicit host approval, trusted device persistence & immediate revocation, `Standalone`/`RemoteController`/`ExtendedDeck`/`Collaborative` modes, per-controller deck ownership enforcement (`ERR_DECK_OWNED`), real native jog-wheel scratching + Slip Mode with `150 ms` watchdog and disconnect safe-release, 30 Hz state delta sync, and catalog-validated authorized library browse + SHA-256 verified file transfer.
- Added [PhantomLink.qml](file:///workspace/fila-dj/native_app/qml/PhantomLink.qml) workspace (`Ctrl+K`) with scannable QR code canvas, live latency/quality telemetry, deck assignment toggles, trusted device management, and remote library browser; upgraded `components/LinkPanel.qml` and `AppRoot.qml`.
- Added automated `djfila_phantom_link` integration test suite (6/6 passed on loopback) and `testPhantomLinkCryptoAndQr` unit suite; fixed a pre-existing heap over-read in `testLoudnessAndTruePeakStandards()`. See [PHANTOM_LINK.md](file:///workspace/fila-dj/docs/PHANTOM_LINK.md) for protocol details, measured loopback metrics, and honest physical-device / Android SDK limitations.

## 0.6.0 — Build 108 engineering alpha

- Added local FFmpeg streaming, a persistent SQLite catalog, recursive import, grid editing and decoded-window waveform peaks.
- Added microphone route confirmation, rack latency, decoder diagnostics, segmented multitrack capture and Linux ARM64 packaging.
- Added metadata indexing before playback, transactional missing-file relinking, recorder queue depth, post-capture recovery and normalization. Verified the production RIFF split with 4,295,032,832 bytes of audio.
- Added filtered playlist Automix with manual takeover, saved smart playlist filters, individual play history and a four-deck waveform view with vertical layout.
- Replaced blocking audio-edit gates on live plugin parameter edits, bypass toggles, output-pair routing and microphone meter polling with lock-free atomics and audio-thread filter recalculation (`editConflicts == 0` under concurrent callback reads).
- Moved `scanFolder()` SQLite batch writes off the Qt UI thread using SQLite WAL mode.
- Added zero-allocation 8-pad native `SoundboardEngine` (`Live.qml` sampler pads + `ConcertMode.qml`) and SQLite-backed Concert Scene save/recall/delete (`concert_scenes_v1`) with conservative `<= 0.85` gain capping and uninterrupted playback.
- Added codec, library, recorder, concurrency, soundboard, scene persistence and timing checks. See [Phase 8 validation](PHASE8.md) for release limitations.

## 0.5.0 — Phase 7: Authoritative Native Qt 6.8 Application, WSOLA Key Lock & Concert Readiness (2026-12-27)
### Added
- **Authoritative Native Qt 6.8.3 Application (`native_app/`):** Compiled Linux `aarch64` native executable `djfila_studio` linking `libdjfila_audio` + `Qt6Quick` + `Qt6Multimedia` (`QAudioSink`/`QAudioSource`/`QMediaDevices` hot-plug) + `Qt6Network` (offline LAN DjFila Link). Runs 100% offline with zero web server dependency.
- **Native QML Modules (`native_app/qml/`):** Companion components (`Deck.qml`, `Platter.qml`, `Fader.qml`, `LinkPanel.qml`, `ElectricBlue.qml`) allowing untouched build-106 `ui/Main.qml` and `ui/components/Live.qml` to load with zero warnings, plus native `AppRoot.qml`, `ConcertMode.qml`, `StageView.qml`, `Soundcheck.qml`, `SmartPanel.qml`, and `Diagnostics.qml`.
- **Native C++20 Smart Engine (`native/src/smart_engine.cpp`):** Background worker thread + SQLite3 versioned cache (`smart_analysis` v2), BPM/variable-tempo/key/Camelot/loudness/silence/structure analysis, harmonic mixing recommendations, vocal/bass collision warnings, and Manual/Assisted/Automatic modes.
- **Native Soundcheck Engine (`native/src/soundcheck.cpp`):** Explicitly activated conservative test tones (`-24 dBFS` default, hard-capped `<= -12 dBFS`), L/R/Headphone/Booth/Stage channel checks, noise floor & storage checks, and local Venue Profile persistence.
- **Lock-Free Background Multitrack WAV Recorder (`native/src/multitrack_recorder.cpp`):** Preallocated SPSC ring buffers + background writer supporting simultaneous Master/Music/Mic stems in 16-bit PCM or 32-bit IEEE Float WAV with crash-safe periodic RIFF header updates.
- **Reproducible Multi-Platform Build Configs:** `native_app/CMakePresets.json` (Linux, Windows, macOS, Android) and `native_app/android/AndroidManifest.xml`.
- **Phase 7 Verification & Audit Docs:** `docs/NATIVE_INTEGRATION_GAP_REPORT.md`, `docs/PLUGIN_VALIDATION_REPORT.md`, `docs/RELIABILITY_SECURITY_AUDIT.md`, updated `docs/PERFORMANCE_REPORT.md`.

### Improved
- **WSOLA Phase-Correlated Stereo Key Lock:** Reduced 440 Hz @ `1.25×` pitch deviation from `-10.6 cents` (`437.31 Hz`) to **`-1.05 cents`** (`439.73 Hz`), with `0.0` stereo L/R phase drift across 20 tested frequency/ratio pairs.
- **Feedback Suppressor:** Upgraded to post-notch 32-band Goertzel analysis with neighbor-sharpness & 3-window persistence gating so dual simultaneous howls (`1200 + 3400 Hz`) are notched (`-16.9 dB`) while broadband musical chords produce `0` false notches.
- **Real Plugin Upgrades:** Replaced placeholder implementations in `vocal_tune` (real autocorrelation F0 pitch correction), `noise_reduction` (3-band adaptive Wiener spectral gate), and `harmonizer` (dual-voice stereo WSOLA harmony).
- **ITU-R BS.1770-4 Loudness & 4× Sinc True-Peak:** Fixed stereo K-weighted power summation and added 8-tap polyphase sinc 4× oversampling validated against `-14 dBFS` sine and Fs/4 inter-sample references.

## 0.4.0 — Smart Engine, Professional Audio Engine & Concert Mode (2026-12-27)
- Initial C++20 `libdjfila_audio` core + web Smart Engine, Concert Audio Engine, and Concert Mode UI integration.
