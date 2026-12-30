// DjFila Concert Mode Microphone Worklet ('fila-mic-dsp'):
// Zero-allocation real-time vocal noise gate, feedback Goertzel detector +
// automatic notch suppressor, sudden-spike guard, limiter, and metering.

const BANDS = 32
const WINDOW = 512

class MicDspProcessor extends AudioWorkletProcessor {
  static get parameterDescriptors() {
    return [
      { name: 'gateThreshold', defaultValue: 0.015, minValue: 0, maxValue: 0.5 },
      { name: 'feedbackOn', defaultValue: 1, minValue: 0, maxValue: 1 },
      { name: 'emergencyMute', defaultValue: 0, minValue: 0, maxValue: 1 },
      { name: 'ceiling', defaultValue: 0.96, minValue: 0.2, maxValue: 0.99 },
    ]
  }

  constructor() {
    super()
    this.sr = typeof sampleRate === 'number' ? sampleRate : 48000
    this.freqs = new Float32Array(BANDS)
    this.coeffs = new Float32Array(BANDS)
    this.s1 = new Float32Array(BANDS)
    this.s2 = new Float32Array(BANDS)
    for (let b = 0; b < BANDS; b++) {
      const f = 300 * Math.pow(8000 / 300, b / (BANDS - 1))
      this.freqs[b] = f
      this.coeffs[b] = 2 * Math.cos((2 * Math.PI * f) / this.sr)
    }
    this.winCount = 0
    this.winEnergy = 0
    this.notch = { active: false, freq: 0, b0: 1, b1: 0, b2: 0, a1: 0, a2: 0, z1: 0, z2: 0 }
    this.gateEnv = 0
    this.gateGain = 1
    this.blocks = 0
    this.lastInPeak = 0
  }

  _setNotch(freqHz) {
    const fc = Math.max(250, Math.min(this.sr * 0.45, freqHz))
    const w0 = (2 * Math.PI * fc) / this.sr
    const cosw = Math.cos(w0)
    const alpha = Math.sin(w0) / (2 * 6.0)
    const a0 = 1 + alpha
    this.notch.active = true
    this.notch.freq = fc
    this.notch.b0 = 1 / a0
    this.notch.b1 = (-2 * cosw) / a0
    this.notch.b2 = 1 / a0
    this.notch.a1 = (-2 * cosw) / a0
    this.notch.a2 = (1 - alpha) / a0
  }

  process(inputs, outputs, parameters) {
    const input = inputs[0]
    const output = outputs[0]
    if (!output || !output.length) return true
    const out0 = output[0]
    const out1 = output[1] || out0
    const n = out0.length

    const mute = (parameters.emergencyMute?.[0] ?? 0) >= 0.5
    if (mute || !input || !input.length || !input[0].length) {
      out0.fill(0)
      if (out1 !== out0) out1.fill(0)
      return true
    }

    const in0 = input[0]
    const gateThresh = parameters.gateThreshold?.[0] ?? 0.015
    const fbOn = (parameters.feedbackOn?.[0] ?? 1) >= 0.5
    const ceiling = parameters.ceiling?.[0] ?? 0.96

    let inPeak = 0
    let outPeak = 0
    let clipped = false
    let spike = false
    let fbDetected = false

    for (let i = 0; i < n; i++) {
      const raw = in0[i]
      const a = Math.abs(raw)
      if (a > inPeak) inPeak = a
      if (a >= 0.98) clipped = true
      if (a > 0.85 && this.lastInPeak < 0.2) spike = true

      // Noise gate envelope
      const c = a > this.gateEnv ? 0.2 : 0.002
      this.gateEnv += c * (a - this.gateEnv)
      const targetGate = this.gateEnv >= gateThresh ? 1 : 0.05
      this.gateGain += 0.02 * (targetGate - this.gateGain)
      let s = raw * this.gateGain

      // Goertzel feedback probe
      this.winEnergy += s * s
      for (let b = 0; b < BANDS; b++) {
        const s0 = s + this.coeffs[b] * this.s1[b] - this.s2[b]
        this.s2[b] = this.s1[b]
        this.s1[b] = s0
      }
      if (++this.winCount >= WINDOW) {
        const avgP = this.winEnergy / WINDOW
        let maxP = 0, sumP = 0, maxB = 0
        for (let b = 0; b < BANDS; b++) {
          const p = Math.max(0, this.s1[b] * this.s1[b] + this.s2[b] * this.s2[b] - this.coeffs[b] * this.s1[b] * this.s2[b])
          sumP += p
          if (p > maxP) { maxP = p; maxB = b }
          this.s1[b] = 0
          this.s2[b] = 0
        }
        this.winCount = 0
        this.winEnergy = 0
        const meanP = sumP / BANDS
        if (avgP > 1e-4 && meanP > 1e-9 && (maxP / meanP) > 6.5) {
          fbDetected = true
          if (fbOn) this._setNotch(this.freqs[maxB])
        }
      }

      if (fbOn && this.notch.active) {
        const y = this.notch.b0 * s + this.notch.z1
        this.notch.z1 = this.notch.b1 * s - this.notch.a1 * y + this.notch.z2
        this.notch.z2 = this.notch.b2 * s - this.notch.a2 * y
        s = y
      }

      s = Math.max(-ceiling, Math.min(ceiling, s))
      if (Math.abs(s) > outPeak) outPeak = Math.abs(s)
      out0[i] = s
      if (out1 !== out0) out1[i] = s
    }

    this.lastInPeak = inPeak
    this.blocks = (this.blocks + 1) & 7
    if (this.port && (clipped || spike || fbDetected || this.blocks === 0)) {
      this.port.postMessage({
        inPeak,
        outPeak,
        clipped,
        spike,
        feedback: fbDetected,
        notchFreq: this.notch.active ? Math.round(this.notch.freq) : 0,
      })
    }
    return true
  }
}

registerProcessor('fila-mic-dsp', MicDspProcessor)
