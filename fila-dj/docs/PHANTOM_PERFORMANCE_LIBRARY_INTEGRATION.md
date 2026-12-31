# PHANTOM combined performance and library candidate

Staging basis: build 163 at `400578fcec485f0e6a87726286c1255ade43e7ff` (Android audio and touch sliders reported improved on Pixel; physical Windows check pending). Preserve existing audio device routing, recovery and tempo notification guards. No production/main promotion implied.

## Sources
- BPM `31282d3eecc7108a82e9d6f1fe9e51863bf6397e`: honest unknown tempo, later-window background refinement, cache v4/manual corrections; safe internal transport fallback kept.
- Automate `4ff8e88281f8eb5ec7ffee8f07b7a54d7c619054` (feature `d62d123` + Windows gate): one-shot loaded-deck transition, independent playlist mode, manual takeover, duplicate starts and buffering/EOF protection.
- Local music `6c1c00d34acb6eba6a78f81cee7f981e95859766`: audio-specific Android MediaStore permission and discovery; selected Windows roots; stable URI identity, cancellable scan, lazy local playback snapshot, preserved annotations.
- Theme `e0860d993cba467d3f851f3ce79ce131e3905c1a`: shared five palettes, actual visual tokens, theme persistence, smooth static vinyl and real spectral waveform colors. No fake stems.

## Reconciliation
- Discovery loader supplies the stable catalog identity and media signature to BPM cache; a shared source object retains the temporary playback copy for later decoding. Generation and media path checks guard asynchronous work. URI-aware playlist, recommendation and recovery handling retained. Unknown tempo uses a time-based fallback fade, not the internal 120 transport default.
- Integrate live theme tokens with discovery controls, Automate labels/status and unknown tempo readouts; keep accepted/rejected dialog lifecycle, removing two reintroduced generic visibility resets. Dedicated vocals remain unavailable pending validated offline model.
- All existing tests and isolated new tests are retained. Android packaging also verifies the MusicDiscovery bridge class definition. Windows full native/Qt gate applies to all feature and integration pushes.

## Required verification
- Android arm64-v8a APK and Windows x64 native/Qt regression suites for this exact commit; package metadata/signing/hash checks.
- Real Pixel: scan permission allow/deny and rescan, locate/stream a discovered track, actual BPM (including long intro), tempo while playing Key Lock off/on, A/B Automate and takeover, switch all themes while playing and rotate. No claim of crash-proof operation.
- Physical Windows audio and controller, library folders/high DPI/Link remain separate tests; do not mark verified from CI alone.
