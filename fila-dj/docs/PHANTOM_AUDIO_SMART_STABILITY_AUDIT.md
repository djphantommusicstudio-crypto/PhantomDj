# PHANTOM Audio + Smart Engine — stability audit
**Baseline:** compatibility revision `8c1e2075834f2b63b83895e950e8e42d7fdc31da`, December 31, 2026.

**Scope:** Make the existing native C++20/Qt audio workflow reliable on Android and Windows. Preserve the original interface, feature set, local library and local-only Phantom Link. Do not add DSP effects, models or online services. Device tests are separate from CI and signal tests.

## Findings reproduced against the baseline
| Priority | Evidence | Required correction |
|---|---|---|
| P0 | Audio render and UI/MIDI callbacks concurrently mutate non-atomic playhead, playing, rate, loop, EQ, filter and scratch state (`studio_backend.cpp:1249–1461`, `audio_engine.cpp:103–126,345–426`). Collision guard in `readData` can emit a full silent block during deck edits. | One real-time owner for transport/DSP state; bounded command queues and immutable snapshots. Stage allocations, decoder replacements and plugin preparation off the callback. No blocking SQLite, UI or heap operations in render. Stress with ThreadSanitizer where supported, plus actual device underrun/callback counters. |
| P1 | An unavailable PlaybackSource returns a silent render block with `playing=true` and frozen playhead. Media worker retries terminal EOF or errors indefinitely (`media.cpp:149–153`). | Distinguish temporary starvation, end-of-stream and terminal decode failure; keep other deck audible; stop failed deck safely and expose recoverable status. Test damaged/truncated files and unavailable storage. |
| P1 | Reverse at frame 10 rendered the first sample indefinitely and left playhead at −1. | Clamp and stop reverse at beginning; preserve fractional loop overshoot. |
| P1 | Key-lock fast bypass at ratio 1 removes nominal 3584-sample latency (≈74.7 ms at 48 kHz); seek, scratch and hotcue do not consistently flush old DSP history. | Test impulse/transient alignment through 0.99→1→1.01, reverse/scratch/seek. Compensate stable latency and crossfade discontinuities. No unmeasured timing claims. |
| P1 | Deterministic eight-second white noise was reported as 200 BPM / 96% confidence and 12B / 84% key confidence. | Reject nonperiodic onset and non-tonal spectra; conservative confidence. Confirm on controlled tempo/key/variable-tempo and real user-provided local tracks, not just one fixture. |
| P1 | The same track yielded five suggested cues on fresh analysis, zero from cache/manual grid. Eight-second opening windows reported invented drop/outro at 5.76 sec. | Reconstruct derived suggestions consistently, track actual duration separately from analyzed coverage, avoid unsupported structure and preserve manual grids. |
| P1 | Out-of-phase stereo with audible signal returned 0 BPM and energy 0. | Analyze channel energy independently and avoid cancellation in rhythm/key input. |
| P1 | A changed nonempty fingerprint reused an empty-signature cache row; recommendations included stale cached paths and mixed 0–100 vs 0–1 scores. | Strict fingerprint validation, cache-version migration preserving manual corrections, validate recommendations against available local files. |
| P2 | Existing Smart reads sort cached tracks synchronously, and unbounded async analysis queue drains at destruction. | Profile real libraries; bound/cancel analysis work and isolate database I/O from UI and audio. Preserve manual edits under concurrent analysis. |

## Isolated first stability patch (not part of the current compatibility build)
- Centered normalized onset correlation; conservative BPM confidence and corrected spectral sampling/tonal confidence.
- True track duration vs. opening analysis window; no fabricated later structure; deterministic cache/manual cue parity.
- Cache v3 invalidates old automatic evidence while preserving matching-file manually confirmed grids/keys.
- Stereo-analysis cancellation guard; finite input guard; strict fingerprint matching and current-version recommendations; consistent score units.
- Correct reverse start boundary and fractional reverse loop.
- Regression fixtures cover deterministic white noise, known pulse train, anti-phase channels, cached/manual cue parity, changed signature, invalid sample rate, legacy manual-grid migration and reverse transport.

## Next gates (not optional)
1. **Baseline physical proof:** Pixel 9 direct speaker, no MIDI/PC/Bluetooth; Windows system-default master and measured cue output; inspect 44.1/48/96 kHz device mappings, plug/unplug, focus restoration; then Phantom Link/Vestax VCI-300. Verify portrait, landscape and normal Windows window.
2. **Real-time ownership:** remove races and edit-conflict-sized silence with bounded event/control delivery; no allocations or blocking in callback. Use repeated rapid transport, cue, scratch, EQ, mixer, plugin edits and track swaps. Measure callback budget rather than claiming supported latency from compilation.
3. **Source starvation/recovery:** explicit transient/fatal/end status, bounded retry, safe pause without stopping other deck. Test corrupt and very long inputs, cache and decode jobs while playing, seek and EOF.
4. **Time/pitch stability:** sample-accurate transport across looping, reverse, scratching, key-lock ratio transitions; impulse checks, audible clicks, tempo drift and cross-deck phase.
5. **Soak:** at least 30 minutes on each actual device and 60 minutes desktop/Android stress in representative use. Record CPU load, stalls, edit conflicts, underruns, peaks, recording output and cue isolation. Keep "performance-ready" blocked until measurements support it.

All controlled fixtures generated locally; no protected songs or external service dependencies. Windows and Android physical results remain unverified.

## First isolated native regression run
Compiled exact C++20 native sources with assertions enabled against SQLite and OpenSSL on Linux x64. All native test cases passed, including the new Smart and reverse fixtures and the accelerated 675,000-block stress run. At a 48 kHz / 256-frame budget (5.33 ms), the 60-minute-equivalent test averaged 0.1474 ms/block, sampled p99 1.7356 ms, peak 31.8828 ms, 35 wall-clock deadline misses (23 classified as thread-CPU over budget), and 28 KiB RSS increase. This is **not** proof of real-time reliability: these misses and concurrent-control races remain blockers. The run used synthetic signals and no actual phone/Windows output, USB controller, or network link.

The first patch is intentionally isolated from the compatibility APK/EXE so Brady can validate baseline speaker routing without unrelated audio changes. Qt/Android/Windows builds and physical tests for this isolated patch have not run yet.

## Second isolated milestone: real-time transport and decoder recovery
- The Qt/MIDI/LAN event thread sends bounded, trivially copyable commands. The render owner consumes up to 32 each block. Transport, tempo, seek, scratch, EQ/filter, fader, cue preview, loop, BPM, mic EQ/gain/mute/monitor and talkover use this path during an active sink. Cold edits synchronize through the existing guard; offline/test operations apply directly.
- Playback and diagnostics are published using lock-free atomic-word snapshots. UI polling never reads live playhead or DSP coefficient state. Queue overflow is visible and causes a deliberate safe stop rather than losing a critical release behind stale commands. Split-cue update is applied in the same render block as the DSP change; route pair bus and level are one atomic update. Mic emergency mute remains immediate.
- PlaybackSource distinguishes buffering, failure and EOF. Media bounded retries terminal failures and explicitly reopens when requested. A 3-second rendered-frame starvation budget prevents indefinitely silent PLAY. Only the affected deck pauses on terminal decode failure. Explicit Play retries; no automatic restart. Existing platter status and track subtitle report buffering/error.
- Plugin latency metadata is cached off render; corrupt-signal quarantine uses preallocated fault records, avoiding render-side blacklist allocation.
- Key-lock DSP history resets on seek, direction changes and scratch release. **This does not yet guarantee latency-aligned key-lock bypass or seamless loop transitions.**
- Remaining cold edits (track buffer replacement, mic plugin chain rebuild) still use the exclusive guard and may cause edit-conflict silence. A prepared-resource handoff and retirement path is the next step, followed by actual device measurements of key-lock latency and loop/cue transients.
- Render-side queue tests exercise simultaneous producer and render threads, paired control and snapshot integrity, safe overflow, and independent deck recovery. Native Qt tests exercise the actual QIODevice bridge; physical audio devices are not simulated by the test.

### Validation of second milestone
Local Qt 6.8.3 Linux x64 compilation + Qt integration, WAV fallback, media and native signal suite passed together, 4/4 CTest targets. The expanded Qt bridge test sent transport, jog, filter, EQ, crossfader and plugin control events while another thread pulled PCM: no silent or non-finite blocks and no rejected commands/edit conflicts. The native 1,200-round concurrent-control test also passed. A separate 500-round GCC ThreadSanitizer control/renderer/snapshot harness exited 0 with no reported race, and a 2,000-block allocation-counter harness using Concert Vocals reported zero `operator new` calls in command/render/snapshot processing. Scope is the tested hot path, not every app operation or arbitrary plugin.

Accelerated 60-minute-equivalent synthetic stress: 675,000 blocks; average 0.1407 ms, sampled p99 1.8266 ms, peak 11.3738 ms against 5.33 ms budget; 43 wall-clock misses (32 thread-CPU over budget); 24 KiB RSS growth. This is a regression test, not certification that real hardware is glitch-free. True latency, cold edit handoff and steady output still require dedicated fixes and physical tests. Local Phantom Link loopback is unavailable in this sandbox (socket denial); Windows CI and physical LAN tests remain separate.

Final focused safety rerun: Qt integration (including concurrent QIODevice controls), WAV fallback, media, focused native stability tests and native QML startup all passed. The final review tightened private-preview route guards, overflow microphone mute/split-cue fail-safe, stale microphone sample clearing, and malformed PCM sanitization. These are included in this candidate. The full native signal suite was run just before the final safety refinements; the focused suite rechecked the changed paths afterward. CI compiles and verifies the complete candidate for both platforms.

Windows baseline compilation previously succeeded but the bounded clean-environment startup check hung on the hosted Windows runner. Packaging evidence is now generated before the unchanged bounded check, with explicit startup status and a flushed Qt/native startup trace. A local trace reached QGuiApplication destruction. The actual Windows hang cause is still unverified and no failed startup is counted as success.
