#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace djfila {

// Phantom Link protocol message types (authenticated via AES-256-GCM AAD).
enum class LinkMsgType : std::uint8_t {
  HandshakeInit = 1,
  HandshakeResp = 2,
  AuthComplete = 3,
  StateSnapshot = 10,
  StateDelta = 11,
  Command = 12,
  JogEvent = 13,
  Ping = 14,
  Pong = 15,
  LibraryReq = 20,
  LibraryResp = 21,
  TransferReq = 22,
  TransferChunk = 23,
  OwnershipUpdate = 24,
  Error = 250,
  Disconnect = 255
};

// Persistent Ed25519 cryptographic identity (unique per device, never hardcoded).
struct DeviceIdentity {
  std::array<std::uint8_t, 32> pubKey{};
  std::array<std::uint8_t, 32> privKey{};

  bool valid() const noexcept;
  static DeviceIdentity generate();
  static std::string fingerprintHex(const std::array<std::uint8_t, 32>& pub);
  static std::string shortFingerprint(const std::array<std::uint8_t, 32>& pub);

  bool sign(const std::uint8_t* msg, std::size_t len, std::array<std::uint8_t, 64>& sigOut) const;
  static bool verify(const std::array<std::uint8_t, 32>& pub,
                     const std::uint8_t* msg,
                     std::size_t len,
                     const std::array<std::uint8_t, 64>& sig);
};

// Per-session ephemeral X25519 key pair for forward-secret ECDH.
struct EphemeralKeyPair {
  std::array<std::uint8_t, 32> pubKey{};
  std::array<std::uint8_t, 32> privKey{};

  static EphemeralKeyPair generate();
  static bool deriveSharedSecret(const std::array<std::uint8_t, 32>& myPriv,
                                 const std::array<std::uint8_t, 32>& peerPub,
                                 std::array<std::uint8_t, 32>& sharedOut);
};

// Directional AES-256-GCM session keys & base IVs derived via HKDF-SHA256.
struct SessionKeys {
  std::array<std::uint8_t, 32> tcpC2HKey{};
  std::array<std::uint8_t, 32> tcpH2CKey{};
  std::array<std::uint8_t, 32> udpC2HKey{};
  std::array<std::uint8_t, 32> udpH2CKey{};
  std::array<std::uint8_t, 12> tcpC2HIv{};
  std::array<std::uint8_t, 12> tcpH2CIv{};
  std::array<std::uint8_t, 12> udpC2HIv{};
  std::array<std::uint8_t, 12> udpH2CIv{};

  static bool derive(const std::array<std::uint8_t, 32>& sharedSecret,
                     const std::array<std::uint8_t, 32>& salt,
                     SessionKeys& out);
};

// Authenticated AES-256-GCM wire packet (20-byte header AAD + ciphertext + 16-byte tag).
struct EncryptedFrame {
  static constexpr std::size_t kHeaderSize = 20;
  static constexpr std::size_t kTagSize = 16;
  static constexpr std::uint8_t kProtocolVersion = 1;
  static constexpr std::size_t kMaxPayloadBytes = 512 * 1024;

  static bool seal(const std::array<std::uint8_t, 32>& key,
                   const std::array<std::uint8_t, 12>& baseIv,
                   std::uint32_t sessionId,
                   LinkMsgType type,
                   std::uint64_t seq,
                   const std::uint8_t* plaintext,
                   std::size_t plainLen,
                   std::vector<std::uint8_t>& packetOut);

  static bool open(const std::array<std::uint8_t, 32>& key,
                   const std::array<std::uint8_t, 12>& baseIv,
                   const std::uint8_t* packet,
                   std::size_t packetLen,
                   std::uint32_t& sessionIdOut,
                   LinkMsgType& typeOut,
                   std::uint64_t& seqOut,
                   std::vector<std::uint8_t>& plaintextOut);
};

// 64-packet sliding anti-replay window (UDP) + strict monotonic mode (TCP).
class ReplayWindow {
public:
  void reset() noexcept { maxSeq_ = 0; mask_ = 0; }
  bool accept(std::uint64_t seq) noexcept;
  bool acceptStrict(std::uint64_t seq) noexcept;
  std::uint64_t highestSeq() const noexcept { return maxSeq_; }

private:
  std::uint64_t maxSeq_{0};
  std::uint64_t mask_{0};
};

// Per-source pairing PIN attempt rate limiter (default: 5 failures -> 60s lockout).
class PinRateLimiter {
public:
  explicit PinRateLimiter(int maxAttempts = 5, int lockoutSec = 60)
      : maxAttempts_(maxAttempts), lockoutSec_(lockoutSec) {}

  bool isLocked(const std::string& key, std::chrono::steady_clock::time_point now) const;
  void recordFailure(const std::string& key, std::chrono::steady_clock::time_point now);
  void recordSuccess(const std::string& key);
  int remainingAttempts(const std::string& key, std::chrono::steady_clock::time_point now) const;

private:
  struct Entry {
    int failures{0};
    std::chrono::steady_clock::time_point lockedUntil{};
  };
  int maxAttempts_{5};
  int lockoutSec_{60};
  std::unordered_map<std::string, Entry> table_;
};

// Real measured network latency (median/P95/P99), RFC 3550 jitter & packet loss telemetry.
class LatencyStats {
public:
  void reset() noexcept;
  void recordRttUs(double rttUs) noexcept;
  void recordPacketSent() noexcept { ++sent_; }
  void recordPacketLost(std::uint64_t count = 1) noexcept { lost_ += count; }

  double lastMs() const noexcept { return lastUs_ * 0.001; }
  double medianMs() const noexcept;
  double p95Ms() const noexcept;
  double p99Ms() const noexcept;
  double jitterMs() const noexcept { return jitterUs_ * 0.001; }
  double lossPercent() const noexcept;
  std::size_t sampleCount() const noexcept { return count_; }
  const char* qualityLabel() const noexcept;

private:
  double percentileMs(double p) const noexcept;
  static constexpr std::size_t kCap = 128;
  std::array<double, kCap> samples_{};
  std::size_t writeIdx_{0};
  std::size_t count_{0};
  double lastUs_{0.0};
  double prevUs_{0.0};
  double jitterUs_{0.0};
  bool hasPrev_{false};
  std::uint64_t sent_{0};
  std::uint64_t lost_{0};
};

// Standards-compliant ISO/IEC 18004 QR Code matrix generator (Versions 1-10, Byte mode, ECC-L).
struct QrMatrix {
  int size{0};
  std::vector<std::uint8_t> modules; // size * size, 1 = dark, 0 = light

  bool at(int x, int y) const noexcept {
    if (x < 0 || y < 0 || x >= size || y >= size) return false;
    return modules[static_cast<std::size_t>(y * size + x)] != 0;
  }

  static QrMatrix encode(const std::string& text);
};

// Cryptographic primitives backed by OpenSSL EVP.
bool randomBytes(std::uint8_t* out, std::size_t len);
std::string generatePairingPin();
std::array<std::uint8_t, 32> sha256(const std::uint8_t* data, std::size_t len);
bool computePinMac(const std::string& pin,
                   const std::uint8_t* salt,
                   std::size_t saltLen,
                   const std::uint8_t* transcript,
                   std::size_t transcriptLen,
                   std::array<std::uint8_t, 32>& macOut);
bool constantTimeEqual(const std::uint8_t* a, const std::uint8_t* b, std::size_t len);
std::string toHex(const std::uint8_t* data, std::size_t len);
bool fromHex(const std::string& hex, std::uint8_t* out, std::size_t outLen);

} // namespace djfila
