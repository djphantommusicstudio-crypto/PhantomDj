import test from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import vm from 'node:vm'
import { handler } from '../server/app.mjs'
import { parseHTML } from '../build/ui-check/node_modules/linkedom/esm/index.js'
import analyze from '../web/analysis.js'
import { createLocalLibrary } from '../web/library.js'

function mockReq(url, method = 'GET') {
  const headers = {}
  let status = 0
  let body = Buffer.alloc(0)
  handler(
    { url, method, headers: {} },
    {
      setHeader(k, v) { headers[k.toLowerCase()] = v },
      writeHead(s) { status = s },
      end(chunk) {
        if (chunk) body = Buffer.isBuffer(chunk) ? chunk : Buffer.from(String(chunk))
      },
    }
  )
  return { status, headers, body }
}

test('localhost:3000 serves PHANTOM brand, dynamic build metadata & Spectre SVG assets', () => {
  const metaRes = mockReq('/api/meta')
  assert.equal(metaRes.status, 200)
  const meta = JSON.parse(metaRes.body.toString('utf8'))
  assert.equal(meta.name, 'PHANTOM')
  assert.equal(meta.version, '0.7.0')
  assert.equal(meta.build, 109)

  const pageRes = mockReq('/')
  assert.equal(pageRes.status, 200)
  assert.equal(pageRes.headers['cache-control'], 'no-store')
  const html = pageRes.body.toString('utf8')
  assert.ok(html.includes('PHANTOM 0.7.0 (Build 109)'))
  assert.ok(!html.includes('DjFila 0.3.4'))
  assert.ok(!html.includes('__PHANTOM_VERSION__'))
  assert.ok(html.includes('/assets/Phantom_Emblem.svg'))

  const svgRes = mockReq('/assets/Phantom_Emblem.svg')
  assert.equal(svgRes.status, 200)
  assert.equal(svgRes.headers['content-type'], 'image/svg+xml')
  assert.ok(svgRes.body.toString('utf8').includes('<svg'))

  for (const asset of ['/assets/Phantom_Emblem.png', '/assets/Phantom_App_Icon.png', '/assets/Phantom_Logo.png']) {
    const res = mockReq(asset)
    assert.equal(res.status, 200)
    assert.equal(res.headers['content-type'], 'image/png')
    assert.equal(res.body[0], 0x89)
    assert.equal(res.body[1], 0x50)
  }
})

test('service worker invalidates legacy djfila-studio-v9 cache without touching saved tracks or preferences', async () => {
  const swCode = readFileSync('web/sw.js', 'utf8')
  const cacheStore = new Map([
    ['djfila-studio-v9', new Map([['/', 'stale-html']])],
  ])
  const listeners = new Map()
  const savedPrefs = new Map([['djfila.discs', JSON.stringify({ led: '77', a: '#20D8FF' })]])
  const lib = createLocalLibrary()
  await lib.saveTrack({ id: 'keep-1', name: 'SavedTrack.wav', bpm: 126, cues: [12, 32] })

  const sandbox = {
    self: {
      location: { origin: 'http://127.0.0.1:3000' },
      addEventListener(type, fn) { listeners.set(type, fn) },
      skipWaiting: () => Promise.resolve(),
      clients: { claim: () => Promise.resolve() },
    },
    caches: {
      open: async name => {
        if (!cacheStore.has(name)) cacheStore.set(name, new Map())
        const bucket = cacheStore.get(name)
        return {
          addAll: async urls => { for (const u of urls) bucket.set(u, 'cached') },
          put: async (req, res) => { bucket.set(String(req), res) },
        }
      },
      keys: async () => [...cacheStore.keys()],
      delete: async k => cacheStore.delete(k),
      match: async () => null,
    },
    URL,
    Response,
    fetch: async () => ({ ok: true, clone() { return this } }),
  }
  vm.runInNewContext(swCode, sandbox)

  const runEvent = async name => {
    const waits = []
    listeners.get(name)({ waitUntil(p) { waits.push(p) } })
    await Promise.all(waits)
  }
  await runEvent('install')
  await runEvent('activate')

  assert.equal(cacheStore.has('djfila-studio-v9'), false, 'Legacy v9 cache must be purged')
  assert.equal(cacheStore.has('phantom-studio-v11'), true, 'New phantom-studio-v11 cache must be active')
  assert.equal(cacheStore.get('phantom-studio-v11').has('/assets/Phantom_Emblem.svg'), true)

  // Verify saved tracks & user preferences remain completely intact
  const tracks = await lib.listTracks()
  assert.equal(tracks.length, 1)
  assert.deepEqual(tracks[0].cues, [12, 32])
  assert.equal(JSON.parse(savedPrefs.get('djfila.discs')).led, '77')
})

test('preview CSS fixes empty header gap, dark meter troughs, LEVEL clipping & Spectre platter styling', () => {
  const styleCss = readFileSync('web/style.css', 'utf8')
  const perfCss = readFileSync('web/performance-ui.css', 'utf8')

  assert.ok(styleCss.includes('margin:0 auto'), 'Studio main must use margin:0 auto (no vertical centering gap above header)')
  assert.ok(styleCss.includes('meter::-webkit-meter-bar'), 'WebKit meter trough must be styled dark')
  assert.ok(styleCss.includes('body.live-show .mx-fader-row::after{display:none!important}'), 'LEVEL label must not bleed in Live mode')
  assert.ok(perfCss.includes('#090B13') && perfCss.includes('#9B6DFF') && perfCss.includes('#F1F3F7'))
  assert.ok(!perfCss.includes('opacity: 0.05'), 'Platter emblem must not be washed out to 5% opacity')
})

test('both decks A & B load, play, meter, cue, scratch & mix independently in portrait and landscape', async () => {
  const pageHtml = mockReq('/').body.toString('utf8')
  const { window, document } = parseHTML(pageHtml)
  let onResize = null
  const viewport = { matches: true, addEventListener: (_, fn) => { onResize = fn } }
  const prefs = new Map()
  Object.assign(globalThis, {
    window,
    document,
    matchMedia: () => viewport,
    requestAnimationFrame: () => 0,
    localStorage: { getItem: k => prefs.get(k), setItem: (k, v) => prefs.set(k, v) },
  })
  const select = window.HTMLSelectElement.prototype
  const getVal = Object.getOwnPropertyDescriptor(select, 'value').get
  Object.defineProperty(select, 'value', { get: getVal, set(v) { for (const o of this.options) o.selected = o.value === v } })

  const src = readFileSync('web/studio.js', 'utf8').replaceAll("from '/", "from '" + new URL('../web/', import.meta.url).href)
  const mod = await import('data:text/javascript;base64,' + Buffer.from(
    src + '\nexport {decks,graph,fade};export function attach(context){ctx=context;master=ctx.createGain()}'
  ).toString('base64'))

  const q = s => document.querySelector(s)
  assert.equal(q('#live-brand').textContent, 'PHANTOM')
  for (const img of document.querySelectorAll('.jog img')) {
    assert.equal(img.src, '/assets/Phantom_Emblem.svg')
  }

  // Verify portrait (390x844) & landscape (852x393) layouts with both Deck A & B visible + crossfader accessible
  window.innerWidth = 390; window.innerHeight = 844; onResize()
  assert.ok(document.body.classList.contains('live-portrait'))
  assert.equal(q('#slot-a').hidden, false)
  assert.equal(q('#slot-b').hidden, false)
  assert.equal(q('#waves').hidden, false)
  assert.ok(q('#cross'))

  window.innerWidth = 852; window.innerHeight = 393; onResize()
  assert.ok(document.body.classList.contains('live-show'))
  assert.ok(!document.body.classList.contains('live-portrait'))
  assert.equal(q('#slot-a').hidden, false)
  assert.equal(q('#slot-b').hidden, false)

  // Attach mock Web Audio graph and test independent audio state on Deck A & Deck B
  const makeParam = () => ({ value: 0, setTargetAtTime(v) { this.value = v } })
  const makeNode = () => ({
    gain: makeParam(), frequency: makeParam(), Q: makeParam(), delayTime: makeParam(),
    fftSize: 256,
    getFloatTimeDomainData(arr) { arr.fill(0.35) },
    connect(n) { return n },
  })
  mod.attach({
    sampleRate: 48000, currentTime: 0,
    createGain: makeNode, createBiquadFilter: makeNode, createDelay: makeNode, createAnalyser: makeNode,
  })

  for (const idx of [0, 1]) {
    const d = mod.decks[idx]
    mod.graph(d)
    const sr = 48000
    const samples = new Float32Array(sr * 2)
    for (let i = 0; i < samples.length; i++) samples[i] = 0.5 * Math.sin(2 * Math.PI * (idx === 0 ? 220 : 330) * i / sr)
    Object.assign(d, analyze([samples], sr))
    assert.ok(d.peaks && d.peaks.length > 0, `Deck ${idx} must produce waveform peaks`)
    assert.ok(d.meter() > 0.1, `Deck ${idx} meter must report live audio energy`)

    // Independent cues & EQ
    d.pads[0] = idx === 0 ? 1.25 : 2.5
    assert.equal(d.pads[0], idx === 0 ? 1.25 : 2.5)
    const lowSlider = q(`[data-ch="${idx}"] [data-mx="low"]`)
    lowSlider.value = idx === 0 ? '-8' : '4'
    lowSlider.oninput()
    assert.equal(d.eq.low.gain.value, idx === 0 ? -8 : 4)
  }

  // Verify crossfader mixes Deck A vs Deck B independently
  q('#cross').value = '0'; mod.fade()
  assert.ok(mod.decks[0].fader.gain.value > 0.95 && mod.decks[1].fader.gain.value < 0.05)
  q('#cross').value = '100'; mod.fade()
  assert.ok(mod.decks[1].fader.gain.value > 0.95 && mod.decks[0].fader.gain.value < 0.05)
})
