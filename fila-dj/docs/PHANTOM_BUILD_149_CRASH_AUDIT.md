# PHANTOM build 149 crash audit and branch reconciliation

Reported on Android hardware after successful build 149 testing; exact trigger and crash stack remain unknown. Do not classify any static finding as the cause without reproduction.

## Consolidation
- Base: ui-waveform-integration a2b53b207efd0c96a45fd5007322bcf54c90c219, preserving the build 144 audio path.
- audio-engine-stability 1ebd5eb: adapt exact frame-field regression to UI seam's B field index 8.
- compatibility-stabilization 8f01fb8: audited its 12 changes since common ancestor 8c1e207; five files byte-identical, remaining runtime changes present; Windows script still gates both offscreen/native startup, while the earlier Windows-only failure debugger diagnostics were superseded. Test database now uses isolated in-memory storage instead of a shared temporary file. Keep newer test and packaging behavior. Preserve branch history.
- audio-engine-p1-fixes and audio-hardening-audit-patch: excluded from integration due to mixed Key Lock alignment repro (3584 frames at 48 kHz, 74.7 ms). No wholesale merge.
- Antigravity owns isolated QML/lifecycle audit, and Phantom owns native core. No main promotion until reviewed code, both CI gates and hardware retest.

## First native finding
The previous queued deck-load generation guard ran only once results arrived on the UI thread. Superseded requests still copied documents, allocated the three PCM cache windows, decoded and analyzed data. Rapid track replacement could create unnecessary memory/CPU pressure. The new atomic generation checks skip stale queued import, decode, analysis and overview jobs at phase boundaries; shutdown invalidates outstanding loads before joining. The new deterministic test queues ten requests behind a semaphore and verifies that only the latest is analyzed and loaded. This is a verified source-level resource issue, not yet proof of the reported crash.

## Release gates
- Android: collect exact trigger, crash-buffer logcat and native tombstone when accessible; stress replacement/seeking, background/resume, rotation, two-deck playback and route changes. Recheck with speaker output and no MIDI required.
- Windows: full Qt/native regressions, startup, library sizing, speaker/controller tests.
- Build and sign from exact integration SHA, hash both artifacts; preserve existing app data.

## Next feature (deferred until stability)
One-tap Automate: existing playlist Automix is already present, but the requested single transition should prefer the other loaded deck, preserve manual takeover, use safe beat/downbeat planning when confidence allows, fade in incoming, fade out then stop outgoing. No auto-loading the entire library, no new parallel engine, no premature feature/UI polish. 
