# Wall-clock concert validation

Four looping decks, two synthesized microphone channels and three PCM16 recording buses run at 48 kHz in 256-frame blocks on the Alpine ARM64 host. Each checkpoint reports cumulative late completions, blocks consuming more than 5.33 ms and dropped recording frames. Physical audio-device validation requires a connected interface.

| Run | Last logged duration | Late completions | Over-budget blocks | Recording frames dropped |
| --- | ---: | ---: | ---: | ---: |
| First interrupted run | 600.002 s | 2,458 | 823 | 0 |
| Second interrupted run | 1,200 s | 3,174 | 507 | 0 |

The first run yielded 829.216 seconds of recoverable audio per bus. The second process stopped between its 20- and 30-minute checkpoints. An uninterrupted hour requires six checkpoints and a successful final recording-length check.

## Current run

```text
blocks=112500 seconds=600.001 late=4915 overBudget=520 masterPeak=0.20334 micPeak=0.0490617 drops=0
```
