# Tempo stress audit — Android build 149 report

Owner adjusted a track's tempo; the control was initially delayed, then tempo rose and the app reportedly crashed. Actual Android process exit versus a transport stop is still being clarified. This is not a root-cause declaration.

## Reproduced on exact candidate's native engine
A blocked render owner plus 2,048 consecutive tempo events produced 511 accepted, 1,537 rejected. Both decks stopped intentionally via the existing queue-overflow emergency stop. This establishes a reproducible responsiveness/playback failure, not a process crash. 
The patched queue accepts all 2,048, applies the last rate (1.47), and both decks remain playing. An ordered Rate A -> Match B -> Rate A test verifies the Match uses the preceding rate. Concurrent producer/render stress with 100,000 tempo updates and Key Lock on produced zero rejects, finite sample output and final 1.25 rate. Native Linux ASan/UBSan run clean with leak checking disabled (sandbox LeakSanitizer cannot operate under ptrace). Physical Android remains necessary.

## Changes
Adjacent unread Rate writes to the same deck coalesce, without replacing non-rate commands or crossing other-deck/barrier commands. The SPSC queue keeps the overflow emergency stop for discrete control saturation (regression now fills with SeekFrame). Slot try-lock is nonblocking; render retries in next block if producer is replacing a pending rate. No changes to pitch-shifter/Key Lock algorithm, Android sink, audio routing, or desktop UI. 
Regression testTempoCoalescingAndOrdering covers burst, Match ordering and concurrent rendering/Key Lock. User-interface partner to coalesce touch gestures at roughly 30Hz independently and preserve final value; avoid stale engine-snapshot snapback.

## Next gates
Verify exact Windows/Android CI; reproduce on Pixel with and without Key Lock, capture Android crash buffer/exit reason if app process exits, and verify touch sliders and local safe paused recovery separately. Do not merge risky constant-latency Key Lock patch. 
