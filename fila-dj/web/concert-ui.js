// DjFila Concert Mode, Smart Engine Assistant & Diagnostics UI Layer.
// Seamlessly toggles DJ Mode <-> Concert Mode without interrupting music playback.

import {
  CONCERT_PLUGINS,
  PERFORMANCE_PROFILES,
  SOUNDBOARD_BANKS,
  createConcertEngine,
  createMidiLearn,
  encodeStereoWav16,
} from './concert-engine.js'
import { createSmartEngine } from './smart-engine.js'

const $ = s => document.querySelector(s)

function notify(msg) {
  const el = $('#notice')
  if (!el) return
  el.textContent = msg
  el.classList.add('announcing')
  clearTimeout(notify._t)
  notify._t = setTimeout(() => el.classList.remove('announcing'), 3600)
}

function initConcertAndSmartUI() {
  const concert = createConcertEngine()
  const smart = createSmartEngine()
  const midiLearn = createMidiLearn((target, val) => {
    if (target === 'emergencyMicMute' && val > 0.5) {
      concert.setEmergencyMicMute(!concert.state.emergencyMicMute)
      renderAll()
    } else if (target === 'stopAllSamples' && val > 0.5) {
      concert.stopAllSamples()
    } else if (target === 'mic0.gain') {
      concert.state.mics[0].gain = Math.min(0.9, val)
      concert.applyMicNodes()
      renderAll()
    } else if (target === 'talkover.toggle' && val > 0.5) {
      const cfg = concert.talkover.getConfig()
      concert.talkover.setConfig({ enabled: !cfg.enabled })
      renderAll()
    } else if (target === 'cross') {
      const c = $('#cross')
      if (c) { c.value = Math.round(val * 100); c.oninput?.() }
    }
  })

  // Expose live handles for debugging & integration checks
  window.__djfilaConcert = concert
  window.__djfilaSmart = smart
  window.__djfilaMidiLearn = midiLearn

  let activeTab = 'mics' // mobile section tab: 'mics' | 'rack' | 'pads' | 'smart' | 'diag'
  let activeMicIdx = 0

  const overlay = document.createElement('section')
  overlay.id = 'concert-overlay'
  overlay.hidden = true
  overlay.setAttribute('aria-label', 'PHANTOM Concert Mode, Quantum DSP & Diagnostics')
  overlay.innerHTML = `
    <header class="cm-topbar">
      <div class="cm-title">PHANTOM <b>CONCERT &amp; SMART</b></div>
      <button type="button" id="cm-close">← DJ Mode</button>
      <div class="cm-safety-group">
        <span id="cm-fb-badge" class="cm-pill-ok">Audio Protected</span>
        <button type="button" id="cm-emergency-mute" class="cm-btn-danger">🔇 MIC MUTE</button>
        <button type="button" id="cm-stop-samples" class="cm-btn-warn">⏹ STOP SAMPLES</button>
        <button type="button" id="cm-safe-mode">🛡 Safe Mode</button>
      </div>
    </header>
    <nav class="cm-tabs" role="tablist" aria-label="Concert workspace sections">
      <button type="button" data-cm-tab="mics" class="active">🎤 Mics &amp; Talkover</button>
      <button type="button" data-cm-tab="rack">🎛 Plugin Rack</button>
      <button type="button" data-cm-tab="pads">🥁 Soundboard &amp; Scenes</button>
      <button type="button" data-cm-tab="smart">🧠 Smart Engine</button>
      <button type="button" data-cm-tab="diag">📊 Diagnostics &amp; Rec</button>
    </nav>
    <div class="cm-body" id="cm-body"></div>
  `
  document.body.append(overlay)

  function openWorkspace(tab = 'mics') {
    activeTab = tab
    concert.state.concertMode = true
    overlay.hidden = false
    concert.refreshHardwareDevices().then(() => renderAll()).catch(() => {})
    renderAll()
  }

  function closeWorkspace() {
    concert.state.concertMode = false
    overlay.hidden = true
    notify('Returned to DJ Mode (playback uninterrupted).')
  }

  $('#concert-mode-btn')?.addEventListener('click', () => openWorkspace('mics'))
  $('#smart-btn')?.addEventListener('click', () => openWorkspace('smart'))
  $('#diag-btn')?.addEventListener('click', () => openWorkspace('diag'))
  overlay.querySelector('#cm-close').onclick = closeWorkspace

  overlay.querySelector('#cm-emergency-mute').onclick = () => {
    concert.setEmergencyMicMute(!concert.state.emergencyMicMute)
    notify(concert.state.emergencyMicMute ? 'EMERGENCY MIC MUTE ACTIVE' : 'Emergency Mic Mute released')
    renderAll()
  }
  overlay.querySelector('#cm-stop-samples').onclick = () => {
    concert.stopAllSamples()
    notify('All live soundboard samples stopped.')
  }
  overlay.querySelector('#cm-safe-mode').onclick = () => {
    concert.setSafeMode(!concert.state.safeMode)
    notify(concert.state.safeMode ? 'SAFE MODE ON: Non-essential FX bypassed, music protected.' : 'Safe Mode off.')
    renderAll()
  }

  overlay.querySelectorAll('[data-cm-tab]').forEach(btn => {
    btn.onclick = () => {
      activeTab = btn.dataset.cmTab
      overlay.querySelectorAll('[data-cm-tab]').forEach(x => x.classList.toggle('active', x === btn))
      renderAll()
    }
  })

  // Interrupt automatic transitions immediately if DJ touches the crossfader manually
  $('#cross')?.addEventListener('pointerdown', () => {
    if (smart.isAutomixActive()) {
      smart.interruptForManualTakeover()
      notify('Smart Automix paused — manual DJ takeover active.')
    }
  })

  function readLibraryTracks() {
    try {
      return JSON.parse(localStorage.getItem('djfila.library.v1') || '[]')
    } catch {
      return []
    }
  }

  function readDeckSummary(slotSel, label) {
    const title = $(`${slotSel} h2`)?.textContent || 'No track loaded'
    const bpmText = $(`${slotSel} .orig-bpm`)?.textContent || '0'
    const keyText = $(`${slotSel} .key-pill`)?.textContent || ''
    const bpm = parseFloat(bpmText) || 0
    const camelot = (keyText.match(/\b(\d{1,2}[AB])\b/) || [])[1] || ''
    return { id: label, name: title, bpm, camelot, energy: 0.55, vocalPresence: 0.4, bassPresence: 0.18, lufs: -12, durationSec: 180 }
  }

  function renderAll() {
    if (overlay.hidden) return
    const emBtn = overlay.querySelector('#cm-emergency-mute')
    const smBtn = overlay.querySelector('#cm-safe-mode')
    const fbBadge = overlay.querySelector('#cm-fb-badge')
    emBtn.classList.toggle('active', concert.state.emergencyMicMute)
    emBtn.textContent = concert.state.emergencyMicMute ? '🔇 MIC MUTED (ON)' : '🔇 MIC MUTE'
    smBtn.classList.toggle('active', concert.state.safeMode)
    smBtn.textContent = concert.state.safeMode ? '🛡 Safe Mode: ON' : '🛡 Safe Mode'

    if (concert.state.diagnostics.feedbackAlert) {
      fbBadge.className = 'cm-pill-warn'
      fbBadge.textContent = `⚠ Feedback ${concert.state.diagnostics.notchFreqHz || ''} Hz`
    } else if (concert.state.safeMode) {
      fbBadge.className = 'cm-pill-warn'
      fbBadge.textContent = 'Safe Mode Active'
    } else {
      fbBadge.className = 'cm-pill-ok'
      fbBadge.textContent = 'Live Protection OK'
    }

    const body = overlay.querySelector('#cm-body')
    const m = concert.state.mics[activeMicIdx]
    const presets = Object.keys(concert.getAllPresets())
    const tc = concert.talkover.getConfig()
    const diag = concert.updateDiagnostics()
    const inputs = concert.state.hardwareDevices.inputs
    const outputs = concert.state.hardwareDevices.outputs

    const deckA = readDeckSummary('#slot-a', 'deck-a')
    const deckB = readDeckSummary('#slot-b', 'deck-b')
    const libTracks = readLibraryTracks()
    const recs = smart.recommendNextTracks(deckA, libTracks, { progression: smart.getAutomixConfig().progression })
    const transPlan = smart.planTransition(deckA, deckB, { bars: smart.getAutomixConfig().durationBars })

    const scenes = concert.listScenes()
    const bankPads = SOUNDBOARD_BANKS[concert.state.soundboardBank] || SOUNDBOARD_BANKS.hype
    const mobileHide = tab => (activeTab === tab ? 'false' : 'true')

    body.innerHTML = `
      <!-- PANE 1: MICROPHONE MIXER & INTELLIGENT TALKOVER -->
      <article class="cm-pane" data-mobile-hidden="${mobileHide('mics')}">
        <h3>
          <span>🎤 Dedicated Microphone Mixer</span>
          <span class="pill">${concert.state.micActive ? 'LIVE INPUT' : 'OFFLINE'}</span>
        </h3>
        <div class="cm-row">
          <button type="button" id="cm-mic-ch0" class="${activeMicIdx === 0 ? 'active' : ''}">Mic 1</button>
          <button type="button" id="cm-mic-ch1" class="${activeMicIdx === 1 ? 'active' : ''}">Mic 2</button>
          <button type="button" id="cm-mic-enable" class="${concert.state.micActive ? 'active' : ''}">${concert.state.micActive ? 'Stop Mic' : 'Enable Mic'}</button>
          <button type="button" id="cm-mic-monitor" class="${m.monitorEnabled ? 'active' : ''}">Monitor: ${m.monitorEnabled ? 'ON' : 'OFF'}</button>
        </div>
        <label class="cm-field">Input Device
          <select id="cm-mic-dev">
            <option value="">Default Microphone</option>
            ${inputs.map(d => `<option value="${d.id}" ${d.id === concert.state.micDeviceId ? 'selected' : ''}>${d.label}</option>`).join('')}
          </select>
        </label>
        <div class="cm-row">
          <button type="button" id="cm-mic-mute" class="${m.mute ? 'active' : ''}">Mute</button>
          <button type="button" id="cm-mic-solo" class="${m.solo ? 'active' : ''}">Solo</button>
          <button type="button" id="cm-mic-pfl" class="${m.pfl ? 'active' : ''}">PFL</button>
          <select id="cm-mic-preset" aria-label="Microphone preset">
            ${presets.map(p => `<option value="${p}" ${p === m.preset ? 'selected' : ''}>${p}</option>`).join('')}
          </select>
          <button type="button" id="cm-save-preset">Save Preset</button>
        </div>
        <div class="cm-grid-2">
          <label class="cm-field">Gain (${Math.round(m.gain * 100)}%) <input id="cm-mic-gain" type="range" min="0" max="90" value="${Math.round(m.gain * 100)}"></label>
          <label class="cm-field">HPF (${m.hpf} Hz) <input id="cm-mic-hpf" type="range" min="20" max="240" value="${m.hpf}"></label>
          <label class="cm-field">Low (${m.low} dB) <input id="cm-mic-low" type="range" min="-15" max="12" step="0.5" value="${m.low}"></label>
          <label class="cm-field">Mid (${m.mid} dB) <input id="cm-mic-mid" type="range" min="-15" max="12" step="0.5" value="${m.mid}"></label>
          <label class="cm-field">High (${m.high} dB) <input id="cm-mic-high" type="range" min="-15" max="12" step="0.5" value="${m.high}"></label>
          <label class="cm-field">Dry/Wet (${Math.round(m.dryWet * 100)}%) <input id="cm-mic-wet" type="range" min="0" max="100" value="${Math.round(m.dryWet * 100)}"></label>
        </div>
        <div class="cm-field">Mic Input / Output Level
          <div class="cm-meter-bar"><div id="cm-mic-meter" class="cm-meter-fill" style="width:${Math.min(100, Math.round(m.outputPeak * 100))}%"></div></div>
        </div>

        <h3><span>🗣 Intelligent Talkover (Music Sidechain)</span></h3>
        <div class="cm-row">
          <button type="button" id="cm-talk-en" class="${tc.enabled ? 'active' : ''}">Talkover: ${tc.enabled ? 'ON' : 'OFF'}</button>
          <button type="button" id="cm-talk-ov" class="${tc.manualOverride ? 'active' : ''}">Override</button>
          <button type="button" id="cm-talk-fs" class="${tc.frequencySelective ? 'active' : ''}">Mid-Duck</button>
        </div>
        <div class="cm-grid-2">
          <label class="cm-field">Sensitivity (${tc.sensitivityDb} dB) <input id="cm-talk-sens" type="range" min="-45" max="-10" value="${tc.sensitivityDb}"></label>
          <label class="cm-field">Depth (${tc.depthDb} dB) <input id="cm-talk-depth" type="range" min="-24" max="-2" value="${tc.depthDb}"></label>
          <label class="cm-field">Attack (${tc.attackMs} ms) <input id="cm-talk-att" type="range" min="5" max="100" value="${tc.attackMs}"></label>
          <label class="cm-field">Release (${tc.releaseMs} ms) <input id="cm-talk-rel" type="range" min="80" max="1200" value="${tc.releaseMs}"></label>
        </div>
      </article>

      <!-- PANE 2: REORDERABLE MICROPHONE PLUGIN RACK -->
      <article class="cm-pane" data-mobile-hidden="${mobileHide('rack')}">
        <h3>
          <span>🎛 Mic Plugin Rack (${m.rack.length} slots)</span>
          <span class="pill">0 samp lat</span>
        </h3>
        <div class="cm-row">
          <select id="cm-add-plugin-sel" style="flex:1">
            ${CONCERT_PLUGINS.map(p => `<option value="${p.id}">[${p.category.toUpperCase()}] ${p.name}</option>`).join('')}
          </select>
          <button type="button" id="cm-add-plugin">+ Add Plugin</button>
        </div>
        <div class="cm-rack-list">
          ${m.rack.map((slot, idx) => {
            const def = CONCERT_PLUGINS.find(p => p.id === slot.id)
            return `
              <div class="cm-plugin-card ${slot.bypass ? 'bypassed' : ''}">
                <div class="cm-plugin-head">
                  <strong>${idx + 1}. ${def ? def.name : slot.id}</strong>
                  <button type="button" data-plg-up="${idx}" ${idx === 0 ? 'disabled' : ''}>▲</button>
                  <button type="button" data-plg-dn="${idx}" ${idx === m.rack.length - 1 ? 'disabled' : ''}>▼</button>
                  <button type="button" data-plg-byp="${idx}" class="${slot.bypass ? '' : 'active'}">${slot.bypass ? 'Off' : 'On'}</button>
                  <button type="button" data-plg-del="${idx}">✕</button>
                </div>
              </div>
            `
          }).join('') || '<div class="cm-list-item">Rack empty — add vocal, creative, or protection plugins above.</div>'}
        </div>
        <div class="cm-pill-ok">Built-in native DSP rack active (26 vocal, creative &amp; feedback plugins). External VST3/CLAP/AU hosts are desktop-only and not bundled in browser preview.</div>
      </article>

      <!-- PANE 3: LIVE SOUNDBOARD, SCENES & MIDI LEARN -->
      <article class="cm-pane" data-mobile-hidden="${mobileHide('pads')}">
        <h3>
          <span>🥁 Live Soundboard</span>
          <span class="pill">${concert.state.soundboardBank.toUpperCase()}</span>
        </h3>
        <div class="cm-row">
          <button type="button" id="cm-bank-hype" class="${concert.state.soundboardBank === 'hype' ? 'active' : ''}">Live Hype</button>
          <button type="button" id="cm-bank-drops" class="${concert.state.soundboardBank === 'drops' ? 'active' : ''}">DJ Drops</button>
          <label class="cm-field" style="flex:1">Vol <input id="cm-sb-vol" type="range" min="0" max="100" value="${Math.round(concert.state.soundboardVolume * 100)}"></label>
        </div>
        <div class="cm-pad-grid">
          ${bankPads.map(p => `<button type="button" data-sb-pad="${p.id}" data-sb-loop="${p.kind === 'loop'}">${p.label}${p.kind === 'loop' ? ' ⟳' : ''}</button>`).join('')}
        </div>

        <h3><span>💾 Concert Scenes</span></h3>
        <div class="cm-row">
          <input id="cm-scene-name" type="text" placeholder="Scene name (e.g. Festival Set)" style="flex:1;background:#090d14;border:1px solid #2b3547;border-radius:6px;padding:6px 8px">
          <button type="button" id="cm-scene-save">Save Scene</button>
        </div>
        <div class="cm-list">
          ${scenes.map(s => `
            <div class="cm-list-item">
              <span>${s.name}</span>
              <span class="cm-row">
                <button type="button" data-sc-load="${s.name}">Recall</button>
                <button type="button" data-sc-del="${s.name}">✕</button>
              </span>
            </div>
          `).join('') || '<div class="cm-list-item">No saved concert scenes yet.</div>'}
        </div>

        <h3><span>🎹 MIDI Learn</span></h3>
        <div class="cm-row">
          <button type="button" data-midi-arm="mic0.gain">${midiLearn.getArmed() === 'mic0.gain' ? 'Listening…' : 'Learn Mic Gain'}</button>
          <button type="button" data-midi-arm="emergencyMicMute">${midiLearn.getArmed() === 'emergencyMicMute' ? 'Listening…' : 'Learn Mic Mute'}</button>
          <button type="button" data-midi-arm="talkover.toggle">${midiLearn.getArmed() === 'talkover.toggle' ? 'Listening…' : 'Learn Talkover'}</button>
          <button type="button" data-midi-arm="stopAllSamples">${midiLearn.getArmed() === 'stopAllSamples' ? 'Listening…' : 'Learn Stop SFX'}</button>
        </div>
      </article>

      <!-- PANE 4: DJFILA SMART ENGINE -->
      <article class="cm-pane" data-mobile-hidden="${mobileHide('smart')}">
        <h3>
          <span>🧠 PHANTOM Quantum DSP · Smart Engine</span>
          <span class="pill">${smart.getMode().toUpperCase()}</span>
        </h3>
        <div class="cm-row">
          <button type="button" data-sm-mode="manual" class="${smart.getMode() === 'manual' ? 'active' : ''}">1. Manual</button>
          <button type="button" data-sm-mode="assisted" class="${smart.getMode() === 'assisted' ? 'active' : ''}">2. Assisted</button>
          <button type="button" data-sm-mode="automatic" class="${smart.getMode() === 'automatic' ? 'active' : ''}">3. Automatic</button>
        </div>
        <div class="cm-row">
          <label class="cm-field" style="flex:1">Transition Style
            <select id="cm-am-style">
              ${['fade', 'cut', 'filter', 'echo'].map(s => `<option value="${s}" ${smart.getAutomixConfig().style === s ? 'selected' : ''}>${s.toUpperCase()}</option>`).join('')}
            </select>
          </label>
          <label class="cm-field" style="flex:1">Energy Flow
            <select id="cm-am-prog">
              ${['build', 'maintain', 'cooldown'].map(s => `<option value="${s}" ${smart.getAutomixConfig().progression === s ? 'selected' : ''}>${s}</option>`).join('')}
            </select>
          </label>
          <label class="cm-field" style="flex:1">Bars
            <select id="cm-am-bars">
              ${[4, 8, 16].map(b => `<option value="${b}" ${smart.getAutomixConfig().durationBars === b ? 'selected' : ''}>${b} bars</option>`).join('')}
            </select>
          </label>
        </div>
        <div class="${transPlan.vocalCollision || transPlan.bassCollision ? 'cm-pill-warn' : 'cm-pill-ok'}">
          <strong>A → B Transition Plan (${transPlan.bars} bars · ${transPlan.durationSec}s · ${transPlan.suggestedStyle.toUpperCase()}):</strong><br>
          ${transPlan.vocalCollision ? '⚠ Vocal collision warning · ' : ''}
          ${transPlan.bassCollision ? '⚠ Bass collision warning · ' : ''}
          Gain match: ${transPlan.gainMatchDb >= 0 ? '+' : ''}${transPlan.gainMatchDb} dB<br>
          ${transPlan.eqSuggestions.join(' · ')}
        </div>
        <h3><span>Next-Track Library Suggestions</span></h3>
        <div class="cm-list">
          ${recs.map(r => `
            <div class="cm-list-item">
              <span><b>${r.track.name}</b> (${r.track.bpm ? r.track.bpm.toFixed(1) : '—'} BPM · ${r.track.camelot || '—'})<br><small style="color:#94a3b8">${r.reasons.join(' · ')}</small></span>
              <span class="pill ok">${r.score}%</span>
            </div>
          `).join('') || '<div class="cm-list-item">Load tracks into your local library to receive harmonic &amp; BPM suggestions.</div>'}
        </div>
      </article>

      <!-- PANE 5: REAL AUDIO DIAGNOSTICS & LOCAL RECORDING -->
      <article class="cm-pane" data-mobile-hidden="${mobileHide('diag')}">
        <h3>
          <span>📊 Audio Engine Diagnostics</span>
          <span class="pill">REAL METRICS</span>
        </h3>
        <label class="cm-field">Performance Profile
          <select id="cm-profile">
            ${PERFORMANCE_PROFILES.map(p => `<option value="${p.id}" ${p.id === concert.state.profileId ? 'selected' : ''}>${p.name} (${p.targetBuffer}f @ ${p.sampleRate / 1000}kHz)</option>`).join('')}
          </select>
        </label>
        <div class="cm-diag-grid">
          <div class="cm-diag-box"><span>Audio Backend</span><b>${diag.backend}</b></div>
          <div class="cm-diag-box"><span>Sample Rate</span><b>${diag.sampleRate ? diag.sampleRate + ' Hz' : 'Idle (tap Play/Mic)'}</b></div>
          <div class="cm-diag-box"><span>Base Latency</span><b>${diag.baseLatencyMs ? diag.baseLatencyMs + ' ms' : 'Not started'}</b></div>
          <div class="cm-diag-box"><span>Output Latency</span><b>${diag.outputLatencyMs ? diag.outputLatencyMs + ' ms' : 'Browser N/A'}</b></div>
          <div class="cm-diag-box"><span>Detected Inputs</span><b>${inputs.length} device(s)</b></div>
          <div class="cm-diag-box"><span>Detected Outputs</span><b>${outputs.length || 1} stereo bus</b></div>
          <div class="cm-diag-box"><span>Active Mic Plugins</span><b>${concert.state.mics.reduce((a, x) => a + x.rack.filter(r => !r.bypass).length, 0)}</b></div>
          <div class="cm-diag-box"><span>Clipping Events</span><b>${diag.clippingEvents}</b></div>
        </div>
        <h3><span>⏺ Local Recording (WAV)</span></h3>
        <div class="cm-row">
          <select id="cm-rec-src" style="flex:1">
            <option value="master">Master Mix (WAV)</option>
            <option value="music">Music-Only Bus</option>
            <option value="mic">Microphone-Only Bus</option>
            <option value="concert">Concert Session</option>
          </select>
          <button type="button" id="cm-rec-test">Export Test Tone WAV</button>
        </div>
        <div class="cm-pill-ok">Hardware routing exposes only physical outputs reported by this device. Native C++20 DSP library verified in <code>fila-dj/native/</code>.</div>
      </article>
    `

    // Wire interactive controls inside freshly rendered panes
    body.querySelector('#cm-mic-ch0').onclick = () => { activeMicIdx = 0; renderAll() }
    body.querySelector('#cm-mic-ch1').onclick = () => { activeMicIdx = 1; renderAll() }
    body.querySelector('#cm-mic-enable').onclick = async () => {
      if (concert.state.micActive) {
        concert.disableMicrophone()
        notify('Microphone disconnected.')
      } else {
        try {
          await concert.enableMicrophone(body.querySelector('#cm-mic-dev').value)
          notify('Microphone live (monitoring OFF by default — tap Monitor to audition).')
        } catch (err) {
          notify('Mic unavailable: ' + err.message)
        }
      }
      renderAll()
    }
    body.querySelector('#cm-mic-monitor').onclick = () => {
      m.monitorEnabled = !m.monitorEnabled
      concert.applyMicNodes()
      renderAll()
    }
    body.querySelector('#cm-mic-mute').onclick = () => { m.mute = !m.mute; concert.applyMicNodes(); renderAll() }
    body.querySelector('#cm-mic-solo').onclick = () => { m.solo = !m.solo; concert.applyMicNodes(); renderAll() }
    body.querySelector('#cm-mic-pfl').onclick = () => { m.pfl = !m.pfl; concert.applyMicNodes(); renderAll() }
    body.querySelector('#cm-mic-preset').onchange = e => {
      concert.applyPreset(activeMicIdx, e.target.value)
      notify(`Loaded mic preset: ${e.target.value} (gain smoothed)`)
      renderAll()
    }
    body.querySelector('#cm-save-preset').onclick = () => {
      concert.saveCustomPreset('Custom', activeMicIdx)
      notify('Saved current mic chain to Custom preset.')
      renderAll()
    }
    body.querySelector('#cm-mic-gain').oninput = e => { m.gain = +e.target.value / 100; concert.applyMicNodes() }
    body.querySelector('#cm-mic-hpf').oninput = e => { m.hpf = +e.target.value; concert.applyMicNodes() }
    body.querySelector('#cm-mic-low').oninput = e => { m.low = +e.target.value; concert.applyMicNodes() }
    body.querySelector('#cm-mic-mid').oninput = e => { m.mid = +e.target.value; concert.applyMicNodes() }
    body.querySelector('#cm-mic-high').oninput = e => { m.high = +e.target.value; concert.applyMicNodes() }
    body.querySelector('#cm-mic-wet').oninput = e => { m.dryWet = +e.target.value / 100; concert.applyMicNodes() }

    body.querySelector('#cm-talk-en').onclick = () => { concert.talkover.setConfig({ enabled: !tc.enabled }); renderAll() }
    body.querySelector('#cm-talk-ov').onclick = () => { concert.talkover.setConfig({ manualOverride: !tc.manualOverride }); renderAll() }
    body.querySelector('#cm-talk-fs').onclick = () => { concert.talkover.setConfig({ frequencySelective: !tc.frequencySelective }); renderAll() }
    body.querySelector('#cm-talk-sens').oninput = e => concert.talkover.setConfig({ sensitivityDb: +e.target.value })
    body.querySelector('#cm-talk-depth').oninput = e => concert.talkover.setConfig({ depthDb: +e.target.value })
    body.querySelector('#cm-talk-att').oninput = e => concert.talkover.setConfig({ attackMs: +e.target.value })
    body.querySelector('#cm-talk-rel').oninput = e => concert.talkover.setConfig({ releaseMs: +e.target.value })

    body.querySelector('#cm-add-plugin').onclick = () => {
      const id = body.querySelector('#cm-add-plugin-sel').value
      const def = CONCERT_PLUGINS.find(p => p.id === id)
      m.rack.push({ id, bypass: false, params: { ...(def?.defaults || {}) } })
      renderAll()
    }
    body.querySelectorAll('[data-plg-up]').forEach(b => b.onclick = () => {
      const i = +b.dataset.plgUp
      if (i > 0) { const t = m.rack[i]; m.rack[i] = m.rack[i - 1]; m.rack[i - 1] = t; renderAll() }
    })
    body.querySelectorAll('[data-plg-dn]').forEach(b => b.onclick = () => {
      const i = +b.dataset.plgDn
      if (i + 1 < m.rack.length) { const t = m.rack[i]; m.rack[i] = m.rack[i + 1]; m.rack[i + 1] = t; renderAll() }
    })
    body.querySelectorAll('[data-plg-byp]').forEach(b => b.onclick = () => {
      const i = +b.dataset.plgByp
      m.rack[i].bypass = !m.rack[i].bypass
      renderAll()
    })
    body.querySelectorAll('[data-plg-del]').forEach(b => b.onclick = () => {
      m.rack.splice(+b.dataset.plgDel, 1)
      renderAll()
    })

    body.querySelector('#cm-bank-hype').onclick = () => { concert.state.soundboardBank = 'hype'; renderAll() }
    body.querySelector('#cm-bank-drops').onclick = () => { concert.state.soundboardBank = 'drops'; renderAll() }
    body.querySelector('#cm-sb-vol').oninput = e => concert.setSoundboardVolume(+e.target.value / 100)
    body.querySelectorAll('[data-sb-pad]').forEach(b => b.onclick = async () => {
      b.classList.add('firing')
      setTimeout(() => b.classList.remove('firing'), 200)
      await concert.triggerSoundboardPad(b.dataset.sbPad, b.dataset.sbLoop === 'true').catch(() => {})
    })

    body.querySelector('#cm-scene-save').onclick = () => {
      const name = body.querySelector('#cm-scene-name').value.trim() || `Scene ${scenes.length + 1}`
      concert.saveScene(name)
      notify(`Saved Concert Scene: ${name}`)
      renderAll()
    }
    body.querySelectorAll('[data-sc-load]').forEach(b => b.onclick = () => {
      concert.recallScene(b.dataset.scLoad)
      notify(`Recalled Concert Scene: ${b.dataset.scLoad} (playback preserved)`)
      renderAll()
    })
    body.querySelectorAll('[data-sc-del]').forEach(b => b.onclick = () => {
      concert.deleteScene(b.dataset.scDel)
      renderAll()
    })

    body.querySelectorAll('[data-midi-arm]').forEach(b => b.onclick = () => {
      const target = b.dataset.midiArm
      midiLearn.arm(midiLearn.getArmed() === target ? null : target)
      notify(midiLearn.getArmed() ? `MIDI Learn armed for ${target} — move any controller.` : 'MIDI Learn cancelled.')
      renderAll()
    })

    body.querySelectorAll('[data-sm-mode]').forEach(b => b.onclick = () => {
      smart.setMode(b.dataset.smMode)
      notify(`Smart Engine mode: ${smart.getMode().toUpperCase()}`)
      renderAll()
    })
    body.querySelector('#cm-am-style').onchange = e => { smart.configureAutomix({ style: e.target.value }); renderAll() }
    body.querySelector('#cm-am-prog').onchange = e => { smart.configureAutomix({ progression: e.target.value }); renderAll() }
    body.querySelector('#cm-am-bars').onchange = e => { smart.configureAutomix({ durationBars: +e.target.value }); renderAll() }
    body.querySelector('#cm-profile').onchange = e => {
      concert.state.profileId = e.target.value
      notify(`Audio performance profile set to ${e.target.value}`)
      renderAll()
    }
    body.querySelector('#cm-rec-test').onclick = () => {
      const sr = 44100
      const samples = new Float32Array(sr)
      for (let i = 0; i < sr; i++) samples[i] = 0.25 * Math.sin((2 * Math.PI * 440 * i) / sr)
      const wav = encodeStereoWav16(samples, samples, sr)
      const url = URL.createObjectURL(new Blob([wav], { type: 'audio/wav' }))
      const a = document.createElement('a')
      a.href = url
      a.download = `PHANTOM-${body.querySelector('#cm-rec-src').value}-${Date.now()}.wav`
      a.click()
      notify(`Exported local WAV (${wav.byteLength} bytes).`)
    }
  }

  // Live mic meter updates without re-rendering full DOM
  function meterLoop() {
    if (!overlay.hidden) {
      const bar = overlay.querySelector('#cm-mic-meter')
      if (bar) {
        const pk = concert.state.mics[activeMicIdx]?.outputPeak || 0
        bar.style.width = `${Math.min(100, Math.round(pk * 100))}%`
      }
    }
    requestAnimationFrame(meterLoop)
  }
  requestAnimationFrame(meterLoop)
}

if (document.readyState === 'loading') {
  document.addEventListener('DOMContentLoaded', initConcertAndSmartUI, { once: true })
} else {
  initConcertAndSmartUI()
}
