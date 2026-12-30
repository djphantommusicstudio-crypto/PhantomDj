// DjFila master output worklet: clamps to ±0.98 and reports clipping/GR.
// Emits silence when the input is disconnected.

class MasterProcessor extends AudioWorkletProcessor {
  constructor() {
    super()
    this._blocks = 0
  }

  process(inputs, outputs) {
    const input = inputs[0]
    const output = outputs[0]
    const out0 = output[0]
    const out1 = output[1] || output[0]
    const n = out0.length

    if (!input || !input.length || !input[0].length) {
      for (let i = 0; i < n; i++) { out0[i] = 0; out1[i] = 0 }
      return true
    }

    const in0 = input[0]
    const in1 = input[1] || input[0]
    let clipped = false
    let rawPeak = 0

    for (let i = 0; i < n; i++) {
      let l = in0[i]
      let r = in1[i]
      const p = Math.max(Math.abs(l), Math.abs(r))
      if (p > rawPeak) rawPeak = p
      if (l > 0.98 || l < -0.98 || r > 0.98 || r < -0.98) clipped = true
      out0[i] = Math.max(-0.98, Math.min(0.98, l))
      out1[i] = Math.max(-0.98, Math.min(0.98, r))
    }

    this._blocks = (this._blocks + 1) & 7
    if (this.port && (clipped || this._blocks === 0)) {
      const gr = rawPeak > 0.98 ? Math.min(1, (rawPeak - 0.98) / rawPeak) : 0
      this.port.postMessage({ clipped, gr })
    }
    return true
  }
}

registerProcessor('fila-master', MasterProcessor)
