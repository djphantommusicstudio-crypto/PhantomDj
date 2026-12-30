# DjFila Professional Audio Architecture

## 1. Real-Time Engine Overview
DjFila's shared native audio core (`fila-dj/native/`, C++20 static library `libdjfila_audio`) processes 32-bit floating-point audio in preallocated block buffers with zero heap allocations, zero blocking locks, and zero file or network I/O inside `AudioEngine::process()`.

### Signal Flow
1. **Four Independent Decks (A–D)**:
   - Linear interpolated playback with forward/reverse transport, scratch velocity override, Slip Mode timeline tracking, quantized loop wrapping, and Beat Sync tempo matching.
   - Zero-allocation stereo dual-head crossfading delay-line Key Lock (`StereoPitchShifter`), exact pass-through at `ratio = 1.0`.
   - Click-free smoothed Trim & Volume (`SmoothedParam`), 3-band EQ (`BiquadFilter` LowShelf / Peaking / HighShelf) with Isolator full-kill mode, resonant HP/LP sweep filters, crossfader curve (`Linear`, `Smooth`, `Sharp`), and pre-fader PFL tap.
2. **Sampler & Auxiliary Inputs**:
   - Summed directly into the music bus with independent soundboard level control and instant Stop All Samples safety cut.
3. **Dedicated Microphone Mixer (Isolated from Deck Tempo/Scratch)**:
   - Up to 4 microphone channels (`MicChannelState`) with conservative initial gain (`0.5`), explicit monitoring enable (`monitorEnabled = false` by default), mute, solo, PFL, HPF, 3-band EQ, real-time Goertzel Feedback Suppressor + automatic notch filters, reorderable `PluginRack`, dry/wet blend, stereo pan, and Emergency Mic Mute.
4. **Intelligent Talkover (Music-Only Sidechain)**:
   - Envelope detector reads only the microphone bus and smoothly ducks only the music bus (adjustable sensitivity, depth, attack, hold, release, optional mid-band frequency-selective ducking, and manual override).
5. **Master Bus & Independent Outputs**:
   - Master gain, 3-band Master EQ, optional 3-band gentle Multiband Compressor, stereo balance, mono folddown, soft-knee ceiling Limiter, clipping counter, and `LoudnessMeter` (Peak, True-Peak estimate, RMS, K-weighted LUFS).
   - **Honest Hardware Bus Routing**: Booth (`>= 6 ch`), Stage Monitor (`>= 8 ch`), and Dedicated Headphone (`>= 4 ch`) buses are exposed only when `HardwareCapabilities::physicalOutputChannels` genuinely supports them; 2-channel devices fall back to mono Split Cue (`L = Master`, `R = PFL/Master blend`).
6. **Non-Blocking Recording & Live Protection**:
   - Preallocated capture buffer supporting Master, Music-Only, Mic-Only, and Concert Session WAV-16 export.
   - **Safe Mode** bypasses nonessential EQ/multiband/mic plugin chains while keeping core music playback uninterrupted; device disconnect cleanly zeroes outputs and increments the underrun counter.

## 2. Platform Audio Backend Abstraction
`HardwareCapabilities` and `AudioBackendType` abstract platform audio hosts (`WASAPI`/`ASIO`, `CoreAudio`, `PipeWire`/`ALSA`, `Oboe`/`AAudio`, `OfflineTest`). In the local browser workstation, `web/concert-engine.js` and `web/mic-worklet.js` mirror the same DSP safety rules using Web Audio API (`AudioWorkletNode`, `getUserMedia`, `enumerateDevices`).
