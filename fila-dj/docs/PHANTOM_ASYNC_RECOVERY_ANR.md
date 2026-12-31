# Android ANR periodic checkpoint mitigation

Build 164 produced two Android OS application-not-responding exits while dual-deck playback was ongoing. Last successful recovery snapshots had no render deadline misses or command rejections. The snapshot is not a native thread stack and cannot establish the ANR root cause.

One concrete GUI blocking path is synchronous QSaveFile commit every two seconds (and on background transition) for recovery checkpoints. This patch schedules those immutable JSON snapshots onto one serial worker, with one active write and replaceable newest pending snapshot. The GUI never waits for the periodic write and only collects completed status under a small mutex held outside storage calls. A failure cannot erase the previous durable state; subsequent snapshots can retry. No protected music, DSP, transport, device, or UI redesign changes.

Explicit begin/resolve/discard remain synchronously durable, since the unresolved previous checkpoint must not be overwritten by background work. The pending state cannot enqueue periodic writes. Main markClean is after the event loop and StudioBackend teardown; it drains ordered work before recording a clean marker. SessionRecovery destruction also joins its worker after draining, so no stale running marker can overwrite a clean marker. These one-off startup/explicit user action/shutdown storage waits remain; periodic checkpoints no longer wait for commit. A process killed during a stalled write retains the last atomically completed checkpoint.

An injectable record writer regression deliberately blocks a periodic write for more than five seconds. It verifies continued Qt heartbeat, Android-style touchscreen Hub interaction, and independently paced audio transport; many pending snapshots collapse to the newest one, startup sees the last flushed frame, unresolved recovery is preserved, and the clean marker cannot be followed by a stale running marker.

This is a bounded GUI-storage mitigation, not proof that storage was the physical ANR root cause. Android/Windows CI and physical retest are required; a local redacted OS ANR trace remains a separately coordinated diagnostic.
