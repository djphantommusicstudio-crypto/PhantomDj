#include "djfila/phantom_link_crypto.hpp"

#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace djfila {

namespace {

struct EvpPkeyDeleter { void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); } };
struct EvpPkeyCtxDeleter { void operator()(EVP_PKEY_CTX* p) const { EVP_PKEY_CTX_free(p); } };
struct EvpMdCtxDeleter { void operator()(EVP_MD_CTX* p) const { EVP_MD_CTX_free(p); } };
struct EvpCipherCtxDeleter { void operator()(EVP_CIPHER_CTX* p) const { EVP_CIPHER_CTX_free(p); } };
struct EvpKdfDeleter { void operator()(EVP_KDF* p) const { EVP_KDF_free(p); } };
struct EvpKdfCtxDeleter { void operator()(EVP_KDF_CTX* p) const { EVP_KDF_CTX_free(p); } };

using EvpPkeyPtr = std::unique_ptr<EVP_PKEY, EvpPkeyDeleter>;
using EvpPkeyCtxPtr = std::unique_ptr<EVP_PKEY_CTX, EvpPkeyCtxDeleter>;
using EvpMdCtxPtr = std::unique_ptr<EVP_MD_CTX, EvpMdCtxDeleter>;
using EvpCipherCtxPtr = std::unique_ptr<EVP_CIPHER_CTX, EvpCipherCtxDeleter>;
using EvpKdfPtr = std::unique_ptr<EVP_KDF, EvpKdfDeleter>;
using EvpKdfCtxPtr = std::unique_ptr<EVP_KDF_CTX, EvpKdfCtxDeleter>;

bool hkdfSha256(const std::uint8_t* ikm, std::size_t ikmLen,
                const std::uint8_t* salt, std::size_t saltLen,
                const char* info,
                std::uint8_t* out, std::size_t outLen) {
  EvpKdfPtr kdf(EVP_KDF_fetch(nullptr, "HKDF", nullptr));
  if (!kdf) return false;
  EvpKdfCtxPtr ctx(EVP_KDF_CTX_new(kdf.get()));
  if (!ctx) return false;

  OSSL_PARAM params[5];
  int idx = 0;
  char digestName[] = "SHA256";
  params[idx++] = OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digestName, 0);
  params[idx++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, const_cast<std::uint8_t*>(ikm), ikmLen);
  if (salt && saltLen > 0) {
    params[idx++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, const_cast<std::uint8_t*>(salt), saltLen);
  }
  if (info) {
    params[idx++] = OSSL_PARAM_construct_octet_string(
        OSSL_KDF_PARAM_INFO, const_cast<char*>(info), std::strlen(info));
  }
  params[idx++] = OSSL_PARAM_construct_end();
  return EVP_KDF_derive(ctx.get(), out, outLen, params) == 1;
}

void writeBe32(std::uint8_t* dst, std::uint32_t v) noexcept {
  dst[0] = static_cast<std::uint8_t>((v >> 24) & 0xff);
  dst[1] = static_cast<std::uint8_t>((v >> 16) & 0xff);
  dst[2] = static_cast<std::uint8_t>((v >> 8) & 0xff);
  dst[3] = static_cast<std::uint8_t>(v & 0xff);
}

void writeBe64(std::uint8_t* dst, std::uint64_t v) noexcept {
  for (int i = 0; i < 8; ++i) {
    dst[i] = static_cast<std::uint8_t>((v >> (56 - i * 8)) & 0xff);
  }
}

std::uint32_t readBe32(const std::uint8_t* src) noexcept {
  return (static_cast<std::uint32_t>(src[0]) << 24) |
         (static_cast<std::uint32_t>(src[1]) << 16) |
         (static_cast<std::uint32_t>(src[2]) << 8) |
         static_cast<std::uint32_t>(src[3]);
}

std::uint64_t readBe64(const std::uint8_t* src) noexcept {
  std::uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v = (v << 8) | src[i];
  return v;
}

void buildNonce(const std::array<std::uint8_t, 12>& baseIv,
                std::uint64_t seq,
                std::array<std::uint8_t, 12>& nonceOut) noexcept {
  nonceOut = baseIv;
  std::uint8_t seqBytes[8];
  writeBe64(seqBytes, seq);
  for (int i = 0; i < 8; ++i) nonceOut[4 + i] ^= seqBytes[i];
}

} // namespace

bool randomBytes(std::uint8_t* out, std::size_t len) {
  if (!out || len == 0) return false;
  return RAND_bytes(out, static_cast<int>(len)) == 1;
}

std::string generatePairingPin() {
  std::uint32_t v = 0;
  if (!randomBytes(reinterpret_cast<std::uint8_t*>(&v), sizeof(v))) {
    return "000000";
  }
  const std::uint32_t pin = v % 1000000u;
  char buf[8];
  std::snprintf(buf, sizeof(buf), "%06u", pin);
  return std::string(buf);
}

std::array<std::uint8_t, 32> sha256(const std::uint8_t* data, std::size_t len) {
  std::array<std::uint8_t, 32> out{};
  EvpMdCtxPtr ctx(EVP_MD_CTX_new());
  if (!ctx) return out;
  unsigned int outLen = 0;
  if (EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) == 1 &&
      (len == 0 || EVP_DigestUpdate(ctx.get(), data, len) == 1)) {
    EVP_DigestFinal_ex(ctx.get(), out.data(), &outLen);
  }
  return out;
}

bool computePinMac(const std::string& pin,
                   const std::uint8_t* salt,
                   std::size_t saltLen,
                   const std::uint8_t* transcript,
                   std::size_t transcriptLen,
                   std::array<std::uint8_t, 32>& macOut) {
  std::array<std::uint8_t, 32> pinKey{};
  if (!hkdfSha256(reinterpret_cast<const std::uint8_t*>(pin.data()), pin.size(),
                  salt, saltLen, "phantom-link-pin-v1",
                  pinKey.data(), pinKey.size())) {
    return false;
  }
  unsigned int outLen = 0;
  const auto* res = HMAC(EVP_sha256(),
                         pinKey.data(), static_cast<int>(pinKey.size()),
                         transcript, transcriptLen,
                         macOut.data(), &outLen);
  OPENSSL_cleanse(pinKey.data(), pinKey.size());
  return res != nullptr && outLen == 32;
}

bool constantTimeEqual(const std::uint8_t* a, const std::uint8_t* b, std::size_t len) {
  if (!a || !b) return false;
  return CRYPTO_memcmp(a, b, len) == 0;
}

std::string toHex(const std::uint8_t* data, std::size_t len) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(len * 2);
  for (std::size_t i = 0; i < len; ++i) {
    out.push_back(kHex[(data[i] >> 4) & 0x0f]);
    out.push_back(kHex[data[i] & 0x0f]);
  }
  return out;
}

bool fromHex(const std::string& hex, std::uint8_t* out, std::size_t outLen) {
  if (hex.size() != outLen * 2) return false;
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
  };
  for (std::size_t i = 0; i < outLen; ++i) {
    const int hi = nib(hex[2 * i]);
    const int lo = nib(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
  }
  return true;
}

// ============================================================================
// DeviceIdentity (Ed25519)
// ============================================================================
bool DeviceIdentity::valid() const noexcept {
  for (auto b : pubKey) if (b != 0) return true;
  return false;
}

DeviceIdentity DeviceIdentity::generate() {
  DeviceIdentity id;
  EvpPkeyCtxPtr pctx(EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr));
  if (!pctx || EVP_PKEY_keygen_init(pctx.get()) <= 0) return id;
  EVP_PKEY* raw = nullptr;
  if (EVP_PKEY_keygen(pctx.get(), &raw) <= 0 || !raw) return id;
  EvpPkeyPtr pkey(raw);
  std::size_t pubLen = id.pubKey.size();
  std::size_t privLen = id.privKey.size();
  EVP_PKEY_get_raw_public_key(pkey.get(), id.pubKey.data(), &pubLen);
  EVP_PKEY_get_raw_private_key(pkey.get(), id.privKey.data(), &privLen);
  return id;
}

std::string DeviceIdentity::fingerprintHex(const std::array<std::uint8_t, 32>& pub) {
  const auto h = sha256(pub.data(), pub.size());
  return toHex(h.data(), h.size());
}

std::string DeviceIdentity::shortFingerprint(const std::array<std::uint8_t, 32>& pub) {
  std::string h = fingerprintHex(pub);
  for (char& c : h) if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 'a' + 'A');
  return h.substr(0, 4) + "-" + h.substr(4, 4) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4);
}

bool DeviceIdentity::sign(const std::uint8_t* msg, std::size_t len,
                          std::array<std::uint8_t, 64>& sigOut) const {
  EvpPkeyPtr pkey(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, privKey.data(), privKey.size()));
  if (!pkey) return false;
  EvpMdCtxPtr mctx(EVP_MD_CTX_new());
  if (!mctx) return false;
  std::size_t sigLen = sigOut.size();
  if (EVP_DigestSignInit(mctx.get(), nullptr, nullptr, nullptr, pkey.get()) <= 0) return false;
  return EVP_DigestSign(mctx.get(), sigOut.data(), &sigLen, msg, len) == 1 && sigLen == 64;
}

bool DeviceIdentity::verify(const std::array<std::uint8_t, 32>& pub,
                            const std::uint8_t* msg,
                            std::size_t len,
                            const std::array<std::uint8_t, 64>& sig) {
  EvpPkeyPtr pkey(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, pub.data(), pub.size()));
  if (!pkey) return false;
  EvpMdCtxPtr mctx(EVP_MD_CTX_new());
  if (!mctx) return false;
  if (EVP_DigestVerifyInit(mctx.get(), nullptr, nullptr, nullptr, pkey.get()) <= 0) return false;
  return EVP_DigestVerify(mctx.get(), sig.data(), sig.size(), msg, len) == 1;
}

// ============================================================================
// EphemeralKeyPair (X25519) & HKDF SessionKeys
// ============================================================================
EphemeralKeyPair EphemeralKeyPair::generate() {
  EphemeralKeyPair kp;
  EvpPkeyCtxPtr pctx(EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, nullptr));
  if (!pctx || EVP_PKEY_keygen_init(pctx.get()) <= 0) return kp;
  EVP_PKEY* raw = nullptr;
  if (EVP_PKEY_keygen(pctx.get(), &raw) <= 0 || !raw) return kp;
  EvpPkeyPtr pkey(raw);
  std::size_t pubLen = kp.pubKey.size();
  std::size_t privLen = kp.privKey.size();
  EVP_PKEY_get_raw_public_key(pkey.get(), kp.pubKey.data(), &pubLen);
  EVP_PKEY_get_raw_private_key(pkey.get(), kp.privKey.data(), &privLen);
  return kp;
}

bool EphemeralKeyPair::deriveSharedSecret(const std::array<std::uint8_t, 32>& myPriv,
                                          const std::array<std::uint8_t, 32>& peerPub,
                                          std::array<std::uint8_t, 32>& sharedOut) {
  EvpPkeyPtr priv(EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, myPriv.data(), myPriv.size()));
  EvpPkeyPtr pub(EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, peerPub.data(), peerPub.size()));
  if (!priv || !pub) return false;
  EvpPkeyCtxPtr ctx(EVP_PKEY_CTX_new(priv.get(), nullptr));
  if (!ctx || EVP_PKEY_derive_init(ctx.get()) <= 0 || EVP_PKEY_derive_set_peer(ctx.get(), pub.get()) <= 0) {
    return false;
  }
  std::size_t outLen = sharedOut.size();
  if (EVP_PKEY_derive(ctx.get(), sharedOut.data(), &outLen) <= 0 || outLen != 32) return false;
  // Reject all-zero low-order X25519 shared secret.
  std::uint8_t acc = 0;
  for (auto b : sharedOut) acc |= b;
  return acc != 0;
}

bool SessionKeys::derive(const std::array<std::uint8_t, 32>& sharedSecret,
                         const std::array<std::uint8_t, 32>& salt,
                         SessionKeys& out) {
  std::array<std::uint8_t, 4 * 32 + 4 * 12> km{};
  if (!hkdfSha256(sharedSecret.data(), sharedSecret.size(),
                  salt.data(), salt.size(),
                  "phantom-link-session-v1",
                  km.data(), km.size())) {
    return false;
  }
  std::size_t off = 0;
  std::memcpy(out.tcpC2HKey.data(), km.data() + off, 32); off += 32;
  std::memcpy(out.tcpH2CKey.data(), km.data() + off, 32); off += 32;
  std::memcpy(out.udpC2HKey.data(), km.data() + off, 32); off += 32;
  std::memcpy(out.udpH2CKey.data(), km.data() + off, 32); off += 32;
  std::memcpy(out.tcpC2HIv.data(), km.data() + off, 12); off += 12;
  std::memcpy(out.tcpH2CIv.data(), km.data() + off, 12); off += 12;
  std::memcpy(out.udpC2HIv.data(), km.data() + off, 12); off += 12;
  std::memcpy(out.udpH2CIv.data(), km.data() + off, 12);
  OPENSSL_cleanse(km.data(), km.size());
  return true;
}

// ============================================================================
// EncryptedFrame (AES-256-GCM)
// ============================================================================
bool EncryptedFrame::seal(const std::array<std::uint8_t, 32>& key,
                          const std::array<std::uint8_t, 12>& baseIv,
                          std::uint32_t sessionId,
                          LinkMsgType type,
                          std::uint64_t seq,
                          const std::uint8_t* plaintext,
                          std::size_t plainLen,
                          std::vector<std::uint8_t>& packetOut) {
  if (plainLen > kMaxPayloadBytes || seq == 0) return false;
  packetOut.resize(kHeaderSize + plainLen + kTagSize);
  packetOut[0] = 'P';
  packetOut[1] = 'L';
  packetOut[2] = kProtocolVersion;
  packetOut[3] = static_cast<std::uint8_t>(type);
  writeBe32(packetOut.data() + 4, sessionId);
  writeBe64(packetOut.data() + 8, seq);
  writeBe32(packetOut.data() + 16, static_cast<std::uint32_t>(plainLen));

  std::array<std::uint8_t, 12> nonce{};
  buildNonce(baseIv, seq, nonce);

  EvpCipherCtxPtr ctx(EVP_CIPHER_CTX_new());
  if (!ctx) return false;
  int len = 0;
  if (EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1) return false;
  if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) != 1) return false;
  if (EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), nonce.data()) != 1) return false;
  if (EVP_EncryptUpdate(ctx.get(), nullptr, &len, packetOut.data(), kHeaderSize) != 1) return false;
  if (plainLen > 0) {
    if (EVP_EncryptUpdate(ctx.get(), packetOut.data() + kHeaderSize, &len, plaintext, static_cast<int>(plainLen)) != 1) {
      return false;
    }
  }
  int finalLen = 0;
  if (EVP_EncryptFinal_ex(ctx.get(), packetOut.data() + kHeaderSize + plainLen, &finalLen) != 1) return false;
  if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, kTagSize, packetOut.data() + kHeaderSize + plainLen) != 1) {
    return false;
  }
  return true;
}

bool EncryptedFrame::open(const std::array<std::uint8_t, 32>& key,
                          const std::array<std::uint8_t, 12>& baseIv,
                          const std::uint8_t* packet,
                          std::size_t packetLen,
                          std::uint32_t& sessionIdOut,
                          LinkMsgType& typeOut,
                          std::uint64_t& seqOut,
                          std::vector<std::uint8_t>& plaintextOut) {
  if (!packet || packetLen < kHeaderSize + kTagSize) return false;
  if (packet[0] != 'P' || packet[1] != 'L' || packet[2] != kProtocolVersion) return false;
  const std::uint32_t plainLen = readBe32(packet + 16);
  if (plainLen > kMaxPayloadBytes || packetLen != kHeaderSize + plainLen + kTagSize) return false;

  const std::uint32_t sid = readBe32(packet + 4);
  const std::uint64_t seq = readBe64(packet + 8);
  if (seq == 0) return false;

  std::array<std::uint8_t, 12> nonce{};
  buildNonce(baseIv, seq, nonce);

  plaintextOut.resize(plainLen);
  EvpCipherCtxPtr ctx(EVP_CIPHER_CTX_new());
  if (!ctx) return false;
  int len = 0;
  if (EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1) return false;
  if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) != 1) return false;
  if (EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), nonce.data()) != 1) return false;
  if (EVP_DecryptUpdate(ctx.get(), nullptr, &len, packet, kHeaderSize) != 1) return false;
  if (plainLen > 0) {
    if (EVP_DecryptUpdate(ctx.get(), plaintextOut.data(), &len, packet + kHeaderSize, static_cast<int>(plainLen)) != 1) {
      return false;
    }
  }
  if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, kTagSize,
                          const_cast<std::uint8_t*>(packet + kHeaderSize + plainLen)) != 1) {
    return false;
  }
  int finalLen = 0;
  if (EVP_DecryptFinal_ex(ctx.get(), plaintextOut.data() + plainLen, &finalLen) != 1) {
    plaintextOut.clear();
    return false;
  }
  sessionIdOut = sid;
  typeOut = static_cast<LinkMsgType>(packet[3]);
  seqOut = seq;
  return true;
}

// ============================================================================
// Anti-Replay Window
// ============================================================================
bool ReplayWindow::accept(std::uint64_t seq) noexcept {
  if (seq == 0) return false;
  if (seq > maxSeq_) {
    const std::uint64_t shift = seq - maxSeq_;
    if (shift >= 64) mask_ = 1ULL;
    else mask_ = (mask_ << shift) | 1ULL;
    maxSeq_ = seq;
    return true;
  }
  const std::uint64_t diff = maxSeq_ - seq;
  if (diff >= 64) return false;
  const std::uint64_t bit = 1ULL << diff;
  if ((mask_ & bit) != 0) return false;
  mask_ |= bit;
  return true;
}

bool ReplayWindow::acceptStrict(std::uint64_t seq) noexcept {
  if (seq == 0 || seq <= maxSeq_) return false;
  maxSeq_ = seq;
  mask_ = 1ULL;
  return true;
}

// ============================================================================
// PIN Rate Limiter
// ============================================================================
bool PinRateLimiter::isLocked(const std::string& key, std::chrono::steady_clock::time_point now) const {
  auto it = table_.find(key);
  if (it == table_.end()) return false;
  return it->second.lockedUntil > now;
}

void PinRateLimiter::recordFailure(const std::string& key, std::chrono::steady_clock::time_point now) {
  auto& e = table_[key];
  if (e.lockedUntil <= now && e.failures >= maxAttempts_) e.failures = 0;
  ++e.failures;
  if (e.failures >= maxAttempts_) {
    e.lockedUntil = now + std::chrono::seconds(lockoutSec_);
  }
}

void PinRateLimiter::recordSuccess(const std::string& key) {
  table_.erase(key);
}

int PinRateLimiter::remainingAttempts(const std::string& key, std::chrono::steady_clock::time_point now) const {
  auto it = table_.find(key);
  if (it == table_.end()) return maxAttempts_;
  if (it->second.lockedUntil > now) return 0;
  return std::max(0, maxAttempts_ - it->second.failures);
}

// ============================================================================
// Latency & Jitter Telemetry
// ============================================================================
void LatencyStats::reset() noexcept {
  samples_.fill(0.0);
  writeIdx_ = 0;
  count_ = 0;
  lastUs_ = prevUs_ = jitterUs_ = 0.0;
  hasPrev_ = false;
  sent_ = lost_ = 0;
}

void LatencyStats::recordRttUs(double rttUs) noexcept {
  const double clamped = std::max(0.0, rttUs);
  if (hasPrev_) {
    const double diff = std::abs(clamped - prevUs_);
    jitterUs_ += (diff - jitterUs_) / 16.0; // RFC 3550 exponential jitter estimator
  }
  prevUs_ = clamped;
  hasPrev_ = true;
  lastUs_ = clamped;
  samples_[writeIdx_] = clamped;
  writeIdx_ = (writeIdx_ + 1) % kCap;
  if (count_ < kCap) ++count_;
}

double LatencyStats::percentileMs(double p) const noexcept {
  if (count_ == 0) return 0.0;
  std::array<double, kCap> sorted{};
  for (std::size_t i = 0; i < count_; ++i) sorted[i] = samples_[i];
  std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count_));
  const std::size_t idx = std::min(count_ - 1, static_cast<std::size_t>(std::floor(p * static_cast<double>(count_ - 1))));
  return sorted[idx] * 0.001;
}

double LatencyStats::medianMs() const noexcept { return percentileMs(0.50); }
double LatencyStats::p95Ms() const noexcept { return percentileMs(0.95); }
double LatencyStats::p99Ms() const noexcept { return percentileMs(0.99); }

double LatencyStats::lossPercent() const noexcept {
  if (sent_ == 0) return 0.0;
  return std::min(100.0, 100.0 * static_cast<double>(lost_) / static_cast<double>(sent_));
}

const char* LatencyStats::qualityLabel() const noexcept {
  if (count_ == 0) return "Measuring";
  const double med = medianMs();
  const double loss = lossPercent();
  if (med < 8.0 && loss < 0.5) return "Excellent";
  if (med < 20.0 && loss < 2.0) return "Good";
  if (med < 50.0 && loss < 5.0) return "Fair";
  return "Poor";
}

// ============================================================================
// Standards-Compliant ISO/IEC 18004 QR Code Generator (Versions 1-10, ECC-L)
// ============================================================================
namespace {

struct QrVerSpec {
  int version;
  int totalCodewords;
  int ecPerBlock;
  int numBlocks;
  int alignCount;
  int alignPos[3];
};

// Exact ISO/IEC 18004 ECC-L tables for Versions 1..10 (up to 271 bytes).
constexpr QrVerSpec kQrSpecs[] = {
  {1,  26,  7, 1, 0, {0, 0, 0}},
  {2,  44, 10, 1, 2, {6, 18, 0}},
  {3,  70, 15, 1, 2, {6, 22, 0}},
  {4, 100, 20, 1, 2, {6, 26, 0}},
  {5, 134, 26, 1, 2, {6, 30, 0}},
  {6, 172, 18, 2, 2, {6, 34, 0}},
  {7, 196, 20, 2, 3, {6, 22, 38}},
  {8, 242, 24, 2, 3, {6, 24, 42}},
  {9, 292, 30, 2, 3, {6, 26, 46}},
  {10, 346, 18, 4, 3, {6, 28, 50}},
};

std::uint8_t gfMul(std::uint8_t x, std::uint8_t y) {
  std::uint8_t z = 0;
  for (int i = 7; i >= 0; --i) {
    z = static_cast<std::uint8_t>((z << 1) ^ ((z >> 7) * 0x11d));
    z ^= static_cast<std::uint8_t>(((y >> i) & 1) * x);
  }
  return z;
}

std::vector<std::uint8_t> rsDivisor(int degree) {
  std::vector<std::uint8_t> res(static_cast<std::size_t>(degree), 0);
  res.back() = 1;
  std::uint8_t root = 1;
  for (int i = 0; i < degree; ++i) {
    for (int j = 0; j < degree; ++j) {
      res[j] = gfMul(res[j], root);
      if (j + 1 < degree) res[j] ^= res[j + 1];
    }
    root = gfMul(root, 0x02);
  }
  return res;
}

std::vector<std::uint8_t> rsRemainder(const std::vector<std::uint8_t>& data, const std::vector<std::uint8_t>& divisor) {
  std::vector<std::uint8_t> rem(divisor.size(), 0);
  for (std::uint8_t b : data) {
    const std::uint8_t factor = b ^ rem[0];
    rem.erase(rem.begin());
    rem.push_back(0);
    for (std::size_t i = 0; i < divisor.size(); ++i) {
      rem[i] ^= gfMul(divisor[i], factor);
    }
  }
  return rem;
}

} // namespace

QrMatrix QrMatrix::encode(const std::string& text) {
  QrMatrix qr;
  const QrVerSpec* spec = nullptr;
  for (const auto& s : kQrSpecs) {
    const int dataBytes = s.totalCodewords - s.ecPerBlock * s.numBlocks;
    const int headerBytes = (s.version <= 9) ? 2 : 3; // 4-bit mode + 8/16-bit count + 4-bit term
    if (static_cast<int>(text.size()) + headerBytes <= dataBytes) {
      spec = &s;
      break;
    }
  }
  if (!spec) return qr;

  const int ver = spec->version;
  const int sz = ver * 4 + 17;
  const int dataCodewords = spec->totalCodewords - spec->ecPerBlock * spec->numBlocks;

  // Build byte-mode bit stream.
  std::vector<std::uint8_t> bits;
  auto pushBits = [&](std::uint32_t val, int len) {
    for (int i = len - 1; i >= 0; --i) bits.push_back(static_cast<std::uint8_t>((val >> i) & 1));
  };
  pushBits(0x4, 4); // Byte mode
  pushBits(static_cast<std::uint32_t>(text.size()), ver <= 9 ? 8 : 16);
  for (unsigned char ch : text) pushBits(ch, 8);
  const std::size_t capacityBits = static_cast<std::size_t>(dataCodewords) * 8;
  const int term = std::min<int>(4, static_cast<int>(capacityBits - bits.size()));
  pushBits(0, term);
  while ((bits.size() & 7) != 0) bits.push_back(0);
  std::vector<std::uint8_t> data;
  data.reserve(static_cast<std::size_t>(dataCodewords));
  for (std::size_t i = 0; i < bits.size(); i += 8) {
    std::uint8_t b = 0;
    for (int k = 0; k < 8; ++k) b = static_cast<std::uint8_t>((b << 1) | bits[i + k]);
    data.push_back(b);
  }
  for (int padIdx = 0; static_cast<int>(data.size()) < dataCodewords; ++padIdx) {
    data.push_back((padIdx & 1) == 0 ? 0xEC : 0x11);
  }

  // Split into blocks & compute Reed-Solomon ECC codewords.
  const int numBlocks = spec->numBlocks;
  const int shortBlockData = dataCodewords / numBlocks;
  const int numShortBlocks = numBlocks - (dataCodewords % numBlocks);
  const auto div = rsDivisor(spec->ecPerBlock);

  std::vector<std::vector<std::uint8_t>> dataBlocks(numBlocks);
  std::vector<std::vector<std::uint8_t>> ecBlocks(numBlocks);
  std::size_t off = 0;
  for (int b = 0; b < numBlocks; ++b) {
    const int len = shortBlockData + (b >= numShortBlocks ? 1 : 0);
    dataBlocks[b].assign(data.begin() + static_cast<std::ptrdiff_t>(off),
                         data.begin() + static_cast<std::ptrdiff_t>(off + len));
    off += static_cast<std::size_t>(len);
    ecBlocks[b] = rsRemainder(dataBlocks[b], div);
  }

  // Interleave data and ECC codewords.
  std::vector<std::uint8_t> codewords;
  codewords.reserve(static_cast<std::size_t>(spec->totalCodewords));
  for (int i = 0; i <= shortBlockData; ++i) {
    for (int b = 0; b < numBlocks; ++b) {
      if (i < static_cast<int>(dataBlocks[b].size())) codewords.push_back(dataBlocks[b][i]);
    }
  }
  for (int i = 0; i < spec->ecPerBlock; ++i) {
    for (int b = 0; b < numBlocks; ++b) codewords.push_back(ecBlocks[b][i]);
  }

  // Allocate grid + function mask.
  qr.size = sz;
  qr.modules.assign(static_cast<std::size_t>(sz * sz), 0);
  std::vector<std::uint8_t> isFunc(static_cast<std::size_t>(sz * sz), 0);
  auto setFunc = [&](int x, int y, bool dark) {
    if (x < 0 || y < 0 || x >= sz || y >= sz) return;
    qr.modules[static_cast<std::size_t>(y * sz + x)] = dark ? 1 : 0;
    isFunc[static_cast<std::size_t>(y * sz + x)] = 1;
  };

  // Timing patterns.
  for (int i = 0; i < sz; ++i) {
    setFunc(6, i, (i & 1) == 0);
    setFunc(i, 6, (i & 1) == 0);
  }
  // Finder patterns + separators.
  auto drawFinder = [&](int cx, int cy) {
    for (int dy = -4; dy <= 4; ++dy) {
      for (int dx = -4; dx <= 4; ++dx) {
        const int dist = std::max(std::abs(dx), std::abs(dy));
        setFunc(cx + dx, cy + dy, dist != 2 && dist != 4);
      }
    }
  };
  drawFinder(3, 3);
  drawFinder(sz - 4, 3);
  drawFinder(3, sz - 4);

  // Alignment patterns.
  for (int i = 0; i < spec->alignCount; ++i) {
    for (int j = 0; j < spec->alignCount; ++j) {
      if ((i == 0 && j == 0) || (i == 0 && j == spec->alignCount - 1) || (i == spec->alignCount - 1 && j == 0)) {
        continue;
      }
      const int cx = spec->alignPos[i];
      const int cy = spec->alignPos[j];
      for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
          setFunc(cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
        }
      }
    }
  }

  // Reserve format info & dark module.
  for (int i = 0; i <= 8; ++i) {
    if (i != 6) { setFunc(8, i, false); setFunc(i, 8, false); }
  }
  for (int i = 0; i < 8; ++i) {
    setFunc(sz - 1 - i, 8, false);
    setFunc(8, sz - 1 - i, false);
  }
  setFunc(8, sz - 8, true);

  // Version info blocks for version >= 7.
  if (ver >= 7) {
    std::uint32_t rem = static_cast<std::uint32_t>(ver);
    for (int i = 0; i < 12; ++i) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
    const std::uint32_t vbits = (static_cast<std::uint32_t>(ver) << 12) | rem;
    for (int i = 0; i < 18; ++i) {
      const bool bit = ((vbits >> i) & 1) != 0;
      const int a = sz - 11 + (i % 3);
      const int b = i / 3;
      setFunc(a, b, bit);
      setFunc(b, a, bit);
    }
  }

  // Place interleaved data bits in standard zig-zag order.
  std::size_t bitIdx = 0;
  for (int right = sz - 1; right >= 1; right -= 2) {
    if (right == 6) right = 5;
    for (int vert = 0; vert < sz; ++vert) {
      const int y = (((right + 1) & 2) == 0) ? (sz - 1 - vert) : vert;
      for (int j = 0; j < 2; ++j) {
        const int x = right - j;
        if (!isFunc[static_cast<std::size_t>(y * sz + x)]) {
          bool dark = false;
          if (bitIdx < codewords.size() * 8) {
            dark = ((codewords[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1) != 0;
            ++bitIdx;
          }
          qr.modules[static_cast<std::size_t>(y * sz + x)] = dark ? 1 : 0;
        }
      }
    }
  }

  // Apply Mask 0 ((x + y) % 2 == 0) and write ECC-L format bits (ec=01, mask=000 -> 0x77c4).
  for (int y = 0; y < sz; ++y) {
    for (int x = 0; x < sz; ++x) {
      if (!isFunc[static_cast<std::size_t>(y * sz + x)] && ((x + y) & 1) == 0) {
        qr.modules[static_cast<std::size_t>(y * sz + x)] ^= 1;
      }
    }
  }
  const std::uint32_t fmtData = (1u << 3) | 0u; // ECC-L = 01, Mask 0 = 000
  std::uint32_t rem = fmtData;
  for (int i = 0; i < 10; ++i) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
  const std::uint32_t fmtBits = ((fmtData << 10) | rem) ^ 0x5412;

  for (int i = 0; i <= 5; ++i) setFunc(8, i, ((fmtBits >> i) & 1) != 0);
  setFunc(8, 7, ((fmtBits >> 6) & 1) != 0);
  setFunc(8, 8, ((fmtBits >> 7) & 1) != 0);
  setFunc(7, 8, ((fmtBits >> 8) & 1) != 0);
  for (int i = 9; i < 15; ++i) setFunc(14 - i, 8, ((fmtBits >> i) & 1) != 0);
  for (int i = 0; i < 8; ++i) setFunc(sz - 1 - i, 8, ((fmtBits >> i) & 1) != 0);
  for (int i = 8; i < 15; ++i) setFunc(8, sz - 15 + i, ((fmtBits >> i) & 1) != 0);
  setFunc(8, sz - 8, true);

  return qr;
}

} // namespace djfila
