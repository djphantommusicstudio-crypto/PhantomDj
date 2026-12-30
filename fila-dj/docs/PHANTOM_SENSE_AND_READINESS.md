# PHANTOM — Native Readiness, Responsive Mobile UI & Phantom Sense (`0.7.0`, Build 109)

> **Product Principle:** *Powerful underneath. Simple on the surface.*

## 1. Pre-Edit Audit & Prioritized Gap Map

Before implementation, an audit of `0.7.0` (build 109) identified:
1. **Runtime Path Coupling:** `main.cpp` loaded QML and icons from `applicationDirPath()/qml_stage` or build-time `DJFILA_QML_STAGE_DIR` instead of embedded Qt resources.
2. **Android SAF & AudioFocus Absence:** `openTrack()` only accepted regular local filesystem paths (`QFileInfo::isFile()`), with no `content://` Storage Access Framework streaming resolver, no `AudioManager` focus / `AUDIO_BECOMING_NOISY` bridge, and no `build.gradle`.
3. **Authoritative Deck Readiness & PFL Bugs:** Unloaded decks (`frames() == 0`) could be toggled to `playing == true`; `AudioEngine::processDeck` tapped PFL post-fader instead of true pre-fader; `tickAutomix()` held `audioIo_.tryEdit()` during live crossfades.
4. **Responsive Mobile UI Gaps:** `AppRoot.qml` embedded legacy `Live.qml`, lacking a native portrait focused-deck mode (`< 420 px`), contextual Mixer & Phantom Sense sheets, persistent bottom crossfader + dark master meter across all orientations, distinct Empty/Suggested/Saved hot cues, and an honest Stems-unavailable state.
5. **Phantom Sense Disconnection:** Backend `smartRecommendations()` and `smartTransitionPlan()` were isolated in `SmartPanel.qml`, without real `Tempo` / `Beat` / `Phrase` sync separation, `halfBpm` / `doubleBpm` / `setDownbeatHere` / `nudgeGrid` tools, master-isolated headphone transition preview, or deduplicated actionable alerts.

## 2. Implemented Changes by Phase

### Phase 1 — Native Application Readiness
- **Self-Contained QRC Bundle (`native_app/CMakeLists.txt`, `native_app/src/main.cpp`):** Embedded all QML screens, themes, and Spectre assets via `qt_add_resources(djfila_backend "phantom_qml_res" PREFIX "/phantom" ...)`. `main.cpp` boots `qrc:/phantom/AppRoot.qml` directly with zero desktop build-directory dependency at runtime.
- **Android SAF, AudioFocus & Gradle (`native_app/src/android_saf.hpp/.cpp`, `native_app/android/src/org/filadj/studio/PhantomBridge.java`, `native_app/android/build.gradle`, `gradle.properties`):** Added bounded 64 KiB streaming materialization for `content://` SAF URIs (512 MiB cap, never loading whole tracks into RAM), `AudioManager` focus + `ACTION_AUDIO_BECOMING_NOISY` receiver, `FLAG_KEEP_SCREEN_ON`, and reproducible Android ARM64 Gradle configuration preserving `org.filadj.studio`.
- **True Pre-Fader Listen & Readiness Guard (`native/src/audio_engine.cpp`, `native_app/src/studio_backend.cpp`, `native_app/src/automix.cpp`):** Fixed PFL to tap pre-fader, added `DeckState::cuePreviewOnly` for hard `0.0f` master isolation, blocked unloaded decks (`frames() == 0`) from entering `playing == true`, and removed `audioIo_.tryEdit()` from `tickAutomix()`.

### Phase 2 — Responsive Mobile UI/UX (`native_app/qml/PhantomPerformance.qml`)
- **Automatic Orientation & Size Adaptation:** Adapts seamlessly across narrow portrait (`320×580`, `360×640`, `390×844` — one-handed focused-deck view with live unfocused-deck status switcher), dual portrait (`430×932`), compact/full landscape (`640×360`, `844×390`, `932×430`), and desktop (`1280×720`) with zero manual configuration and uninterrupted playback on rotation.
- **Persistent Core Controls:** Persistent bottom crossfader, dark obsidian master meter (never white!), clip dot, and Mixer Drawer toggle across both portrait and landscape; scrolling beat-aligned dual spectral waveforms; rotating Spectre platters; distinct Empty / Suggested (electric violet) / Saved (deck color) hot cues; single pad mode selector explicitly marking `STEMS (N/A)` unavailable without faking stems via EQ.

### Phase 3 — Phantom Sense (Built Directly on C++ `SmartEngine`)
- **Contextual `✦ Sense` Pill & Compact Assistant Sheet:** Replaces permanent secondary dashboards on the mixing screen. Surfaces up to **3** local next-track recommendations with short harmonic/BPM reasons and 1-tap `Load A/B` or `Dismiss`, plus the A→B transition plan (entry/exit, duration, EQ advice, vocal/bass conflict warnings, `Estimated` vs `Confirmed` grid indicator).
- **Real Sync State Separation (`deckSyncState`):** Separates `Off` (`0`), `Tempo` (`1`, BPM matched only), `Beat` (`2`, beat phase `<= 25 ms`), and `Phrase` (`3`, 8-bar phrase phase `<= 50 ms`) from authoritative audio playheads.
- **Beat-Grid Correction Tools:** Added `halfBpm()`, `doubleBpm()`, `setDownbeatHere()`, and `nudgeGrid()` setting `manualOverride = true` and persisting to SQLite so background analysis never overwrites DJ edits.
- **Private Headphone Transition Preview (`startTransitionPreview` / `stopTransitionPreview`):** Requires a verified 4-channel headphone bus or Split Cue (refuses on unsplit 2ch hardware), hard-isolates `Master` output (`0.0f` bleed verified by audio signal test), and routes preview strictly to Headphones.
- **Deduplicated Actionable Alerts (`actionableAlerts` / `dismissAlert`):** Surfaces only real engine issues (decoder starvation, clipping, uncertain grid, low recording storage, CPU overload).

## 3. Honest Verification Boundaries & Remaining Blockers

- **Verified (Automated & Headless on Alpine Linux ARM64):**
  - Embedded `qrc:/phantom/AppRoot.qml` + `PhantomPerformance.qml` loaded with zero QML warnings across all 8 tested viewports (`320×580`, `360×640`, `390×844`, `430×932`, `640×360`, `844×390`, `932×430`, `1280×720`) with continuous playback across every resize/rotation.
  - Authoritative readiness guard, `Tempo`/`Beat`/`Phrase` sync separation, grid tools, honest preview refusal on 2ch hardware, and exact `0.0f` Master bleed + audible Headphone preview on 4ch hardware verified in `djfila_qt_integration` (11/11).
  - `djfila_phantom_link` (6/6 loopback), `djfila_media` (8 codecs), `djfila_audio_signal_suite` (C++20 DSP + OpenSSL crypto + 60-min synthetic stress), `npm test` (9/9), `test:dom` (2/2), `test:smart` (4/4), and `test-preview-parity.mjs` (4/4) verified.
- **Not Yet Verified (Physical Hardware & Platform Toolchains):**
  - **Android APK Blocker:** Android SDK, Android NDK, Gradle binary, and Qt 6.8 Android ARM64 kits are not installed on this Alpine Linux host (`ANDROID_HOME` and `ANDROID_NDK_ROOT` are unset). Build version remains `0.7.0` (`versionCode 109`) until an actual APK is compiled and verified on an Android toolchain host.
  - **Windows x64 & macOS packages:** No MSVC/Windows or Xcode/macOS cross-toolchains exist on this Alpine ARM64 host.
  - **Physical-Device Tests & GUI Screenshots:** Real Android SAF file pickers, physical USB audio interfaces, hardware headphone unplug (`AUDIO_BECOMING_NOISY`), real-device Wi-Fi/hotspot Phantom Link, thermal/battery endurance, and interactive GUI window screenshots cannot be performed inside this headless single-host container.
