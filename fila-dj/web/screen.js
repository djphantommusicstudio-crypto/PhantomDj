export const LAYOUTS = ['auto', 'split', 'focus']

export function createScreenState(saved = {}) {
  const layout = LAYOUTS.includes(saved.layout) ? saved.layout : 'auto'
  const four = Boolean(saved.four)
  const maxDeck = four ? 3 : 1
  const focusDeck = Number.isInteger(saved.focusDeck) && saved.focusDeck >= 0 && saved.focusDeck <= maxDeck ? saved.focusDeck : 0
  return {
    layout,
    four,
    focusDeck,
    compact: Boolean(saved.compact),
    waves: saved.waves !== false,
    awake: Boolean(saved.awake),
  }
}

export function deckVisible(state, id) {
  if (!state.four && id > 1) return false
  if (state.layout === 'focus') return id === state.focusDeck
  return true
}

export function nextLayout(current) {
  const i = LAYOUTS.indexOf(current)
  return LAYOUTS[(i + 1) % LAYOUTS.length]
}

export function viewportSummary(width, height) {
  const orient = width >= height ? 'Landscape' : 'Portrait'
  return `${Math.round(width)}×${Math.round(height)} · ${orient}`
}

// Two-deck touch performance is a viewport choice, not a mixer/transport reset.
export function performanceViewport(width, height, four = false) {
  if (four) return null
  if (width >= 580 && height <= 560 && width > height) return 'landscape'
  if (width >= 320 && width <= 550 && height >= 580 && height > width) return 'portrait'
  return null
}

export function initScreenManager({ decks, notice, onRedraw }) {
  const STORAGE_KEY = 'fila.screen.v1'
  let saved = {}
  try {
    saved = JSON.parse(localStorage.getItem(STORAGE_KEY) || '{}')
  } catch {}

  const state = createScreenState(saved)
  let wakeLock = null

  const $ = s => document.querySelector(s)
  const modeBtn = $('#mode')
  const layoutBtn = $('#layout')
  const compactBtn = $('#compact')
  const wavesBtn = $('#waves-toggle')
  const awakeBtn = $('#awake')
  const fullBtn = $('#full')
  const focusTabs = $('#focus-tabs')
  const viewportBadge = $('#viewport-badge')
  const wavesBox = $('#waves')

  function persist() {
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(state))
    } catch {}
  }

  function updateViewportBadge() {
    if (viewportBadge) viewportBadge.textContent = viewportSummary(window.innerWidth, window.innerHeight)
  }

  function apply() {
    if (!state.four && state.focusDeck > 1) state.focusDeck = 0

    document.body.classList.remove('layout-auto', 'layout-split', 'layout-focus')
    document.body.classList.add('layout-' + state.layout)
    document.body.classList.toggle('compact', state.compact)

    if (wavesBox) wavesBox.hidden = !state.waves

    for (const d of decks) {
      if (!state.four && d.id > 1) d.pause()
      d.el.hidden = !deckVisible(state, d.id)
      d.wave.hidden = !state.four && d.id > 1
    }

    if (modeBtn) {
      modeBtn.textContent = state.four ? '2 decks' : '4 decks'
      modeBtn.classList.toggle('active', state.four)
    }
    const left = $('#left')
    const right = $('#right')
    if (left) left.textContent = state.four ? 'AC' : 'A'
    if (right) right.textContent = state.four ? 'BD' : 'B'

    if (layoutBtn) {
      const labels = { auto: 'Layout: Auto', split: 'Layout: Split', focus: 'Layout: Focus' }
      layoutBtn.textContent = labels[state.layout]
      layoutBtn.classList.toggle('active', state.layout !== 'auto')
    }

    if (compactBtn) {
      compactBtn.classList.toggle('active', state.compact)
      compactBtn.setAttribute('aria-pressed', String(state.compact))
    }

    if (wavesBtn) {
      wavesBtn.classList.toggle('active', state.waves)
      wavesBtn.setAttribute('aria-pressed', String(state.waves))
    }

    if (focusTabs) {
      focusTabs.hidden = state.layout !== 'focus'
      for (const btn of focusTabs.querySelectorAll('button[data-deck]')) {
        const id = Number(btn.dataset.deck)
        btn.hidden = !state.four && id > 1
        btn.classList.toggle('active', id === state.focusDeck)
      }
    }

    updateViewportBadge()
    persist()
    if (onRedraw) requestAnimationFrame(onRedraw)
  }

  function syncFullscreen() {
    if (!fullBtn) return
    const active = Boolean(document.fullscreenElement)
    fullBtn.textContent = active ? 'Exit full' : 'Full screen'
    fullBtn.classList.toggle('active', active)
    fullBtn.setAttribute('aria-pressed', String(active))
    updateViewportBadge()
    if (onRedraw) requestAnimationFrame(onRedraw)
  }

  async function requestWakeLock(silent = false) {
    if (!('wakeLock' in navigator)) {
      if (!silent) notice('Keep-awake is not supported in this browser.')
      state.awake = false
      syncAwake()
      return
    }
    try {
      wakeLock = await navigator.wakeLock.request('screen')
      wakeLock.addEventListener('release', () => {
        wakeLock = null
        syncAwake()
      })
      state.awake = true
      syncAwake()
      if (!silent) notice('Screen will stay awake during your session.')
    } catch {
      state.awake = false
      syncAwake()
      if (!silent) notice('Unable to acquire screen wake lock.')
    }
  }

  async function releaseWakeLock() {
    state.awake = false
    if (wakeLock) {
      try { await wakeLock.release() } catch {}
      wakeLock = null
    }
    syncAwake()
  }

  function syncAwake() {
    if (!awakeBtn) return
    const active = Boolean(wakeLock) || state.awake
    awakeBtn.classList.toggle('active', active)
    awakeBtn.textContent = active ? 'Awake: On' : 'Keep awake'
    awakeBtn.setAttribute('aria-pressed', String(active))
    persist()
  }

  if (modeBtn) {
    modeBtn.onclick = () => {
      state.four = !state.four
      apply()
    }
  }

  if (layoutBtn) {
    layoutBtn.onclick = () => {
      state.layout = nextLayout(state.layout)
      apply()
    }
  }

  if (compactBtn) {
    compactBtn.onclick = () => {
      state.compact = !state.compact
      apply()
    }
  }

  if (wavesBtn) {
    wavesBtn.onclick = () => {
      state.waves = !state.waves
      apply()
    }
  }

  if (focusTabs) {
    for (const btn of focusTabs.querySelectorAll('button[data-deck]')) {
      btn.onclick = () => {
        state.focusDeck = Number(btn.dataset.deck)
        apply()
      }
    }
  }

  if (awakeBtn) {
    awakeBtn.hidden = !('wakeLock' in navigator)
    awakeBtn.onclick = () => (state.awake ? releaseWakeLock() : requestWakeLock(false))
  }

  if (fullBtn) {
    fullBtn.hidden = !document.fullscreenEnabled
    fullBtn.onclick = async () => {
      try {
        if (document.fullscreenElement) await document.exitFullscreen()
        else await document.documentElement.requestFullscreen()
      } catch (e) {
        notice('Fullscreen unavailable: ' + e.message)
      }
    }
    document.addEventListener('fullscreenchange', syncFullscreen)
    syncFullscreen()
  }

  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'visible' && state.awake && !wakeLock) {
      requestWakeLock(true)
    }
  })

  window.addEventListener('resize', () => {
    updateViewportBadge()
    if (onRedraw) requestAnimationFrame(onRedraw)
  })

  window.addEventListener('orientationchange', () => {
    updateViewportBadge()
    if (onRedraw) setTimeout(onRedraw, 120)
  })

  window.addEventListener('keydown', e => {
    if (e.target && ['INPUT', 'TEXTAREA', 'SELECT'].includes(e.target.tagName)) return
    if (e.key === 'f' || e.key === 'F') {
      if (document.fullscreenEnabled && fullBtn && !fullBtn.hidden) fullBtn.click()
    } else if (e.key === 'c' || e.key === 'C') {
      state.compact = !state.compact
      apply()
    } else if (state.layout === 'focus' && ['1', '2', '3', '4'].includes(e.key)) {
      const idx = Number(e.key) - 1
      if (state.four || idx < 2) {
        state.focusDeck = idx
        apply()
      }
    }
  })

  if (state.awake && 'wakeLock' in navigator) requestWakeLock(true)
  apply()
  syncAwake()

  return { state, apply }
}
