// DjFila local library: tracks and sessions persisted to localStorage (with
// in-memory fallback for Node tests), and optional offline audio copies in IndexedDB.

const memory = new Map()

function storageGet(key) {
  try {
    if (typeof localStorage !== 'undefined') return localStorage.getItem(key)
  } catch {}
  return memory.has(key) ? memory.get(key) : null
}

function storageSet(key, val) {
  try {
    if (typeof localStorage !== 'undefined') { localStorage.setItem(key, val); return }
  } catch {}
  memory.set(key, val)
}

const TRACK_KEY = 'djfila.library.v1'
const SESSION_KEY = 'djfila.session.v1'
const IDB_NAME = 'djfila-audio-v1'
const IDB_STORE = 'audio'

function openAudioDb() {
  if (typeof indexedDB === 'undefined') return Promise.resolve(null)
  return new Promise((resolve, reject) => {
    const req = indexedDB.open(IDB_NAME, 1)
    req.onupgradeneeded = () => {
      if (!req.result.objectStoreNames.contains(IDB_STORE)) {
        req.result.createObjectStore(IDB_STORE)
      }
    }
    req.onsuccess = () => resolve(req.result)
    req.onerror = () => reject(req.error)
  })
}

async function idbPut(id, file) {
  const db = await openAudioDb()
  if (!db) return false
  return new Promise((resolve, reject) => {
    const tx = db.transaction(IDB_STORE, 'readwrite')
    tx.objectStore(IDB_STORE).put(file, id)
    tx.oncomplete = () => { db.close(); resolve(true) }
    tx.onerror = () => { db.close(); reject(tx.error) }
  })
}

async function idbGet(id) {
  const db = await openAudioDb()
  if (!db) return null
  return new Promise((resolve, reject) => {
    const tx = db.transaction(IDB_STORE, 'readonly')
    const req = tx.objectStore(IDB_STORE).get(id)
    req.onsuccess = () => { db.close(); resolve(req.result || null) }
    req.onerror = () => { db.close(); reject(req.error) }
  })
}

async function idbDelete(id) {
  const db = await openAudioDb()
  if (!db) return
  return new Promise(resolve => {
    const tx = db.transaction(IDB_STORE, 'readwrite')
    tx.objectStore(IDB_STORE).delete(id)
    tx.oncomplete = tx.onerror = () => { db.close(); resolve() }
  })
}

export function trackKey(name, size, mtime) {
  let h = 2166136261
  const s = String(name) + ':' + String(size) + ':' + String(mtime)
  for (let i = 0; i < s.length; i++) {
    h ^= s.charCodeAt(i)
    h = Math.imul(h, 16777619)
  }
  return 'trk_' + (h >>> 0).toString(36)
}

export function filterTracks(tracks, q, filter = 'all') {
  let list = (tracks || []).slice()
  if (filter === 'favorite') list = list.filter(t => t.favorite)
  else if (filter === 'offline') list = list.filter(t => t.storedOffline)
  const query = String(q || '').trim().toLowerCase()
  if (!query) return list
  return list.filter(t => {
    const name = String(t.name || '').toLowerCase()
    const bpm = t.bpm != null ? String(t.bpm) : ''
    const key = String((t.camelot || '') + ' ' + (t.key || '')).toLowerCase()
    return name.includes(query) || bpm.includes(query) || key.includes(query)
  })
}

export function createLocalLibrary() {
  function readAll() {
    try {
      const raw = storageGet(TRACK_KEY)
      return raw ? JSON.parse(raw) : []
    } catch { return [] }
  }
  function writeAll(list) {
    storageSet(TRACK_KEY, JSON.stringify(list))
  }

  return {
    async listTracks() {
      return readAll()
    },

    async getTrack(id) {
      return readAll().find(t => t.id === id) || null
    },

    async saveTrack(track) {
      const list = readAll()
      const i = list.findIndex(t => t.id === track.id)
      const now = Date.now()
      if (i >= 0) list[i] = { ...list[i], ...track, updatedAt: now }
      else list.push({ ...track, updatedAt: now, createdAt: now })
      writeAll(list)
      return track
    },

    async deleteTrack(id) {
      writeAll(readAll().filter(t => t.id !== id))
      try { await idbDelete(id) } catch {}
    },

    async markPlayed(id) {
      const list = readAll()
      const t = list.find(x => x.id === id)
      if (t) { t.lastPlayed = Date.now(); writeAll(list) }
    },

    async toggleFavorite(id) {
      const list = readAll()
      const t = list.find(x => x.id === id)
      if (t) { t.favorite = !t.favorite; writeAll(list) }
    },

    async saveSession(s) {
      storageSet(SESSION_KEY, JSON.stringify(s))
    },

    async loadSession() {
      try {
        const raw = storageGet(SESSION_KEY)
        return raw ? JSON.parse(raw) : null
      } catch { return null }
    },

    async storeAudioCopy(id, file) {
      if (!file || typeof file !== 'object') return false
      try {
        return await idbPut(id, file)
      } catch {
        return false
      }
    },

    async loadAudioCopy(id) {
      try {
        return await idbGet(id)
      } catch {
        return null
      }
    },

    async storageEstimate() {
      try {
        if (typeof navigator !== 'undefined' && navigator.storage && navigator.storage.estimate) {
          return await navigator.storage.estimate()
        }
      } catch {}
      return { usage: 0, quota: 0 }
    },
  }
}

export default createLocalLibrary
