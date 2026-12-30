# Build 108 plugin validation

AArch64 synthetic measurements from the instrumented native suite. Each line reports the test harness latency field, mean block time and bypass result. The latency field comes from plugin declarations. These are not physical round-trip measurements, continuous real-time profiling or listening tests.

```text
vocal_eq               lat=0s  avg=6.8 us/blk  bypass=OK
noise_gate             lat=0s  avg=4.1 us/blk  bypass=OK
noise_reduction        lat=0s  avg=19.1 us/blk  bypass=OK
compressor             lat=0s  avg=16.5 us/blk  bypass=OK
de_esser               lat=0s  avg=5.4 us/blk  bypass=OK
vocal_enhancer         lat=0s  avg=15.4 us/blk  bypass=OK
expander               lat=0s  avg=4.0 us/blk  bypass=OK
limiter                lat=0s  avg=9.6 us/blk  bypass=OK
agc                    lat=0s  avg=20.5 us/blk  bypass=OK
studio_reverb          lat=0s  avg=7.9 us/blk  bypass=OK
hall_reverb            lat=0s  avg=9.0 us/blk  bypass=OK
room_reverb            lat=0s  avg=7.9 us/blk  bypass=OK
echo                   lat=0s  avg=12.5 us/blk  bypass=OK
tempo_delay            lat=0s  avg=12.5 us/blk  bypass=OK
doubler                lat=0s  avg=12.1 us/blk  bypass=OK
chorus                 lat=0s  avg=12.1 us/blk  bypass=OK
flanger                lat=0s  avg=11.9 us/blk  bypass=OK
pitch_shift            lat=0s  avg=25.0 us/blk  bypass=OK
vocal_tune             lat=0s  avg=101.0 us/blk  bypass=OK
harmonizer             lat=0s  avg=48.7 us/blk  bypass=OK
robot_voice            lat=0s  avg=3.7 us/blk  bypass=OK
telephone              lat=0s  avg=14.1 us/blk  bypass=OK
megaphone              lat=0s  avg=17.1 us/blk  bypass=OK
deep_voice             lat=0s  avg=27.7 us/blk  bypass=OK
radio_announcer        lat=0s  avg=14.9 us/blk  bypass=OK
feedback_suppressor    lat=0s  avg=11.2 us/blk  bypass=OK
```
