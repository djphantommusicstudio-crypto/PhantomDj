// DjFila MIDI controller mapping.

export function midiMessageKey(status, data1, data2) {
  const chan = (status & 0x0f) + 1
  return status.toString(16) + ':' + chan + ':' + data1
}

export function createMidiController({ onControl, onStatus }) {
  const mappings = {}

  return {
    map(midiKey, target) {
      mappings[midiKey] = target
    },

    getMappings() {
      return { ...mappings }
    },

    exportProfile() {
      return JSON.stringify(mappings)
    },

    importProfile(json) {
      try {
        const obj = JSON.parse(json)
        if (obj && typeof obj === 'object') {
          Object.assign(mappings, obj)
          return Object.keys(obj).length
        }
      } catch {}
      return 0
    },

    async connect() {
      if (typeof navigator !== 'undefined' && navigator.requestMIDIAccess) {
        try {
          const access = await navigator.requestMIDIAccess()
          for (const input of access.inputs.values()) {
            input.onmidimessage = e => {
              const data = e.data || []
              const status = data[0]
              const d1 = data[1]
              const d2 = data[2]
              const key = midiMessageKey(status, d1, d2)
              const target = mappings[key]
              if (target && onControl) {
                onControl(target, (d2 ?? 0) / 127)
              } else if (onStatus) {
                onStatus('MIDI: ' + key)
              }
            }
          }
          if (onStatus) onStatus('MIDI connected')
        } catch {
          if (onStatus) onStatus('MIDI unavailable')
        }
      } else {
        if (onStatus) onStatus('MIDI not supported')
      }
    },
  }
}

export default createMidiController
