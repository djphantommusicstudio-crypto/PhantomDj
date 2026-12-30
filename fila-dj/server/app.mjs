// DjFila HTTP handler: serves the static web app and guards the developer
// console and update API. No filesystem exposure.

import { existsSync, readFileSync, statSync } from 'node:fs'
import { createHash } from 'node:crypto'
import { createServer } from 'node:http'
import { join, normalize, resolve, sep } from 'node:path'
import { fileURLToPath } from 'node:url'

const __filename = fileURLToPath(import.meta.url)
const __dirname = fileURLToPath(new URL('.', import.meta.url))
const ROOT = join(__dirname, '..')
const WEB = join(ROOT, 'web')
const DIST = join(ROOT, 'dist')

const DOWNLOAD_FILES = [
  { file: 'PHANTOM-Setup-x64.exe', label: 'Windows 10/11 x64 Installer (.exe)', platform: 'Windows x64', hint: 'Build on local Windows PC via scripts/build-windows-x64.ps1' },
  { file: 'PHANTOM-Portable-x64.zip', label: 'Windows 10/11 x64 Portable (.zip)', platform: 'Windows x64', hint: 'Build on local Windows PC via scripts/build-windows-x64.ps1' },
  { file: 'PHANTOM-Windows-x64.sha256', label: 'Windows x64 SHA-256 Checksums', platform: 'Windows x64', hint: 'Generated alongside Windows x64 packages' },
  { file: 'PHANTOM-Windows-x64.json', label: 'Windows x64 Release Metadata', platform: 'Windows x64', hint: 'Generated alongside Windows x64 packages' },
  { file: 'PHANTOM-0.7.0-109-linux-aarch64-musl.tar.gz', label: 'Linux ARM64 Native Build (.tar.gz)', platform: 'Alpine Linux ARM64', hint: 'Built locally via sh scripts/package-linux.sh' },
  { file: 'PHANTOM-0.7.0-109-linux-aarch64-musl.tar.gz.sha256', label: 'Linux ARM64 SHA-256 Checksum', platform: 'Alpine Linux ARM64', hint: 'Generated alongside Linux ARM64 archive' },
  { file: 'PHANTOM-0.7.0-109-arm64-v8a.apk', label: 'Android ARM64 Debug/Local APK (.apk)', platform: 'Android arm64-v8a', hint: 'Build on local x86_64 PC via scripts/build-android-arm64.sh' },
]
const DOWNLOAD_ALLOWLIST = new Set(DOWNLOAD_FILES.map(d => d.file))

function renderDownloadsPage() {
  const meta = readBuildMetadata()
  const rows = DOWNLOAD_FILES.map(item => {
    const full = join(DIST, item.file)
    const present = existsSync(full)
    let detail = item.hint
    let action = '<span class="badge pending">Not built on this host</span>'
    if (present) {
      const sz = statSync(full).size
      const mb = (sz / (1024 * 1024)).toFixed(2)
      const sha = createHash('sha256').update(readFileSync(full)).digest('hex')
      detail = `${mb} MB · SHA-256: <code>${sha.slice(0, 16)}…</code>`
      action = `<a class="btn" href="/downloads/${encodeURIComponent(item.file)}" download>Download</a>`
    }
    return `<tr><td><b>${item.label}</b><div class="sub">${item.platform} · ${detail}</div></td><td>${action}</td></tr>`
  }).join('')
  return `<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>PHANTOM Local Downloads</title><style>
body{margin:0;background:#090B13;color:#F1F3F7;font:14px/1.45 system-ui,sans-serif;padding:20px}
.wrap{max-width:760px;margin:0 auto}.hdr{display:flex;align-items:center;gap:12px;margin-bottom:18px}
.hdr img{width:40px;height:40px}h1{margin:0;font-size:22px;letter-spacing:.08em}h1 b{color:#9B6DFF}
.note{background:#111422;border:1px solid #252B42;border-radius:10px;padding:12px;color:#9099B0;margin-bottom:16px}
table{width:100%;border-collapse:collapse;background:#111422;border:1px solid #252B42;border-radius:10px;overflow:hidden}
td{padding:12px;border-bottom:1px solid #252B42;vertical-align:middle}td:last-child{text-align:right;white-space:nowrap}
.sub{font-size:12px;color:#9099B0;margin-top:2px}.btn{display:inline-block;background:#9B6DFF;color:#090B13;font-weight:700;padding:7px 14px;border-radius:7px;text-decoration:none}
.badge{display:inline-block;padding:5px 10px;border-radius:7px;font-size:12px;font-weight:600;background:#1B2034;color:#9099B0;border:1px solid #252B42}
a.back{color:#9B6DFF;text-decoration:none;font-weight:600;display:inline-block;margin-top:14px}
</style></head><body><div class="wrap">
<div class="hdr"><img src="/assets/Phantom_Emblem.svg" alt="PHANTOM"><div><h1>PHAN<b>TOM</b> Local Builds</h1><div class="sub">${meta.name} ${meta.version} (Build ${meta.build}) · ${meta.tagline}</div></div></div>
<div class="note">Local offline development staging directory (<code>dist/</code>). Only actually verified artifacts present on disk offer download links; unbuilt targets show honest pending status.</div>
<table>${rows}</table>
<a class="back" href="/">← Back to PHANTOM Studio Preview</a>
</div></body></html>`
}

function readBuildMetadata() {
  let version = '0.7.0'
  let build = 109
  try {
    const cmake = readFileSync(join(ROOT, 'native_app', 'CMakeLists.txt'), 'utf8')
    const vm = cmake.match(/project\([^)]*VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)/i)
    if (vm) version = vm[1]
  } catch {}
  try {
    const manifest = readFileSync(join(ROOT, 'native_app', 'android', 'AndroidManifest.xml'), 'utf8')
    const bm = manifest.match(/android:versionCode="(\d+)"/)
    if (bm) build = Number(bm[1])
  } catch {}
  return { name: 'PHANTOM', tagline: 'Command the Sound.', version, build }
}

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.webmanifest': 'application/manifest+json; charset=utf-8',
  '.png': 'image/png',
  '.svg': 'image/svg+xml',
  '.ico': 'image/x-icon',
  '.exe': 'application/vnd.microsoft.portable-executable',
  '.zip': 'application/zip',
  '.gz': 'application/gzip',
  '.apk': 'application/vnd.android.package-archive',
  '.sha256': 'text/plain; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
}

const STATIC = new Map([
  ['/studio.js', 'studio.js'],
  ['/screen.js', 'screen.js'],
  ['/analysis.js', 'analysis.js'],
  ['/library.js', 'library.js'],
  ['/midi.js', 'midi.js'],
  ['/sfx.js', 'sfx.js'],
  ['/master.js', 'master.js'],
  ['/keylock.js', 'keylock.js'],
  ['/sw.js', 'sw.js'],
  ['/style.css', 'style.css'],
  ['/performance-ui.css', 'performance-ui.css'],
  ['/performance-ui.js', 'performance-ui.js'],
  ['/smart-engine.js', 'smart-engine.js'],
  ['/mic-worklet.js', 'mic-worklet.js'],
  ['/concert-engine.js', 'concert-engine.js'],
  ['/concert-ui.css', 'concert-ui.css'],
  ['/concert-ui.js', 'concert-ui.js'],
  ['/manifest.webmanifest', 'manifest.webmanifest'],
  ['/assets/djfila-logo.png', 'assets/djfila-logo.png'],
  ['/assets/Phantom_Logo.svg', 'assets/Phantom_Logo.svg'],
  ['/assets/Phantom_Logo.png', 'assets/Phantom_Logo.png'],
  ['/assets/Phantom_App_Icon.png', 'assets/Phantom_App_Icon.png'],
  ['/assets/Phantom_Emblem.svg', 'assets/Phantom_Emblem.svg'],
  ['/assets/Phantom_Emblem.png', 'assets/Phantom_Emblem.png'],
  ['/assets/Phantom_Monochrome.svg', 'assets/Phantom_Monochrome.svg'],
])

const PAGE_ROUTES = new Set(['/', '/studio', '/studio/', '/studio.html'])

export function handler(req, res) {
  const rawUrl = String(req.url || '/')
  const method = String(req.method || 'GET').toUpperCase()

  let path
  try {
    path = decodeURIComponent(rawUrl.split('?')[0])
  } catch {
    res.writeHead(400)
    res.end()
    return
  }
  if (!path.startsWith('/')) path = '/' + path

  // Protected developer console.
  if (path === '/developer' || path.startsWith('/developer/')) {
    res.writeHead(401)
    res.end()
    return
  }

  // Local build metadata endpoint (no external services or filesystem exposure).
  if (path === '/api/meta') {
    if (method !== 'GET') {
      res.writeHead(405)
      res.end()
      return
    }
    const meta = readBuildMetadata()
    res.setHeader('Content-Type', 'application/json; charset=utf-8')
    res.setHeader('Cache-Control', 'no-store')
    res.writeHead(200)
    res.end(JSON.stringify(meta))
    return
  }

  // Update API — no real releases are published.
  if (path.startsWith('/api/updates/')) {
    if (method !== 'GET') {
      res.writeHead(405)
      res.end()
      return
    }
    res.writeHead(404)
    res.end()
    return
  }

  const normalized = normalize(path)
  if (normalized.startsWith('..') || normalized.includes('..' + sep)) {
    res.writeHead(404)
    res.end()
    return
  }

  if (path === '/downloads' || path === '/releases') {
    res.setHeader('Content-Type', MIME['.html'])
    res.setHeader('Cache-Control', 'no-store')
    res.writeHead(200)
    res.end(renderDownloadsPage())
    return
  }

  if (path.startsWith('/downloads/')) {
    const file = path.slice('/downloads/'.length)
    if (!DOWNLOAD_ALLOWLIST.has(file)) {
      res.writeHead(404)
      res.end()
      return
    }
    serve(res, join(DIST, file))
    return
  }

  if (PAGE_ROUTES.has(path)) {
    const meta = readBuildMetadata()
    let html
    try {
      html = readFileSync(join(WEB, 'studio.html'), 'utf8')
    } catch {
      res.writeHead(404)
      res.end()
      return
    }
    const label = `${meta.name} ${meta.version} (Build ${meta.build}) · ${meta.tagline}`
    html = html.replaceAll('__PHANTOM_VERSION__', label)
    res.setHeader('Content-Type', MIME['.html'])
    res.setHeader('Cache-Control', 'no-store')
    res.writeHead(200)
    res.end(html)
    return
  }

  if (path === '/favicon.ico') {
    res.writeHead(204)
    res.end()
    return
  }

  const rel = STATIC.get(path)
  if (rel) {
    serve(res, join(WEB, rel))
    return
  }

  res.writeHead(404)
  res.end()
}

function serve(res, file) {
  let body
  try {
    body = readFileSync(file)
  } catch {
    res.writeHead(404)
    res.end()
    return
  }
  const dot = file.lastIndexOf('.')
  const ext = dot >= 0 ? file.slice(dot).toLowerCase() : ''
  res.setHeader('Content-Type', MIME[ext] || 'application/octet-stream')
  res.setHeader('Cache-Control', 'no-store')
  res.writeHead(200)
  res.end(body)
}

if (process.argv[1] && resolve(process.argv[1]) === __filename) {
  const port = Number(process.env.PORT) || 3000
  const host = '127.0.0.1'
  createServer(handler).listen(port, host, () => {
    console.log(`DjFila listening on http://${host}:${port}`)
  })
}

export default handler
