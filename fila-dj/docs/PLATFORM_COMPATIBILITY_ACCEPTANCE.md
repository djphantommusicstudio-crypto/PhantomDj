# PHANTOM compatibility stabilization — release gates

The approved original `ui/components/Live.qml` interface is the visual reference. Do not replace it with an unrelated layout. The Windows and Android binaries must use the same native C++20 engine, transport semantics, mixer, DSP, waveforms and logo. Differences are only device-specific interaction, screen arrangement and system APIs. No internet service is required by the installed applications.

## Verification levels

- **Implemented:** a change exists at the recorded Git revision.
- **Automated check:** a named test actually passed on its stated OS/toolchain. A simulated click or PCM stream is not a physical audio test.
- **Packaged:** fresh EXE/ZIP or APK was produced and verified; its source revision, checksum and signing mode are recorded.
- **Device verified:** a person observes playback/control on Windows and a Pixel, including the Vestax VCI-300 where applicable. Never infer this from CI.

## Acceptance sequence

| Gate | Windows | Android |
|---|---|---|
| Launch | portable EXE on clean PATH, normal and maximized | install APK on physical Pixel; portrait and landscape, system insets |
| Playback | test tone/rights-cleared local WAV on built-in audio; then MP3 and FLAC | same local WAV/MP3/FLAC by Android document picker; reopen after restart |
| Mix | both decks play; fader, gain/EQ, crossfader, cues, loops and scratch respond | both decks visible; touch both decks, release/cancel scratch, rotate while playing |
| Library | search, select and load idle deck while other deck plays; resize at 1366x768 and 1920x1080; 100/125/150% scaling | browse and import while playing; back/rotate; no stale file paths or lost metadata |
| Audio route | speakers then VCI-300 in PC mode; 2/4 ch negotiated, independent headphone cue only if actual signal is isolated | speakers, wired/USB audio, split cue only when explicitly enabled; headphone unplug does not unexpectedly play to speaker |
| Life cycle | detach/reconnect audio/MIDI device; transport state accurate | focus loss/call, background/foreground, rotation, wired unplug, storage permission revoked |
| Link | host on a trusted local LAN, assign A/B and mixer access; host maintains playback when mobile leaves | Find Devices; if discovery fails test manual IP/port/fingerprint/PIN; command both decks, verify returning state and disconnect/reconnect |
| MIDI | VCI-300 MIDI input, buttons, faders, high-resolution jog and LED feedback; distinguish mapping from audio output | USB MIDI only if backend actually supports and hardware verifies; otherwise label unavailable |

Run all existing native regression suites, preserving original UI and keeping actual audio failures visible. Record render screenshot dimensions, OS/device, artifact SHA and each result. Do not mark the installer ready for live performances until the physical checks pass.

## Build identity and Android signing

The Android CI artifact records `sourceCommit`, `versionCode`, `signingMode`, checksum and hardware verification status. Its version code is derived from the workflow run number. The same run rerun keeps the same code. A new run gets a greater code. The local Android script accepts `PHANTOM_ANDROID_VERSION_CODE` for intentional in-place updates. Versions from distinct local/CI build sources must not collide.

A persistent, dedicated PHANTOM test keystore must be configured as GitHub Actions repository secrets (`PHANTOM_ANDROID_KEYSTORE_B64`, `PHANTOM_ANDROID_STORE_PASSWORD`, `PHANTOM_ANDROID_KEY_PASSWORD`, `PHANTOM_ANDROID_KEY_ALIAS`). Never commit the key or secret values, and never reuse a RootWise or production key. Without these secrets CI produces a clearly labeled **fresh-install-only** APK; Android cannot update an installation signed by a different certificate. Keep the first stable test signer and verify certificate fingerprints before upgrading. Never uninstall or clear user data automatically.

The compatibility branch runs the existing Windows packaging path, then automated Windows regression checks. CI is evidence of compilation/packaging and the named tests only; use the table above on the actual machines.
