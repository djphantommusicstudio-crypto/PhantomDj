// DjFila Performance UI/UX enhancement layer:
// - Segmented 14-LED vertical VU meters synced to #meter-a / #meter-b
// - Structured white-platter pitch & stacked elapsed/remaining readouts
// - Per-mode vibrant pad styling + vertical PADS mode badges
// - Central beat-phase alignment strip between Deck A & Deck B waveforms
// - Blue ♪ quick-load buttons, mirrored mixer button, ▲ crossfader toggle
// - 1-tap built-in 124 BPM stereo WAV demo groove synthesizer for instant play

const $ = s => document.querySelector(s)

const MIXER_SVG =
  '<svg width="16" height="16" viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round">' +
  '<line x1="3.5" y1="2" x2="3.5" y2="14"/><circle cx="3.5" cy="6" r="1.7" fill="currentColor"/>' +
  '<line x1="8" y1="2" x2="8" y2="14"/><circle cx="8" cy="10.5" r="1.7" fill="currentColor"/>' +
  '<line x1="12.5" y1="2" x2="12.5" y2="14"/><circle cx="12.5" cy="5" r="1.7" fill="currentColor"/>' +
  '</svg>'

const GEAR_SVG =
  '<svg width="15" height="15" viewBox="0 0 20 20" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">' +
  '<circle cx="10" cy="10" r="3"/>' +
  '<path d="M10 2.5v2M10 15.5v2M2.5 10h2M15.5 10h2M4.7 4.7l1.4 1.4M13.9 13.9l1.4 1.4M15.3 4.7l-1.4 1.4M6.1 13.9l-1.4 1.4"/>' +
  '</svg>'

const MODE_LABELS = {
  cue: 'HOT\nCUE',
  loop: 'AUTO\nLOOP',
  roll: 'BEAT\nROLL',
  jump: 'BEAT\nJUMP',
  fx: 'PAD\nFX',
  sampler: 'SMPL',
}

// ---------------------------------------------------------------------------
// Synthesize a punchy 124 BPM stereo WAV File in memory (zero network/assets)
// ---------------------------------------------------------------------------
function encodeWav(left, right, sampleRate) {
  const numSamples = left.length
  const buf = new ArrayBuffer(44 + numSamples * 4)
  const v = new DataView(buf)
  const writeStr = (off, s) => { for (let i = 0; i < s.length; i++) v.setUint8(off + i, s.charCodeAt(i)) }
  writeStr(0, 'RIFF')
  v.setUint32(4, 36 + numSamples * 4, true)
  writeStr(8, 'WAVE')
  writeStr(12, 'fmt ')
  v.setUint32(16, 16, true)
  v.setUint16(20, 1, true) // PCM
  v.setUint16(22, 2, true) // stereo
  v.setUint32(24, sampleRate, true)
  v.setUint32(28, sampleRate * 4, true)
  v.setUint16(32, 4, true)
  v.setUint16(34, 16, true)
  writeStr(36, 'data')
  v.setUint32(40, numSamples * 4, true)
  let o = 44
  for (let i = 0; i < numSamples; i++) {
    const l = Math.max(-1, Math.min(1, left[i]))
    const r = Math.max(-1, Math.min(1, right[i]))
    v.setInt16(o, l * 0x7fff, true)
    v.setInt16(o + 2, r * 0x7fff, true)
    o += 4
  }
  return buf
}

function buildDemoTrack(variant) {
  const sr = 22050
  const bpm = 124
  const beat = 60 / bpm
  const beats = 32 // 8 bars (~15.5s loopable groove)
  const len = Math.floor(beats * beat * sr)
  const left = new Float32Array(len)
  const right = new Float32Array(len)
  // A minor (8A): A2, C3, E3, G3, A3, B3
  const bassA = [110, 110, 130.81, 110, 146.83, 130.81, 110, 98]
  const arpB = [440, 523.25, 659.25, 783.99, 659.25, 523.25, 587.33, 659.25]

  let noise = 1234567
  const rand = () => {
    noise = (noise * 16807) % 2147483647
    return (noise / 1073741824) - 1
  }

  for (let i = 0; i < len; i++) {
    const t = i / sr
    const bPos = t / beat
    const bFrac = bPos - Math.floor(bPos)
    const step = Math.floor(bPos * 2) % 8
    const stepFrac = (bPos * 2) - Math.floor(bPos * 2)

    // Punchy 4-on-the-floor kick
    const kickEnv = Math.exp(-bFrac * 14)
    const kickPitch = 52 + 125 * Math.exp(-bFrac * 36)
    const kick = Math.sin(2 * Math.PI * kickPitch * bFrac * beat) * kickEnv * 0.72

    // Offbeat crisp hi-hat
    const hatPos = (bFrac + 0.5) % 1
    const hat = rand() * Math.exp(-hatPos * 38) * 0.18

    // Clap on beats 2 & 4
    const onClap = (Math.floor(bPos) % 2) === 1
    const clap = onClap ? rand() * Math.exp(-bFrac * 22) * 0.28 : 0

    let l = kick + hat * 0.8 + clap * 0.7
    let r = kick + hat * 1.1 + clap * 0.9

    if (variant === 0) {
      // Deck A: warm sub-bass + saw chord stabs
      const f = bassA[step]
      const bEnv = Math.exp(-stepFrac * 5)
      const bass = (Math.sin(2 * Math.PI * f * t) * 0.55 + Math.sin(4 * Math.PI * f * t) * 0.18) * bEnv * 0.5
      const chord = (Math.sin(2 * Math.PI * 220 * t) + Math.sin(2 * Math.PI * 261.63 * t) + Math.sin(2 * Math.PI * 329.63 * t)) * 0.08 * Math.exp(-bFrac * 6)
      l += bass + chord * 1.1
      r += bass + chord * 0.9
    } else {
      // Deck B: bright stereo synth arp + syncopated top percussion
      const f = arpB[step]
      const aEnv = Math.exp(-stepFrac * 7)
      const leadL = Math.sin(2 * Math.PI * f * t) * aEnv * 0.28
      const leadR = Math.sin(2 * Math.PI * (f * 1.003) * t) * aEnv * 0.28
      const sub = Math.sin(2 * Math.PI * 110 * t) * Math.exp(-bFrac * 4) * 0.26
      l += leadL + sub
      r += leadR + sub
    }

    left[i] = Math.tanh(l) * 0.82
    right[i] = Math.tanh(r) * 0.82
  }

  const wav = encodeWav(left, right, sr)
  const name = variant === 0 ? 'PHANTOM_Groove_A_124.wav' : 'PHANTOM_Synth_B_124.wav'
  return new File([wav], name, { type: 'audio/wav', lastModified: Date.now() })
}

function dropFileOnDeck(slotSelector, file) {
  const deckEl = $(`${slotSelector} .deck`)
  if (!deckEl || !deckEl.ondrop) return
  deckEl.ondrop({
    preventDefault() {},
    dataTransfer: { files: [file] },
  })
}

function buildPerformanceChrome() {
  // Background ambient glow + lower hardware tray backdrop
  const stageBg = document.createElement('div')
  stageBg.className = 'pro-stage-bg'
  stageBg.setAttribute('aria-hidden', 'true')

  const trayBg = document.createElement('div')
  trayBg.className = 'pro-tray-bg'
  trayBg.setAttribute('aria-hidden', 'true')
  document.body.prepend(stageBg, trayBg)

  // Central beat-phase alignment strip inside .waves-wrap
  const wavesWrap = $('.waves-wrap')
  let phaseCanvas = null
  if (wavesWrap) {
    phaseCanvas = document.createElement('canvas')
    phaseCanvas.className = 'pro-phase-strip'
    phaseCanvas.setAttribute('aria-hidden', 'true')
    wavesWrap.append(phaseCanvas)
  }

  // Segmented 14-LED vertical VU meters for Decks A & B
  const vuColumns = [0, 1].map(idx => {
    const col = document.createElement('div')
    col.className = 'pro-vu'
    col.dataset.vu = String(idx)
    col.setAttribute('aria-hidden', 'true')
    const segs = []
    for (let s = 0; s < 14; s++) {
      const seg = document.createElement('i')
      col.append(seg)
      segs.push(seg)
    }
    document.body.append(col)
    return { idx, segs }
  })

  // Quick-load blue ♪ buttons below each VU meter + vertical PADS mode badges
  const padModeBadges = []
  for (const [idx, slot] of ['#slot-a', '#slot-b'].entries()) {
    const loadFab = document.createElement('button')
    loadFab.type = 'button'
    loadFab.className = 'pro-load-fab'
    loadFab.dataset.deck = String(idx)
    loadFab.setAttribute('aria-label', `Import track to Deck ${idx === 0 ? 'A' : 'B'}`)
    loadFab.textContent = '♪'
    loadFab.onclick = () => $(`${slot} [data-act="load"]`)?.click()
    document.body.append(loadFab)

    const badge = document.createElement('div')
    badge.className = 'pro-pad-mode-badge'
    badge.dataset.deck = String(idx)
    badge.setAttribute('aria-hidden', 'true')
    badge.innerHTML = '<small>PADS</small><b>HOT\nCUE</b>'
    document.body.append(badge)
    padModeBadges.push(badge)

    // Clicking the square deck artwork badge in header also triggers track load
    const idBadge = $(`${slot} .deck-id`)
    if (idBadge) {
      idBadge.title = `Import track to Deck ${idx === 0 ? 'A' : 'B'}`
      idBadge.onclick = () => $(`${slot} [data-act="load"]`)?.click()
    }
  }

  // Sync per-deck data-pad-mode & vertical badge text across all 4 decks
  for (const [idx, slot] of ['#slot-a', '#slot-b', '#slot-c', '#slot-d'].entries()) {
    const deckEl = $(`${slot} .deck`)
    const sel = $(`${slot} [data-act="pad-mode"]`)
    if (!deckEl || !sel) continue
    const updateMode = () => {
      const m = sel.value || 'cue'
      deckEl.dataset.padMode = m
      if (padModeBadges[idx]) {
        const lbl = MODE_LABELS[m] || m.toUpperCase()
        padModeBadges[idx].querySelector('b').textContent = lbl
      }
    }
    sel.addEventListener('change', updateMode)
    updateMode()
  }

  // Attach structured PHANTOM platter pitch + status + elapsed/remaining overlays to all 4 decks
  const platters = [...document.querySelectorAll('.deck .jog')].map(jog => {
    const deckEl = jog.closest('.deck')
    const em = jog.querySelector('em')
    const raw = em?.querySelector('.live-time')
    const meta = document.createElement('div')
    meta.className = 'pro-platter-meta'
    meta.innerHTML =
      '<div class="pro-platter-pitch"><span class="p-val">+0.0%</span><span class="p-rng">±50%</span></div>' +
      '<div class="pro-platter-times"><span class="pro-platter-status">PAUSE</span><span class="pro-platter-elapsed">00:00.0</span><span class="pro-platter-remain">00:00.0</span></div>'
    if (em) em.append(meta)
    return {
      deckEl,
      raw,
      lastRaw: '',
      pVal: meta.querySelector('.p-val'),
      pRng: meta.querySelector('.p-rng'),
      status: meta.querySelector('.pro-platter-status'),
      elapsed: meta.querySelector('.pro-platter-elapsed'),
      remain: meta.querySelector('.pro-platter-remain'),
    }
  })

  // Hydrate footer version from authoritative /api/meta build metadata when served locally
  const verEl = $('#app-version')
  if (verEl && typeof fetch === 'function') {
    fetch('/api/meta', { cache: 'no-store' })
      .then(r => (r.ok ? r.json() : null))
      .then(m => {
        if (m && m.version) {
          verEl.textContent = `${m.name || 'PHANTOM'} ${m.version} (Build ${m.build || 109}) · ${m.tagline || 'Command the Sound.'}`
        }
      })
      .catch(() => {})
  }

  // Built-in 1-tap Demo Groove trigger (wired to #demo-load in Studio & #pro-demo-fab in Live)
  let demoBusy = false
  function loadDemoPair() {
    if (demoBusy) return
    demoBusy = true
    try {
      const fA = buildDemoTrack(0)
      const fB = buildDemoTrack(1)
      dropFileOnDeck('#slot-a', fA)
      setTimeout(() => {
        dropFileOnDeck('#slot-b', fB)
        demoBusy = false
      }, 280)
    } catch {
      demoBusy = false
    }
  }

  const demoTopBtn = $('#demo-load')
  if (demoTopBtn) demoTopBtn.onclick = loadDemoPair

  const demoFab = document.createElement('button')
  demoFab.id = 'pro-demo-fab'
  demoFab.type = 'button'
  demoFab.title = 'Load built-in 124 BPM demo tracks'
  demoFab.setAttribute('aria-label', 'Load built-in demo tracks')
  demoFab.textContent = '♫'
  demoFab.onclick = loadDemoPair
  document.body.append(demoFab)

  // Right-side mirrored mixer button (delegates to #live-hub)
  const hubRight = document.createElement('button')
  hubRight.id = 'pro-hub-right'
  hubRight.type = 'button'
  hubRight.setAttribute('aria-label', 'Toggle mixer hub')
  hubRight.innerHTML = MIXER_SVG
  hubRight.onclick = () => $('#live-hub')?.click()
  document.body.append(hubRight)

  // Center bottom ▲ crossfader drawer button
  const xfadeBtn = document.createElement('button')
  xfadeBtn.id = 'pro-xfade-toggle'
  xfadeBtn.type = 'button'
  xfadeBtn.setAttribute('aria-label', 'Toggle crossfader')
  xfadeBtn.setAttribute('aria-expanded', 'false')
  xfadeBtn.textContent = '▲'
  xfadeBtn.onclick = () => {
    const open = document.body.classList.toggle('xfade-open')
    xfadeBtn.setAttribute('aria-expanded', String(open))
    xfadeBtn.textContent = open ? '▼' : '▲'
  }
  document.body.append(xfadeBtn)

  // Guarded icon & layout sync (prevents redundant MutationObserver loops)
  let syncing = false
  function syncIcons() {
    if (syncing) return
    syncing = true
    try {
      const isLandscapeLive =
        document.body.classList.contains('live-show') &&
        !document.body.classList.contains('live-portrait')
      const hub = $('#live-hub')
      const sw = $('#live-switch')

      if (!isLandscapeLive && document.body.classList.contains('xfade-open')) {
        document.body.classList.remove('xfade-open')
        xfadeBtn.setAttribute('aria-expanded', 'false')
        xfadeBtn.textContent = '▲'
      }

      if (hub) {
        if (isLandscapeLive) {
          if (!hub.querySelector('svg')) hub.innerHTML = MIXER_SVG
          hub.setAttribute('aria-label', document.body.classList.contains('hub-open') ? 'Close mixer' : 'Open mixer')
        } else if (hub.querySelector('svg')) {
          hub.textContent = document.body.classList.contains('hub-open') ? 'Close' : 'Mixer'
        }
      }
      if (sw) {
        if (isLandscapeLive) {
          if (!sw.querySelector('svg')) sw.innerHTML = GEAR_SVG
          sw.setAttribute('aria-label', 'Switch to Studio view')
        } else if (sw.querySelector('svg')) {
          sw.textContent = document.body.classList.contains('live-show') ? 'Studio' : 'Live'
        }
      }
    } finally {
      syncing = false
    }
  }

  const mo = new MutationObserver(syncIcons)
  mo.observe(document.body, { attributes: true, attributeFilter: ['class'] })
  const hubEl = $('#live-hub')
  const swEl = $('#live-switch')
  if (hubEl) mo.observe(hubEl, { childList: true, characterData: true })
  if (swEl) mo.observe(swEl, { childList: true, characterData: true })
  syncIcons()

  // Draw the central beat-phase alignment strip synced pixel-for-pixel with Deck A & Deck B waveforms
  function drawPhaseStrip() {
    if (!phaseCanvas) return
    const w = phaseCanvas.clientWidth
    const h = phaseCanvas.clientHeight
    if (!w || !h) return
    const dpr = Math.min(2, window.devicePixelRatio || 1)
    const bw = Math.max(1, Math.round(w * dpr))
    const bh = Math.max(1, Math.round(h * dpr))
    if (phaseCanvas.width !== bw || phaseCanvas.height !== bh) {
      phaseCanvas.width = bw
      phaseCanvas.height = bh
    }
    const c = phaseCanvas.getContext('2d')
    if (typeof c.setTransform === 'function') c.setTransform(dpr, 0, 0, dpr, 0, 0)
    c.clearRect(0, 0, w, h)

    // Subtle center baseline
    c.fillStyle = 'rgba(255,255,255,0.08)'
    c.fillRect(0, Math.floor(h / 2), w, 1)

    const waveState = window.__phantomWaveState || []
    const synced = $('#slot-a [data-act="match"]')?.classList.contains('active') ||
                   $('#slot-b [data-act="match"]')?.classList.contains('active')

    const midX = w / 2
    const phaseErr = [null, null]
    const drawDeckGrid = (idx, isBottom, color) => {
      const s = waveState[idx]
      if (!s || !(s.bpm > 0) || !(s.duration > 0) || !(s.rate > 0)) return
      const zoom = Math.max(1, s.zoom || 1)
      const windowSec = (12 * s.rate) / zoom
      if (!(windowSec > 0)) return
      const tStart = s.pos - windowSec / 2
      const tEnd = s.pos + windowSec / 2
      const beat = 60 / s.bpm
      const offset = s.beatOffset || 0
      const phase = (((s.pos - offset) / beat) % 1 + 1) % 1
      phaseErr[idx] = phase > 0.5 ? phase - 1 : phase
      const y = isBottom ? h * 0.56 : h * 0.10
      const barH = h * 0.34
      const first = Math.ceil((tStart - offset) / beat)
      for (let b = first; ; b++) {
        const bt = offset + b * beat
        if (bt > tEnd) break
        if (bt < 0) continue
        const x = ((bt - tStart) / windowSec) * w
        if (x < -2 || x > w + 2) continue
        const isDownbeat = ((b % 4) + 4) % 4 === 0
        c.fillStyle = isDownbeat ? color : 'rgba(180,196,220,0.42)'
        c.fillRect(Math.round(x - (isDownbeat ? 1.25 : 0.75)), y, isDownbeat ? 2.5 : 1.5, barH)
      }
    }

    drawDeckGrid(0, false, '#20d8ff')
    drawDeckGrid(1, true, '#ff982e')

    let phaseLocked = false
    if (synced && phaseErr[0] !== null && phaseErr[1] !== null) {
      let delta = phaseErr[1] - phaseErr[0]
      if (delta > 0.5) delta -= 1
      else if (delta < -0.5) delta += 1
      phaseLocked = Math.abs(delta) <= 0.12
      c.fillStyle = phaseLocked ? 'rgba(70,224,101,0.28)' : 'rgba(148,163,184,0.20)'
      c.fillRect(midX - (phaseLocked ? 12 : 7), 0, phaseLocked ? 24 : 14, h)
    }

    // Center phase-lock marker
    c.fillStyle = phaseLocked ? '#46e065' : '#ffffff'
    c.fillRect(midX - 1.5, 0, 3, h)
  }

  // Main lightweight visual sync loop (platter timers, LED VU bars, beat-phase lane)
  let lastTick = 0
  function tick(now) {
    if (now - lastTick >= 24) {
      lastTick = now

      // Sync PHANTOM platter pitch, playback status & elapsed/remaining timers from studio.js readout
      for (const p of platters) {
        const playing = !!p.deckEl?.querySelector('[data-act="play"]')?.classList.contains('playing')
        if (p.status) {
          const stTxt = playing ? 'PLAY' : 'PAUSE'
          if (p.status.textContent !== stTxt) {
            p.status.textContent = stTxt
            p.status.classList.toggle('on', playing)
          }
        }
        const txt = p.raw?.textContent || ''
        if (txt && txt !== p.lastRaw) {
          p.lastRaw = txt
          const [line1 = '', line2 = ''] = txt.split('\n')
          const parts1 = line1.trim().split(/\s+/)
          const parts2 = line2.trim().split(/\s+/)
          if (parts1[0]) p.pVal.textContent = parts1[0]
          if (parts1[1]) p.pRng.textContent = parts1[1]
          if (parts2[0]) p.elapsed.textContent = parts2[0]
          if (parts2[1]) p.remain.textContent = parts2[1].replace(/^[−-]/, '')
        }
      }

      if (document.body.classList.contains('live-show') && !document.body.classList.contains('live-portrait')) {
        for (const { idx, segs } of vuColumns) {
          const m = $(idx === 0 ? '#meter-a' : '#meter-b')
          const level = m ? Math.min(1, Math.max(0, Number(m.value) || 0)) : 0
          const lit = Math.round(Math.pow(level, 0.7) * segs.length)
          for (let i = 0; i < segs.length; i++) {
            const on = i < lit
            const cls = !on ? '' : i >= 12 ? 'on-r' : i >= 9 ? 'on-y' : 'on-g'
            if (segs[i].className !== cls) segs[i].className = cls
          }
        }
        drawPhaseStrip()
      }
    }
    requestAnimationFrame(tick)
  }
  requestAnimationFrame(tick)
}

if (document.readyState === 'loading') {
  document.addEventListener('DOMContentLoaded', buildPerformanceChrome, { once: true })
} else {
  buildPerformanceChrome()
}
