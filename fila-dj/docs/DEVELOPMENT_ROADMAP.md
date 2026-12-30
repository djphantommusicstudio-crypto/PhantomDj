# PHANTOM DJ — Windows-First Development Roadmap

## Phase 0 — Repository Synchronization & Windows Preparation (Current Phase)
- [x] Complete source code & architecture audit (`PROJECT_STATUS.md`, `ARCHITECTURE.md`).
- [x] Repository hygiene (`.gitignore`), workflow guide (`DEVELOPMENT_WORKFLOW.md`), and honest sync report (`REPOSITORY_SYNC_REPORT.md`).
- [x] Modular native C++20 MIDI controller & mapping architecture (`winmm` + Learn + Jog/Pad/LED + JSON profiles + unit tests).
- [x] Deterministic Windows x64 build & CI pipeline (`vcpkg.json`, `scripts/setup|build|test|package-windows.ps1`, `.github/workflows/windows-build.yml`, `WINDOWS_BUILD.md`).
- [x] PolyDev Source Control reports a connection to `brady347-lang/djprogram` on `main`.
- [ ] Reconcile the workspace with the remote Windows changes and verify the first `windows-latest` CI run.

## Phase 1 — First Verified Windows x64 Build & Audio Engine Stabilization
1. Compile `PHANTOM.exe` natively on Windows 10/11 x64 (and via GitHub Actions) and fix any MSVC/vcpkg/FFmpeg linkage issues.
2. Execute physical Windows audio testing: WASAPI device selection, 44.1/48 kHz playback, Split Cue, multi-channel USB interface routing, microphone input, and USB disconnect recovery.
3. Implement direct native **WASAPI Exclusive Mode** (COM `IAudioClient3` / `IAudioRenderClient`) alongside Qt Multimedia fallback for sub-10 ms desktop latency; evaluate ASIO SDK licensing separately.
4. Measure real Windows round-trip latency, CPU load, and 30–60 minute stability on physical hardware.

## Phase 2 — Windows MIDI Hardware Integration & Desktop UI Polish
1. [x] Expose `MidiControllerManager` through `StudioBackend` (`Q_INVOKABLE` + signals) and add a non-intrusive MIDI Settings / Learn / Monitor drawer (`MidiPanel.qml`) in QML.
2. [ ] Add hardware-specific controller mapping profiles once the target physical DJ controller model is provided, and verify jog wheel scratching, fader pickup, and LED feedback on Windows.
3. [ ] Polish Windows desktop workspace: resizable/collapsible library height, persistent window & panel preferences, HiDPI verification, and full-screen performance mode.

## Phase 3 — Cross-Device Phantom Link & Android Packaging
1. Validate physical Windows PC <-> Android phone Phantom Link over internet-free Wi-Fi and mobile hotspot (latency, jitter, disconnect recovery, jog scratching).
2. Build and sign the native Android `arm64-v8a` APK on a compatible x86_64 Windows/Linux host with Qt 6.8 Android kit + NDK r26b/r27c.
3. Run clean-machine Windows installer verification (`PHANTOM-Setup-x64.exe` and `PHANTOM-Portable-x64.zip`).
