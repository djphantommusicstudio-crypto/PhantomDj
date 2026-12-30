// DjFila Concert Mode Audio Engine, Live Sound Protection, Soundboard,
// Concert Scene Manager, Local WAV Recording, MIDI Learn & Real Diagnostics.
// Operates 100% locally with zero cloud dependencies.

export const PERFORMANCE_PROFILES = [
  { id: 'ultra_low', name: 'Ultra Low Latency', latencyHint: 'interactive', targetBuffer: 128, sampleRate: 48000 },
  { id: 'balanced', name: 'Balanced', latencyHint: 'interactive', targetBuffer: 256, sampleRate: 48000 },
  { id: 'high_quality', name: 'High Quality', latencyHint: 'playback', targetBuffer: 512, sampleRate: 48000 },
  { id: 'battery', name: 'Mobile Battery Saver', latencyHint: 'playback', targetBuffer: 1024, sampleRate: 44100 },
  { id: 'concert', name: 'Concert Stability', latencyHint: 'playback', targetBuffer: 512, sampleRate: 48000 },
]

export const CONCERT_PLUGINS = [
  // Vocal processing
  { id: 'vocal_eq', name: 'Vocal EQ', category: 'vocal', latencySamples: 0, defaults: { hpf: 85, low: 0, mid: 2, high: 2.5 } },
  { id: 'noise_gate', name: 'Noise Gate', category: 'vocal', latencySamples: 0, defaults: { thresholdDb: -36, rangeDb: -50 } },
  { id: 'noise_reduction', name: 'Noise Reduction', category: 'vocal', latencySamples: 0, defaults: { thresholdDb: -42, amount: 0.6 } },
  { id: 'compressor', name: 'Compressor', category: 'vocal', latencySamples: 0, defaults: { thresholdDb: -16, ratio: 4, makeupDb: 2 } },
  { id: 'de_esser', name: 'De-Esser', category: 'vocal', latencySamples: 0, defaults: { freq: 6800, amount: 0.65 } },
  { id: 'vocal_enhancer', name: 'Vocal Enhancer', category: 'vocal', latencySamples: 0, defaults: { airDb: 3.5, drive: 0.3 } },
  { id: 'expander', name: 'Expander', category: 'vocal', latencySamples: 0, defaults: { thresholdDb: -34, ratio: 2.5 } },
  { id: 'limiter', name: 'Limiter', category: 'vocal', latencySamples: 0, defaults: { thresholdDb: -1.5 } },
  { id: 'agc', name: 'Auto Gain (AGC)', category: 'vocal', latencySamples: 0, defaults: { targetDb: -16, maxGainDb: 9 } },
  // Creative effects
  { id: 'studio_reverb', name: 'Studio Reverb', category: 'creative', latencySamples: 0, defaults: { wet: 0.24, decay: 1.6 } },
  { id: 'hall_reverb', name: 'Hall Reverb', category: 'creative', latencySamples: 0, defaults: { wet: 0.34, decay: 2.8 } },
  { id: 'room_reverb', name: 'Room Reverb', category: 'creative', latencySamples: 0, defaults: { wet: 0.18, decay: 0.9 } },
  { id: 'echo', name: 'Echo', category: 'creative', latencySamples: 0, defaults: { timeMs: 320, feedback: 0.4, wet: 0.32 } },
  { id: 'tempo_delay', name: 'Tempo Sync Delay', category: 'creative', latencySamples: 0, defaults: { division: 0.5, feedback: 0.42, wet: 0.32 } },
  { id: 'doubler', name: 'Doubler', category: 'creative', latencySamples: 0, defaults: { timeMs: 22, wet: 0.45 } },
  { id: 'chorus', name: 'Chorus', category: 'creative', latencySamples: 0, defaults: { rateHz: 1.2, depthMs: 5, wet: 0.35 } },
  { id: 'flanger', name: 'Flanger', category: 'creative', latencySamples: 0, defaults: { rateHz: 0.35, feedback: 0.5, wet: 0.35 } },
  { id: 'pitch_shift', name: 'Pitch Shift', category: 'creative', latencySamples: 0, defaults: { semitones: 2, wet: 1.0 } },
  { id: 'vocal_tune', name: 'Vocal Tuning', category: 'creative', latencySamples: 0, defaults: { semitones: 0, wet: 0.5 } },
  { id: 'harmonizer', name: 'Harmonizer', category: 'creative', latencySamples: 0, defaults: { semitones: 4, wet: 0.4 } },
  { id: 'robot_voice', name: 'Robot Voice', category: 'creative', latencySamples: 0, defaults: { freq: 95, wet: 0.85 } },
  { id: 'telephone', name: 'Telephone Voice', category: 'creative', latencySamples: 0, defaults: { lowCut: 420, highCut: 2800 } },
  { id: 'megaphone', name: 'Megaphone', category: 'creative', latencySamples: 0, defaults: { drive: 0.65, freq: 1450 } },
  { id: 'deep_voice', name: 'Deep Voice', category: 'creative', latencySamples: 0, defaults: { semitones: -5, warmDb: 4.5 } },
  { id: 'radio_announcer', name: 'Radio Announcer', category: 'creative', latencySamples: 0, defaults: { warmthDb: 5, presenceDb: 4 } },
  // Live Sound Protection
  { id: 'feedback_suppressor', name: 'Feedback Suppressor', category: 'protection', latencySamples: 0, defaults: { sensitivity: 0.7 } },
]

export const DEFAULT_MIC_PRESETS = {
  'Clean Voice': { hpf: 85, low: 0, mid: 1.5, high: 1.5, gain: 0.55, rack: ['noise_gate', 'compressor', 'limiter'] },
  'Professional MC': { hpf: 100, low: -1.5, mid: 3.5, high: 2.5, gain: 0.55, rack: ['noise_gate', 'compressor', 'de_esser', 'vocal_enhancer', 'limiter'] },
  'Concert Vocals': { hpf: 90, low: 0.5, mid: 2.5, high: 3.0, gain: 0.55, rack: ['noise_gate', 'compressor', 'de_esser', 'hall_reverb', 'limiter'] },
  'Radio Announcer': { hpf: 75, low: 4.0, mid: 3.0, high: 2.0, gain: 0.55, rack: ['noise_gate', 'radio_announcer', 'compressor', 'limiter'] },
  'Karaoke': { hpf: 95, low: 0, mid: 2.0, high: 2.5, gain: 0.55, rack: ['compressor', 'echo', 'studio_reverb', 'limiter'] },
  'Podcast': { hpf: 80, low: 2.0, mid: 2.0, high: 1.5, gain: 0.55, rack: ['noise_reduction', 'expander', 'compressor', 'de_esser', 'limiter'] },
  'Deep Voice': { hpf: 60, low: 4.5, mid: 1.0, high: 0, gain: 0.52, rack: ['deep_voice', 'compressor', 'limiter'] },
  'Live Hall': { hpf: 95, low: -1.0, mid: 2.0, high: 2.5, gain: 0.55, rack: ['noise_gate', 'compressor', 'hall_reverb', 'tempo_delay', 'limiter'] },
  'Festival Hype': { hpf: 110, low: -2.0, mid: 4.0, high: 3.5, gain: 0.55, rack: ['noise_gate', 'compressor', 'doubler', 'echo', 'limiter'] },
  'Custom': { hpf: 85, low: 0, mid: 0, high: 0, gain: 0.5, rack: ['vocal_eq', 'limiter'] },
}

export const SOUNDBOARD_BANKS = {
  hype: [
    { id: 'airhorn', label: 'Air Horn', kind: 'oneshot' },
    { id: 'riser', label: 'Riser', kind: 'oneshot' },
    { id: 'impact', label: 'Impact', kind: 'oneshot' },
    { id: 'drumfill', label: 'Drum Fill', kind: 'oneshot' },
    { id: 'crowd', label: 'Crowd Cheer', kind: 'oneshot' },
    { id: 'bassdrop', label: 'Sub Drop', kind: 'oneshot' },
    { id: 'siren', label: 'Siren', kind: 'loop' },
    { id: 'scratch', label: 'Scratch', kind: 'oneshot' },
  ],
  drops: [
    { id: 'djdrop', label: 'DJ Drop', kind: 'oneshot' },
    { id: 'voicetag', label: 'Voice Tag', kind: 'oneshot' },
    { id: 'countdown', label: '3-2-1 Hit', kind: 'oneshot' },
    { id: 'claproll', label: 'Clap Roll', kind: 'loop' },
    { id: 'laser', label: 'Laser', kind: 'oneshot' },
    { id: 'cowbell', label: 'Cowbell', kind: 'oneshot' },
    { id: 'sweep', label: 'Filter Sweep', kind: 'oneshot' },
    { id: 'gunshot', label: 'Impact Shot', kind: 'oneshot' },
  ],
}

// ---------------------------------------------------------------------------
// Pure DSP utilities (used both live and in Node audio-signal unit tests)
// ---------------------------------------------------------------------------

export function detectFeedbackInBlock(samples, sampleRate = 48000, sensitivity = 0.7) {
  const bands = 32
  const n = samples.length
  if (!n) return { detected: false, frequencyHz: 0, dominance: 0 }
  let totalEnergy = 0
  for (let i = 0; i < n; i++) totalEnergy += samples[i] * samples[i]
  const avgP = totalEnergy / n
  if (avgP <= 1e-4) return { detected: false, frequencyHz: 0, dominance: 0 }

  const freqs = new Float64Array(bands)
  const powers = new Float64Array(bands)
  let maxP = 0, sumP = 0, maxB = 0

  for (let b = 0; b < bands; b++) {
    const f = 300 * Math.pow(8000 / 300, b / (bands - 1))
    freqs[b] = f
    const coeff = 2 * Math.cos((2 * Math.PI * f) / sampleRate)
    let s1 = 0, s2 = 0
    for (let i = 0; i < n; i++) {
      const s0 = samples[i] + coeff * s1 - s2
      s2 = s1; s1 = s0
    }
    const p = Math.max(0, s1 * s1 + s2 * s2 - coeff * s1 * s2)
    powers[b] = p
    sumP += p
    if (p > maxP) { maxP = p; maxB = b }
  }

  const meanP = sumP / bands
  const dominance = meanP > 1e-9 ? maxP / meanP : 0
  const thresh = 10 - sensitivity * 5
  if (dominance <= thresh) return { detected: false, frequencyHz: 0, dominance }

  let exactFreq = freqs[maxB]
  if (maxB > 0 && maxB + 1 < bands) {
    const y0 = Math.sqrt(powers[maxB - 1])
    const y1 = Math.sqrt(powers[maxB])
    const y2 = Math.sqrt(powers[maxB + 1])
    const denom = y0 - 2 * y1 + y2
    if (Math.abs(denom) > 1e-6) {
      const delta = Math.max(-0.5, Math.min(0.5, 0.5 * (y0 - y2) / denom))
      exactFreq = 300 * Math.pow(8000 / 300, (maxB + delta) / (bands - 1))
    }
  }
  return { detected: true, frequencyHz: Number(exactFreq.toFixed(1)), dominance: Number(dominance.toFixed(2)) }
}

export function applyNotchFilter(samples, sampleRate, freqHz, q = 6.0) {
  const out = new Float32Array(samples.length)
  const w0 = (2 * Math.PI * Math.max(100, Math.min(sampleRate * 0.45, freqHz))) / sampleRate
  const cosw = Math.cos(w0)
  const alpha = Math.sin(w0) / (2 * q)
  const a0 = 1 + alpha
  const b0 = 1 / a0, b1 = (-2 * cosw) / a0, b2 = 1 / a0
  const a1 = (-2 * cosw) / a0, a2 = (1 - alpha) / a0
  let z1 = 0, z2 = 0
  for (let i = 0; i < samples.length; i++) {
    const x = samples[i]
    const y = b0 * x + z1
    z1 = b1 * x - a1 * y + z2
    z2 = b2 * x - a2 * y
    out[i] = y
  }
  return out
}

export function createTalkoverProcessor(initial = {}) {
  const cfg = {
    enabled: false,
    manualOverride: false,
    sensitivityDb: -28,
    depthDb: -12,
    attackMs: 15,
    holdMs: 250,
    releaseMs: 450,
    frequencySelective: false,
    ...initial,
  }
  let env = 0
  let gain = 1
  let holdSamples = 0

  return {
    getConfig() { return { ...cfg } },
    setConfig(patch) { Object.assign(cfg, patch) },
    getGain() { return gain },
    reset() { env = 0; gain = 1; holdSamples = 0 },
    processBlock(micSamples, musicSamples, sampleRate = 48000) {
      const out = new Float32Array(musicSamples.length)
      const thresh = Math.pow(10, cfg.sensitivityDb / 20)
      const targetDuck = Math.pow(10, Math.max(-30, Math.min(0, cfg.depthDb)) / 20)
      const att = 1 - Math.exp(-1 / Math.max(1, (cfg.attackMs * 0.001) * sampleRate))
      const rel = 1 - Math.exp(-1 / Math.max(1, (cfg.releaseMs * 0.001) * sampleRate))
      const holdMax = Math.floor(Math.max(0, cfg.holdMs) * 0.001 * sampleRate)

      for (let i = 0; i < musicSamples.length; i++) {
        if (cfg.enabled && !cfg.manualOverride) {
          const m = Math.abs(micSamples[i] || 0)
          env = env * 0.985 + m * 0.015
          if (env >= thresh) {
            holdSamples = holdMax
            gain += att * (targetDuck - gain)
          } else if (holdSamples > 0) {
            holdSamples--
          } else {
            gain += rel * (1 - gain)
          }
        } else {
          gain += rel * (1 - gain)
        }
        out[i] = musicSamples[i] * gain
      }
      return out
    },
  }
}

export function encodeStereoWav16(left, right, sampleRate = 48000) {
  const n = left.length
  const r = right || left
  const buf = new ArrayBuffer(44 + n * 4)
  const v = new DataView(buf)
  const putStr = (off, s) => { for (let i = 0; i < s.length; i++) v.setUint8(off + i, s.charCodeAt(i)) }
  putStr(0, 'RIFF')
  v.setUint32(4, 36 + n * 4, true)
  putStr(8, 'WAVEfmt ')
  v.setUint32(16, 16, true)
  v.setUint16(20, 1, true)
  v.setUint16(22, 2, true)
  v.setUint32(24, sampleRate, true)
  v.setUint32(28, sampleRate * 4, true)
  v.setUint16(32, 4, true)
  v.setUint16(34, 16, true)
  putStr(36, 'data')
  v.setUint32(40, n * 4, true)
  let o = 44
  for (let i = 0; i < n; i++) {
    v.setInt16(o, Math.max(-1, Math.min(1, left[i])) * 0x7fff, true)
    v.setInt16(o + 2, Math.max(-1, Math.min(1, r[i])) * 0x7fff, true)
    o += 4
  }
  return new Uint8Array(buf)
}

// ---------------------------------------------------------------------------
// Concert Scene Store & MIDI Learn
// ---------------------------------------------------------------------------

const SCENES_KEY = 'djfila.concert.scenes.v1'
const PRESETS_KEY = 'djfila.concert.presets.v1'
const MIDI_LEARN_KEY = 'djfila.midi.learn.v1'
const memStore = new Map()

function storeGet(k) {
  try { if (typeof localStorage !== 'undefined') return localStorage.getItem(k) } catch {}
  return memStore.get(k) || null
}
function storeSet(k, v) {
  try { if (typeof localStorage !== 'undefined') { localStorage.setItem(k, v); return } } catch {}
  memStore.set(k, v)
}

export function createSceneStore() {
  function readAll() {
    try { return JSON.parse(storeGet(SCENES_KEY) || '[]') } catch { return [] }
  }
  return {
    list() { return readAll() },
    save(name, snapshot) {
      const list = readAll().filter(s => s.name !== name)
      const safeSnap = {
        ...snapshot,
        // Enforce safe gain caps on stored scenes so recall never spikes volume.
        mics: (snapshot.mics || []).map(m => ({ ...m, gain: Math.min(0.85, Math.max(0, Number(m.gain) || 0.5)) })),
      }
      const entry = { name, savedAt: Date.now(), snapshot: safeSnap }
      list.unshift(entry)
      storeSet(SCENES_KEY, JSON.stringify(list.slice(0, 24)))
      return entry
    },
    recall(name) {
      return readAll().find(s => s.name === name)?.snapshot || null
    },
    remove(name) {
      storeSet(SCENES_KEY, JSON.stringify(readAll().filter(s => s.name !== name)))
    },
  }
}

export function createMidiLearn(onDispatch) {
  let bindings = {}
  try { bindings = JSON.parse(storeGet(MIDI_LEARN_KEY) || '{}') } catch {}
  let armedTarget = null

  return {
    arm(target) { armedTarget = target },
    cancel() { armedTarget = null },
    getArmed() { return armedTarget },
    getBindings() { return { ...bindings } },
    bind(midiKey, target) {
      bindings[midiKey] = target
      storeSet(MIDI_LEARN_KEY, JSON.stringify(bindings))
    },
    unbind(midiKey) {
      delete bindings[midiKey]
      storeSet(MIDI_LEARN_KEY, JSON.stringify(bindings))
    },
    handleMessage(midiKey, value01) {
      if (armedTarget) {
        const assigned = armedTarget
        this.bind(midiKey, assigned)
        armedTarget = null
        return { learned: true, midiKey, target: assigned }
      }
      const target = bindings[midiKey]
      if (target && onDispatch) onDispatch(target, value01)
      return { learned: false, midiKey, target: target || null }
    },
  }
}

// ---------------------------------------------------------------------------
// Live Browser Concert Engine (Web Audio Mic Mixer, Rack, Soundboard, Safety)
// ---------------------------------------------------------------------------

export function createConcertEngine() {
  let ctx = null
  let micGainMaster = null
  let soundboardGain = null
  let activeSoundNodes = []
  let micStream = null
  let micWorkletNode = null
  let micInputNode = null
  let micNodes = null
  let workletLoaded = false
  let customPresets = {}
  try { customPresets = JSON.parse(storeGet(PRESETS_KEY) || '{}') } catch {}

  const sceneStore = createSceneStore()
  const talkover = createTalkoverProcessor()

  const state = {
    concertMode: false,
    profileId: 'concert',
    safeMode: false,
    emergencyMicMute: false,
    soundboardBank: 'hype',
    soundboardVolume: 0.75,
    soundboardQuantize: false,
    recordingSource: 'master',
    recordingActive: false,
    recordingStartMs: 0,
    micActive: false,
    micDeviceId: '',
    hardwareDevices: { inputs: [], outputs: [] },
    diagnostics: {
      backend: 'Web Audio API (Local)',
      sampleRate: 0,
      baseLatencyMs: 0,
      outputLatencyMs: 0,
      underruns: 0,
      clippingEvents: 0,
      feedbackAlert: false,
      notchFreqHz: 0,
    },
    mics: [
      {
        id: 0,
        name: 'Mic 1 (Lead / MC)',
        deviceId: '',
        gain: 0.5,
        mute: false,
        solo: false,
        pfl: false,
        monitorEnabled: false,
        hpf: 85,
        low: 0,
        mid: 1.5,
        high: 1.5,
        dryWet: 1,
        pan: 0,
        preset: 'Clean Voice',
        inputPeak: 0,
        outputPeak: 0,
        clipped: false,
        rack: [
          { id: 'noise_gate', bypass: false, params: { thresholdDb: -36, rangeDb: -50 } },
          { id: 'compressor', bypass: false, params: { thresholdDb: -16, ratio: 4, makeupDb: 2 } },
          { id: 'limiter', bypass: false, params: { thresholdDb: -1.5 } },
        ],
      },
      {
        id: 1,
        name: 'Mic 2 (Guest / Aux)',
        deviceId: '',
        gain: 0.45,
        mute: true,
        solo: false,
        pfl: false,
        monitorEnabled: false,
        hpf: 90,
        low: 0,
        mid: 1,
        high: 1,
        dryWet: 1,
        pan: 0,
        preset: 'Clean Voice',
        inputPeak: 0,
        outputPeak: 0,
        clipped: false,
        rack: [
          { id: 'noise_gate', bypass: false, params: { thresholdDb: -36, rangeDb: -50 } },
          { id: 'limiter', bypass: false, params: { thresholdDb: -1.5 } },
        ],
      },
    ],
  }

  async function ensureAudio() {
    if (!ctx && typeof AudioContext !== 'undefined') {
      const prof = PERFORMANCE_PROFILES.find(p => p.id === state.profileId) || PERFORMANCE_PROFILES[1]
      ctx = new AudioContext({ latencyHint: prof.latencyHint })
      micGainMaster = ctx.createGain()
      micGainMaster.gain.value = 1
      micGainMaster.connect(ctx.destination)
      soundboardGain = ctx.createGain()
      soundboardGain.gain.value = state.soundboardVolume
      soundboardGain.connect(ctx.destination)
      try {
        await ctx.audioWorklet.addModule('/mic-worklet.js')
        workletLoaded = true
      } catch {
        workletLoaded = false
      }
    }
    if (ctx && ctx.state === 'suspended') await ctx.resume()
    updateDiagnostics()
    return ctx
  }

  function smoothParam(param, val) {
    if (!ctx || !param) return
    param.setTargetAtTime(val, ctx.currentTime, 0.015)
  }

  function applyMicNodes() {
    if (!micNodes || !ctx) return
    const m = state.mics[0]
    const muted = state.emergencyMicMute || m.mute || !m.monitorEnabled
    smoothParam(micNodes.gain.gain, muted ? 0 : Math.min(0.95, m.gain))
    smoothParam(micNodes.hpf.frequency, m.hpf)
    smoothParam(micNodes.low.gain, state.safeMode ? 0 : m.low)
    smoothParam(micNodes.mid.gain, state.safeMode ? 0 : m.mid)
    smoothParam(micNodes.high.gain, state.safeMode ? 0 : m.high)
    if (micNodes.pan?.pan) smoothParam(micNodes.pan.pan, m.pan)
    if (micWorkletNode) {
      const pMute = micWorkletNode.parameters.get('emergencyMute')
      if (pMute) pMute.setValueAtTime(state.emergencyMicMute ? 1 : 0, ctx.currentTime)
    }
  }

  async function enableMicrophone(deviceId = '') {
    if (typeof navigator === 'undefined' || !navigator.mediaDevices?.getUserMedia) {
      throw new Error('Microphone input is not supported in this browser.')
    }
    await ensureAudio()
    if (micStream) {
      for (const t of micStream.getTracks()) t.stop()
      micStream = null
    }
    const audioConstraints = {
      echoCancellation: false,
      noiseSuppression: false,
      autoGainControl: false,
      ...(deviceId ? { deviceId: { exact: deviceId } } : {}),
    }
    micStream = await navigator.mediaDevices.getUserMedia({ audio: audioConstraints })
    micInputNode = ctx.createMediaStreamSource(micStream)
    const gain = ctx.createGain()
    const hpf = ctx.createBiquadFilter(); hpf.type = 'highpass'; hpf.frequency.value = state.mics[0].hpf
    const low = ctx.createBiquadFilter(); low.type = 'lowshelf'; low.frequency.value = 180
    const mid = ctx.createBiquadFilter(); mid.type = 'peaking'; mid.frequency.value = 2600
    const high = ctx.createBiquadFilter(); high.type = 'highshelf'; high.frequency.value = 7200
    const comp = ctx.createDynamicsCompressor(); comp.threshold.value = -16; comp.ratio.value = 4
    const pan = ctx.createStereoPanner ? ctx.createStereoPanner() : null

    let tail = micInputNode.connect(gain).connect(hpf).connect(low).connect(mid).connect(high).connect(comp)
    if (workletLoaded && typeof AudioWorkletNode !== 'undefined') {
      micWorkletNode = new AudioWorkletNode(ctx, 'fila-mic-dsp', { outputChannelCount: [2] })
      micWorkletNode.port.onmessage = e => {
        const d = e.data || {}
        state.mics[0].inputPeak = d.inPeak || 0
        state.mics[0].outputPeak = d.outPeak || 0
        state.mics[0].clipped = !!d.clipped
        if (d.clipped) state.diagnostics.clippingEvents++
        state.diagnostics.feedbackAlert = !!d.feedback
        if (d.notchFreq) state.diagnostics.notchFreqHz = d.notchFreq
      }
      tail = tail.connect(micWorkletNode)
    }
    if (pan) tail = tail.connect(pan)
    tail.connect(micGainMaster)

    micNodes = { gain, hpf, low, mid, high, comp, pan }
    state.micActive = true
    state.micDeviceId = deviceId
    // Conservative monitoring: explicitly requires monitorEnabled to hear live mic through speakers.
    applyMicNodes()
    await refreshHardwareDevices()
    return true
  }

  function disableMicrophone() {
    if (micStream) {
      for (const t of micStream.getTracks()) t.stop()
      micStream = null
    }
    try { micInputNode?.disconnect() } catch {}
    micInputNode = null
    micWorkletNode = null
    micNodes = null
    state.micActive = false
    state.mics[0].inputPeak = 0
    state.mics[0].outputPeak = 0
  }

  async function refreshHardwareDevices() {
    if (typeof navigator === 'undefined' || !navigator.mediaDevices?.enumerateDevices) {
      state.hardwareDevices = { inputs: [], outputs: [] }
      return state.hardwareDevices
    }
    try {
      const list = await navigator.mediaDevices.enumerateDevices()
      state.hardwareDevices = {
        inputs: list.filter(d => d.kind === 'audioinput').map((d, i) => ({ id: d.deviceId, label: d.label || `Audio Input ${i + 1}` })),
        outputs: list.filter(d => d.kind === 'audiooutput').map((d, i) => ({ id: d.deviceId, label: d.label || `Audio Output ${i + 1}` })),
      }
    } catch {
      state.hardwareDevices = { inputs: [], outputs: [] }
    }
    return state.hardwareDevices
  }

  function updateDiagnostics() {
    if (!ctx) return state.diagnostics
    state.diagnostics.sampleRate = ctx.sampleRate || 0
    state.diagnostics.baseLatencyMs = typeof ctx.baseLatency === 'number' ? Number((ctx.baseLatency * 1000).toFixed(2)) : 0
    state.diagnostics.outputLatencyMs = typeof ctx.outputLatency === 'number' ? Number((ctx.outputLatency * 1000).toFixed(2)) : 0
    return state.diagnostics
  }

  function getAllPresets() {
    return { ...DEFAULT_MIC_PRESETS, ...customPresets }
  }

  function applyPreset(micIdx, presetName) {
    const preset = getAllPresets()[presetName]
    const m = state.mics[micIdx]
    if (!preset || !m) return false
    m.preset = presetName
    m.hpf = preset.hpf
    m.low = preset.low
    m.mid = preset.mid
    m.high = preset.high
    // Smoothed conservative gain cap on preset change
    m.gain = Math.min(0.8, Math.max(0.1, preset.gain))
    m.rack = (preset.rack || []).map(id => {
      const def = CONCERT_PLUGINS.find(p => p.id === id)
      return { id, bypass: false, params: { ...(def?.defaults || {}) } }
    })
    if (micIdx === 0) applyMicNodes()
    return true
  }

  function saveCustomPreset(name, micIdx = 0) {
    const m = state.mics[micIdx]
    if (!m || !name) return
    customPresets[name] = {
      hpf: m.hpf, low: m.low, mid: m.mid, high: m.high, gain: Math.min(0.8, m.gain),
      rack: m.rack.map(s => s.id),
    }
    storeSet(PRESETS_KEY, JSON.stringify(customPresets))
  }

  function stopAllSamples() {
    for (const node of activeSoundNodes) {
      try { node.stop?.() } catch {}
      try { node.disconnect?.() } catch {}
    }
    activeSoundNodes = []
  }

  async function triggerSoundboardPad(padId, loop = false) {
    await ensureAudio()
    const now = ctx.currentTime
    const g = ctx.createGain()
    g.gain.value = state.soundboardVolume * 0.4
    g.connect(soundboardGain)

    const osc = ctx.createOscillator()
    const dur = loop ? 1.8 : 0.7
    if (padId === 'airhorn' || padId === 'djdrop') {
      osc.type = 'sawtooth'; osc.frequency.setValueAtTime(311, now); osc.frequency.linearRampToValueAtTime(466, now + 0.08)
    } else if (padId === 'riser' || padId === 'sweep') {
      osc.type = 'sawtooth'; osc.frequency.setValueAtTime(180, now); osc.frequency.exponentialRampToValueAtTime(2200, now + dur)
    } else if (padId === 'impact' || padId === 'bassdrop' || padId === 'gunshot') {
      osc.type = 'sine'; osc.frequency.setValueAtTime(190, now); osc.frequency.exponentialRampToValueAtTime(36, now + 0.55)
    } else if (padId === 'siren') {
      osc.type = 'triangle'; osc.frequency.setValueAtTime(620, now); osc.frequency.linearRampToValueAtTime(980, now + 0.35); osc.frequency.linearRampToValueAtTime(620, now + 0.7)
    } else if (padId === 'crowd' || padId === 'drumfill' || padId === 'claproll' || padId === 'scratch') {
      // Synthesized noise burst for crowd / drum fill / scratch
      const buf = ctx.createBuffer(1, Math.floor(ctx.sampleRate * dur), ctx.sampleRate)
      const data = buf.getChannelData(0)
      for (let i = 0; i < data.length; i++) data[i] = (Math.random() * 2 - 1) * Math.exp(-i / (ctx.sampleRate * 0.35))
      const src = ctx.createBufferSource()
      src.buffer = buf; src.loop = Boolean(loop)
      const flt = ctx.createBiquadFilter()
      flt.type = 'bandpass'; flt.frequency.value = padId === 'crowd' ? 1200 : 800; flt.Q.value = 1.4
      src.connect(flt).connect(g)
      src.start(now)
      if (!loop) src.stop(now + dur + 0.05)
      activeSoundNodes.push(src)
      src.onended = () => { activeSoundNodes = activeSoundNodes.filter(x => x !== src) }
      return
    } else {
      osc.type = 'square'; osc.frequency.setValueAtTime(540, now)
    }
    g.gain.setValueAtTime(0.001, now)
    g.gain.exponentialRampToValueAtTime(Math.max(0.01, state.soundboardVolume * 0.35), now + 0.015)
    g.gain.exponentialRampToValueAtTime(0.0001, now + dur)
    osc.connect(g)
    osc.start(now)
    osc.stop(now + dur + 0.04)
    activeSoundNodes.push(osc)
    osc.onended = () => { activeSoundNodes = activeSoundNodes.filter(x => x !== osc) }
  }

  function snapshotScene() {
    return {
      mics: state.mics.map(m => ({
        id: m.id, gain: m.gain, mute: m.mute, hpf: m.hpf, low: m.low, mid: m.mid, high: m.high,
        dryWet: m.dryWet, pan: m.pan, preset: m.preset, monitorEnabled: m.monitorEnabled,
        rack: m.rack.map(r => ({ id: r.id, bypass: r.bypass, params: { ...r.params } })),
      })),
      talkover: talkover.getConfig(),
      soundboardBank: state.soundboardBank,
      soundboardVolume: state.soundboardVolume,
      profileId: state.profileId,
    }
  }

  function recallScene(name) {
    const snap = sceneStore.recall(name)
    if (!snap) return false
    if (Array.isArray(snap.mics)) {
      snap.mics.forEach((sm, idx) => {
        if (!state.mics[idx]) return
        Object.assign(state.mics[idx], sm, {
          gain: Math.min(0.85, Math.max(0, Number(sm.gain) || 0.5)),
        })
      })
    }
    if (snap.talkover) talkover.setConfig(snap.talkover)
    if (snap.soundboardBank) state.soundboardBank = snap.soundboardBank
    if (typeof snap.soundboardVolume === 'number') {
      state.soundboardVolume = Math.max(0, Math.min(1, snap.soundboardVolume))
      if (soundboardGain) smoothParam(soundboardGain.gain, state.soundboardVolume)
    }
    applyMicNodes()
    return true
  }

  return {
    state,
    talkover,
    sceneStore,
    ensureAudio,
    enableMicrophone,
    disableMicrophone,
    refreshHardwareDevices,
    updateDiagnostics,
    getAllPresets,
    applyPreset,
    saveCustomPreset,
    applyMicNodes,
    triggerSoundboardPad,
    stopAllSamples,
    setEmergencyMicMute(on) {
      state.emergencyMicMute = Boolean(on)
      applyMicNodes()
    },
    setSafeMode(on) {
      state.safeMode = Boolean(on)
      if (state.safeMode) stopAllSamples()
      applyMicNodes()
    },
    setSoundboardVolume(v) {
      state.soundboardVolume = Math.max(0, Math.min(1, v))
      if (soundboardGain) smoothParam(soundboardGain.gain, state.soundboardVolume)
    },
    saveScene(name) { return sceneStore.save(name, snapshotScene()) },
    recallScene,
    listScenes() { return sceneStore.list() },
    deleteScene(name) { sceneStore.remove(name) },
  }
}

export default createConcertEngine
