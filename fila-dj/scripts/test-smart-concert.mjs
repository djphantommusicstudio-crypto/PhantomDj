import test from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import vm from 'node:vm'

import {
  SMART_CACHE_VERSION,
  analyzeTrackDeep,
  applyManualOverride,
  bpmCompatibility,
  createSmartEngine,
  getCachedAnalysis,
  planTransition,
  recommendNextTracks,
} from '../web/smart-engine.js'

import {
  CONCERT_PLUGINS,
  DEFAULT_MIC_PRESETS,
  PERFORMANCE_PROFILES,
  SOUNDBOARD_BANKS,
  applyNotchFilter,
  createConcertEngine,
  createMidiLearn,
  createTalkoverProcessor,
  detectFeedbackInBlock,
  encodeStereoWav16,
} from '../web/concert-engine.js'

function rms(arr, start = 0) {
  let sq = 0, cnt = 0
  for (let i = start; i < arr.length; i++) { sq += arr[i] * arr[i]; cnt++ }
  return cnt ? Math.sqrt(sq / cnt) : 0
}

test('Smart Engine deep track analysis, versioned cache, loudness, silence & manual override', () => {
  const rate = 8000
  const len = rate * 10 // 10 seconds
  const L = new Float32Array(len)
  const R = new Float32Array(len)
  // 0.5s leading silence, then 120 BPM impulses + A-minor chord tone, then 0.5s trailing silence
  for (let i = rate * 0.5; i < len - rate * 0.5; i++) {
    const beatHit = ((i - rate * 0.5) % 4000) < 40 ? 0.8 : 0
    const tone = 0.2 * Math.sin((2 * Math.PI * 220 * i) / rate) + 0.12 * Math.sin((2 * Math.PI * 261.63 * i) / rate)
    L[i] = Math.max(-0.95, Math.min(0.95, beatHit + tone))
    R[i] = L[i]
  }

  const res = analyzeTrackDeep([L, R], rate, { id: 'trk_smart_1', name: 'Test Groove', signature: 'sig1' })
  assert.equal(res.fromCache, false)
  assert.ok(Math.abs(res.bpm - 120) <= 1, 'expected ~120 BPM, got ' + res.bpm)
  assert.ok(res.beatGrid.length >= 10)
  assert.ok(res.lufs > -35 && res.lufs < 0)
  assert.ok(res.leadingSilenceSec >= 0.45 && res.leadingSilenceSec <= 0.55)
  assert.ok(res.trailingSilenceSec >= 0.45 && res.trailingSilenceSec <= 0.55)
  assert.ok(res.suggestedCues.length === 5)
  assert.ok(res.suggestedLoops.length === 2)
  assert.ok(res.confidence.bpm > 0.5)

  // Versioned cache hit on unchanged track
  const cached = analyzeTrackDeep([L, R], rate, { id: 'trk_smart_1', name: 'Test Groove', signature: 'sig1' })
  assert.equal(cached.fromCache, true)
  assert.equal(getCachedAnalysis('trk_smart_1', 'sig1').cacheVersion, SMART_CACHE_VERSION)

  // Manual override takes priority with confidence 1.0
  const overridden = applyManualOverride('trk_smart_1', { bpm: 124, camelot: '8A' })
  assert.equal(overridden.bpm, 124)
  assert.equal(overridden.camelot, '8A')
  assert.equal(overridden.manualOverride, true)
  assert.equal(overridden.confidence.bpm, 1.0)
})

test('Smart Mixing Assistant: harmonic ranking, collision warnings, modes & manual takeover', () => {
  const active = {
    id: 'a', name: 'Track A', bpm: 124, camelot: '8A', energy: 0.55,
    lufs: -11, vocalPresence: 0.65, vocalRegions: [{ startSec: 120, endSec: 180 }],
    bassPresence: 0.25, outroStartSec: 150, durationSec: 180,
  }
  const library = [
    { id: 'b', name: 'Harmonic Match', bpm: 125, camelot: '9A', energy: 0.62, lufs: -13, vocalPresence: 0.5, vocalRegions: [{ startSec: 0, endSec: 30 }], bassPresence: 0.22 },
    { id: 'c', name: 'Clash Track', bpm: 95, camelot: '3B', energy: 0.2, lufs: -16 },
  ]

  const recs = recommendNextTracks(active, library, { progression: 'build' })
  assert.equal(recs[0].track.id, 'b')
  assert.ok(recs[0].score > recs[1].score)
  assert.equal(bpmCompatibility(124, 62).compatible, true)

  const plan = planTransition(active, library[0], { bars: 8 })
  assert.equal(plan.harmonic, true)
  assert.equal(plan.vocalCollision, true)
  assert.equal(plan.bassCollision, true)
  assert.equal(plan.gainMatchDb, 2)

  // Manual / Assisted / Automatic safety guarantees
  const sm = createSmartEngine()
  assert.equal(sm.getMode(), 'manual')
  assert.equal(sm.startAutomix(['a', 'b']), false)
  sm.setMode('assisted')
  assert.equal(sm.startAutomix(['a', 'b']), false)
  sm.setMode('automatic')
  assert.equal(sm.startAutomix(['a', 'b']), true)
  assert.equal(sm.isAutomixActive(), true)
  // Immediate manual takeover
  sm.interruptForManualTakeover()
  assert.equal(sm.isAutomixActive(), false)
  assert.equal(sm.getMode(), 'assisted')
})

test('Mic AudioWorklet: gate, feedback detection + notch attenuation, ceiling & emergency mute', () => {
  let MicProc
  vm.runInNewContext(readFileSync('web/mic-worklet.js', 'utf8'), {
    sampleRate: 48000,
    AudioWorkletProcessor: class {},
    registerProcessor: (name, cls) => { assert.equal(name, 'fila-mic-dsp'); MicProc = cls },
  })
  const node = new MicProc()
  const sr = 48000
  const howl = new Float32Array(4096)
  for (let i = 0; i < howl.length; i++) howl[i] = 0.7 * Math.sin((2 * Math.PI * 2500 * i) / sr)

  const outAll = []
  for (let b = 0; b < 32; b++) {
    const inBlk = howl.subarray(b * 128, (b + 1) * 128)
    const out = [new Float32Array(128), new Float32Array(128)]
    node.process([[inBlk]], [out], {
      gateThreshold: new Float32Array([0.01]),
      feedbackOn: new Float32Array([1]),
      emergencyMute: new Float32Array([0]),
      ceiling: new Float32Array([0.96]),
    })
    outAll.push(...out[0])
  }
  const inRms = rms(howl, 2048)
  const outRms = rms(outAll, 2048)
  assert.ok(outRms < inRms * 0.5, `expected worklet notch attenuation: ${inRms} -> ${outRms}`)

  // Emergency mute outputs exact silence
  const mutedOut = [new Float32Array(128), new Float32Array(128)]
  node.process([[howl.subarray(0, 128)]], [mutedOut], {
    gateThreshold: new Float32Array([0.01]),
    feedbackOn: new Float32Array([1]),
    emergencyMute: new Float32Array([1]),
    ceiling: new Float32Array([0.96]),
  })
  assert.equal(rms(mutedOut[0]), 0)
})

test('Concert Engine: feedback detector, talkover attack/release, WAV, presets, scenes & MIDI Learn', () => {
  const sr = 48000
  const howl = new Float32Array(1024)
  for (let i = 0; i < howl.length; i++) howl[i] = 0.65 * Math.sin((2 * Math.PI * 2500 * i) / sr)
  const fb = detectFeedbackInBlock(howl, sr, 0.8)
  assert.equal(fb.detected, true)
  assert.ok(Math.abs(fb.frequencyHz - 2500) < 120, 'detected ' + fb.frequencyHz)
  const notched = applyNotchFilter(howl, sr, fb.frequencyHz, 6.0)
  assert.ok(rms(notched, 256) < rms(howl, 256) * 0.35)

  // Talkover attack & release on real music/voice signals
  const talk = createTalkoverProcessor({ enabled: true, sensitivityDb: -30, depthDb: -14, attackMs: 15, holdMs: 40, releaseMs: 80 })
  const music = new Float32Array(4096).fill(0.5)
  const voice = new Float32Array(4096).fill(0.6)
  const silence = new Float32Array(16384).fill(0)
  const ducked = talk.processBlock(voice, music, sr)
  assert.ok(rms(ducked, 2048) < 0.25)
  const restored = talk.processBlock(silence, new Float32Array(16384).fill(0.5), sr)
  assert.ok(rms(restored, 14000) > 0.42)

  // WAV header & PCM size integrity
  const wav = encodeStereoWav16(music.subarray(0, 256), music.subarray(0, 256), 44100)
  assert.equal(wav.byteLength, 44 + 256 * 4)
  assert.equal(String.fromCharCode(wav[0], wav[1], wav[2], wav[3]), 'RIFF')

  // Plugins, presets, soundboard, profiles, scenes & Safe Mode
  assert.ok(CONCERT_PLUGINS.length >= 26)
  assert.equal(Object.keys(DEFAULT_MIC_PRESETS).length, 10)
  assert.equal(PERFORMANCE_PROFILES.length, 5)
  assert.equal(SOUNDBOARD_BANKS.hype.length, 8)
  assert.equal(SOUNDBOARD_BANKS.drops.length, 8)

  const ce = createConcertEngine()
  assert.equal(ce.state.mics[0].monitorEnabled, false) // explicit monitor required
  assert.ok(ce.state.mics[0].gain <= 0.6) // conservative initial gain
  assert.equal(ce.applyPreset(0, 'Festival Hype'), true)
  ce.saveScene('Club Main')
  ce.state.mics[0].gain = 0.2
  assert.equal(ce.recallScene('Club Main'), true)
  assert.ok(ce.state.mics[0].gain <= 0.85 && ce.state.mics[0].gain > 0.4)
  ce.setSafeMode(true)
  assert.equal(ce.state.safeMode, true)

  // MIDI Learn arm -> bind -> dispatch
  let fired = null
  const ml = createMidiLearn((target, val) => { fired = { target, val } })
  ml.arm('emergencyMicMute')
  const learned = ml.handleMessage('90:1:36', 1)
  assert.equal(learned.learned, true)
  assert.equal(learned.target, 'emergencyMicMute')
  ml.handleMessage('90:1:36', 1)
  assert.deepEqual(fired, { target: 'emergencyMicMute', val: 1 })
})
