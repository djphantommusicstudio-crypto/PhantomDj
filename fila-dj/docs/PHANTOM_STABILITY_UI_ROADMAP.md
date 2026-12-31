# PHANTOM stabilization and UI roadmap — December 31, 2026

## Baseline
- User confirmed Android audio now works (build 144 delivered, commit 02cac5f38a6a574a2bb2c1edd8335b2dcad570ca). Preserve dedicated Android output worker and fixed DSP/device-rate adapter. Keep that commit as a recovery baseline.
- Windows builds and four regression suites passed for the same source; all 17 Qt integration tests passed, including blocked-GUI dual-deck transport. Physical Windows speaker/headphone/controller playback and phone/PC Phantom Link are separate gates, not marked done.
- main contains the original Live restoration (a933fc537d82feb2ce667ec75824682954d2dfab). The audio candidate descends from that commit; original mirrored deck interface, waveforms, platter, performance pads and persistent crossfader are already in source. Older source isn't needed to begin.
- No new features. Preserve brand colors, mirrored controls, local/offline architecture and the existing native UI. Avoid wholesale redesign and audio changes while physical baseline is working.

## Phase 1 — stability and usability fixes
- Keep existing original Live workspace. Avoid unnecessary static waveform repainting from fresh 30 ms state objects; draw when visual data changes, including zoom/loop/cues; fix the phase seam repaint key that previously XOR-cancelled when synced tracks moved together.
- Unify the Windows dock's visibility conditions with its Music Library/Ctrl+L activation. Short but wide windows now open the existing library drawer instead of toggling an invisible dock.
- Test original entry points, insets, resizing and playback state. Existing desktop dock remains, with enough space for the split handle and both deck controls.
- Next physical check: play each deck independently and together 15–30 minutes on the Pixel; browse library, rotate, seek, loop, hot cues, toggle key lock, and leave/re-enter foreground. Record interruptions, underruns, decoder stalls and skipped edits from existing Diagnostics. Do not mark professional performance reliable until checked. Verify Windows speakers and headphone cue separately.

## Phase 2 — platform-specific polishing (no redesign)
- Android portrait: retain both decks; make primary play/cue/library hit areas and expanded scratch access obvious; ensure labels, time/BPM, status, waveform and system bars remain readable.
- Android landscape: prioritize original dual platter + central waveform geometry; check 640×360, 844×390, 932×430 with cutout/insets. Minimize wasted margins and confirm controls never overlap or leave the safe area.
- Windows: validate 1024×600, 1366×768, 1920×1080 and high-DPI; library dock or full-window Prepare stays in one app window, crossfader remains visible in Live. Verify keyboard shortcuts and resizing with playback.
- Existing secondary screens: verify Studio menu, mixer hub, library, diagnostics and Phantom Link; use consistent text and existing contrast palette. No duplicate navigation or new controls unless an existing action cannot be accessed.
- Geometry checks and screenshots on the actual phone and PC, not only an offscreen QML load.

## Phase 3 — hardware, reliability, packaging
- Real Vestax VCI-300 MIDI mapping, output and headphone routing; device disconnect must safely release controls and never leak private cue. Native Windows and Android testing remains separate.
- Phantom Link: actual PC + phone on same Wi-Fi, bidirectional deck ownership and link-loss recovery. No online dependency.
- Persistent PHANTOM Android signing and in-place upgrade preserving media library/settings, before broader APK testing. Windows portable + installer startup and rollback; record version/source SHA and artifact checksum.
- Finish with release checklist. Freeze UI and existing features until the core audio/UI/hardware gates pass.
