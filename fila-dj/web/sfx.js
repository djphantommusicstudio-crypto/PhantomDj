// DjFila offline SFX sampler pads (synthesized, no audio assets).

export const SFX_PADS = [
  { id: 'airhorn', label: 'Air Horn' },
  { id: 'laser', label: 'Laser' },
  { id: 'gunshot', label: 'Gunshot' },
  { id: 'siren', label: 'Siren' },
  { id: 'scratch', label: 'Scratch' },
  { id: 'bassdrop', label: 'Bass Drop' },
  { id: 'riser', label: 'Riser' },
  { id: 'cowbell', label: 'Cowbell' },
]

function noiseBuffer(ctx, seconds) {
  const len = Math.floor(ctx.sampleRate * seconds)
  const buffer = ctx.createBuffer(1, len, ctx.sampleRate)
  const data = buffer.getChannelData(0)
  for (let i = 0; i < len; i++) data[i] = Math.random() * 2 - 1
  return buffer
}

function playNoise(ctx, dest, seconds, filterFreq, q, gain) {
  const src = ctx.createBufferSource()
  src.buffer = noiseBuffer(ctx, seconds)
  const filter = ctx.createBiquadFilter()
  filter.type = 'bandpass'
  filter.frequency.value = filterFreq
  filter.Q.value = q
  const g = ctx.createGain()
  g.gain.value = gain
  src.connect(filter).connect(g).connect(dest)
  src.start()
}

function tone(ctx, dest, freq, seconds, type, gain) {
  const osc = ctx.createOscillator()
  osc.type = type || 'square'
  osc.frequency.value = freq
  const g = ctx.createGain()
  const now = ctx.currentTime
  g.gain.setValueAtTime(0.0001, now)
  g.gain.exponentialRampToValueAtTime(gain, now + 0.01)
  g.gain.exponentialRampToValueAtTime(0.0001, now + seconds)
  osc.connect(g).connect(dest)
  osc.start(now)
  osc.stop(now + seconds + 0.05)
}

export function triggerSfx(ctx, master, id) {
  if (!ctx || !master) return
  switch (id) {
    case 'airhorn':
      tone(ctx, master, 311, 0.9, 'sawtooth', 0.25)
      tone(ctx, master, 466, 0.9, 'sawtooth', 0.2)
      break
    case 'laser':
      {
        const osc = ctx.createOscillator()
        osc.type = 'sawtooth'
        const g = ctx.createGain()
        const now = ctx.currentTime
        osc.frequency.setValueAtTime(1800, now)
        osc.frequency.exponentialRampToValueAtTime(120, now + 0.35)
        g.gain.setValueAtTime(0.2, now)
        g.gain.exponentialRampToValueAtTime(0.0001, now + 0.35)
        osc.connect(g).connect(master)
        osc.start(now); osc.stop(now + 0.4)
      }
      break
    case 'gunshot':
      playNoise(ctx, master, 0.4, 120, 0.8, 0.6)
      tone(ctx, master, 70, 0.3, 'sine', 0.5)
      break
    case 'siren':
      {
        const osc = ctx.createOscillator()
        osc.type = 'sine'
        const g = ctx.createGain()
        const now = ctx.currentTime
        osc.frequency.setValueAtTime(600, now)
        for (let i = 0; i < 2; i++) {
          osc.frequency.linearRampToValueAtTime(900, now + (i + 0.5) * 0.4)
          osc.frequency.linearRampToValueAtTime(600, now + (i + 1) * 0.4)
        }
        g.gain.setValueAtTime(0.15, now)
        osc.connect(g).connect(master)
        osc.start(now); osc.stop(now + 0.85)
      }
      break
    case 'scratch':
      playNoise(ctx, master, 0.3, 900, 6, 0.4)
      playNoise(ctx, master, 0.3, 400, 6, 0.4)
      break
    case 'bassdrop':
      {
        const osc = ctx.createOscillator()
        osc.type = 'sine'
        const g = ctx.createGain()
        const now = ctx.currentTime
        osc.frequency.setValueAtTime(200, now)
        osc.frequency.exponentialRampToValueAtTime(40, now + 0.6)
        g.gain.setValueAtTime(0.5, now)
        g.gain.exponentialRampToValueAtTime(0.0001, now + 0.6)
        osc.connect(g).connect(master)
        osc.start(now); osc.stop(now + 0.65)
      }
      break
    case 'riser':
      {
        const osc = ctx.createOscillator()
        osc.type = 'sawtooth'
        const g = ctx.createGain()
        const now = ctx.currentTime
        osc.frequency.setValueAtTime(200, now)
        osc.frequency.exponentialRampToValueAtTime(2000, now + 0.8)
        g.gain.setValueAtTime(0.0001, now)
        g.gain.exponentialRampToValueAtTime(0.2, now + 0.8)
        g.gain.exponentialRampToValueAtTime(0.0001, now + 0.9)
        osc.connect(g).connect(master)
        osc.start(now); osc.stop(now + 0.95)
      }
      break
    case 'cowbell':
      tone(ctx, master, 540, 0.18, 'square', 0.35)
      tone(ctx, master, 810, 0.14, 'square', 0.2)
      break
    default:
      tone(ctx, master, 440, 0.15, 'square', 0.25)
  }
}

export default SFX_PADS
