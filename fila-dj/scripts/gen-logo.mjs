// Generates a small branded DjFila logo PNG (256x256 RGBA).
import { deflateSync } from 'node:zlib'
import { writeFileSync, mkdirSync } from 'node:fs'
import { dirname } from 'node:path'
import { fileURLToPath } from 'node:url'

const W = 256, H = 256
const px = new Uint8Array(W * H * 4)

function setPx(x, y, r, g, b, a) {
  if (x < 0 || y < 0 || x >= W || y >= H) return
  const i = (y * W + x) * 4
  px[i] = r; px[i + 1] = g; px[i + 2] = b; px[i + 3] = a
}

const cx = W / 2, cy = H / 2
const R = 96        // outer record radius
const centerR = 30  // label radius

for (let y = 0; y < H; y++) {
  for (let x = 0; x < W; x++) {
    const dx = x - cx, dy = y - cy
    const d = Math.hypot(dx, dy)
    // background
    setPx(x, y, 10, 14, 20, 255)
    if (d > R + 2) continue
    // vinyl body (dark with subtle grooves)
    if (d <= R) setPx(x, y, 22, 26, 34, 255)
    // grooves
    if (d > centerR + 8 && d < R - 6) {
      const groove = Math.round(d / 6) % 2 === 0
      if (groove) setPx(x, y, 30, 35, 45, 255)
    }
    // cyan ring (brand)
    if (d > R - 12 && d <= R) setPx(x, y, 32, 216, 255, 255)
    // center label
    if (d <= centerR) setPx(x, y, 16, 22, 32, 255)
    // label ring
    if (d > centerR - 4 && d <= centerR) setPx(x, y, 32, 216, 255, 255)
    // spindle hole
    if (d <= 7) setPx(x, y, 8, 10, 14, 255)
  }
}

// Text-ish "F" mark on the label (simple block pixels).
const letters = [
  '1111', '1000', '1111', '1000', '1000', '1000', '1000'
]
const lx = cx - 18, ly = cy - 18
for (let r = 0; r < letters.length; r++) {
  for (let c = 0; c < letters[r].length; c++) {
    if (letters[r][c] === '1') {
      for (let dy = 0; dy < 4; dy++)
        for (let dx = 0; dx < 4; dx++)
          setPx(lx + c * 5 + dx, ly + r * 5 + dy, 32, 216, 255, 255)
    }
  }
}

function crc32(buf) {
  let c = ~0
  for (let i = 0; i < buf.length; i++) {
    c ^= buf[i]
    for (let k = 0; k < 8; k++) c = (c >>> 1) ^ (0xEDB88320 & -(c & 1))
  }
  return (~c) >>> 0
}

function chunk(type, data) {
  const len = Buffer.alloc(4)
  len.writeUInt32BE(data.length)
  const typeBuf = Buffer.from(type, 'ascii')
  const crcBuf = Buffer.alloc(4)
  crcBuf.writeUInt32BE(crc32(Buffer.concat([typeBuf, data])))
  return Buffer.concat([len, typeBuf, data, crcBuf])
}

// Raw scanlines with filter byte 0 per row.
const raw = Buffer.alloc(H * (1 + W * 4))
for (let y = 0; y < H; y++) {
  const rowStart = y * (1 + W * 4)
  raw[rowStart] = 0
  Buffer.from(px.buffer, y * W * 4, W * 4).copy(raw, rowStart + 1)
}

const ihdr = Buffer.alloc(13)
ihdr.writeUInt32BE(W, 0)
ihdr.writeUInt32BE(H, 4)
ihdr[8] = 8   // bit depth
ihdr[9] = 6   // color type RGBA
ihdr[10] = 0
ihdr[11] = 0
ihdr[12] = 0

const png = Buffer.concat([
  Buffer.from([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A]),
  chunk('IHDR', ihdr),
  chunk('IDAT', deflateSync(raw, { level: 9 })),
  chunk('IEND', Buffer.alloc(0)),
])

const here = dirname(fileURLToPath(import.meta.url))
const out = here + '/../web/assets/djfila-logo.png'
mkdirSync(dirname(out), { recursive: true })
writeFileSync(out, png)
console.log('wrote', out, png.length, 'bytes')
