# PHANTOM Android ANR and touch integration candidate

## Reproduction and verified baseline

Physical Android build 154 reported application not responding while changing Deck A tempo to 1.291x, Key Lock off. Last local checkpoint recorded zero render deadline misses, control queue rejections, edit conflicts, decoder stalls/errors and underruns; this is not a native ANR trace. Recovery successfully captured the exit reason. No claim of root cause or hardware resolution until the integrated candidate is physically retested.

## Reconciliation

- Base `84c5001deb60cf945a41c37cf59d3eb4effbec17`: working Android sink, realtime queue tempo coalescing, generation-aware media cancellation, private recovery.
- `android-tempo-anr` `dcff671f493559f96f335d1274d1d4b4a2910591`: Windows 23 Qt tests and 4/4 CTest passed; Android build passed. Immediate tempo command submission remains while broad GUI notifications are limited to a trailing 34 ms update. Hidden hardware model refresh is prevented. 2,049 raw edits delivered one general notification.
- `android-touch-mixer-redesign` `eecf33926de2a458ed388a574e1f4f5946c44ffd`: Windows 23 Qt tests and 4/4 CTest passed; Android build passed. Direct sliders, portrait tabs, landscape columns, guarded horizontal vs vertical gesture, final value acknowledgement, opaque overlay hides covered rendering. Desktop rotary controls preserved.
- Antigravity `crash-audit-ui` `c8a806496b97219b7a2264debf51af56f1523707`: Android package passed; original Windows test failed on frame advancement in 4-second fixture; latest isolated Windows test pending. Reconcile reviewed lifecycle/Canvas/Java inset/SAF/library/recording safeguards without overwriting the newer recovery or media cancellation code. No blanket native picker reset on hidden, no silent deck A fallback on invalid index. Preserve actual app state and explicit recovery. The original lifecycle test is strengthened using 45-second fixtures, RAII thread cleanup, verified pre-hide playback/headroom and advancement independently before, during and after hide/show; no artificial seek/replay to conceal previous interruption.

## Release gates

This is an integration candidate only, not a release. All native and Qt regression tests, exact Android and Windows package verification, and real Pixel tempo/rotation/recovery testing are required. Main remains untouched. No DSP, Key Lock, audio routing, new stem separation, Automate or unrelated visual changes are included. Theme and broad design implementation will follow independently.
