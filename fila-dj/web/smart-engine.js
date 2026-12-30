// DjFila Smart Engine — 100% local deterministic DSP & mixing intelligence.
// Provides deep track analysis with versioned caching, confidence scores and
// manual overrides, Smart Mixing Assistant (Manual / Assisted / Automatic),
// vocal & bass collision warnings, and phrase-aware Smart Automix.

import { analyze, detectKeyFromSamples, isHarmonicMatch, parseCamelot } from './analysis.js'

export const SMART_CACHE_VERSION = 2
const CACHE_STORAGE_KEY = 'djfila.smart.cache.v2'
const memCache = new Map()

function readCacheMap() {
  try {
    if (typeof localStorage !== 'undefined') {
      const raw = localStorage.getItem(CACHE_STORAGE_KEY)
      return raw ? JSON.parse(raw) : {}
    }
  } catch {}
  return Object.fromEntries(memCache.entries())
}

function writeCacheMap(obj) {
  try {
    if (typeof localStorage !== 'undefined') {
      localStorage.setItem(CACHE_STORAGE_KEY, JSON.stringify(obj))
      return
    }
  } catch {}
  memCache.clear()
  for (const [k, v] of Object.entries(obj)) memCache.set(k, v)
}

export function getCachedAnalysis(trackId, signature = '') {
  if (!trackId) return null
  const all = readCacheMap()
  const entry = all[trackId]
  if (!entry || entry.cacheVersion !== SMART_CACHE_VERSION) return null
  if (signature && entry.signature && entry.signature !== signature) return null
  return entry
}

export function saveCachedAnalysis(trackId, record) {
  if (!trackId || !record) return
  const all = readCacheMap()
  all[trackId] = { ...record, cacheVersion: SMART_CACHE_VERSION, cachedAt: Date.now() }
  writeCacheMap(all)
}

export function applyManualOverride(trackId, patch) {
  const existing = getCachedAnalysis(trackId) || { id: trackId, cacheVersion: SMART_CACHE_VERSION }
  const merged = {
    ...existing,
    ...patch,
    manualOverride: true,
    confidence: {
      ...(existing.confidence || {}),
      ...(patch.bpm != null ? { bpm: 1.0 } : {}),
      ...(patch.camelot != null ? { key: 1.0 } : {}),
      ...(patch.beatOffset != null ? { beatGrid: 1.0 } : {}),
    },
  }
  saveCachedAnalysis(trackId, merged)
  return merged
}

// ---------------------------------------------------------------------------
// Deep Local Track Analysis
// ---------------------------------------------------------------------------

function estimateWindowBpm(mono, rate, start, length) {
  const slice = mono.subarray(start, Math.min(mono.length, start + length))
  if (slice.length < rate * 2) return 0
  return analyze([slice], rate).bpm
}

function computeSilenceBounds(mono, rate) {
  const thresh = 0.004 // ~-48 dBFS
  let startIdx = 0
  while (startIdx < mono.length && Math.abs(mono[startIdx]) < thresh) startIdx++
  let endIdx = mono.length - 1
  while (endIdx > startIdx && Math.abs(mono[endIdx]) < thresh) endIdx--
  return {
    trimStartSec: Number((startIdx / rate).toFixed(3)),
    trimEndSec: Number(((endIdx + 1) / rate).toFixed(3)),
    leadingSilenceSec: Number((startIdx / rate).toFixed(3)),
    trailingSilenceSec: Number(((mono.length - 1 - endIdx) / rate).toFixed(3)),
  }
}

function computeLoudnessAndDynamicRange(channels, rate) {
  const n = channels[0].length
  if (!n) return { lufs: -70, peakDb: -70, rmsDb: -70, dynamicRangeDb: 0, recommendedGainDb: 0 }

  let peak = 0
  let sumSq = 0
  const frameLen = Math.max(256, Math.floor(rate * 0.4))
  const frameRms = []
  for (let start = 0; start < n; start += frameLen) {
    const end = Math.min(n, start + frameLen)
    let fSq = 0
    for (let i = start; i < end; i++) {
      let s = 0
      for (let c = 0; c < channels.length; c++) {
        const v = channels[c][i]
        const a = Math.abs(v)
        if (a > peak) peak = a
        s += v
      }
      s /= channels.length
      fSq += s * s
      sumSq += s * s
    }
    const rms = Math.sqrt(fSq / Math.max(1, end - start))
    if (rms > 1e-4) frameRms.push(20 * Math.log10(rms))
  }

  const meanSq = sumSq / n
  const rmsDb = meanSq > 1e-10 ? 10 * Math.log10(meanSq) : -70
  const peakDb = peak > 1e-7 ? 20 * Math.log10(peak) : -70
  const lufs = meanSq > 1e-10 ? Number((-0.691 + 10 * Math.log10(meanSq)).toFixed(2)) : -70

  frameRms.sort((a, b) => a - b)
  const p95 = frameRms.length ? frameRms[Math.floor(frameRms.length * 0.95)] : rmsDb
  const p20 = frameRms.length ? frameRms[Math.floor(frameRms.length * 0.2)] : rmsDb
  const dynamicRangeDb = Number(Math.max(0, p95 - p20).toFixed(2))
  const recommendedGainDb = lufs > -60 ? Number(Math.max(-6, Math.min(6, -14 - lufs)).toFixed(2)) : 0

  return {
    lufs,
    peakDb: Number(peakDb.toFixed(2)),
    rmsDb: Number(rmsDb.toFixed(2)),
    dynamicRangeDb,
    recommendedGainDb,
  }
}

function detectStructureAndVocals(base, durationSec) {
  const N = base.low.length
  const segCount = Math.max(4, Math.min(32, Math.round(durationSec / 4) || 4))
  const segBins = N / segCount
  const segEnergy = []
  const segLow = []
  const segVocalRatio = []

  for (let s = 0; s < segCount; s++) {
    const a = Math.floor(s * segBins)
    const b = Math.min(N, Math.floor((s + 1) * segBins))
    let lo = 0, md = 0, hi = 0, pk = 0
    for (let i = a; i < b; i++) {
      lo += base.low[i]
      md += base.mid[i]
      hi += base.high[i]
      pk += base.peaks[i]
    }
    const cnt = Math.max(1, b - a)
    lo /= cnt; md /= cnt; hi /= cnt; pk /= cnt
    const total = lo + md + hi + 1e-6
    segEnergy.push(pk)
    segLow.push(lo)
    // Vocal fundamental + formant energy concentrates in mid band relative to sub-bass + air.
    segVocalRatio.push(md / total)
  }

  const avgEnergy = segEnergy.reduce((a, b) => a + b, 0) / segCount || 0.01
  const segDur = durationSec / segCount

  const breakdowns = []
  const buildups = []
  const drops = []
  const vocalRegions = []

  for (let s = 0; s < segCount; s++) {
    const startSec = Number((s * segDur).toFixed(2))
    const endSec = Number(((s + 1) * segDur).toFixed(2))
    const e = segEnergy[s]
    const prev = s > 0 ? segEnergy[s - 1] : e
    const next = s + 1 < segCount ? segEnergy[s + 1] : e

    if (e < avgEnergy * 0.65 && s > 0 && s < segCount - 1) {
      breakdowns.push({ startSec, endSec, energy: Number(e.toFixed(3)) })
    }
    if (e > prev * 1.35 && e >= avgEnergy * 0.95) {
      drops.push({ startSec, endSec, energy: Number(e.toFixed(3)) })
    } else if (next > e * 1.25 && e < next) {
      buildups.push({ startSec, endSec })
    }

    if (segVocalRatio[s] > 0.34 && e > avgEnergy * 0.45) {
      vocalRegions.push({ startSec, endSec, score: Number(segVocalRatio[s].toFixed(2)) })
    }
  }

  const introEndSec = Number(Math.min(durationSec * 0.25, (drops[0]?.startSec ?? durationSec * 0.15)).toFixed(2))
  const outroStartSec = Number(Math.max(durationSec * 0.72, durationSec - Math.max(8, durationSec * 0.18)).toFixed(2))

  // Phrase boundaries (every 8 bars when BPM is known, else every 16s)
  const barSec = base.bpm > 0 ? (240 / base.bpm) : 2
  const phraseSec = barSec * 8
  const phrases = []
  for (let t = base.beatOffset || 0, bar = 1; t < durationSec; t += phraseSec, bar += 8) {
    phrases.push({ bar, timeSec: Number(t.toFixed(2)) })
  }

  const suggestedCues = [
    { label: 'INTRO', timeSec: Number((base.beatOffset || 0).toFixed(2)) },
    { label: 'BUILD', timeSec: buildups[0]?.startSec ?? Number((introEndSec * 0.6).toFixed(2)) },
    { label: 'DROP', timeSec: drops[0]?.startSec ?? introEndSec },
    { label: 'BREAK', timeSec: breakdowns[0]?.startSec ?? Number((durationSec * 0.5).toFixed(2)) },
    { label: 'OUTRO', timeSec: outroStartSec },
  ]

  const loopLen = barSec * 4
  const suggestedLoops = [
    { label: 'Intro 4-Bar', startSec: suggestedCues[0].timeSec, endSec: Number(Math.min(durationSec, suggestedCues[0].timeSec + loopLen).toFixed(2)) },
    { label: 'Outro 4-Bar', startSec: outroStartSec, endSec: Number(Math.min(durationSec, outroStartSec + loopLen).toFixed(2)) },
  ]

  const vocalPresence = Number((vocalRegions.length / segCount).toFixed(2))
  const bassPresence = Number((segLow.reduce((a, b) => a + b, 0) / segCount).toFixed(3))

  return {
    introEndSec,
    outroStartSec,
    breakdowns,
    buildups,
    drops,
    phrases,
    suggestedCues,
    suggestedLoops,
    vocalRegions,
    vocalPresence,
    bassPresence,
  }
}

export function analyzeTrackDeep(channels, rate, meta = {}) {
  const trackId = meta.id || null
  const signature = meta.signature || ''
  if (trackId && !meta.force) {
    const cached = getCachedAnalysis(trackId, signature)
    if (cached) return { ...cached, fromCache: true }
  }

  const n = channels[0].length
  const durationSec = n / rate
  const base = analyze(channels, rate)

  // Mix mono for silence and variable-tempo window checks
  const mono = new Float32Array(n)
  for (let i = 0; i < n; i++) {
    let s = 0
    for (let c = 0; c < channels.length; c++) s += channels[c][i]
    mono[i] = s / channels.length
  }

  // Variable-tempo detection across 3 segments if track is >= 9s
  const localBpms = []
  if (durationSec >= 9) {
    const winLen = Math.floor(n / 3)
    for (let w = 0; w < 3; w++) {
      const b = estimateWindowBpm(mono, rate, w * winLen, winLen)
      if (b > 0) localBpms.push(b)
    }
  }
  let tempoVarianceBpm = 0
  if (localBpms.length >= 2) {
    const mn = Math.min(...localBpms)
    const mx = Math.max(...localBpms)
    tempoVarianceBpm = Number((mx - mn).toFixed(2))
  }
  const isVariableTempo = tempoVarianceBpm > 2.5

  // Beat grid generation
  const beatGrid = []
  if (base.bpm > 0) {
    const beatSec = 60 / base.bpm
    for (let t = base.beatOffset, idx = 0; t < durationSec && beatGrid.length < 2048; t += beatSec, idx++) {
      beatGrid.push({ timeSec: Number(t.toFixed(3)), downbeat: (idx % 4) === 0 })
    }
  }

  const keyInfo = base.camelot ? { key: base.key, camelot: base.camelot } : detectKeyFromSamples(mono, rate)
  const loudness = computeLoudnessAndDynamicRange(channels, rate)
  const silence = computeSilenceBounds(mono, rate)
  const structure = detectStructureAndVocals(base, durationSec)

  const confidence = {
    bpm: base.bpm > 0 ? Number(Math.max(0.4, 0.96 - tempoVarianceBpm * 0.04).toFixed(2)) : 0,
    key: keyInfo.camelot ? (base.energy > 0.08 ? 0.84 : 0.55) : 0,
    beatGrid: beatGrid.length > 4 ? 0.88 : 0.2,
    vocals: 0.65,
  }

  const record = {
    id: trackId,
    name: meta.name || '',
    signature,
    durationSec: Number(durationSec.toFixed(2)),
    bpm: base.bpm,
    isVariableTempo,
    tempoVarianceBpm,
    beatOffset: base.beatOffset,
    downbeatOffsetSec: beatGrid[0]?.timeSec ?? base.beatOffset,
    beatGrid,
    key: keyInfo.key,
    camelot: keyInfo.camelot,
    energy: Number(base.energy.toFixed(3)),
    ...loudness,
    ...silence,
    ...structure,
    confidence,
    manualOverride: false,
    fromCache: false,
  }

  if (trackId) saveCachedAnalysis(trackId, record)
  return record
}

// ---------------------------------------------------------------------------
// Smart Mixing Assistant (Manual / Assisted / Automatic)
// ---------------------------------------------------------------------------

export function bpmCompatibility(bpmA, bpmB) {
  if (!bpmA || !bpmB) return { compatible: false, ratio: 1, deltaPct: 100 }
  const candidates = [bpmB, bpmB * 2, bpmB * 0.5]
  let bestDiff = Infinity
  let bestTarget = bpmB
  for (const c of candidates) {
    const pct = Math.abs(c - bpmA) / bpmA * 100
    if (pct < bestDiff) { bestDiff = pct; bestTarget = c }
  }
  return {
    compatible: bestDiff <= 8,
    ratio: Number((bpmA / bestTarget).toFixed(4)),
    deltaPct: Number(bestDiff.toFixed(2)),
    halfOrDouble: bestTarget !== bpmB,
  }
}

export function recommendNextTracks(activeTrack, libraryTracks, opts = {}) {
  const progression = opts.progression || 'maintain' // 'build' | 'maintain' | 'cooldown'
  if (!activeTrack || !Array.isArray(libraryTracks)) return []

  const results = []
  for (const candidate of libraryTracks) {
    if (!candidate || (activeTrack.id && candidate.id === activeTrack.id)) continue
    let score = 0
    const reasons = []

    const harmonic = isHarmonicMatch(activeTrack.camelot, candidate.camelot)
    if (harmonic) {
      score += 42
      const pa = parseCamelot(activeTrack.camelot), pb = parseCamelot(candidate.camelot)
      if (pa && pb && pa.num === pb.num && pa.letter === pb.letter) reasons.push(`Exact key (${candidate.camelot})`)
      else reasons.push(`Harmonic ${activeTrack.camelot} → ${candidate.camelot}`)
    } else if (activeTrack.camelot && candidate.camelot) {
      score += 5
    }

    const bpmInfo = bpmCompatibility(activeTrack.bpm, candidate.bpm)
    if (bpmInfo.compatible) {
      score += Math.round(35 * (1 - bpmInfo.deltaPct / 10))
      reasons.push(`BPM Δ${bpmInfo.deltaPct}%${bpmInfo.halfOrDouble ? ' (2×/½×)' : ''}`)
    }

    const eA = activeTrack.energy ?? 0.5
    const eB = candidate.energy ?? 0.5
    const eDiff = eB - eA
    if (progression === 'build' && eDiff >= 0.02 && eDiff <= 0.35) {
      score += 23; reasons.push('Builds energy')
    } else if (progression === 'cooldown' && eDiff <= -0.02 && eDiff >= -0.35) {
      score += 23; reasons.push('Smooth cooldown')
    } else if (progression === 'maintain' && Math.abs(eDiff) <= 0.15) {
      score += 23; reasons.push('Matches energy')
    } else {
      score += 8
    }

    results.push({
      track: candidate,
      score: Math.min(100, Math.max(0, score)),
      harmonic,
      bpmInfo,
      reasons,
    })
  }

  results.sort((a, b) => b.score - a.score)
  return results.slice(0, opts.limit || 8)
}

export function planTransition(fromTrack, toTrack, opts = {}) {
  const bars = opts.bars || 8
  const bpm = fromTrack?.bpm || toTrack?.bpm || 124
  const barSec = 240 / bpm
  const durationSec = Number((bars * barSec).toFixed(2))
  const exitSec = fromTrack?.outroStartSec ?? Math.max(0, (fromTrack?.durationSec || 60) - durationSec)
  const entrySec = toTrack?.suggestedCues?.[0]?.timeSec ?? (toTrack?.beatOffset || 0)

  const harmonic = isHarmonicMatch(fromTrack?.camelot, toTrack?.camelot)
  const bpmInfo = bpmCompatibility(fromTrack?.bpm, toTrack?.bpm)

  // Vocal collision detection: check if outgoing outro & incoming intro both have vocal presence
  const outHasVocals = (fromTrack?.vocalPresence || 0) >= 0.35 &&
    (fromTrack?.vocalRegions || []).some(r => r.endSec >= exitSec)
  const inHasVocals = (toTrack?.vocalPresence || 0) >= 0.35 &&
    (toTrack?.vocalRegions || []).some(r => r.startSec <= entrySec + durationSec)
  const vocalCollision = Boolean(outHasVocals && inHasVocals)

  // Bass frequency collision detection: both tracks carry strong low-end simultaneously
  const bassCollision = Boolean((fromTrack?.bassPresence || 0) > 0.14 && (toTrack?.bassPresence || 0) > 0.14)

  const lufsDelta = (typeof fromTrack?.lufs === 'number' && typeof toTrack?.lufs === 'number')
    ? Number(Math.max(-6, Math.min(6, fromTrack.lufs - toTrack.lufs)).toFixed(2))
    : 0

  const eqSuggestions = []
  if (bassCollision) eqSuggestions.push('Cut incoming Low EQ (-12 dB) for first half, then swap bass on bar ' + Math.max(1, Math.floor(bars / 2) + 1))
  if (vocalCollision) eqSuggestions.push('Vocal collision risk: attenuate outgoing Mid EQ (-6 dB) or delay incoming entry by 4 bars')
  if (!bassCollision && !vocalCollision) eqSuggestions.push('Clean frequency separation: gradual full-range blend recommended')

  return {
    bars,
    durationSec,
    exitSec: Number(exitSec.toFixed(2)),
    entrySec: Number(entrySec.toFixed(2)),
    harmonic,
    bpmInfo,
    vocalCollision,
    bassCollision,
    gainMatchDb: lufsDelta,
    suggestedStyle: vocalCollision ? 'filter' : (harmonic ? 'fade' : 'cut'),
    crossfaderCurve: harmonic ? 'smooth' : 'sharp',
    eqSuggestions,
  }
}

export function createSmartEngine() {
  let mode = 'manual' // 'manual' | 'assisted' | 'automatic'
  const automixConfig = {
    style: 'fade', // 'fade' | 'cut' | 'filter' | 'echo'
    durationBars: 8,
    progression: 'maintain',
    queue: [],
  }
  let automixActive = false
  let manualInterrupted = false

  return {
    getMode() { return mode },
    setMode(next) {
      if (!['manual', 'assisted', 'automatic'].includes(next)) return mode
      mode = next
      if (mode !== 'automatic') automixActive = false
      return mode
    },
    canAutomate() {
      return mode === 'automatic' && !manualInterrupted
    },
    configureAutomix(patch) {
      Object.assign(automixConfig, patch)
      return { ...automixConfig }
    },
    getAutomixConfig() { return { ...automixConfig } },
    startAutomix(queue = []) {
      if (mode !== 'automatic') return false
      if (Array.isArray(queue) && queue.length) automixConfig.queue = queue.slice()
      manualInterrupted = false
      automixActive = true
      return true
    },
    // Immediate manual takeover: never fights the DJ.
    interruptForManualTakeover() {
      manualInterrupted = true
      automixActive = false
      if (mode === 'automatic') mode = 'assisted'
    },
    isAutomixActive() { return automixActive && mode === 'automatic' && !manualInterrupted },
    analyzeTrackDeep,
    getCachedAnalysis,
    applyManualOverride,
    recommendNextTracks,
    planTransition,
    bpmCompatibility,
  }
}

export default createSmartEngine
