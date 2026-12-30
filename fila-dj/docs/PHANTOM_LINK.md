# PHANTOM — Native Architecture & Phantom Link Protocol (`0.7.0`, Build 109)

> **PHANTOM — Command the Sound.**
> - Main application: **PHANTOM**
> - Native C++20 audio engine: **Phantom Core** (`libdjfila_audio` / CMake alias `phantom_core`)
> - Digital signal processing: **Quantum DSP**
> - Local device connectivity: **Phantom Link**
> - Audio effects: **Phantom FX**
> - Mobile edition: **Phantom Mobile**

## 1. Pre-Implementation Audit & Compatibility Preservation

Before implementing Phantom Link, an inspection of the prior DjFila `0.6.0` codebase identified:
- `StudioBackend` only bound an unused ephemeral `QUdpSocket` (`linkSocket_`) returning its local port in `linkState()`.
- `native_app/qml/components/LinkPanel.qml` was a 22-line static popup with no discovery, pairing, encryption, controller routing, or telemetry.
- No mDNS/DNS-SD responder, cryptographic device identity, session key exchange, deck ownership arbitration, remote jog scratching, or remote library browse existed.

Backward compatibility preserved during the `DjFila -> PHANTOM` migration:
- Android application package ID remains `org.filadj.studio` (`android:label="PHANTOM"`, `versionCode="109"`, `versionName="0.7.0"`).
- Existing SQLite database (`djfila_smart.sqlite`) and `QSettings("DjFila", "Studio")` paths are preserved via `setApplicationName("DjFila")` + `setApplicationDisplayName("PHANTOM")`, keeping all existing libraries (`library_v1`), cues, play history (`performance_v1`), smart playlists (`smart_playlists_v1`), smart analysis (`smart_analysis`), and Concert Scenes (`concert_scenes_v1`) intact.
- Additive SQLite tables store Phantom Link state: `phantom_link_identity_v1` and `phantom_link_trusted_v1`.
- Zero cloud services, external auth, STUN/TURN, or internet dependencies are used anywhere.

## 2. Phantom Link Protocol & Cryptography

All cryptographic primitives are implemented using **OpenSSL 3.5 EVP (`libcrypto`)** in `native/include/djfila/phantom_link_crypto.hpp` and `native/src/phantom_link_crypto.cpp`. No custom encryption algorithms or hardcoded keys exist.

### Identity & Handshake
1. **Unique Device Identity:** Each installation generates a persistent **Ed25519** key pair (`EVP_PKEY_ED25519`) stored locally in `phantom_link_identity_v1`. Its SHA-256 digest forms the `deviceId` and 16-hex short verification fingerprint (`XXXX-XXXX-XXXX-XXXX`).
2. **Ephemeral Forward-Secret Key Exchange:** Every session generates fresh **X25519** key pairs (`EVP_PKEY_X25519`) and 128-bit CSPRNG nonces (`RAND_bytes`) on both Host and Controller.
3. **Authenticated Transcript:** Both sides sign `"PHANTOM-LINK-V1" || hostPubEd || clientPubEd || hostEphX || clientEphX || hostNonce || clientNonce || mode` with their Ed25519 private keys. Clients connecting via QR or a pinned host verify the host's Ed25519 fingerprint before completing authentication.
4. **Expiring Pairing PIN & Rate Limiting:** New devices authenticate using `HMAC-SHA256(HKDF-SHA256(pin, hostNonce || clientNonce, "phantom-link-pin-v1"), transcript)` verified in constant time (`CRYPTO_memcmp`). PINs expire after `120s`. `PinRateLimiter` enforces a `60s` lockout after `5` failed PIN attempts per source IP.
5. **Trusted Devices & Revocation:** Authorized devices are stored in `phantom_link_trusted_v1` and reconnect using their Ed25519 identity without re-entering a PIN. Revoking a device (`linkRevokeDevice`) immediately disconnects its active session and persists `revoked = 1`, rejecting all future reconnects.

### Authenticated Transport & Anti-Replay
- **HKDF-SHA256** (`EVP_KDF` `HKDF`) derives four independent 256-bit keys and 96-bit base IVs from the X25519 shared secret (`tcpC2H`, `tcpH2C`, `udpC2H`, `udpH2C`).
- **AES-256-GCM** (`EVP_aes_256_gcm`) encrypts every post-handshake TCP and UDP packet using a 20-byte AAD header (`'P','L', ver=1, msgType, sessionId, seq64, payloadLen`) and a 16-byte authentication tag, with nonce `baseIv XOR (0 || be64(seq))`.
- **Anti-Replay:** TCP enforces strictly increasing `seq > lastSeq` (`ReplayWindow::acceptStrict`). UDP uses a 64-packet sliding bitmask (`ReplayWindow::accept`), and continuous jog/mixer events additionally reject stale out-of-order monotonic `gestureTsUs` timestamps.

### Threading & Fail-Safe Architecture
- `PhantomLinkWorker` runs on a dedicated `QThread` (`PhantomLinkNet`), completely separated from the real-time audio callback (`EngineAudioIoDevice::readData()`) and the UI thread.
- **Discovery:** RFC 6762/6763 mDNS/DNS-SD (`_phantomlink._tcp.local` on `224.0.0.251:5353`) + LAN UDP broadcast fallback (`47892`) + Manual IP:Port entry + standards-compliant ISO/IEC 18004 QR code (`QrMatrix::encode`, `phantomlink://v1?ip=...&port=...&udp=...&fp=...&pin=...&exp=...&name=...`).
- **Modes & Ownership:** Supports `Standalone`, `RemoteController` (Decks A–D), `ExtendedDeck` (Host A/B, Mobile C/D), and `Collaborative` (multi-controller with per-device deck bitmasks `0x0..0xF`, `allowMixer`, `allowLibrary`, `allowTransfer`). Conflicting deck commands are rejected with `ERR_DECK_OWNED`.
- **Jog-Wheel Scratching & Disconnect Safety:** Remote jog gestures drive native `AudioEngine::setDeckScratch` (real forward/reverse playback position + Slip Mode) and pitch bend. A `150 ms` watchdog and TCP disconnect handler immediately release active remote scratches while preserving Slip Mode, keeping host playback uninterrupted, and leaving other connected controllers operational.
- **Authorized Local Library & File Transfer:** Remote browse/search returns catalog metadata without duplicating the library. Remote track loads and optional chunked encrypted file transfers strictly validate that the requested path is registered in the host's SQLite `library_v1` catalog (blocking path traversal such as `/etc/passwd`) and verify SHA-256 integrity on receipt.

## 3. Verified Test Results vs. Unverified Physical Hardware

### Verified Automated Tests (Loopback & Synthetic on Alpine Linux ARM64)
- **OpenSSL Crypto & ISO QR (`djfila_audio_signal_suite`):** Verified Ed25519 keygen/sign/verify, X25519 ECDH, HKDF-SHA256, AES-256-GCM seal/open + AAD/tag tamper rejection, TCP/UDP replay windows, 5-attempt PIN lockout, latency/jitter percentiles, and ISO/IEC 18004 `41×41` QR matrix generation.
- **Phantom Link Integration (`djfila_phantom_link` — 6/6 passed, loopback):**
  - QR URI parsing, host fingerprint mismatch abort, 5-failure `RATE_LIMITED` lockout, and immediate `REVOKED` disconnect + reconnect rejection.
  - Explicit host approval queue + Collaborative mode with 2 simultaneous controllers enforcing Decks A/B vs. C/D ownership (`ERR_DECK_OWNED`, `ERR_MIXER_DENIED`) and graceful survival when one controller disconnects.
  - Real native reverse playhead movement during UDP jog scratching, stale timestamp rejection, abrupt disconnect scratch safe-release with Slip Mode + uninterrupted playback (`hostEditConflicts = 0`), and zero-PIN trusted Ed25519 reconnect.
  - Authorized remote library search, remote deck load, path-traversal `/etc/passwd` rejection (`TRANSFER_DENIED`), and SHA-256 verified encrypted file transfer.
  - **Measured Loopback Latency (`127.0.0.1`):** `median = 3.027 ms`, `P95 = 5.733 ms`, `P99 = 5.733 ms`, `jitter = 1.06 ms`, `loss = 0%`, `quality = Excellent`, `hostEditConflicts = 0`.
- **Qt Integration (`djfila_qt_integration` — 10/10 passed):** Verified `AppRoot.qml` including `PhantomLink.qml` loads with zero QML warnings, alongside lock-free live DSP edits, 8-pad soundboard, SQLite Concert Scenes, Automix, and library relinking.
- **Media & Web Regression:** `djfila_media` (8 codecs), `npm test` (9/9), `npm run test:dom` (2/2), and `npm run test:smart` (4/4) all passed.

### Known Limitations & Unverified Physical Scenarios
- **Physical cross-device testing not performed here:** Real PC-to-Android Wi-Fi, internet-disabled router multicast isolation, mobile hotspot, USB tethering, Wi-Fi Direct, and live multi-hour physical wireless latency/jitter remain unverified in this single-host Alpine PRoot container. Loopback latency (`3.03 ms` median) must not be conflated with physical wireless latency.
- **Android APK not generated here:** JDK 17, CMake, Ninja, and ADB are installed, but Android SDK, NDK, Gradle, and Qt 6.8 Android ARM64/ARMv7 kits are absent on this Alpine Linux host. `native_app/CMakePresets.json` (`android-arm64`) and `native_app/android/AndroidManifest.xml` are prepared for local compilation on a host with the Android NDK + Qt Android kit.
- **Camera QR scanner on desktop/Android:** `PhantomLink.qml` renders a genuinely scannable QR code on Host and parses pasted/scanned `phantomlink://v1?...` URIs on Client; live camera barcode decoding (e.g. ZXing/QtMultimedia camera frame hook) requires an Android/desktop camera build with physical camera access.
