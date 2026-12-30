// DjFila release manifest validation: RSA signature verification plus field
// checks. No releases are actually published; this guards the update API.

import { verify } from 'node:crypto'

const HEX64 = /^[0-9a-f]{64}$/i
const APP_ID = 'org.filadj.studio'

export function validate(raw, sigB64, publicKey, origin, channel, cert) {
  const sig = Buffer.from(sigB64, 'base64')
  const ok = verify('sha256', raw, publicKey, sig)
  if (!ok) throw new Error('invalid signature')

  const m = JSON.parse(raw.toString('utf8'))

  if (m.schemaVersion !== 1) throw new Error('schemaVersion')
  if (m.applicationId !== APP_ID) throw new Error('applicationId')
  if (m.platform !== 'android') throw new Error('platform')
  if (m.channel !== channel) throw new Error('channel')

  if (!Number.isInteger(m.versionCode) || m.versionCode <= 0) throw new Error('versionCode')
  if (!Number.isInteger(m.minimumAndroidVersion) || m.minimumAndroidVersion < 1) throw new Error('minimumAndroidVersion')
  if (!Number.isInteger(m.minimumSupportedVersionCode) || m.minimumSupportedVersionCode > m.versionCode) throw new Error('minimumSupportedVersionCode')

  if (typeof m.versionName !== 'string' || !m.versionName) throw new Error('versionName')
  if (typeof m.releaseNotes !== 'string') throw new Error('releaseNotes')
  if (typeof m.mandatoryUpdate !== 'boolean') throw new Error('mandatoryUpdate')
  if (typeof m.fileSize !== 'number' || !Number.isFinite(m.fileSize) || m.fileSize < 0) throw new Error('fileSize')

  if (!HEX64.test(m.sha256)) throw new Error('sha256')
  if (typeof m.signingCertificateFingerprint !== 'string' || !HEX64.test(m.signingCertificateFingerprint)) throw new Error('fingerprint')
  if (m.signingCertificateFingerprint !== cert) throw new Error('fingerprint mismatch')

  if (typeof m.downloadUrl !== 'string' || !m.downloadUrl.startsWith('https://')) throw new Error('downloadUrl')
  let urlOrigin
  try { urlOrigin = new URL(m.downloadUrl).origin } catch { throw new Error('downloadUrl') }
  if (urlOrigin !== origin) throw new Error('downloadUrl origin')

  if (Number.isNaN(Date.parse(m.releaseDate))) throw new Error('releaseDate')

  return m
}

export default validate
