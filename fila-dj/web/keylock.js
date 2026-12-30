// DjFila key-lock worklet: zero-allocation dual-head crossfading delay-line
// pitch shifter. Ratio 1 is exact pass-through; ratio < 1 lowers pitch and
// ratio > 1 raises pitch on both stereo channels.

const BUF_SIZE = 8192
const BUF_MASK = BUF_SIZE - 1
const WIN_SIZE = 2048

class KeyLockProcessor extends AudioWorkletProcessor {
  static get parameterDescriptors() {
    return [{ name: 'ratio', defaultValue: 1, minValue: 0.25, maxValue: 4 }]
  }

  constructor() {
    super()
    this.rings = [new Float32Array(BUF_SIZE), new Float32Array(BUF_SIZE)]
    this.writeIdx = 0
    this.phase = 0
  }

  process(inputs, outputs, parameters) {
    const input = inputs[0]
    const output = outputs[0]
    if (!output || !output.length) return true

    const n = output[0].length
    if (!input || !input.length || !input[0].length) {
      for (let c = 0; c < output.length; c++) output[c].fill(0)
      return true
    }

    const ratioParam = parameters.ratio
    const ratio0 = ratioParam ? ratioParam[0] : 1
    const isPass = Math.abs(ratio0 - 1) < 1e-6 && (!ratioParam || ratioParam.length === 1)
    const chCount = Math.min(output.length, 2)

    if (isPass) {
      for (let c = 0; c < chCount; c++) {
        const src = input[c] || input[0]
        const dst = output[c]
        const ring = this.rings[c]
        let w = this.writeIdx
        for (let i = 0; i < n; i++) {
          const s = src[i]
          ring[w] = s
          dst[i] = s
          w = (w + 1) & BUF_MASK
        }
      }
      this.writeIdx = (this.writeIdx + n) & BUF_MASK
      return true
    }

    const startW = this.writeIdx
    const startP = this.phase

    for (let c = 0; c < chCount; c++) {
      const src = input[c] || input[0]
      const dst = output[c]
      const ring = this.rings[c]
      let w = startW
      let phase = startP

      for (let i = 0; i < n; i++) {
        ring[w] = src[i]
        const ratio = (ratioParam && ratioParam.length > 1) ? ratioParam[i] : ratio0

        phase += (1 - ratio) / WIN_SIZE
        phase -= Math.floor(phase)

        const p0 = phase
        const p1 = phase >= 0.5 ? phase - 0.5 : phase + 0.5
        const w0 = 1 - Math.abs(2 * p0 - 1)
        const w1 = 1 - w0

        const pos0 = w - p0 * WIN_SIZE
        const i0 = Math.floor(pos0)
        const f0 = pos0 - i0
        const s0 = ring[i0 & BUF_MASK] * (1 - f0) + ring[(i0 + 1) & BUF_MASK] * f0

        const pos1 = w - p1 * WIN_SIZE
        const i1 = Math.floor(pos1)
        const f1 = pos1 - i1
        const s1 = ring[i1 & BUF_MASK] * (1 - f1) + ring[(i1 + 1) & BUF_MASK] * f1

        dst[i] = s0 * w0 + s1 * w1
        w = (w + 1) & BUF_MASK
      }

      if (c === chCount - 1) {
        this.writeIdx = w
        this.phase = phase
      }
    }

    return true
  }
}

registerProcessor('fila-keylock', KeyLockProcessor)
