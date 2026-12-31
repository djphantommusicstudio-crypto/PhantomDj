# Android tempo interaction ANR audit

## Device evidence and limits

A physical Android build 154 recovery report identifies "application not responding" rather than a confirmed native crash. It last recorded Deck A playing at 1.291× tempo, Key Lock off, 48 kHz output and one late refill (maximum gap 131.898 ms). The last successful report had zero render deadline misses, decoder stalls/errors, command rejections, edit conflicts or underruns. These counters describe the last checkpoint, not necessarily the exact exit instant. An earlier build 152 also reportedly stopped responding during a tempo gesture.

The exact audio engine, realtime rate queue and DSP from both builds were inspected and tested separately with synthetic sources. A desktop stress harness processed 9,600 2,048-frame packets at 48 kHz and resampled 44.1 kHz, with rapidly varying tempo on two decks and Key Lock off/on. AddressSanitizer, UndefinedBehaviorSanitizer and float-cast-overflow checks passed; an additional 2,400 packets with mixed Key Lock and periodic seeks passed. No command rejection, silent block, non-finite output or stopped deck occurred in these isolated tests. Neither the Android UI/OS input dispatcher, actual decoder worker nor physical audio endpoint is represented by that harness.

## Synchronous notification path

Every local mixer Dial movement invoked StudioBackend::perform("tempo"), immediately submitted a small Rate command and synchronously emitted the general changed() signal. AppRoot eagerly constructs the entire StackLayout. Consequently hidden ConcertMode, hidden Diagnostics/OutputMatrix and active Live all received each notification, regenerating hardware capability maps and cached device-name lists. ConcertMode additionally assigned an unchanged input device ComboBox model on every update. This is unnecessary GUI-thread work even when the audio queue coalesces Rate messages and the high-priority Android audio worker continues to render successfully.

The independently scoped patch:

- Enqueues/applies every validated tempo command immediately and schedules a trailing general changed() notification at most once per 34 ms burst, without restarting the timer on every move.
- Keeps non-tempo signals and invalid/rejected-control safety feedback synchronous. Does not change realtime queue, audio sink, routing, Key Lock, or crash-recovery checkpoints.
- Skips unrelated hardware refreshes in hidden ConcertMode and OutputMatrix, refreshes when they become visible, and avoids replacing unchanged input/output device lists.
- Redesign of Android mixer touch controls, waveform paint scheduling and actual touch gesture tests belong to a separate UI branch.

## Regression gate

testTempoNotificationsCoalesceWithoutLosingRate drives 2,049 consecutive local tempo requests and expects one deferred changed() signal (the previous implementation emitted 2,049 synchronous notifications), while verifying the final authoritative rate. It checks a discrete filter signal is immediate during the tempo burst. Six additional 257-event bursts run through an active transport and verify final rate, playback, zero queue rejection, no hidden workspace hardware/model notifications, refresh on workspace reentry and no unchanged model replacement. This verifies notification pressure and semantics, not the exact physical Android ANR.

## Physical verification still required

Run a new candidate only after automated regression and Android package verification, then reproduce using the actual Android mixer on a local track, Key Lock off and on, both portrait and landscape, including repeated slow-to-fast gestures. Preserve the local recovery checkpoint. If another ANR occurs collect the OS exit reason and, if available via authorized ADB, package-specific crash/ANR trace. A recovery report is not a native thread stack. Do not describe this source change as the proven ANR root cause until a physical retest or trace confirms it.
