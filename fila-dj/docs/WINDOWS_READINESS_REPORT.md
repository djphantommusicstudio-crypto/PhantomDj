# PHANTOM DJ — Windows 10/11 x64 Readiness Report (Phase 0)

- **Target Platform:** Windows 10 (1809+) / Windows 11 x64
- **Toolchain:** MSVC 2022 (`v143` x64), CMake >= 3.20, Ninja, Qt 6.8.3 (`msvc2022_64`), vcpkg (`x64-windows`), Inno Setup 6
- **Current Host Status:** Audited on Alpine Linux ARM64 (no MSVC/Windows Qt kit on this device). **No Windows `.exe` or `.zip` has been compiled on this host.**

## 1. Windows Build & Packaging Readiness

| Component | Status | Notes |
|---|---|---|
| `native/CMakeLists.txt` MSVC flags & Win32 libs | **Ready (Needs Windows Compile)** | Sets `NOMINMAX`, `WIN32_LEAN_AND_MEAN`, `_CRT_SECURE_NO_WARNINGS`, `/O2 /W3 /permissive- /EHsc /utf-8`, links `ws2_32`, `crypt32`, `bcrypt`, `winmm`. |
| `native_app/CMakeLists.txt` Windows target | **Ready (Needs Windows Compile)** | Produces `PHANTOM.exe` (`WIN32_EXECUTABLE TRUE`), embeds `phantom.ico` + `VS_VERSION_INFO` (`phantom.rc`), bundles all QML/brand assets in QRC, locates vcpkg FFmpeg without `pkg-config`. |
| `vcpkg.json` manifest | **Ready** | Declares `openssl`, `sqlite3`, and `ffmpeg` (`avcodec`, `avformat`, `swresample`, `mp3lame`, `opus`, `vorbis`). |
| Modular PowerShell scripts | **Ready** | `scripts/setup-windows.ps1`, `scripts/build-windows.ps1`, `scripts/test-windows.ps1`, `scripts/package-windows.ps1`, plus `scripts/windows/phantom-setup.iss`. |
| GitHub Actions Windows CI | **Ready (Activates on GitHub Push)** | `.github/workflows/windows-build.yml` compiles, tests, runs clean-PATH `--check-startup`, and uploads private ZIP/Setup artifacts on `windows-latest`. |

## 2. Windows Audio Signal Path Readiness

Signal path: `File -> FFmpeg (local_decoder.cpp) -> AudioEngine (32-bit float) -> EngineAudioIoDevice::readData() -> Qt6Multimedia QAudioSink -> Windows WASAPI (Shared Mode)`.

- **Supported out-of-the-box via Qt 6.8 Multimedia on Windows:**
  - WASAPI shared-mode output & microphone input enumeration (`QMediaDevices::audioOutputs()` / `audioInputs()`).
  - Multi-channel device channel-pair mapping (`configureOutputs`, `mapOutput`), Split Cue, and PFL headphone routing.
  - Real-time underrun/slow-callback telemetry (`callbackMisses`, `slowCallbacks`, `inputDrops`).
- **Windows-specific risks & items requiring physical Windows testing:**
  1. **WASAPI Exclusive Mode & Low-Latency Buffers (<10 ms):** Qt6Multimedia uses WASAPI Shared Mode; low-latency exclusive access or ASIO requires a dedicated native Windows WASAPI/ASIO backend in Phase 1.
  2. **USB Audio Hot-Plug / Disconnect Recovery:** Must verify `QMediaDevices::audioOutputsChanged` cleanly recovers without freezing playback or leaking `QAudioSink` handles on Windows.
  3. **Sample-Rate Negotiation (44.1 / 48 / 96 kHz):** Verify Windows Shared Mode mixer sample rate matches `AudioEngine` without pitch drift or resampling artifacts.
  4. **Microphone Feedback & Default Routing Safety:** Verify Windows default communications microphone is never auto-routed to main speakers without explicit user enablement.

## 3. Windows MIDI & Hardware Readiness

- **Implemented in Phase 0:** `MidiControllerManager` (`native/include/djfila/midi_controller.hpp`, `native/src/midi_controller.cpp`) uses native Windows `<mmsystem.h>` (`winmm.lib`: `midiInOpen`/`midiOutOpen`/`midiOutShortMsg`) with MIDI Learn, relative jog wheels, pads/buttons/faders/knobs, LED feedback, and JSON profile persistence.
- **Requires Windows Hardware Testing:** USB MIDI enumeration, hot-plug reconnect, LED feedback timing, and controller-specific mapping profiles once the physical DJ controller model is provided.

## 4. Windows Desktop UI Readiness

- **Existing:** Embedded QRC QML workspace (`PhantomPerformance.qml`, `FourDeckView.qml`, `ConcertMode.qml`, `Soundcheck.qml`, `SmartPanel.qml`, `Diagnostics.qml`, `PhantomLink.qml`).
- **Needs Windows Desktop Validation:** High-DPI scaling (125%/150%/200%), 1366x768 / 1920x1080 / 2560x1440 / 4K resizing, maximized & full-screen toggling, persistent window geometry, and adjustable library panel height.
