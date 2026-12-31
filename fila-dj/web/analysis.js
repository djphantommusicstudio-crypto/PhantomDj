// DjFila analysis module: BPM/beat detection, 4096-bin spectral band envelopes
// and Camelot harmonic key analysis. Runs both as an ES module and a Web Worker.

const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B']

// Camelot wheel codes for each pitch-class root (0 = C).
const CAMELOT_MAJOR = ['8B', '3B', '10B', '5B', '12B', '4B', '9B', '6B', '1B', '11B', '7B', '2B']
const CAMELOT_MINOR = ['5A', '12A', '7A', '2A', '9A', '4A', '11A', '6A', '1A', '8A', '3A', '10A']

const BINS = 4096

export function mixToMono(channels) {
  const n = channels[0].length
  const mono = new Float32Array(n)
  const count = channels.length
  for (let i = 0; i < n; i++) {
    let s = 0
    for (let c = 0; c < count; c++) s += channels[c][i]
    mono[i] = s / count
  }
  return mono
}

function lowpass(x, alpha) {
  const y = new Float32Array(x.length)
  let s = 0
  for (let i = 0; i < x.length; i++) {
    s += alpha * (x[i] - s)
    y[i] = s
  }
  return y
}

function computeEnvelopes(channels, mono) {
  const n = mono.length
  const peaks = new Float32Array(BINS)
  const low = new Float32Array(BINS)
  const mid = new Float32Array(BINS)
  const high = new Float32Array(BINS)
  if (!n) return { peaks, low, mid, high, energy: 0 }

  const seg = n / BINS
  const lpSlow = lowpass(mono, 0.02)
  const lpFast = lowpass(mono, 0.2)
  const alphaL = 0.015, alphaM = 0.06, alphaH = 0.25
  let l = 0, m = 0, h = 0, sqSum = 0

  for (let i = 0; i < n; i++) {
    const idx = Math.min(BINS - 1, Math.floor(i / seg))
    let pk = 0
    for (let c = 0; c < channels.length; c++) {
      const v = Math.abs(channels[c][i])
      if (v > pk) pk = v
    }
    if (pk > peaks[idx]) peaks[idx] = pk

    const s = mono[i]
    sqSum += s * s
    const a = Math.abs(lpSlow[i])
    l += alphaL * (a - l)
    const hp = Math.abs(s - lpFast[i])
    h += alphaH * (hp - h)
    const bp = Math.abs(lpFast[i] - lpSlow[i])
    m += alphaM * (bp - m)

    if (l > low[idx]) low[idx] = l
    if (m > mid[idx]) mid[idx] = m
    if (h > high[idx]) high[idx] = h
  }

  const energy = Math.min(1, Math.sqrt(sqSum / n) * 2.5)
  return { peaks, low, mid, high, energy }
}

function autoCorr(onset, lag, nFrames) {
  let score = 0
  for (let f = lag; f < nFrames; f++) score += onset[f] * onset[f - lag]
  return score
}

export function analyze(channels, rate) {
  const n = channels[0].length
  const mono = mixToMono(channels)
  const { peaks, low, mid, high, energy } = computeEnvelopes(channels, mono)

  // Onset envelope via frame RMS energy difference.
  const hop = Math.max(64, Math.round(rate * 0.0125))
  const nFrames = Math.max(1, Math.floor(n / hop))
  const frameEnergy = new Float32Array(nFrames)
  for (let f = 0; f < nFrames; f++) {
    let e = 0
    const start = f * hop
    const end = Math.min(n, start + hop)
    for (let i = start; i < end; i++) e += mono[i] * mono[i]
    frameEnergy[f] = Math.sqrt(e / Math.max(1, end - start))
  }
  const onset = new Float32Array(nFrames)
  for (let f = 1; f < nFrames; f++) onset[f] = Math.max(0, frameEnergy[f] - frameEnergy[f - 1])

  // Autocorrelation over 60–200 BPM.
  const minLag = Math.max(1, Math.floor(rate * 60 / 200 / hop))
  const maxLag = Math.max(minLag + 1, Math.ceil(rate * 60 / 60 / hop))
  let bestLag = 0
  let bestScore = 0
  for (let lag = minLag; lag <= maxLag; lag++) {
    const score = autoCorr(onset, lag, nFrames)
    if (score > bestScore) { bestScore = score; bestLag = lag }
  }

  let bpm = 0
  let beatOffset = 0
  if (bestScore > 0 && bestLag > 0) {
    const s0 = bestLag > minLag ? autoCorr(onset, bestLag - 1, nFrames) : 0
    const s1 = bestScore
    const s2 = bestLag < maxLag ? autoCorr(onset, bestLag + 1, nFrames) : 0
    const denom = s0 - 2 * s1 + s2
    let fracLag = bestLag
    if (Math.abs(denom) > 1e-12) {
      const delta = 0.5 * (s0 - s2) / denom
      fracLag = Math.max(minLag, Math.min(maxLag, bestLag + delta))
    }
    const period = fracLag * hop
    if (period > 0) {
      bpm = Math.round(60 * rate / period * 100) / 100
    }

    // First strong onset mapped to seconds within one beat period [0, beat).
    const beatSec = bpm > 0 ? 60 / bpm : 0
    if (beatSec > 0) {
      let maxOnset = 0
      for (let f = 0; f < nFrames; f++) if (onset[f] > maxOnset) maxOnset = onset[f]
      const threshold = maxOnset * 0.35
      for (let f = 0; f < nFrames; f++) {
        if (onset[f] >= threshold) {
          const t0 = (f * hop) / rate
          let off = t0 % beatSec
          if (off < 0) off += beatSec
          beatOffset = off
          break
        }
      }
    }
  }

  const keyInfo = energy > 1e-4 ? detectKeyFromSamples(mono, rate) : { key: '', camelot: '' }
  return {
    bpm,
    peaks,
    beatOffset,
    low,
    mid,
    high,
    key: keyInfo.key,
    camelot: keyInfo.camelot,
    energy,
  }
}

// ---------------------------------------------------------------------------
// Harmonic / Camelot analysis
// ---------------------------------------------------------------------------

export function parseCamelot(s) {
  const m = String(s || '').match(/^(\d{1,2})([AB])$/)
  if (!m) return null
  const num = Number(m[1])
  if (num < 1 || num > 12) return null
  return { num, letter: m[2] }
}

export function isHarmonicMatch(a, b) {
  const pa = parseCamelot(a)
  const pb = parseCamelot(b)
  if (!pa || !pb) return false
  let diff = Math.abs(pa.num - pb.num)
  if (diff > 6) diff = 12 - diff
  if (pa.letter === pb.letter) return diff <= 1
  return diff === 0
}

// Radix-2 iterative FFT in place.
function fft(re, im) {
  const n = re.length
  for (let i = 1, j = 0; i < n; i++) {
    let bit = n >> 1
    for (; j & bit; bit >>= 1) j ^= bit
    j ^= bit
    if (i < j) {
      let t = re[i]; re[i] = re[j]; re[j] = t
      t = im[i]; im[i] = im[j]; im[j] = t
    }
  }
  for (let len = 2; len <= n; len <<= 1) {
    const ang = -2 * Math.PI / len
    const wRe = Math.cos(ang)
    const wIm = Math.sin(ang)
    for (let i = 0; i < n; i += len) {
      let curRe = 1, curIm = 0
      const half = len >> 1
      for (let j = 0; j < half; j++) {
        const uRe = re[i + j], uIm = im[i + j]
        const vRe = re[i + j + half] * curRe - im[i + j + half] * curIm
        const vIm = re[i + j + half] * curIm + im[i + j + half] * curRe
        re[i + j] = uRe + vRe; im[i + j] = uIm + vIm
        re[i + j + half] = uRe - vRe; im[i + j + half] = uIm - vIm
        const nRe = curRe * wRe - curIm * wIm
        curIm = curRe * wIm + curIm * wRe
        curRe = nRe
      }
    }
  }
}

export function detectKeyFromSamples(samples, rate) {
  const n = samples.length
  if (!n || !rate) return { key: '', camelot: '' }

  // Fixed-size windowed FFT across evenly spaced frames keeps work bounded on long tracks.
  const size = 4096
  const maxFrames = 32
  const frameCount = Math.max(1, Math.min(maxFrames, Math.floor(n / size) || 1))
  const stride = frameCount > 1 ? Math.floor((n - size) / (frameCount - 1)) : 0

  const re = new Float64Array(size)
  const im = new Float64Array(size)
  const pc = new Float64Array(12)
  const half = size >> 1

  for (let f = 0; f < frameCount; f++) {
    const start = f * stride
    re.fill(0)
    im.fill(0)
    const limit = Math.min(size, n - start)
    for (let i = 0; i < limit; i++) {
      const w = 0.5 * (1 - Math.cos((2 * Math.PI * i) / (size - 1)))
      re[i] = samples[start + i] * w
    }
    fft(re, im)
    for (let k = 1; k < half; k++) {
      const freq = k * rate / size
      if (freq < 60 || freq > 4000) continue
      const midi = 69 + 12 * Math.log2(freq / 440)
      const idx = ((Math.round(midi) % 12) + 12) % 12
      pc[idx] += Math.hypot(re[k], im[k])
    }
  }

  let root = 0
  for (let i = 1; i < 12; i++) if (pc[i] > pc[root]) root = i

  const majorThird = pc[(root + 4) % 12]
  const minorThird = pc[(root + 3) % 12]
  const isMinor = minorThird > majorThird

  const key = NOTE_NAMES[root] + (isMinor ? 'm' : '')
  const camelot = isMinor ? CAMELOT_MINOR[root] : CAMELOT_MAJOR[root]
  return { key, camelot }
}

// Worker entrypoint for browser track analysis.
if (typeof self !== 'undefined' && typeof self.postMessage === 'function' && typeof window === 'undefined') {
  self.onmessage = e => {
    const { channels, rate } = e.data || {}
    if (!channels || !channels.length) return
    const result = analyze(channels, rate)
    self.postMessage(result)
  }
}

export default analyze
