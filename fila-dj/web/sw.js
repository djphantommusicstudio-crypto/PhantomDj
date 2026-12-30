// PHANTOM offline-first local development service worker.
// Cache invalidation ONLY deletes old CacheStorage shells — IndexedDB tracks,
// cue points, playlists, and localStorage user preferences are never touched.
const CACHE_NAME = 'phantom-studio-v11'
const APP_SHELL = [
  '/',
  '/studio',
  '/style.css',
  '/performance-ui.css',
  '/concert-ui.css',
  '/studio.js',
  '/performance-ui.js',
  '/concert-ui.js',
  '/smart-engine.js',
  '/concert-engine.js',
  '/mic-worklet.js',
  '/screen.js',
  '/analysis.js',
  '/master.js',
  '/keylock.js',
  '/library.js',
  '/midi.js',
  '/sfx.js',
  '/manifest.webmanifest',
  '/assets/Phantom_Emblem.svg',
  '/assets/Phantom_Emblem.png',
  '/assets/Phantom_Logo.svg',
  '/assets/Phantom_App_Icon.png',
]

self.addEventListener('install', event => {
  event.waitUntil(
    caches.open(CACHE_NAME).then(cache => cache.addAll(APP_SHELL)).then(() => self.skipWaiting())
  )
})

self.addEventListener('activate', event => {
  event.waitUntil(
    caches.keys()
      .then(keys => Promise.all(
        keys
          .filter(k => (k.startsWith('djfila-studio-') || k.startsWith('phantom-studio-')) && k !== CACHE_NAME)
          .map(k => caches.delete(k))
      ))
      .then(() => self.clients.claim())
  )
})

self.addEventListener('fetch', event => {
  const req = event.request
  if (req.method !== 'GET') return
  const url = new URL(req.url)
  if (url.origin !== self.location.origin) return
  if (url.pathname.startsWith('/api/') || url.pathname.startsWith('/developer') || url.pathname.startsWith('/apk/')) return

  // Network-first so local preview updates appear immediately, falling back to cache offline.
  event.respondWith(
    fetch(req, { cache: 'no-store' })
      .then(res => {
        if (res && res.ok) {
          const copy = res.clone()
          caches.open(CACHE_NAME).then(cache => cache.put(req, copy)).catch(() => {})
        }
        return res
      })
      .catch(() => caches.match(req).then(cached => cached || (req.mode === 'navigate' ? caches.match('/studio') : Response.error())))
  )
})
