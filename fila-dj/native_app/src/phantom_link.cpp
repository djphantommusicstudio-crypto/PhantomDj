#include "phantom_link.hpp"

#include <QDateTime>
#include <QCryptographicHash>
#include <QSaveFile>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>
#include <QUrlQuery>

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

namespace djfila {

namespace {

constexpr quint16 kMdnsPort = 5353;
constexpr const char* kMdnsGroup = "224.0.0.251";
constexpr quint16 kLanDiscoverPort = 47892;
constexpr int kPairingTtlSeconds = 120;
constexpr qint64 kScratchWatchdogMs = 150;
constexpr qint64 kHeartbeatIntervalMs = 500;
constexpr qint64 kPeerTimeoutMs = 4500;
constexpr qint64 kHandshakeTimeoutMs = 5000;
constexpr qint64 kDiscoveryStaleMs = 8000;
constexpr std::size_t kMaxPendingHandshakes = 16;
constexpr int kMaxReconnectAttempts = 6;

QString friendlyLinkError(const QString& code, const QString& fallback = QString()) {
  if (code == QLatin1String("BAD_PIN")) {
    return QStringLiteral("Incorrect 6-digit PIN. Check the PIN shown on your Windows host and try again.");
  }
  if (code == QLatin1String("PIN_EXPIRED")) {
    return QStringLiteral("That pairing PIN expired. Tap Refresh PIN on your Windows host and enter the new PIN.");
  }
  if (code == QLatin1String("RATE_LIMITED")) {
    return QStringLiteral("Too many incorrect PIN attempts. Wait 60 seconds and try again.");
  }
  if (code == QLatin1String("REVOKED")) {
    return QStringLiteral("This device's access was revoked by the host.");
  }
  if (code == QLatin1String("REJECTED")) {
    return QStringLiteral("The host declined this pairing request.");
  }
  if (code == QLatin1String("BAD_SIG") || code == QLatin1String("FP_MISMATCH")) {
    return QStringLiteral("Host identity verification failed. Confirm you selected the right Windows host.");
  }
  if (code == QLatin1String("INVALID_INPUT")) {
    return QStringLiteral("Enter a valid local IP address and port before connecting.");
  }
  if (code == QLatin1String("UNREACHABLE")) {
    return QStringLiteral("Could not reach the Windows host on local Wi-Fi. Confirm both devices are on the same network and Host Session is active.");
  }
  if (code == QLatin1String("CONNECTION_LOST")) {
    return QStringLiteral("Connection to the Windows host was lost. Host audio continues uninterrupted — tap Reconnect when back on Wi-Fi.");
  }
  if (code == QLatin1String("DISCONNECTED_BY_HOST")) {
    return QStringLiteral("Disconnected by the Windows host. Local phone audio stays paused until you reconnect or return to Standalone.");
  }
  return fallback;
}

bool isVirtualInterfaceName(const QString& name) {
  const QString lower = name.toLower();
  static const char* const kVirtualTokens[] = {
    "vethernet", "wsl", "hyper-v", "docker", "vmnet", "vbox", "virtual",
    "tailscale", "zerotier", "hamachi", "tun", "tap", "wg", "loopback", "utun", "awdl"
  };
  for (const char* tok : kVirtualTokens) {
    if (lower.contains(QLatin1String(tok))) return true;
  }
  return false;
}

int scoreLanIpv4(const QNetworkInterface& iface, const QHostAddress& ip) {
  if (ip.protocol() != QAbstractSocket::IPv4Protocol || ip.isLoopback()) return -1000;
  const quint32 v = ip.toIPv4Address();
  const quint8 a = static_cast<quint8>((v >> 24) & 0xff);
  const quint8 b = static_cast<quint8>((v >> 16) & 0xff);
  if (a == 127 || a == 0) return -1000;

  int score = 0;
  const bool linkLocal = (a == 169 && b == 254);
  const bool rfc1918 = (a == 192 && b == 168) || (a == 10) || (a == 172 && b >= 16 && b <= 31);
  if (rfc1918) score += 60;
  else if (!linkLocal) score += 20;
  else score -= 40;

  const auto type = iface.type();
  if (type == QNetworkInterface::Wifi) score += 50;
  else if (type == QNetworkInterface::Ethernet) score += 45;
  else if (type == QNetworkInterface::Virtual) score -= 70;

  if (isVirtualInterfaceName(iface.name()) || isVirtualInterfaceName(iface.humanReadableName())) {
    score -= 80;
  }
  if (iface.flags() & QNetworkInterface::CanBroadcast) score += 10;
  return score;
}

QString normalizeIpv4Address(const QHostAddress& addr) {
  if (addr.isNull()) return {};
  bool ok = false;
  const quint32 v4 = addr.toIPv4Address(&ok);
  if (ok && v4 != 0) return QHostAddress(v4).toString();
  if (addr.protocol() == QAbstractSocket::IPv4Protocol) return addr.toString();
  return {};
}

QList<QHostAddress> collectLanBroadcastTargets() {
  QList<QHostAddress> out;
  auto appendUnique = [&](const QHostAddress& target) {
    if (target.isNull() || target.protocol() != QAbstractSocket::IPv4Protocol) return;
    if (!out.contains(target)) out.append(target);
  };
  for (const auto& iface : QNetworkInterface::allInterfaces()) {
    if (!(iface.flags() & QNetworkInterface::IsUp) ||
        !(iface.flags() & QNetworkInterface::IsRunning) ||
        (iface.flags() & QNetworkInterface::IsLoopBack) ||
        !(iface.flags() & QNetworkInterface::CanBroadcast)) {
      continue;
    }
    if (isVirtualInterfaceName(iface.name()) || isVirtualInterfaceName(iface.humanReadableName())) {
      continue;
    }
    for (const auto& entry : iface.addressEntries()) {
      if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol || entry.ip().isLoopback()) continue;
      if (!entry.broadcast().isNull()) appendUnique(entry.broadcast());
    }
  }
  appendUnique(QHostAddress::Broadcast);
  return out;
}

qint64 monoUs() noexcept {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

qint64 monoMs() noexcept { return monoUs() / 1000; }

void writeU16Be(QByteArray& out, quint16 v) {
  out.append(static_cast<char>((v >> 8) & 0xff));
  out.append(static_cast<char>(v & 0xff));
}

void writeU32Be(QByteArray& out, quint32 v) {
  out.append(static_cast<char>((v >> 24) & 0xff));
  out.append(static_cast<char>((v >> 16) & 0xff));
  out.append(static_cast<char>((v >> 8) & 0xff));
  out.append(static_cast<char>(v & 0xff));
}

quint32 readU32Be(const char* p) {
  return (static_cast<quint32>(static_cast<unsigned char>(p[0])) << 24) |
         (static_cast<quint32>(static_cast<unsigned char>(p[1])) << 16) |
         (static_cast<quint32>(static_cast<unsigned char>(p[2])) << 8) |
         static_cast<quint32>(static_cast<unsigned char>(p[3]));
}

// Build canonical handshake transcript signed by both Ed25519 identities.
std::vector<std::uint8_t> buildTranscript(const std::array<std::uint8_t, 32>& hostPubEd,
                                          const std::array<std::uint8_t, 32>& clientPubEd,
                                          const std::array<std::uint8_t, 32>& hostEphX,
                                          const std::array<std::uint8_t, 32>& clientEphX,
                                          const std::array<std::uint8_t, 16>& hostNonce,
                                          const std::array<std::uint8_t, 16>& clientNonce,
                                          std::uint8_t mode) {
  static constexpr char kLabel[] = "PHANTOM-LINK-V1";
  std::vector<std::uint8_t> buf;
  buf.reserve(sizeof(kLabel) - 1 + 32 * 4 + 16 * 2 + 1);
  buf.insert(buf.end(), kLabel, kLabel + sizeof(kLabel) - 1);
  buf.insert(buf.end(), hostPubEd.begin(), hostPubEd.end());
  buf.insert(buf.end(), clientPubEd.begin(), clientPubEd.end());
  buf.insert(buf.end(), hostEphX.begin(), hostEphX.end());
  buf.insert(buf.end(), clientEphX.begin(), clientEphX.end());
  buf.insert(buf.end(), hostNonce.begin(), hostNonce.end());
  buf.insert(buf.end(), clientNonce.begin(), clientNonce.end());
  buf.push_back(mode);
  return buf;
}

std::array<std::uint8_t, 32> combineSalts(const std::array<std::uint8_t, 16>& hostNonce,
                                          const std::array<std::uint8_t, 16>& clientNonce) {
  std::array<std::uint8_t, 32> salt{};
  std::memcpy(salt.data(), hostNonce.data(), 16);
  std::memcpy(salt.data() + 16, clientNonce.data(), 16);
  return salt;
}

// Plaintext handshake envelope: 'P','H', version(1), type(1), len(4 BE), JSON payload.
QByteArray packHandshakeFrame(LinkMsgType type, const QJsonObject& obj) {
  const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  QByteArray frame;
  frame.reserve(8 + payload.size());
  frame.append('P');
  frame.append('H');
  frame.append(static_cast<char>(EncryptedFrame::kProtocolVersion));
  frame.append(static_cast<char>(type));
  writeU32Be(frame, static_cast<quint32>(payload.size()));
  frame.append(payload);
  return frame;
}

QByteArray packEncryptedJson(const std::array<std::uint8_t, 32>& key,
                             const std::array<std::uint8_t, 12>& baseIv,
                             std::uint32_t sessionId,
                             LinkMsgType type,
                             std::uint64_t seq,
                             const QJsonObject& obj) {
  const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  std::vector<std::uint8_t> pkt;
  if (!EncryptedFrame::seal(key, baseIv, sessionId, type, seq,
                            reinterpret_cast<const std::uint8_t*>(payload.constData()),
                            static_cast<std::size_t>(payload.size()), pkt)) {
    return {};
  }
  return QByteArray(reinterpret_cast<const char*>(pkt.data()), static_cast<int>(pkt.size()));
}

// Pick best local LAN IPv4 (prefer real Wi-Fi/Ethernet private LAN over WSL/Hyper-V/Docker/VPN).
QString detectLocalLanIp() {
  QString bestIp = QStringLiteral("127.0.0.1");
  int bestScore = -999;
  for (const auto& iface : QNetworkInterface::allInterfaces()) {
    if (!(iface.flags() & QNetworkInterface::IsUp) ||
        !(iface.flags() & QNetworkInterface::IsRunning) ||
        (iface.flags() & QNetworkInterface::IsLoopBack)) {
      continue;
    }
    for (const auto& entry : iface.addressEntries()) {
      const auto ip = entry.ip();
      const int score = scoreLanIpv4(iface, ip);
      if (score > bestScore) {
        bestScore = score;
        bestIp = ip.toString();
      }
    }
  }
  return bestIp;
}

// Encode DNS label sequence e.g. "_phantomlink._tcp.local"
void appendDnsName(QByteArray& pkt, const QString& dotted) {
  for (const auto& label : dotted.split('.', Qt::SkipEmptyParts)) {
    const QByteArray utf = label.toUtf8().left(63);
    pkt.append(static_cast<char>(utf.size()));
    pkt.append(utf);
  }
  pkt.append('\0');
}

// RFC 6762/6763 mDNS PTR query for _phantomlink._tcp.local
QByteArray buildMdnsQuery() {
  QByteArray pkt;
  writeU16Be(pkt, 0);      // ID = 0 for mDNS
  writeU16Be(pkt, 0x0000); // Standard query
  writeU16Be(pkt, 1);      // QDCOUNT = 1
  writeU16Be(pkt, 0);      // ANCOUNT
  writeU16Be(pkt, 0);      // NSCOUNT
  writeU16Be(pkt, 0);      // ARCOUNT
  appendDnsName(pkt, QStringLiteral("_phantomlink._tcp.local"));
  writeU16Be(pkt, 12);     // QTYPE = PTR
  writeU16Be(pkt, 1);      // QCLASS = IN
  return pkt;
}

// RFC 6762/6763 mDNS announcement (PTR + TXT with Phantom Link metadata)
QByteArray buildMdnsAnnouncement(const QString& hostName, const QString& ip, quint16 tcpPort,
                                 quint16 udpPort, const QString& shortFp, int mode) {
  QByteArray pkt;
  writeU16Be(pkt, 0);
  writeU16Be(pkt, 0x8400); // Response, Authoritative
  writeU16Be(pkt, 0);      // QDCOUNT
  writeU16Be(pkt, 2);      // ANCOUNT (PTR + TXT)
  writeU16Be(pkt, 0);
  writeU16Be(pkt, 0);

  const QString safeInstance = hostName.trimmed().left(32).replace('.', '_') + QStringLiteral("._phantomlink._tcp.local");

  // PTR record: _phantomlink._tcp.local -> <instance>
  appendDnsName(pkt, QStringLiteral("_phantomlink._tcp.local"));
  writeU16Be(pkt, 12); // PTR
  writeU16Be(pkt, 1);  // IN
  writeU32Be(pkt, 120);
  QByteArray ptrData;
  appendDnsName(ptrData, safeInstance);
  writeU16Be(pkt, static_cast<quint16>(ptrData.size()));
  pkt.append(ptrData);

  // TXT record: key=value pairs
  appendDnsName(pkt, safeInstance);
  writeU16Be(pkt, 16); // TXT
  writeU16Be(pkt, 0x8001); // IN + cache-flush
  writeU32Be(pkt, 120);
  QByteArray txtData;
  const QStringList kvs = {
    QStringLiteral("ver=1"),
    QStringLiteral("name=%1").arg(hostName.left(40)),
    QStringLiteral("ip=%1").arg(ip),
    QStringLiteral("port=%1").arg(tcpPort),
    QStringLiteral("udp=%1").arg(udpPort),
    QStringLiteral("fp=%1").arg(shortFp),
    QStringLiteral("mode=%1").arg(mode)
  };
  for (const auto& kv : kvs) {
    const QByteArray b = kv.toUtf8().left(255);
    txtData.append(static_cast<char>(b.size()));
    txtData.append(b);
  }
  writeU16Be(pkt, static_cast<quint16>(txtData.size()));
  pkt.append(txtData);
  return pkt;
}

bool parseMdnsTxtAnnouncement(const QByteArray& pkt, QVariantMap& outHost) {
  if (pkt.size() < 12) return false;
  const quint16 flags = (static_cast<quint8>(pkt[2]) << 8) | static_cast<quint8>(pkt[3]);
  if ((flags & 0x8000) == 0) return false; // Must be response
  if (!pkt.contains("_phantomlink")) return false;
  // Extract TXT key=value pairs directly from the TXT record payload
  const int idx = pkt.indexOf("ver=1");
  if (idx < 1) return false;
  QVariantMap kv;
  int pos = idx - 1;
  while (pos < pkt.size()) {
    const int len = static_cast<unsigned char>(pkt[pos]);
    ++pos;
    if (len == 0 || pos + len > pkt.size()) break;
    const QString entry = QString::fromUtf8(pkt.mid(pos, len));
    pos += len;
    const int eq = entry.indexOf('=');
    if (eq > 0) kv.insert(entry.left(eq), entry.mid(eq + 1));
  }
  if (!kv.contains("port") || !kv.contains("fp")) return false;
  outHost["name"] = kv.value("name", "PHANTOM Host").toString();
  outHost["ip"] = kv.value("ip").toString();
  outHost["port"] = kv.value("port").toInt();
  outHost["udpPort"] = kv.value("udp").toInt();
  outHost["fingerprint"] = kv.value("fp").toString();
  outHost["mode"] = kv.value("mode").toInt();
  return outHost["port"].toInt() > 0;
}

} // namespace

// ============================================================================
// Dedicated Networking Thread Worker (owns all sockets, crypto sessions & DB)
// ============================================================================
class PhantomLinkWorker : public QObject {
  Q_OBJECT

public:
  PhantomLinkWorker(const QString& sqlitePath, const QString& deviceName)
      : sqlitePath_(sqlitePath),
        deviceName_(deviceName.isEmpty() ? QStringLiteral("PHANTOM-%1").arg(QHostInfo::localHostName().left(20)) : deviceName) {}

  ~PhantomLinkWorker() override {
    stopAllInternal();
    if (db_) { sqlite3_close(db_); db_ = nullptr; }
  }

public slots:
  void initialize() {
    openDatabaseAndIdentity();
    heartbeatTimer_ = new QTimer(this);
    connect(heartbeatTimer_, &QTimer::timeout, this, &PhantomLinkWorker::onHeartbeatTick);
    heartbeatTimer_->start(kHeartbeatIntervalMs);

    watchdogTimer_ = new QTimer(this);
    connect(watchdogTimer_, &QTimer::timeout, this, &PhantomLinkWorker::onWatchdogTick);
    watchdogTimer_->start(50);

    reconnectTimer_ = new QTimer(this);
    reconnectTimer_->setSingleShot(true);
    connect(reconnectTimer_, &QTimer::timeout, this, &PhantomLinkWorker::attemptReconnect);

    emitSnapshot();
  }

  void startHost(int operatingMode, const QString& sessionName, quint16 tcpPort, bool requireApproval) {
    stopAllInternal();
    role_ = Role::Host;
    mode_ = static_cast<LinkOperatingMode>(std::clamp(operatingMode, 1, 3));
    if (!sessionName.trimmed().isEmpty()) deviceName_ = sessionName.trimmed().left(48);
    requireApproval_ = requireApproval;

    tcpServer_ = new QTcpServer(this);
    connect(tcpServer_, &QTcpServer::newConnection, this, &PhantomLinkWorker::onIncomingTcpConnection);
    if (!tcpServer_->listen(QHostAddress::AnyIPv4, tcpPort)) {
      emit notice(QStringLiteral("Phantom Link failed to bind local TCP port: %1").arg(tcpServer_->errorString()));
      stopAllInternal();
      return;
    }

    udpSocket_ = new QUdpSocket(this);
    udpSocket_->bind(QHostAddress::AnyIPv4, 0, QUdpSocket::ShareAddress);
    connect(udpSocket_, &QUdpSocket::readyRead, this, &PhantomLinkWorker::onHostUdpReadyRead);

    startDiscoverySockets(true);
    refreshPairingPin();
    state_ = LinkConnectionState::Connected;
    announceHostOnLan();
    emit notice(QStringLiteral("Phantom Link Host active on %1:%2 (UDP %3)")
                    .arg(detectLocalLanIp())
                    .arg(tcpServer_->serverPort())
                    .arg(udpSocket_->localPort()));
    emitSnapshot();
  }

  void stopSession() {
    stopAllInternal();
    emitSnapshot();
  }

  void refreshPairingPin() {
    pairingPin_ = QString::fromStdString(generatePairingPin());
    pairingExpiresAtMs_ = QDateTime::currentMSecsSinceEpoch() + kPairingTtlSeconds * 1000LL;
    rebuildPairingQr();
    emitSnapshot();
  }

  void setRequireApproval(bool require) {
    requireApproval_ = require;
    emitSnapshot();
  }

  void approvePending(const QString& deviceId, int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer) {
    auto it = peersById_.find(deviceId);
    if (it == peersById_.end()) return;
    auto& peer = it->second;
    if (role_ != Role::Host || !peer->pendingApproval || peer->authorized) return;
    peer->pendingApproval = false;
    peer->authorized = true;
    peer->deckMask = std::clamp(deckMask, 0, 15);
    peer->allowMixer = allowMixer;
    peer->allowLibrary = allowLibrary;
    Q_UNUSED(allowTransfer);
    peer->allowTransfer = false;
    if (mode_ == LinkOperatingMode::Collaborative) enforceExclusiveDeckMask(deviceId, peer->deckMask);
    saveTrustedDevice(peer->deviceId, peer->name, peer->pubEd, peer->deckMask,
                      peer->allowMixer, peer->allowLibrary, peer->allowTransfer, false);
    sendPeerOwnershipAndSnapshot(*peer);
    emit notice(QStringLiteral("Approved controller: %1").arg(peer->name));
    emitSnapshot();
  }

  void rejectPending(const QString& deviceId) {
    auto it = peersById_.find(deviceId);
    if (it == peersById_.end()) return;
    sendPeerEncrypted(*it->second, LinkMsgType::Error, {{"code", "REJECTED"}, {"message", "Host rejected pairing request"}});
    closeHostPeer(it->second->socket, true);
    emitSnapshot();
  }

  void setControllerAssignment(const QString& deviceId, int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer) {
    Q_UNUSED(allowTransfer);
    if (role_ != Role::Host) return;
    const int mask = std::clamp(deckMask, 0, 15);
    if (auto it = peersById_.find(deviceId); it != peersById_.end()) {
      auto& p = *it->second;
      if (!p.authorized || p.pendingApproval) return;
      if (mode_ == LinkOperatingMode::Collaborative) enforceExclusiveDeckMask(deviceId, mask);
      p.deckMask = mask;
      p.allowMixer = allowMixer;
      p.allowLibrary = allowLibrary;
      p.allowTransfer = false;
      saveTrustedDevice(p.deviceId, p.name, p.pubEd, p.deckMask, p.allowMixer, p.allowLibrary, p.allowTransfer, false);
      sendPeerOwnership(p);
    } else if (auto tr = trusted_.find(deviceId); tr != trusted_.end()) {
      if (tr->second.revoked) return;
      tr->second.deckMask = mask;
      tr->second.allowMixer = allowMixer;
      tr->second.allowLibrary = allowLibrary;
      tr->second.allowTransfer = false;
      saveTrustedDevice(tr->second.deviceId, tr->second.name, tr->second.pubEd, mask,
                        allowMixer, allowLibrary, false, tr->second.revoked);
    }
    emitSnapshot();
  }

  void disconnectController(const QString& deviceId) {
    auto it = peersById_.find(deviceId);
    if (it == peersById_.end()) return;
    sendPeerEncrypted(*it->second, LinkMsgType::Disconnect, {{"reason", "Disconnected by host"}});
    closeHostPeer(it->second->socket, true);
    emitSnapshot();
  }

  void revokeDevice(const QString& deviceId) {
    if (role_ != Role::Host) return;
    auto tr = trusted_.find(deviceId);
    if (tr == trusted_.end()) return;
    // Release and deny in memory before attempting storage. A failed write
    // must never leave a live remote controller authorized.
    auto& rec = tr->second;
    rec.revoked = true;
    rec.restorePending = false;
    rec.deckMask = 0;
    rec.allowMixer = rec.allowLibrary = rec.allowTransfer = false;
    rec.revocationPending = true;
    rec.revocationDurable = false;
    if (auto it = peersById_.find(deviceId); it != peersById_.end()) {
      sendPeerEncrypted(*it->second, LinkMsgType::Error, {{"code", "REVOKED"}, {"message", "Access revoked by host"}});
      closeHostPeer(it->second->socket, false);
    }
    tryPersistRevocation(rec);
    if (!rec.revocationDurable)
      emit notice(QStringLiteral("Controller disconnected and blocked for this session. Revocation could not be saved; keep PHANTOM open until storage is writable."));
    else if (rec.revocationPending)
      emit notice(QStringLiteral("Device revoked. Local safety record saved; database update will retry."));
    else
      emit notice(QStringLiteral("Revoked device access: %1").arg(deviceId.left(12)));
    emitSnapshot();
  }

  void restoreDevice(const QString& deviceId) {
    // Only the local host operator can make a revoked device eligible to pair again.
    if (role_ != Role::Host) return;
    auto it = trusted_.find(deviceId);
    if (it == trusted_.end() || !it->second.revoked || it->second.restorePending || it->second.revocationPending) return;
    sqlite3_stmt* stmt = nullptr;
    const QByteArray id = deviceId.toUtf8();
    // State 2 allows a *new* PIN-authenticated request, but never old grants.
    // Persist before changing memory: a write failure must leave access revoked.
    const bool saved = db_ && sqlite3_prepare_v2(db_,
      "UPDATE phantom_link_trusted_v1 SET revoked=2, deck_mask=0, allow_mixer=0, allow_library=0, allow_transfer=0 WHERE device_id=? AND revoked IN (1,2)",
      -1, &stmt, nullptr) == SQLITE_OK &&
      sqlite3_bind_text(stmt, 1, id.constData(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
      sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db_) == 1;
    sqlite3_finalize(stmt);
    if (!saved) {
      emit notice(QStringLiteral("Could not restore device access. The device remains revoked."));
      return;
    }
    // Only discard the durable safety record after SQLite has persisted an
    // approval-required state. Failed removal leaves the device revoked.
    const auto marker = revocationMarkerPath(deviceId);
    if (!marker.isEmpty() && QFileInfo::exists(marker) && !QFile::remove(marker)) {
      emit notice(QStringLiteral("Could not clear the local revocation record. Device remains revoked."));
      return;
    }
    auto& rec = it->second;
    rec.restorePending = true;
    rec.revocationDurable = false;
    rec.deckMask = 0;
    rec.allowMixer = rec.allowLibrary = rec.allowTransfer = false;
    // Discard any held prior session. Re-pairing never adopts old permissions.
    if (auto peer = peersById_.find(deviceId); peer != peersById_.end())
      closeHostPeer(peer->second->socket, false);
    refreshPairingPin();
    emit notice(QStringLiteral("Device may pair again. Enter the new PIN and approve the request on the host."));
    emitSnapshot();
  }

  // ---- Client / Mobile Controller Slots ----
  void startDiscovery() {
    if (role_ == Role::Host) return;
    if (role_ == Role::Client &&
        (state_ == LinkConnectionState::Connected ||
         state_ == LinkConnectionState::Pairing ||
         state_ == LinkConnectionState::Synchronizing ||
         state_ == LinkConnectionState::Reconnecting)) {
      return;
    }
    discovered_.clear();
    clientLastError_.clear();
    clientLastErrorCode_.clear();
    startDiscoverySockets(false);
    state_ = LinkConnectionState::Discovering;
    if (!clientBackgrounded_) sendDiscoveryProbes();
    emitSnapshot();
  }

  void stopDiscovery() {
    if (role_ == Role::None) {
      stopDiscoverySockets();
      state_ = LinkConnectionState::Disconnected;
      emitSnapshot();
    }
  }

  void connectManual(const QString& hostIp, quint16 tcpPort, const QString& pin,
                     const QString& expectedFingerprint, int requestedMode) {
    const QString trimmedIp = hostIp.trimmed();
    if (trimmedIp.isEmpty() || tcpPort == 0) {
      clientLastErrorCode_ = QStringLiteral("INVALID_INPUT");
      clientLastError_ = friendlyLinkError(clientLastErrorCode_);
      emit notice(clientLastError_);
      emitSnapshot();
      return;
    }
    stopAllInternal();
    role_ = Role::Client;
    mode_ = static_cast<LinkOperatingMode>(std::clamp(requestedMode, 1, 3));
    targetIp_ = trimmedIp;
    targetPort_ = tcpPort;
    clientPin_ = pin.trimmed();
    expectedHostFp_ = expectedFingerprint.trimmed().toUpper();
    reconnectAttempts_ = 0;
    autoReconnect_ = true;
    clientLastError_.clear();
    clientLastErrorCode_.clear();
    latency_.reset();
    startClientSocket();
  }

  void reportClientError(const QString& code, const QString& message) {
    clientLastErrorCode_ = code;
    clientLastError_ = message.isEmpty() ? friendlyLinkError(code) : message;
    emit notice(clientLastError_);
    emitSnapshot();
  }

  void reconnectNow() {
    if (role_ != Role::Client || targetIp_.isEmpty() || targetPort_ == 0) return;
    if (clientLastErrorCode_ == QLatin1String("REVOKED") ||
        clientLastErrorCode_ == QLatin1String("REJECTED") ||
        clientLastErrorCode_ == QLatin1String("FP_MISMATCH") ||
        clientLastErrorCode_ == QLatin1String("BAD_SIG")) {
      return;
    }
    if (reconnectTimer_) reconnectTimer_->stop();
    reconnectAttempts_ = 0;
    autoReconnect_ = true;
    clientLastError_.clear();
    clientLastErrorCode_.clear();
    latency_.reset();
    startClientSocket();
  }

  void notifyApplicationState(bool active) {
    const bool wasBackgrounded = clientBackgrounded_;
    clientBackgrounded_ = !active;
    if (!active) {
      // Screen lock or app background on a controller MUST release any held remote
      // jog gestures cleanly while NEVER pausing or stopping the Windows host.
      if (role_ == Role::Client && state_ == LinkConnectionState::Connected) {
        releaseClientActiveScratches();
      }
      if (wasBackgrounded != clientBackgrounded_) emitSnapshot();
      return;
    }

    // Returning to foreground: verify liveness or resume reconnect immediately.
    if (role_ == Role::Client) {
      if (state_ == LinkConnectionState::Connected) {
        clientLastSeenMonoMs_ = monoMs();
        sendClientPing();
      } else if ((state_ == LinkConnectionState::ConnectionLost ||
                  state_ == LinkConnectionState::Reconnecting) &&
                 !targetIp_.isEmpty() && targetPort_ > 0 &&
                 clientLastErrorCode_ != QLatin1String("REVOKED") &&
                 clientLastErrorCode_ != QLatin1String("REJECTED") &&
                 clientLastErrorCode_ != QLatin1String("FP_MISMATCH") &&
                 clientLastErrorCode_ != QLatin1String("BAD_SIG")) {
        reconnectNow();
        return;
      }
    } else if (state_ == LinkConnectionState::Discovering) {
      sendDiscoveryProbes();
    }
    if (wasBackgrounded != clientBackgrounded_) emitSnapshot();
  }

  void sendCommand(const QVariantMap& cmd) {
    if (role_ != Role::Client || state_ != LinkConnectionState::Connected || !clientSocket_) return;
    QJsonObject obj = QJsonObject::fromVariantMap(cmd);
    obj["tsUs"] = monoUs();
    sendClientTcpEncrypted(LinkMsgType::Command, obj);
  }

  void sendContinuousControl(const QVariantMap& cmd) {
    if (role_ != Role::Client || state_ != LinkConnectionState::Connected) return;
    QJsonObject obj = QJsonObject::fromVariantMap(cmd);
    obj["tsUs"] = monoUs();
    if (clientUdpPort_ > 0 && udpSocket_) {
      sendClientUdpEncrypted(LinkMsgType::Command, obj);
    } else {
      sendClientTcpEncrypted(LinkMsgType::Command, obj);
    }
  }

  void sendJogEvent(int deckIdx, bool touching, double velocity, double bend, qint64 gestureTimestampUs) {
    if (role_ != Role::Client || state_ != LinkConnectionState::Connected) return;
    if (deckIdx >= 0 && deckIdx < 4) {
      if (touching) clientActiveScratchMask_ |= (1 << deckIdx);
      else clientActiveScratchMask_ &= ~(1 << deckIdx);
    }
    const qint64 ts = gestureTimestampUs > 0 ? gestureTimestampUs : monoUs();
    QJsonObject obj{
      {"deck", deckIdx},
      {"touching", touching},
      {"velocity", velocity},
      {"bend", bend},
      {"tsUs", ts}
    };
    // Send release over TCP when possible so a dropped UDP packet never delays release.
    if (!touching) {
      sendClientTcpEncrypted(LinkMsgType::JogEvent, obj);
    } else if (clientUdpPort_ > 0 && udpSocket_) {
      sendClientUdpEncrypted(LinkMsgType::JogEvent, obj);
    } else {
      sendClientTcpEncrypted(LinkMsgType::JogEvent, obj);
    }
  }

  void requestLibraryBrowse(const QString& query, int offset, int limit) {
    if (role_ != Role::Client || state_ != LinkConnectionState::Connected) return;
    sendClientTcpEncrypted(LinkMsgType::LibraryReq, {
      {"action", "browse"},
      {"query", query},
      {"offset", std::max(0, offset)},
      {"limit", std::clamp(limit, 1, 200)}
    });
  }

  void requestTrackLoad(int deckIdx, const QString& canonicalPath) {
    if (role_ != Role::Client || state_ != LinkConnectionState::Connected) return;
    sendClientTcpEncrypted(LinkMsgType::LibraryReq, {
      {"action", "load"},
      {"deck", deckIdx},
      {"path", canonicalPath}
    });
  }

  void requestTrackTransfer(const QString& canonicalPath, const QString& saveDir) {
    Q_UNUSED(canonicalPath);
    Q_UNUSED(saveDir);
    // Fail closed: existing download persistence and protocol have not passed
    // bounded streaming, atomic destination, cancellation and integrity gates.
    const QString reason = QStringLiteral("Track transfer temporarily unavailable; host playback and remote library remain available.");
    emit transferCompleted(QString(), QString(), false, reason);
    emit notice(QStringLiteral("[TRANSFER_DENIED] %1").arg(reason));
  }

  // ---- Host State Broadcast & Replies ----
  void publishHostStateSnapshot(const QVariantMap& fullState) {
    latestHostState_ = fullState;
    if (role_ != Role::Host) return;
    const QJsonObject obj = QJsonObject::fromVariantMap(fullState);
    for (auto& [id, peer] : peersById_) {
      if (peer->authorized) sendPeerEncrypted(*peer, LinkMsgType::StateSnapshot, obj);
    }
  }

  void publishHostStateDelta(const QVariantMap& deltaState) {
    if (role_ != Role::Host || peersById_.empty()) return;
    QJsonObject obj = QJsonObject::fromVariantMap(deltaState);
    obj["hostUs"] = monoUs();
    for (auto& [id, peer] : peersById_) {
      if (!peer->authorized) continue;
      if (peer->udpPort > 0 && udpSocket_) {
        sendPeerUdpEncrypted(*peer, LinkMsgType::StateDelta, obj);
      } else {
        sendPeerEncrypted(*peer, LinkMsgType::StateDelta, obj);
      }
    }
  }

  void sendLibraryResponse(const QString& deviceId, const QVariantMap& response) {
    auto it = peersById_.find(deviceId);
    if (it == peersById_.end() || !it->second->authorized) return;
    sendPeerEncrypted(*it->second, LinkMsgType::LibraryResp, QJsonObject::fromVariantMap(response));
  }

  void sendTransferReply(const QString& deviceId, const QString& canonicalPath, bool allowed, const QString& errorMsg) {
    Q_UNUSED(canonicalPath);
    Q_UNUSED(allowed);
    auto it = peersById_.find(deviceId);
    if (it == peersById_.end() || !it->second->authorized) return;
    sendPeerEncrypted(*it->second, LinkMsgType::Error, {{"code", "TRANSFER_DENIED"}, {"message",
      errorMsg.isEmpty() ? QStringLiteral("Track transfer temporarily unavailable") : errorMsg}});
  }

signals:
  void snapshotReady(const QVariantMap& status,
                     const QVariantMap& pairing,
                     const QVariantList& discovered,
                     const QVariantList& controllers,
                     const QVariantList& trusted,
                     const QVariantList& pending,
                     const QVariantMap& latency);
  void remoteStateReceived(const QVariantMap& state);
  void remoteLibraryReceived(const QVariantList& items, int total);
  void transferCompleted(const QString& savedPath, const QString& sha256Hex, bool ok, const QString& error);
  void notice(const QString& message);
  void hostRemoteCommand(const QString& deviceId, const QVariantMap& cmd);
  void hostRemoteJog(const QString& deviceId, int deckIdx, bool touching, double velocity, double bend);
  void hostScratchForceRelease(int deckIdx);
  void hostLibraryRequested(const QString& deviceId, const QString& query, int offset, int limit);
  void hostTrackLoadRequested(const QString& deviceId, int deckIdx, const QString& canonicalPath);
  void hostTransferRequested(const QString& deviceId, const QString& canonicalPath);

private:
  enum class Role { None, Host, Client };

  struct TrustedRecord {
    QString deviceId;
    QString name;
    std::array<std::uint8_t, 32> pubEd{};
    int deckMask{0x0F};
    bool allowMixer{true};
    bool allowLibrary{true};
    bool allowTransfer{false};
    bool revoked{false};
    // SQLite revoked=2 is still denied auto-trust, including in older builds.
    bool restorePending{false};
    bool revocationPending{false};
    bool revocationDurable{false};
    qint64 lastSeenMs{0};
  };

  struct HostPeer {
    QTcpSocket* socket{nullptr};
    QByteArray rxBuf;
    QString deviceId;
    QString name;
    std::array<std::uint8_t, 32> pubEd{};
    EphemeralKeyPair hostEph{};
    std::array<std::uint8_t, 32> clientEphPub{};
    std::array<std::uint8_t, 16> hostNonce{};
    std::array<std::uint8_t, 16> clientNonce{};
    std::vector<std::uint8_t> transcript;
    SessionKeys keys{};
    std::uint32_t sessionId{0};
    bool keysReady{false};
    bool authorized{false};
    bool pendingApproval{false};
    int deckMask{0x0F};
    bool allowMixer{true};
    bool allowLibrary{true};
    bool allowTransfer{false};
    std::uint64_t txTcpSeq{1};
    std::uint64_t txUdpSeq{1};
    ReplayWindow rxTcpReplay;
    ReplayWindow rxUdpReplay;
    QHostAddress udpAddr;
    quint16 udpPort{0};
    qint64 lastSeenMonoMs{0};
    int activeScratchMask{0};
    std::array<qint64, 4> lastJogTsUs{0, 0, 0, 0};
    std::array<qint64, 4> lastJogMonoMs{0, 0, 0, 0};
    qint64 lastContinuousTsUs{0};
    LatencyStats latency;
  };

  void openDatabaseAndIdentity() {
    if (sqlitePath_.isEmpty()) {
      identity_ = DeviceIdentity::generate();
      return;
    }
    if (sqlite3_open(sqlitePath_.toUtf8().constData(), &db_) != SQLITE_OK) {
      if (db_) sqlite3_close(db_);
      db_ = nullptr;
      identity_ = DeviceIdentity::generate();
      return;
    }
    sqlite3_busy_timeout(db_, 1000);
    sqlite3_exec(db_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;", nullptr, nullptr, nullptr);
    sqlite3_exec(db_,
                 "CREATE TABLE IF NOT EXISTS phantom_link_identity_v1("
                 "id INTEGER PRIMARY KEY, pub BLOB NOT NULL, priv BLOB NOT NULL, name TEXT NOT NULL);"
                 "CREATE TABLE IF NOT EXISTS phantom_link_trusted_v1("
                 "device_id TEXT PRIMARY KEY, name TEXT NOT NULL, pub BLOB NOT NULL, "
                 "deck_mask INTEGER NOT NULL, allow_mixer INTEGER NOT NULL, allow_library INTEGER NOT NULL, "
                 "allow_transfer INTEGER NOT NULL, revoked INTEGER NOT NULL, last_seen_ms INTEGER NOT NULL);",
                 nullptr, nullptr, nullptr);

    // Load or generate persistent unique Ed25519 identity (never hardcoded).
    sqlite3_stmt* stmt = nullptr;
    bool loaded = false;
    if (sqlite3_prepare_v2(db_, "SELECT pub, priv, name FROM phantom_link_identity_v1 WHERE id=1", -1, &stmt, nullptr) == SQLITE_OK) {
      if (sqlite3_step(stmt) == SQLITE_ROW &&
          sqlite3_column_bytes(stmt, 0) == 32 &&
          sqlite3_column_bytes(stmt, 1) == 32) {
        std::memcpy(identity_.pubKey.data(), sqlite3_column_blob(stmt, 0), 32);
        std::memcpy(identity_.privKey.data(), sqlite3_column_blob(stmt, 1), 32);
        const auto* nm = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        if (nm && nm[0] != '\0') deviceName_ = QString::fromUtf8(nm);
        loaded = identity_.valid();
      }
    }
    sqlite3_finalize(stmt);

    if (!loaded) {
      identity_ = DeviceIdentity::generate();
      if (sqlite3_prepare_v2(db_, "INSERT OR REPLACE INTO phantom_link_identity_v1 VALUES(1,?,?,?)", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_blob(stmt, 1, identity_.pubKey.data(), 32, SQLITE_TRANSIENT);
        sqlite3_bind_blob(stmt, 2, identity_.privKey.data(), 32, SQLITE_TRANSIENT);
        const QByteArray nm = deviceName_.toUtf8();
        sqlite3_bind_text(stmt, 3, nm.constData(), -1, SQLITE_TRANSIENT);
        sqlite3_step(stmt);
      }
      sqlite3_finalize(stmt);
    }

    // Load trusted & revoked devices.
    if (sqlite3_prepare_v2(db_,
                           "SELECT device_id, name, pub, deck_mask, allow_mixer, allow_library, allow_transfer, revoked, last_seen_ms "
                           "FROM phantom_link_trusted_v1", -1, &stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (sqlite3_column_bytes(stmt, 2) != 32) continue;
        TrustedRecord rec;
        rec.deviceId = QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0)));
        rec.name = QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1)));
        std::memcpy(rec.pubEd.data(), sqlite3_column_blob(stmt, 2), 32);
        rec.deckMask = sqlite3_column_int(stmt, 3);
        rec.allowMixer = sqlite3_column_int(stmt, 4) != 0;
        rec.allowLibrary = sqlite3_column_int(stmt, 5) != 0;
        // Stored grants from earlier versions cannot enable unverified downloads.
        rec.allowTransfer = false;
        const int restriction = sqlite3_column_int(stmt, 7);
        rec.revoked = restriction != 0;
        rec.restorePending = restriction == 2;
        const bool safetyRecord = hasRevocationMarker(rec.deviceId);
        if (safetyRecord) {
          rec.revoked = true;
          rec.restorePending = false;
          rec.revocationPending = restriction != 1;
          rec.revocationDurable = true;
        } else {
          rec.revocationDurable = restriction == 1;
        }
        if (rec.revoked) {
          rec.deckMask = 0;
          rec.allowMixer = false;
          rec.allowLibrary = false;
        }
        rec.lastSeenMs = sqlite3_column_int64(stmt, 8);
        trusted_[rec.deviceId] = rec;
      }
    }
    sqlite3_finalize(stmt);
  }

  QString revocationMarkerPath(const QString& deviceId) const {
    if (sqlitePath_.isEmpty() || sqlitePath_ == QLatin1String(":memory:")) return {};
    // Hash even internally generated IDs before using them in a file path.
    const auto suffix = QCryptographicHash::hash(deviceId.toUtf8(), QCryptographicHash::Sha256).toHex();
    return sqlitePath_ + QStringLiteral(".revoked-") + QString::fromLatin1(suffix);
  }

  bool hasRevocationMarker(const QString& deviceId) const {
    const auto path = revocationMarkerPath(deviceId);
    return !path.isEmpty() && QFileInfo::exists(path);
  }

  bool writeRevocationMarker(const QString& deviceId) const {
    const auto path = revocationMarkerPath(deviceId);
    if (path.isEmpty()) return false;
    if (QFileInfo::exists(path)) return true;
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    const QByteArray record("revoked\n");
    return file.open(QIODevice::WriteOnly) && file.write(record) == record.size() && file.commit();
  }

  bool persistTrustedRecord(const TrustedRecord& rec, bool nonBlocking = false) {
    if (!db_) return false;
    // Retry revocations without waiting on a busy SQLite writer. This
    // worker also handles controller heartbeat and gesture cleanup.
    if (nonBlocking) sqlite3_busy_timeout(db_, 0);
    sqlite3_stmt* stmt = nullptr;
    const auto id = rec.deviceId.toUtf8(), name = rec.name.toUtf8();
    const bool saved = sqlite3_prepare_v2(db_,
      "INSERT OR REPLACE INTO phantom_link_trusted_v1 VALUES(?,?,?,?,?,?,?,?,?)",
      -1, &stmt, nullptr) == SQLITE_OK &&
      sqlite3_bind_text(stmt, 1, id.constData(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
      sqlite3_bind_text(stmt, 2, name.constData(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
      sqlite3_bind_blob(stmt, 3, rec.pubEd.data(), 32, SQLITE_TRANSIENT) == SQLITE_OK &&
      sqlite3_bind_int(stmt, 4, rec.deckMask) == SQLITE_OK &&
      sqlite3_bind_int(stmt, 5, rec.allowMixer ? 1 : 0) == SQLITE_OK &&
      sqlite3_bind_int(stmt, 6, rec.allowLibrary ? 1 : 0) == SQLITE_OK &&
      sqlite3_bind_int(stmt, 7, rec.allowTransfer ? 1 : 0) == SQLITE_OK &&
      sqlite3_bind_int(stmt, 8, rec.revoked ? (rec.restorePending ? 2 : 1) : 0) == SQLITE_OK &&
      sqlite3_bind_int64(stmt, 9, rec.lastSeenMs) == SQLITE_OK &&
      sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db_) == 1;
    sqlite3_finalize(stmt);
    if (nonBlocking) sqlite3_busy_timeout(db_, 1000);
    return saved;
  }

  void tryPersistRevocation(TrustedRecord& rec) {
    if (!rec.revocationPending) return;
    if (persistTrustedRecord(rec, true)) {
      rec.revocationPending = false;
      rec.revocationDurable = true;
    } else if (!rec.revocationDurable) {
      // SQLite may be locked or its schema unavailable while the local
      // directory remains writable. An atomic record denies auto-trust
      // across restart; it is cleared only after explicit Restore Access.
      rec.revocationDurable = writeRevocationMarker(rec.deviceId);
    }
  }

  void saveTrustedDevice(const QString& deviceId, const QString& name, const std::array<std::uint8_t, 32>& pubEd,
                         int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer, bool revoked) {
    TrustedRecord rec;
    rec.deviceId = deviceId;
    rec.name = name;
    rec.pubEd = pubEd;
    rec.deckMask = deckMask;
    rec.allowMixer = allowMixer;
    rec.allowLibrary = allowLibrary;
    rec.allowTransfer = allowTransfer;
    rec.revoked = revoked;
    rec.lastSeenMs = QDateTime::currentMSecsSinceEpoch();
    trusted_[deviceId] = rec;

    if (!persistTrustedRecord(rec))
      emit notice(QStringLiteral("Could not save trusted device changes to local storage."));
  }

  void stopDiscoverySockets() {
    if (mdnsSocket_) { mdnsSocket_->close(); mdnsSocket_->deleteLater(); mdnsSocket_ = nullptr; }
    if (lanDiscSocket_) { lanDiscSocket_->close(); lanDiscSocket_->deleteLater(); lanDiscSocket_ = nullptr; }
  }

  void startDiscoverySockets(bool isHost) {
    stopDiscoverySockets();
    mdnsSocket_ = new QUdpSocket(this);
    if (mdnsSocket_->bind(QHostAddress::AnyIPv4, kMdnsPort, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
      mdnsSocket_->joinMulticastGroup(QHostAddress(QString::fromLatin1(kMdnsGroup)));
      connect(mdnsSocket_, &QUdpSocket::readyRead, this, &PhantomLinkWorker::onMdnsReadyRead);
    }
    lanDiscSocket_ = new QUdpSocket(this);
    lanDiscSocket_->bind(QHostAddress::AnyIPv4, isHost ? kLanDiscoverPort : 0,
                         QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint);
    connect(lanDiscSocket_, &QUdpSocket::readyRead, this, &PhantomLinkWorker::onLanDiscReadyRead);
  }

  void announceHostOnLan() {
    if (role_ != Role::Host || !tcpServer_ || !udpSocket_) return;
    const QString ip = detectLocalLanIp();
    const QString fp = QString::fromStdString(DeviceIdentity::shortFingerprint(identity_.pubKey));
    if (mdnsSocket_) {
      const QByteArray pkt = buildMdnsAnnouncement(deviceName_, ip, tcpServer_->serverPort(),
                                                   udpSocket_->localPort(), fp, static_cast<int>(mode_));
      mdnsSocket_->writeDatagram(pkt, QHostAddress(QString::fromLatin1(kMdnsGroup)), kMdnsPort);
    }
    if (lanDiscSocket_) {
      const QJsonObject ann{
        {"proto", "phantomlink-disc-v1"},
        {"kind", "announce"},
        {"name", deviceName_},
        {"ip", ip},
        {"port", tcpServer_->serverPort()},
        {"udpPort", udpSocket_->localPort()},
        {"fingerprint", fp},
        {"mode", static_cast<int>(mode_)}
      };
      const QByteArray raw = QJsonDocument(ann).toJson(QJsonDocument::Compact);
      for (const auto& target : collectLanBroadcastTargets()) {
        lanDiscSocket_->writeDatagram(raw, target, kLanDiscoverPort);
      }
    }
  }

  void announceHostGoodbye() {
    if (role_ != Role::Host || !lanDiscSocket_) return;
    const QString fp = QString::fromStdString(DeviceIdentity::shortFingerprint(identity_.pubKey));
    const QJsonObject bye{
      {"proto", "phantomlink-disc-v1"},
      {"kind", "goodbye"},
      {"fingerprint", fp}
    };
    const QByteArray raw = QJsonDocument(bye).toJson(QJsonDocument::Compact);
    for (const auto& target : collectLanBroadcastTargets()) {
      lanDiscSocket_->writeDatagram(raw, target, kLanDiscoverPort);
    }
    lanDiscSocket_->writeDatagram(raw, QHostAddress::LocalHost, kLanDiscoverPort);
    for (const auto& [addr, port] : recentProbeSenders_) {
      lanDiscSocket_->writeDatagram(raw, addr, port);
    }
  }

  void sendDiscoveryProbes() {
    if (mdnsSocket_) {
      mdnsSocket_->writeDatagram(buildMdnsQuery(), QHostAddress(QString::fromLatin1(kMdnsGroup)), kMdnsPort);
    }
    if (lanDiscSocket_) {
      const QJsonObject probe{{"proto", "phantomlink-disc-v1"}, {"kind", "probe"}};
      const QByteArray raw = QJsonDocument(probe).toJson(QJsonDocument::Compact);
      for (const auto& target : collectLanBroadcastTargets()) {
        lanDiscSocket_->writeDatagram(raw, target, kLanDiscoverPort);
      }
      lanDiscSocket_->writeDatagram(raw, QHostAddress::LocalHost, kLanDiscoverPort);
    }
  }

  void onMdnsReadyRead() {
    while (mdnsSocket_ && mdnsSocket_->hasPendingDatagrams()) {
      const auto dg = mdnsSocket_->receiveDatagram();
      const QByteArray data = dg.data();
      if (role_ == Role::Host) {
        // Respond if a peer queries for _phantomlink._tcp.local
        if (data.size() >= 12 && (static_cast<quint8>(data[2]) & 0x80) == 0 && data.contains("_phantomlink")) {
          announceHostOnLan();
        }
      } else if (state_ == LinkConnectionState::Discovering) {
        QVariantMap host;
        if (parseMdnsTxtAnnouncement(data, host)) {
          const QString senderIp = normalizeIpv4Address(dg.senderAddress());
          if (!senderIp.isEmpty() && senderIp != QLatin1String("0.0.0.0")) {
            host["ip"] = senderIp;
          } else if (host["ip"].toString().isEmpty()) {
            host["ip"] = dg.senderAddress().toString();
          }
          recordDiscoveredHost(host);
        }
      }
    }
  }

  void onLanDiscReadyRead() {
    while (lanDiscSocket_ && lanDiscSocket_->hasPendingDatagrams()) {
      const auto dg = lanDiscSocket_->receiveDatagram();
      const auto obj = QJsonDocument::fromJson(dg.data()).object();
      if (obj.value("proto").toString() != QLatin1String("phantomlink-disc-v1")) continue;
      const QString kind = obj.value("kind").toString();
      if (role_ == Role::Host && kind == QLatin1String("probe") && tcpServer_ && udpSocket_) {
        const auto senderKey = std::make_pair(dg.senderAddress(), static_cast<quint16>(dg.senderPort()));
        if (senderKey.second > 0 &&
            std::find(recentProbeSenders_.begin(), recentProbeSenders_.end(), senderKey) == recentProbeSenders_.end()) {
          if (recentProbeSenders_.size() >= 16) recentProbeSenders_.erase(recentProbeSenders_.begin());
          recentProbeSenders_.push_back(senderKey);
        }
        const QJsonObject ann{
          {"proto", "phantomlink-disc-v1"},
          {"kind", "announce"},
          {"name", deviceName_},
          {"ip", detectLocalLanIp()},
          {"port", tcpServer_->serverPort()},
          {"udpPort", udpSocket_->localPort()},
          {"fingerprint", QString::fromStdString(DeviceIdentity::shortFingerprint(identity_.pubKey))},
          {"mode", static_cast<int>(mode_)}
        };
        lanDiscSocket_->writeDatagram(QJsonDocument(ann).toJson(QJsonDocument::Compact),
                                      dg.senderAddress(), dg.senderPort());
      } else if (kind == QLatin1String("announce") && state_ == LinkConnectionState::Discovering) {
        QVariantMap host = obj.toVariantMap();
        const QString senderIp = normalizeIpv4Address(dg.senderAddress());
        if (!senderIp.isEmpty() && senderIp != QLatin1String("0.0.0.0")) {
          // Prefer the actual reachable sender IPv4 from the LAN packet over a
          // possibly multi-homed host advertisement.
          host["ip"] = senderIp;
        } else if (host["ip"].toString().isEmpty() || host["ip"].toString() == QLatin1String("0.0.0.0")) {
          host["ip"] = dg.senderAddress().toString();
        }
        recordDiscoveredHost(host);
      } else if (kind == QLatin1String("goodbye") && state_ == LinkConnectionState::Discovering) {
        const QString fp = obj.value("fingerprint").toString().toUpper();
        if (!fp.isEmpty() && discovered_.erase(fp) > 0) {
          emitSnapshot();
        }
      }
    }
  }

  bool isTrustedShortFingerprint(const QString& shortFp) const {
    const QString target = shortFp.trimmed().toUpper();
    if (target.isEmpty()) return false;
    for (const auto& [id, t] : trusted_) {
      if (t.revoked) continue;
      if (QString::fromStdString(DeviceIdentity::shortFingerprint(t.pubEd)).toUpper() == target) {
        return true;
      }
    }
    return false;
  }

  void recordDiscoveredHost(const QVariantMap& host) {
    const QString fp = host.value("fingerprint").toString().trimmed().toUpper();
    if (fp.isEmpty() || fp == QString::fromStdString(DeviceIdentity::shortFingerprint(identity_.pubKey)).toUpper()) return;
    QVariantMap entry = host;
    entry["fingerprint"] = fp;
    entry["lastSeenMs"] = monoMs();
    entry["previouslyPaired"] = isTrustedShortFingerprint(fp);
    entry["modeLabel"] = PhantomLinkService::modeToString(
        static_cast<LinkOperatingMode>(std::clamp(entry.value("mode", 1).toInt(), 1, 3)));
    discovered_[fp] = entry;
    emitSnapshot();
  }

  void rebuildPairingQr() {
    if (role_ != Role::Host || !tcpServer_ || !udpSocket_) {
      pairingUri_.clear();
      qrMatrix_ = QrMatrix{};
      return;
    }
    const QString ip = detectLocalLanIp();
    const QString fp = QString::fromStdString(DeviceIdentity::shortFingerprint(identity_.pubKey));
    QUrl url;
    url.setScheme(QStringLiteral("phantomlink"));
    url.setHost(QStringLiteral("v1"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("ip"), ip);
    q.addQueryItem(QStringLiteral("port"), QString::number(tcpServer_->serverPort()));
    q.addQueryItem(QStringLiteral("udp"), QString::number(udpSocket_->localPort()));
    q.addQueryItem(QStringLiteral("fp"), fp);
    q.addQueryItem(QStringLiteral("pin"), pairingPin_);
    q.addQueryItem(QStringLiteral("exp"), QString::number(pairingExpiresAtMs_ / 1000));
    q.addQueryItem(QStringLiteral("name"), deviceName_.left(24));
    url.setQuery(q);
    pairingUri_ = url.toString(QUrl::FullyEncoded);
    qrMatrix_ = QrMatrix::encode(pairingUri_.toStdString());
  }

  void releaseClientActiveScratches() {
    if (role_ != Role::Client || !clientSocket_ || !clientKeysReady_ || clientActiveScratchMask_ == 0) {
      clientActiveScratchMask_ = 0;
      return;
    }
    const qint64 ts = monoUs();
    for (int d = 0; d < 4; ++d) {
      if ((clientActiveScratchMask_ & (1 << d)) != 0) {
        sendClientTcpEncrypted(LinkMsgType::JogEvent, {
          {"deck", d},
          {"touching", false},
          {"velocity", 0.0},
          {"bend", 0.0},
          {"tsUs", ts}
        });
      }
    }
    clientActiveScratchMask_ = 0;
  }

  void closeClientSocketQuietly() {
    if (clientSocket_) {
      clientSocket_->disconnect(this);
      clientSocket_->close();
      clientSocket_->deleteLater();
      clientSocket_ = nullptr;
    }
    clientKeysReady_ = false;
    clientRxBuf_.clear();
    clientActiveScratchMask_ = 0;
  }

  void stopAllInternal() {
    if (reconnectTimer_) reconnectTimer_->stop();
    autoReconnect_ = false;

    if (role_ == Role::Host) {
      announceHostGoodbye();
    } else if (role_ == Role::Client && state_ == LinkConnectionState::Connected) {
      releaseClientActiveScratches();
    }

    // Safely release any active remote scratching on host before shutting down.
    for (auto& [sock, peer] : peersBySocket_) {
      releasePeerScratches(*peer);
      if (sock) {
        sock->disconnect(this);
        sock->close();
        sock->deleteLater();
      }
    }
    peersBySocket_.clear();
    peersById_.clear();
    peersBySid_.clear();

    if (tcpServer_) { tcpServer_->close(); tcpServer_->deleteLater(); tcpServer_ = nullptr; }
    closeClientSocketQuietly();
    if (udpSocket_) { udpSocket_->close(); udpSocket_->deleteLater(); udpSocket_ = nullptr; }
    stopDiscoverySockets();
    recentProbeSenders_.clear();

    clientSessionId_ = 0;
    clientUdpPort_ = 0;
    clientTxTcpSeq_ = 1;
    clientTxUdpSeq_ = 1;
    clientRxTcpReplay_.reset();
    clientRxUdpReplay_.reset();
    clientLastSeenMonoMs_ = 0;
    pendingPings_ = 0;
    clientPendingApproval_ = false;
    clientLastError_.clear();
    clientLastErrorCode_.clear();
    connectedHostName_.clear();
    connectedHostFp_.clear();
    connectedHostDeviceId_.clear();
    connectedHostPubEd_.fill(0);
    role_ = Role::None;
    mode_ = LinkOperatingMode::Standalone;
    state_ = LinkConnectionState::Disconnected;
    pairingUri_.clear();
    qrMatrix_ = QrMatrix{};
  }

  // ==========================================================================
  // Host TCP & UDP Session Handling
  // ==========================================================================
  void onIncomingTcpConnection() {
    while (tcpServer_ && tcpServer_->hasPendingConnections()) {
      QTcpSocket* sock = tcpServer_->nextPendingConnection();
      // Cap unauthenticated sockets so stale/flooded handshakes cannot exhaust resources.
      std::size_t pendingHandshakes = 0;
      for (const auto& [s, p] : peersBySocket_) {
        if (!p->authorized && !p->pendingApproval) ++pendingHandshakes;
      }
      if (pendingHandshakes >= kMaxPendingHandshakes) {
        sock->close();
        sock->deleteLater();
        continue;
      }
      sock->setSocketOption(QAbstractSocket::LowDelayOption, 1);
      auto peer = std::make_shared<HostPeer>();
      peer->socket = sock;
      peer->lastSeenMonoMs = monoMs();
      peersBySocket_[sock] = peer;

      connect(sock, &QTcpSocket::readyRead, this, [this, sock]() { onHostTcpReadyRead(sock); });
      connect(sock, &QTcpSocket::disconnected, this, [this, sock]() { closeHostPeer(sock, true); });
    }
  }

  void releasePeerScratches(HostPeer& peer) {
    for (int d = 0; d < 4; ++d) {
      if ((peer.activeScratchMask & (1 << d)) != 0) {
        peer.activeScratchMask &= ~(1 << d);
        emit hostScratchForceRelease(d);
      }
    }
  }

  void closeHostPeer(QTcpSocket* sock, bool emitUpdate) {
    auto it = peersBySocket_.find(sock);
    if (it == peersBySocket_.end()) return;
    auto peer = it->second;
    releasePeerScratches(*peer);
    if (!peer->deviceId.isEmpty()) {
      if (auto idIt = peersById_.find(peer->deviceId); idIt != peersById_.end() && idIt->second.get() == peer.get()) {
        peersById_.erase(idIt);
      }
    }
    if (peer->sessionId != 0) {
      if (auto sidIt = peersBySid_.find(peer->sessionId); sidIt != peersBySid_.end() && sidIt->second.get() == peer.get()) {
        peersBySid_.erase(sidIt);
      }
    }
    peersBySocket_.erase(it);
    if (sock) {
      sock->disconnect(this);
      sock->close();
      sock->deleteLater();
    }
    if (emitUpdate) emitSnapshot();
  }

  void onHostTcpReadyRead(QTcpSocket* sock) {
    auto it = peersBySocket_.find(sock);
    if (it == peersBySocket_.end()) return;
    auto peer = it->second;
    peer->rxBuf.append(sock->readAll());
    peer->lastSeenMonoMs = monoMs();

    while (true) {
      if (!peer->keysReady) {
        if (peer->rxBuf.size() < 8) return;
        if (peer->rxBuf[0] != 'P' || peer->rxBuf[1] != 'H' ||
            static_cast<std::uint8_t>(peer->rxBuf[2]) != EncryptedFrame::kProtocolVersion) {
          closeHostPeer(sock, true);
          return;
        }
        const auto type = static_cast<LinkMsgType>(static_cast<std::uint8_t>(peer->rxBuf[3]));
        const quint32 len = readU32Be(peer->rxBuf.constData() + 4);
        if (len > 65536) { closeHostPeer(sock, true); return; }
        if (peer->rxBuf.size() < static_cast<qsizetype>(8 + len)) return;
        const QByteArray body = peer->rxBuf.mid(8, static_cast<int>(len));
        peer->rxBuf.remove(0, static_cast<int>(8 + len));
        if (!handleHostHandshakeInit(*peer, type, QJsonDocument::fromJson(body).object())) {
          closeHostPeer(sock, true);
          return;
        }
      } else {
        if (peer->rxBuf.size() < static_cast<qsizetype>(EncryptedFrame::kHeaderSize)) return;
        if (peer->rxBuf[0] != 'P' || peer->rxBuf[1] != 'L') { closeHostPeer(sock, true); return; }
        const quint32 plainLen = readU32Be(peer->rxBuf.constData() + 16);
        const std::size_t totalLen = EncryptedFrame::kHeaderSize + plainLen + EncryptedFrame::kTagSize;
        if (plainLen > EncryptedFrame::kMaxPayloadBytes) { closeHostPeer(sock, true); return; }
        if (static_cast<std::size_t>(peer->rxBuf.size()) < totalLen) return;

        std::uint32_t sid = 0;
        LinkMsgType type = LinkMsgType::Error;
        std::uint64_t seq = 0;
        std::vector<std::uint8_t> plain;
        const bool ok = EncryptedFrame::open(
            peer->keys.tcpC2HKey, peer->keys.tcpC2HIv,
            reinterpret_cast<const std::uint8_t*>(peer->rxBuf.constData()), totalLen,
            sid, type, seq, plain);
        peer->rxBuf.remove(0, static_cast<int>(totalLen));
        if (!ok || sid != peer->sessionId || !peer->rxTcpReplay.acceptStrict(seq)) {
          closeHostPeer(sock, true);
          return;
        }
        const QJsonObject obj = QJsonDocument::fromJson(
            QByteArray(reinterpret_cast<const char*>(plain.data()), static_cast<int>(plain.size()))).object();
        if (!handleHostEncryptedMsg(*peer, type, obj, false)) {
          closeHostPeer(sock, true);
          return;
        }
      }
    }
  }

  bool handleHostHandshakeInit(HostPeer& peer, LinkMsgType type, const QJsonObject& obj) {
    if (type != LinkMsgType::HandshakeInit) return false;
    std::array<std::uint8_t, 32> cPubEd{}, cEphX{};
    std::array<std::uint8_t, 16> cNonce{};
    if (!fromHex(obj.value("clientPubEd").toString().toStdString(), cPubEd.data(), 32) ||
        !fromHex(obj.value("clientEphX").toString().toStdString(), cEphX.data(), 32) ||
        !fromHex(obj.value("clientNonce").toString().toStdString(), cNonce.data(), 16)) {
      return false;
    }

    peer.pubEd = cPubEd;
    peer.clientEphPub = cEphX;
    peer.clientNonce = cNonce;
    peer.deviceId = QString::fromStdString(DeviceIdentity::fingerprintHex(cPubEd));
    peer.name = obj.value("clientName").toString(QStringLiteral("Phantom Mobile")).trimmed().left(48);

    peer.hostEph = EphemeralKeyPair::generate();
    randomBytes(peer.hostNonce.data(), peer.hostNonce.size());
    do {
      randomBytes(reinterpret_cast<std::uint8_t*>(&peer.sessionId), sizeof(peer.sessionId));
    } while (peer.sessionId == 0 || peersBySid_.count(peer.sessionId) > 0);

    peer.transcript = buildTranscript(identity_.pubKey, peer.pubEd,
                                      peer.hostEph.pubKey, peer.clientEphPub,
                                      peer.hostNonce, peer.clientNonce,
                                      static_cast<std::uint8_t>(mode_));
    std::array<std::uint8_t, 64> hostSig{};
    if (!identity_.sign(peer.transcript.data(), peer.transcript.size(), hostSig)) return false;

    std::array<std::uint8_t, 32> shared{};
    if (!EphemeralKeyPair::deriveSharedSecret(peer.hostEph.privKey, peer.clientEphPub, shared)) return false;
    const auto salt = combineSalts(peer.hostNonce, peer.clientNonce);
    if (!SessionKeys::derive(shared, salt, peer.keys)) return false;
    peer.keysReady = true;

    const auto trIt = trusted_.find(peer.deviceId);
    const bool alreadyTrusted = (trIt != trusted_.end() && !trIt->second.revoked && !hasRevocationMarker(peer.deviceId));

    const QJsonObject resp{
      {"hostName", deviceName_},
      {"hostPubEd", QString::fromStdString(toHex(identity_.pubKey.data(), 32))},
      {"hostEphX", QString::fromStdString(toHex(peer.hostEph.pubKey.data(), 32))},
      {"hostNonce", QString::fromStdString(toHex(peer.hostNonce.data(), 16))},
      {"hostSig", QString::fromStdString(toHex(hostSig.data(), 64))},
      {"sessionId", static_cast<qint64>(peer.sessionId)},
      {"udpPort", udpSocket_ ? udpSocket_->localPort() : 0},
      {"mode", static_cast<int>(mode_)},
      {"alreadyTrusted", alreadyTrusted},
      {"requiresApproval", !alreadyTrusted && (requireApproval_ || (trIt != trusted_.end() && trIt->second.restorePending))}
    };
    peer.socket->write(packHandshakeFrame(LinkMsgType::HandshakeResp, resp));
    peer.socket->flush();
    return true;
  }

  int defaultDeckMaskForNewPeer() const {
    if (mode_ == LinkOperatingMode::ExtendedDeck) return 0x0C; // Decks C & D (Host owns A & B)
    if (mode_ == LinkOperatingMode::Collaborative) {
      int used = 0;
      for (const auto& [id, p] : peersById_) if (p->authorized) used |= p->deckMask;
      // Pick first unowned pair or deck cleanly
      if ((used & 0x0C) == 0) return 0x0C;
      for (int d = 0; d < 4; ++d) {
        if ((used & (1 << d)) == 0) return (1 << d);
      }
      return 0x00;
    }
    return 0x0F; // Remote Controller: Decks A-D
  }

  void enforceExclusiveDeckMask(const QString& ownerId, int newMask) {
    for (auto& [id, peer] : peersById_) {
      if (id == ownerId || !peer->authorized) continue;
      const int updated = peer->deckMask & (~newMask);
      if (updated != peer->deckMask) {
        peer->deckMask = updated;
        sendPeerOwnership(*peer);
      }
    }
  }

  bool handleHostEncryptedMsg(HostPeer& peer, LinkMsgType type, const QJsonObject& obj, bool viaUdp) {
    if (type == LinkMsgType::AuthComplete) {
      if (viaUdp || peer.authorized) return false;
      std::array<std::uint8_t, 64> clientSig{};
      if (!fromHex(obj.value("clientSig").toString().toStdString(), clientSig.data(), 64)) return false;
      if (!DeviceIdentity::verify(peer.pubEd, peer.transcript.data(), peer.transcript.size(), clientSig)) {
        sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "BAD_SIG"}, {"message", "Invalid client signature"}});
        return false;
      }

      const std::string rateKey = peer.socket->peerAddress().toString().toStdString();
      const auto nowSteady = std::chrono::steady_clock::now();
      const auto trIt = trusted_.find(peer.deviceId);
      const bool restorePending = trIt != trusted_.end() && trIt->second.restorePending;
      if (hasRevocationMarker(peer.deviceId) || (trIt != trusted_.end() && trIt->second.revoked && !restorePending)) {
        sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "REVOKED"}, {"message", "Device access revoked"}});
        return false;
      }

      if (trIt != trusted_.end() && !trIt->second.revoked) {
        peer.authorized = true;
        peer.deckMask = trIt->second.deckMask;
        peer.allowMixer = trIt->second.allowMixer;
        peer.allowLibrary = trIt->second.allowLibrary;
        peer.allowTransfer = false;
        if (mode_ == LinkOperatingMode::ExtendedDeck) peer.deckMask = (peer.deckMask & 0x0C) ? (peer.deckMask & 0x0C) : 0x0C;
      } else {
        if (rateLimiter_.isLocked(rateKey, nowSteady)) {
          sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "RATE_LIMITED"}, {"message", "Too many failed PIN attempts. Locked for 60s."}});
          return false;
        }
        if (QDateTime::currentMSecsSinceEpoch() > pairingExpiresAtMs_) {
          sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "PIN_EXPIRED"}, {"message", "Pairing PIN expired. Generate a new PIN on host."}});
          return false;
        }
        std::array<std::uint8_t, 32> providedMac{}, expectedMac{};
        const auto salt = combineSalts(peer.hostNonce, peer.clientNonce);
        const bool hexOk = fromHex(obj.value("pinMac").toString().toStdString(), providedMac.data(), 32);
        computePinMac(pairingPin_.toStdString(), salt.data(), salt.size(),
                      peer.transcript.data(), peer.transcript.size(), expectedMac);
        if (!hexOk || !constantTimeEqual(providedMac.data(), expectedMac.data(), 32)) {
          rateLimiter_.recordFailure(rateKey, nowSteady);
          sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "BAD_PIN"}, {"message", "Invalid pairing PIN"}});
          return false;
        }
        rateLimiter_.recordSuccess(rateKey);

        peer.deckMask = defaultDeckMaskForNewPeer();
        peer.allowMixer = true;
        peer.allowLibrary = true;
        peer.allowTransfer = false;

        if (requireApproval_ || restorePending) {
          if (auto old = peersById_.find(peer.deviceId); old != peersById_.end() && old->second->socket != peer.socket) {
            closeHostPeer(old->second->socket, false);
          }
          peer.pendingApproval = true;
          auto sp = peersBySocket_[peer.socket];
          peersById_[peer.deviceId] = sp;
          peersBySid_[peer.sessionId] = sp;
          sendPeerEncrypted(peer, LinkMsgType::OwnershipUpdate, {{"pendingApproval", true}});
          emit notice(QStringLiteral("Pairing request awaiting approval: %1").arg(peer.name));
          emitSnapshot();
          return true;
        }
        peer.authorized = true;
        saveTrustedDevice(peer.deviceId, peer.name, peer.pubEd, peer.deckMask,
                          peer.allowMixer, peer.allowLibrary, peer.allowTransfer, false);
      }

      // Disconnect any stale previous session from the same deviceId cleanly.
      if (auto old = peersById_.find(peer.deviceId); old != peersById_.end() && old->second->socket != peer.socket) {
        closeHostPeer(old->second->socket, false);
      }
      auto sp = peersBySocket_[peer.socket];
      peersById_[peer.deviceId] = sp;
      peersBySid_[peer.sessionId] = sp;
      if (mode_ == LinkOperatingMode::Collaborative) enforceExclusiveDeckMask(peer.deviceId, peer.deckMask);
      sendPeerOwnershipAndSnapshot(peer);
      emit notice(QStringLiteral("Controller connected: %1").arg(peer.name));
      emitSnapshot();
      return true;
    }

    if (!peer.authorized) {
      sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "UNAUTHORIZED"}, {"message", "Session not authorized"}});
      return true;
    }

    if (type == LinkMsgType::Ping) {
      const QJsonObject pong{{"t1", obj.value("t1")}, {"t2", monoUs()}, {"t3", monoUs()}};
      if (viaUdp && peer.udpPort > 0) sendPeerUdpEncrypted(peer, LinkMsgType::Pong, pong);
      else sendPeerEncrypted(peer, LinkMsgType::Pong, pong);
      return true;
    }

    if (type == LinkMsgType::Disconnect) {
      return false;
    }

    if (type == LinkMsgType::JogEvent) {
      const int deck = obj.value("deck").toInt(-1);
      if (deck < 0 || deck >= 4) return true;
      if ((peer.deckMask & (1 << deck)) == 0) {
        sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "ERR_DECK_OWNED"}, {"deck", deck}, {"message", "Deck not assigned to this controller"}});
        return true;
      }
      const qint64 tsUs = obj.value("tsUs").toVariant().toLongLong();
      if (tsUs > 0 && tsUs <= peer.lastJogTsUs[deck]) {
        return true; // Reject stale out-of-order jog gesture
      }
      if (tsUs > 0) peer.lastJogTsUs[deck] = tsUs;
      const bool touching = obj.value("touching").toBool(false);
      const double vel = std::clamp(obj.value("velocity").toDouble(0.0), -4.0, 4.0);
      const double bend = std::clamp(obj.value("bend").toDouble(0.0), -0.5, 0.5);
      if (touching) {
        peer.activeScratchMask |= (1 << deck);
        peer.lastJogMonoMs[deck] = monoMs();
      } else {
        peer.activeScratchMask &= ~(1 << deck);
      }
      emit hostRemoteJog(peer.deviceId, deck, touching, vel, bend);
      return true;
    }

    if (type == LinkMsgType::Command) {
      const QString op = obj.value("op").toString();
      const qint64 tsUs = obj.value("tsUs").toVariant().toLongLong();
      const bool isContinuous = (op == QLatin1String("level") || op == QLatin1String("filter") || op == QLatin1String("tempo"));
      if (viaUdp && isContinuous && tsUs > 0) {
        if (tsUs <= peer.lastContinuousTsUs) return true; // Stale continuous update rejected
        peer.lastContinuousTsUs = tsUs;
      }

      const bool isMixerOp = (op == QLatin1String("level") || op == QLatin1String("curve") ||
                              op == QLatin1String("splitCue") || op == QLatin1String("cueMix") ||
                              op == QLatin1String("automix"));
      if (isMixerOp) {
        if (!peer.allowMixer) {
          sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "ERR_MIXER_DENIED"}, {"message", "Mixer access disabled for this controller"}});
          return true;
        }
        // Derive the controlled deck from the actual mixer channel, not its
        // client-supplied id. Older controls may use id 4 for channel strips.
        if (op == QLatin1String("level")) {
          const int k = obj.value("k").toInt(-1);
          if (k < 0 || k >= 18) return true;
          const int deck = k >= 2 ? (k - 2) / 4 : -1;
          if (deck >= 0 && (peer.deckMask & (1 << deck)) == 0) {
            sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "ERR_DECK_OWNED"}, {"deck", deck}, {"message", "Deck mixer strip owned by another controller"}});
            return true;
          }
        }
      } else if (op != QLatin1String("sampler")) {
        const int deck = obj.value("id").toInt(-1);
        if (deck >= 0 && deck < 4 && (peer.deckMask & (1 << deck)) == 0) {
          sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "ERR_DECK_OWNED"}, {"deck", deck}, {"message", "Deck not assigned to this controller"}});
          return true;
        }
      }
      emit hostRemoteCommand(peer.deviceId, obj.toVariantMap());
      return true;
    }

    if (type == LinkMsgType::LibraryReq) {
      if (!peer.allowLibrary) {
        sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "ERR_LIBRARY_DENIED"}, {"message", "Library access disabled"}});
        return true;
      }
      const QString action = obj.value("action").toString();
      if (action == QLatin1String("browse")) {
        emit hostLibraryRequested(peer.deviceId, obj.value("query").toString(),
                                  obj.value("offset").toInt(0), obj.value("limit").toInt(50));
      } else if (action == QLatin1String("load")) {
        const int deck = obj.value("deck").toInt(-1);
        if (deck < 0 || deck >= 4 || (peer.deckMask & (1 << deck)) == 0) {
          sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "ERR_DECK_OWNED"}, {"deck", deck}, {"message", "Deck not assigned to this controller"}});
          return true;
        }
        emit hostTrackLoadRequested(peer.deviceId, deck, obj.value("path").toString());
      }
      return true;
    }

    if (type == LinkMsgType::TransferReq) {
      // Reject requests from legacy peers as well as this client.
      sendPeerEncrypted(peer, LinkMsgType::Error, {{"code", "TRANSFER_DENIED"}, {"message", "Track transfer temporarily unavailable"}});
      return true;
    }

    return true;
  }

  void onHostUdpReadyRead() {
    while (udpSocket_ && udpSocket_->hasPendingDatagrams()) {
      const auto dg = udpSocket_->receiveDatagram();
      const QByteArray raw = dg.data();
      if (raw.size() < static_cast<qsizetype>(EncryptedFrame::kHeaderSize + EncryptedFrame::kTagSize)) continue;
      if (raw[0] != 'P' || raw[1] != 'L') continue;
      const std::uint32_t sid = readU32Be(raw.constData() + 4);
      auto it = peersBySid_.find(sid);
      if (it == peersBySid_.end() || !it->second->authorized) continue;
      auto& peer = *it->second;

      std::uint32_t outSid = 0;
      LinkMsgType type = LinkMsgType::Error;
      std::uint64_t seq = 0;
      std::vector<std::uint8_t> plain;
      if (!EncryptedFrame::open(peer.keys.udpC2HKey, peer.keys.udpC2HIv,
                                reinterpret_cast<const std::uint8_t*>(raw.constData()),
                                static_cast<std::size_t>(raw.size()),
                                outSid, type, seq, plain)) {
        continue;
      }
      if (!peer.rxUdpReplay.accept(seq)) continue;
      peer.udpAddr = dg.senderAddress();
      peer.udpPort = dg.senderPort();
      peer.lastSeenMonoMs = monoMs();
      const QJsonObject obj = QJsonDocument::fromJson(
          QByteArray(reinterpret_cast<const char*>(plain.data()), static_cast<int>(plain.size()))).object();
      handleHostEncryptedMsg(peer, type, obj, true);
    }
  }

  void sendPeerEncrypted(HostPeer& peer, LinkMsgType type, const QJsonObject& obj) {
    if (!peer.socket || !peer.keysReady) return;
    const QByteArray pkt = packEncryptedJson(peer.keys.tcpH2CKey, peer.keys.tcpH2CIv,
                                             peer.sessionId, type, peer.txTcpSeq++, obj);
    if (!pkt.isEmpty()) {
      peer.socket->write(pkt);
      peer.socket->flush();
    }
  }

  void sendPeerUdpEncrypted(HostPeer& peer, LinkMsgType type, const QJsonObject& obj) {
    if (!udpSocket_ || !peer.keysReady || peer.udpPort == 0) return;
    const QByteArray pkt = packEncryptedJson(peer.keys.udpH2CKey, peer.keys.udpH2CIv,
                                             peer.sessionId, type, peer.txUdpSeq++, obj);
    if (!pkt.isEmpty()) {
      udpSocket_->writeDatagram(pkt, peer.udpAddr, peer.udpPort);
    }
  }

  void sendPeerOwnership(HostPeer& peer) {
    sendPeerEncrypted(peer, LinkMsgType::OwnershipUpdate, {
      {"pendingApproval", false},
      {"mode", static_cast<int>(mode_)},
      {"deckMask", peer.deckMask},
      {"allowMixer", peer.allowMixer},
      {"allowLibrary", peer.allowLibrary},
      {"allowTransfer", peer.allowTransfer}
    });
  }

  void sendPeerOwnershipAndSnapshot(HostPeer& peer) {
    sendPeerOwnership(peer);
    if (!latestHostState_.isEmpty()) {
      sendPeerEncrypted(peer, LinkMsgType::StateSnapshot, QJsonObject::fromVariantMap(latestHostState_));
    }
  }

  // ==========================================================================
  // Client / Mobile Controller TCP & UDP Handling
  // ==========================================================================
  void startClientSocket() {
    closeClientSocketQuietly();
    if (!udpSocket_) {
      udpSocket_ = new QUdpSocket(this);
      udpSocket_->bind(QHostAddress::AnyIPv4, 0, QUdpSocket::ShareAddress);
      connect(udpSocket_, &QUdpSocket::readyRead, this, &PhantomLinkWorker::onClientUdpReadyRead);
    }
    clientSessionId_ = 0;
    clientUdpPort_ = 0;
    clientTxTcpSeq_ = 1;
    clientTxUdpSeq_ = 1;
    clientRxTcpReplay_.reset();
    clientRxUdpReplay_.reset();
    clientLastSeenMonoMs_ = monoMs();
    pendingPings_ = 0;
    clientPendingApproval_ = false;
    state_ = reconnectAttempts_ > 0 ? LinkConnectionState::Reconnecting : LinkConnectionState::Pairing;
    emitSnapshot();

    clientSocket_ = new QTcpSocket(this);
    clientSocket_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    connect(clientSocket_, &QTcpSocket::connected, this, &PhantomLinkWorker::onClientConnected);
    connect(clientSocket_, &QTcpSocket::readyRead, this, &PhantomLinkWorker::onClientTcpReadyRead);
    connect(clientSocket_, &QTcpSocket::disconnected, this, &PhantomLinkWorker::onClientDisconnected);
    connect(clientSocket_, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError err) {
      if (role_ != Role::Client || state_ == LinkConnectionState::Disconnected) return;
      if (err == QAbstractSocket::ConnectionRefusedError ||
          err == QAbstractSocket::HostNotFoundError ||
          err == QAbstractSocket::NetworkError ||
          err == QAbstractSocket::SocketTimeoutError) {
        if (clientLastErrorCode_.isEmpty()) {
          clientLastErrorCode_ = QStringLiteral("UNREACHABLE");
          clientLastError_ = friendlyLinkError(clientLastErrorCode_);
        }
      }
      scheduleClientReconnect();
    });
    clientSocket_->connectToHost(targetIp_, targetPort_);
  }

  void onClientConnected() {
    clientLastSeenMonoMs_ = monoMs();
    clientEph_ = EphemeralKeyPair::generate();
    randomBytes(clientNonce_.data(), clientNonce_.size());
    const QJsonObject init{
      {"clientName", deviceName_},
      {"clientPubEd", QString::fromStdString(toHex(identity_.pubKey.data(), 32))},
      {"clientEphX", QString::fromStdString(toHex(clientEph_.pubKey.data(), 32))},
      {"clientNonce", QString::fromStdString(toHex(clientNonce_.data(), 16))},
      {"requestedMode", static_cast<int>(mode_)},
      {"protoVer", EncryptedFrame::kProtocolVersion}
    };
    clientSocket_->write(packHandshakeFrame(LinkMsgType::HandshakeInit, init));
    clientSocket_->flush();
  }

  void onClientDisconnected() {
    if (role_ != Role::Client || state_ == LinkConnectionState::Disconnected) return;
    clientKeysReady_ = false;
    clientActiveScratchMask_ = 0;
    scheduleClientReconnect();
  }

  void scheduleClientReconnect() {
    if (role_ != Role::Client) return;
    if (reconnectTimer_ && reconnectTimer_->isActive()) return; // Deduplicate simultaneous errorOccurred + disconnected
    if (!autoReconnect_) {
      if (state_ != LinkConnectionState::Disconnected) {
        state_ = LinkConnectionState::ConnectionLost;
        if (clientLastErrorCode_.isEmpty()) {
          clientLastErrorCode_ = QStringLiteral("CONNECTION_LOST");
          clientLastError_ = friendlyLinkError(clientLastErrorCode_);
        }
        emitSnapshot();
      }
      return;
    }
    ++reconnectAttempts_;
    if (reconnectAttempts_ > kMaxReconnectAttempts) {
      state_ = LinkConnectionState::ConnectionLost;
      if (clientLastErrorCode_.isEmpty()) {
        clientLastErrorCode_ = QStringLiteral("CONNECTION_LOST");
        clientLastError_ = friendlyLinkError(clientLastErrorCode_);
      }
      emit notice(QStringLiteral("Connection lost to PHANTOM host %1:%2").arg(targetIp_).arg(targetPort_));
      emitSnapshot();
      return;
    }
    state_ = LinkConnectionState::Reconnecting;
    emitSnapshot();
    reconnectTimer_->start(std::min(3000, 300 * reconnectAttempts_));
  }

  void attemptReconnect() {
    if (role_ == Role::Client && autoReconnect_) startClientSocket();
  }

  void onClientTcpReadyRead() {
    if (!clientSocket_) return;
    clientRxBuf_.append(clientSocket_->readAll());
    clientLastSeenMonoMs_ = monoMs();

    while (true) {
      if (!clientKeysReady_) {
        if (clientRxBuf_.size() < 8) return;
        if (clientRxBuf_[0] != 'P' || clientRxBuf_[1] != 'H') {
          autoReconnect_ = false;
          clientLastErrorCode_ = QStringLiteral("BAD_SIG");
          clientLastError_ = friendlyLinkError(clientLastErrorCode_);
          state_ = LinkConnectionState::Disconnected;
          closeClientSocketQuietly();
          emitSnapshot();
          return;
        }
        const auto type = static_cast<LinkMsgType>(static_cast<std::uint8_t>(clientRxBuf_[3]));
        const quint32 len = readU32Be(clientRxBuf_.constData() + 4);
        if (len > 65536) {
          autoReconnect_ = false;
          clientLastErrorCode_ = QStringLiteral("BAD_SIG");
          clientLastError_ = friendlyLinkError(clientLastErrorCode_);
          state_ = LinkConnectionState::Disconnected;
          closeClientSocketQuietly();
          emitSnapshot();
          return;
        }
        if (clientRxBuf_.size() < static_cast<qsizetype>(8 + len)) return;
        const QByteArray body = clientRxBuf_.mid(8, static_cast<int>(len));
        clientRxBuf_.remove(0, static_cast<int>(8 + len));
        if (!handleClientHandshakeResp(type, QJsonDocument::fromJson(body).object())) {
          autoReconnect_ = false;
          state_ = LinkConnectionState::Disconnected;
          closeClientSocketQuietly();
          emitSnapshot();
          return;
        }
      } else {
        if (clientRxBuf_.size() < static_cast<qsizetype>(EncryptedFrame::kHeaderSize)) return;
        if (clientRxBuf_[0] != 'P' || clientRxBuf_[1] != 'L') { clientSocket_->close(); return; }
        const quint32 plainLen = readU32Be(clientRxBuf_.constData() + 16);
        const std::size_t totalLen = EncryptedFrame::kHeaderSize + plainLen + EncryptedFrame::kTagSize;
        if (plainLen > EncryptedFrame::kMaxPayloadBytes) { clientSocket_->close(); return; }
        if (static_cast<std::size_t>(clientRxBuf_.size()) < totalLen) return;

        std::uint32_t sid = 0;
        LinkMsgType type = LinkMsgType::Error;
        std::uint64_t seq = 0;
        std::vector<std::uint8_t> plain;
        const bool ok = EncryptedFrame::open(
            clientKeys_.tcpH2CKey, clientKeys_.tcpH2CIv,
            reinterpret_cast<const std::uint8_t*>(clientRxBuf_.constData()), totalLen,
            sid, type, seq, plain);
        clientRxBuf_.remove(0, static_cast<int>(totalLen));
        if (!ok || sid != clientSessionId_ || !clientRxTcpReplay_.acceptStrict(seq)) {
          clientSocket_->close();
          return;
        }
        const QJsonObject obj = QJsonDocument::fromJson(
            QByteArray(reinterpret_cast<const char*>(plain.data()), static_cast<int>(plain.size()))).object();
        handleClientEncryptedMsg(type, obj);
      }
    }
  }

  bool handleClientHandshakeResp(LinkMsgType type, const QJsonObject& obj) {
    if (type != LinkMsgType::HandshakeResp) return false;
    std::array<std::uint8_t, 32> hPubEd{}, hEphX{};
    std::array<std::uint8_t, 16> hNonce{};
    std::array<std::uint8_t, 64> hSig{};
    if (!fromHex(obj.value("hostPubEd").toString().toStdString(), hPubEd.data(), 32) ||
        !fromHex(obj.value("hostEphX").toString().toStdString(), hEphX.data(), 32) ||
        !fromHex(obj.value("hostNonce").toString().toStdString(), hNonce.data(), 16) ||
        !fromHex(obj.value("hostSig").toString().toStdString(), hSig.data(), 64)) {
      clientLastErrorCode_ = QStringLiteral("BAD_SIG");
      clientLastError_ = friendlyLinkError(clientLastErrorCode_);
      return false;
    }

    const QString actualShortFp = QString::fromStdString(DeviceIdentity::shortFingerprint(hPubEd));
    const QString actualFullFp = QString::fromStdString(DeviceIdentity::fingerprintHex(hPubEd)).toUpper();
    if (!expectedHostFp_.isEmpty() && expectedHostFp_ != actualShortFp && expectedHostFp_ != actualFullFp) {
      clientLastErrorCode_ = QStringLiteral("FP_MISMATCH");
      clientLastError_ = friendlyLinkError(clientLastErrorCode_);
      emit notice(QStringLiteral("Security alert: Host identity fingerprint mismatch (%1 != %2)").arg(actualShortFp, expectedHostFp_));
      return false;
    }

    const int hostMode = obj.value("mode").toInt(static_cast<int>(mode_));
    const auto transcript = buildTranscript(hPubEd, identity_.pubKey,
                                            hEphX, clientEph_.pubKey,
                                            hNonce, clientNonce_,
                                            static_cast<std::uint8_t>(hostMode));
    if (!DeviceIdentity::verify(hPubEd, transcript.data(), transcript.size(), hSig)) {
      clientLastErrorCode_ = QStringLiteral("BAD_SIG");
      clientLastError_ = friendlyLinkError(clientLastErrorCode_);
      emit notice(QStringLiteral("Security alert: Invalid host Ed25519 signature."));
      return false;
    }

    std::array<std::uint8_t, 32> shared{};
    if (!EphemeralKeyPair::deriveSharedSecret(clientEph_.privKey, hEphX, shared)) return false;
    const auto salt = combineSalts(hNonce, clientNonce_);
    if (!SessionKeys::derive(shared, salt, clientKeys_)) return false;

    clientSessionId_ = static_cast<std::uint32_t>(obj.value("sessionId").toVariant().toULongLong());
    clientUdpPort_ = static_cast<quint16>(obj.value("udpPort").toInt(0));
    connectedHostName_ = obj.value("hostName").toString(QStringLiteral("PHANTOM Host"));
    connectedHostFp_ = actualShortFp;
    connectedHostDeviceId_ = actualFullFp.toLower();
    connectedHostPubEd_ = hPubEd;
    expectedHostFp_ = actualShortFp; // Pin host identity for subsequent reconnects
    mode_ = static_cast<LinkOperatingMode>(std::clamp(hostMode, 1, 3));
    clientKeysReady_ = true;

    std::array<std::uint8_t, 64> clientSig{};
    if (!identity_.sign(transcript.data(), transcript.size(), clientSig)) return false;
    std::array<std::uint8_t, 32> pinMac{};
    computePinMac(clientPin_.toStdString(), salt.data(), salt.size(),
                  transcript.data(), transcript.size(), pinMac);

    state_ = LinkConnectionState::Synchronizing;
    sendClientTcpEncrypted(LinkMsgType::AuthComplete, {
      {"clientSig", QString::fromStdString(toHex(clientSig.data(), 64))},
      {"pinMac", QString::fromStdString(toHex(pinMac.data(), 32))}
    });
    emitSnapshot();
    return true;
  }

  void handleClientEncryptedMsg(LinkMsgType type, const QJsonObject& obj) {
    if (type == LinkMsgType::OwnershipUpdate) {
      if (obj.value("pendingApproval").toBool(false)) {
        clientPendingApproval_ = true;
        clientLastError_.clear();
        clientLastErrorCode_.clear();
        state_ = LinkConnectionState::Pairing;
        emit notice(QStringLiteral("Waiting for host approval on %1...").arg(connectedHostName_));
        emitSnapshot();
        return;
      }
      clientPendingApproval_ = false;
      clientDeckMask_ = obj.value("deckMask").toInt(0x0F);
      clientAllowMixer_ = obj.value("allowMixer").toBool(true);
      clientAllowLibrary_ = obj.value("allowLibrary").toBool(true);
      // Older hosts may advertise a grant; this build never accepts downloads.
      mode_ = static_cast<LinkOperatingMode>(std::clamp(obj.value("mode").toInt(static_cast<int>(mode_)), 1, 3));
      reconnectAttempts_ = 0;
      clientLastSeenMonoMs_ = monoMs();
      pendingPings_ = 0;
      clientLastError_.clear();
      clientLastErrorCode_.clear();
      state_ = LinkConnectionState::Connected;
      // Persist authenticated host identity on the client so future Wi-Fi scans
      // recognize it as already paired and enable one-tap zero-PIN reconnect.
      if (!connectedHostDeviceId_.isEmpty()) {
        const auto prior = trusted_.find(connectedHostDeviceId_);
        // Acting as a client must not silently undo a prior host-side
        // revocation of that identity. Only local Restore Access may do so.
        if (!hasRevocationMarker(connectedHostDeviceId_) &&
            (prior == trusted_.end() || !prior->second.revoked))
          saveTrustedDevice(connectedHostDeviceId_, connectedHostName_, connectedHostPubEd_,
                            clientDeckMask_, clientAllowMixer_, clientAllowLibrary_, false, false);
      }
      // Prime UDP path immediately with an authenticated ping so Host binds our UDP endpoint
      sendClientPing();
      emitSnapshot();
      return;
    }

    if (type == LinkMsgType::StateSnapshot || type == LinkMsgType::StateDelta) {
      emit remoteStateReceived(obj.toVariantMap());
      return;
    }

    if (type == LinkMsgType::Pong) {
      const qint64 t1 = obj.value("t1").toVariant().toLongLong();
      const qint64 t2 = obj.value("t2").toVariant().toLongLong();
      const qint64 t3 = obj.value("t3").toVariant().toLongLong();
      const qint64 t4 = monoUs();
      const double rttUs = std::max(0.0, static_cast<double>((t4 - t1) - (t3 - t2)));
      latency_.recordRttUs(rttUs);
      pendingPings_ = std::max(0, pendingPings_ - 1);
      emitSnapshot();
      return;
    }

    if (type == LinkMsgType::LibraryResp) {
      emit remoteLibraryReceived(obj.value("items").toArray().toVariantList(), obj.value("total").toInt(0));
      return;
    }

    if (type == LinkMsgType::TransferChunk) {
      // Never accumulate or write bytes from a legacy or unsolicited transfer.
      emit notice(QStringLiteral("[TRANSFER_DENIED] Unrequested track transfer discarded"));
      return;
    }

    if (type == LinkMsgType::Error) {
      const QString code = obj.value("code").toString();
      const QString msg = obj.value("message").toString(QStringLiteral("Phantom Link error"));
      emit notice(QStringLiteral("[%1] %2").arg(code, msg));
      if (code == QLatin1String("REVOKED") || code == QLatin1String("BAD_PIN") ||
          code == QLatin1String("PIN_EXPIRED") || code == QLatin1String("RATE_LIMITED") ||
          code == QLatin1String("REJECTED") || code == QLatin1String("BAD_SIG")) {
        autoReconnect_ = false;
        clientPendingApproval_ = false;
        clientLastErrorCode_ = code;
        clientLastError_ = friendlyLinkError(code, msg);
        state_ = LinkConnectionState::Disconnected;
        closeClientSocketQuietly();
        emitSnapshot();
      }
      return;
    }

    if (type == LinkMsgType::Disconnect) {
      autoReconnect_ = false;
      clientPendingApproval_ = false;
      clientLastErrorCode_ = QStringLiteral("DISCONNECTED_BY_HOST");
      clientLastError_ = friendlyLinkError(clientLastErrorCode_, obj.value("reason").toString());
      state_ = LinkConnectionState::Disconnected;
      closeClientSocketQuietly();
      emit notice(obj.value("reason").toString(QStringLiteral("Disconnected from host")));
      emitSnapshot();
    }
  }

  void onClientUdpReadyRead() {
    while (udpSocket_ && udpSocket_->hasPendingDatagrams()) {
      const auto dg = udpSocket_->receiveDatagram();
      const QByteArray raw = dg.data();
      if (!clientKeysReady_ || raw.size() < static_cast<qsizetype>(EncryptedFrame::kHeaderSize + EncryptedFrame::kTagSize)) continue;
      std::uint32_t sid = 0;
      LinkMsgType type = LinkMsgType::Error;
      std::uint64_t seq = 0;
      std::vector<std::uint8_t> plain;
      if (!EncryptedFrame::open(clientKeys_.udpH2CKey, clientKeys_.udpH2CIv,
                                reinterpret_cast<const std::uint8_t*>(raw.constData()),
                                static_cast<std::size_t>(raw.size()),
                                sid, type, seq, plain)) {
        continue;
      }
      if (sid != clientSessionId_ || !clientRxUdpReplay_.accept(seq)) continue;
      clientLastSeenMonoMs_ = monoMs();
      const QJsonObject obj = QJsonDocument::fromJson(
          QByteArray(reinterpret_cast<const char*>(plain.data()), static_cast<int>(plain.size()))).object();
      handleClientEncryptedMsg(type, obj);
    }
  }

  void sendClientTcpEncrypted(LinkMsgType type, const QJsonObject& obj) {
    if (!clientSocket_ || !clientKeysReady_) return;
    const QByteArray pkt = packEncryptedJson(clientKeys_.tcpC2HKey, clientKeys_.tcpC2HIv,
                                             clientSessionId_, type, clientTxTcpSeq_++, obj);
    if (!pkt.isEmpty()) {
      clientSocket_->write(pkt);
      clientSocket_->flush();
    }
  }

  void sendClientUdpEncrypted(LinkMsgType type, const QJsonObject& obj) {
    if (!udpSocket_ || !clientKeysReady_ || clientUdpPort_ == 0) return;
    const QByteArray pkt = packEncryptedJson(clientKeys_.udpC2HKey, clientKeys_.udpC2HIv,
                                             clientSessionId_, type, clientTxUdpSeq_++, obj);
    if (!pkt.isEmpty()) {
      udpSocket_->writeDatagram(pkt, QHostAddress(targetIp_), clientUdpPort_);
    }
  }

  void sendClientPing() {
    if (role_ != Role::Client || !clientKeysReady_) return;
    latency_.recordPacketSent();
    if (pendingPings_ >= 2) latency_.recordPacketLost(1);
    ++pendingPings_;
    const QJsonObject ping{{"t1", monoUs()}};
    if (clientUdpPort_ > 0 && udpSocket_) sendClientUdpEncrypted(LinkMsgType::Ping, ping);
    else sendClientTcpEncrypted(LinkMsgType::Ping, ping);
  }

  // ==========================================================================
  // Heartbeats, Watchdogs & Snapshot Publishing
  // ==========================================================================
  void onHeartbeatTick() {
    const qint64 now = monoMs();
    for (auto& [id, rec] : trusted_) {
      if (!rec.revocationPending) continue;
      const bool wasDurable = rec.revocationDurable;
      tryPersistRevocation(rec);
      if (!rec.revocationPending || rec.revocationDurable != wasDurable) {
        emit notice(rec.revocationPending ? QStringLiteral("Local revocation record saved. Database update will retry.")
                                         : QStringLiteral("Device revocation saved."));
        emitSnapshot();
      }
      break; // bound storage work per heartbeat
    }
    if (role_ == Role::Host) {
      announceHostOnLan();
      std::vector<QTcpSocket*> dead;
      for (auto& [sock, peer] : peersBySocket_) {
        const qint64 limit = (peer->authorized || peer->pendingApproval) ? kPeerTimeoutMs : kHandshakeTimeoutMs;
        if (now - peer->lastSeenMonoMs > limit) dead.push_back(sock);
      }
      for (auto* sock : dead) closeHostPeer(sock, false);
      if (!dead.empty()) emitSnapshot();
    } else if (role_ == Role::Client && state_ == LinkConnectionState::Connected) {
      sendClientPing();
      if (!clientBackgrounded_ && clientLastSeenMonoMs_ > 0 && (now - clientLastSeenMonoMs_ > kPeerTimeoutMs)) {
        if (clientSocket_) clientSocket_->abort();
      }
    } else if (state_ == LinkConnectionState::Discovering) {
      bool pruned = false;
      for (auto it = discovered_.begin(); it != discovered_.end(); ) {
        const qint64 seen = it->second.value("lastSeenMs").toLongLong();
        if (seen > 0 && (now - seen) > kDiscoveryStaleMs) {
          it = discovered_.erase(it);
          pruned = true;
        } else {
          ++it;
        }
      }
      if (!clientBackgrounded_) sendDiscoveryProbes();
      if (pruned) emitSnapshot();
    }
  }

  void onWatchdogTick() {
    if (role_ != Role::Host) return;
    const qint64 now = monoMs();
    for (auto& [sock, peer] : peersBySocket_) {
      if (peer->activeScratchMask == 0) continue;
      for (int d = 0; d < 4; ++d) {
        if ((peer->activeScratchMask & (1 << d)) != 0 &&
            (now - peer->lastJogMonoMs[d]) > kScratchWatchdogMs) {
          peer->activeScratchMask &= ~(1 << d);
          emit hostScratchForceRelease(d);
        }
      }
    }
  }

  void emitSnapshot() {
    QVariantMap st;
    st["state"] = static_cast<int>(state_);
    st["stateLabel"] = PhantomLinkService::stateToString(state_);
    st["mode"] = static_cast<int>(mode_);
    st["modeLabel"] = PhantomLinkService::modeToString(mode_);
    st["role"] = role_ == Role::Host ? QStringLiteral("host")
                : (role_ == Role::Client ? QStringLiteral("client") : QStringLiteral("standalone"));
    st["deviceName"] = deviceName_;
    st["deviceId"] = QString::fromStdString(DeviceIdentity::fingerprintHex(identity_.pubKey));
    st["fingerprint"] = QString::fromStdString(DeviceIdentity::shortFingerprint(identity_.pubKey));
    st["localIp"] = detectLocalLanIp();
    st["tcpPort"] = tcpServer_ ? static_cast<int>(tcpServer_->serverPort()) : 0;
    st["udpPort"] = udpSocket_ ? static_cast<int>(udpSocket_->localPort()) : 0;
    st["port"] = st["tcpPort"]; // legacy alias
    st["offline"] = true;
    st["requireApproval"] = requireApproval_;
    st["revocationSavePending"] = std::any_of(trusted_.begin(), trusted_.end(),
        [](const auto& item){ return item.second.revocationPending; });
    st["revocationNotDurable"] = std::any_of(trusted_.begin(), trusted_.end(),
        [](const auto& item){ return item.second.revocationPending && !item.second.revocationDurable; });
    st["connectedHostName"] = connectedHostName_;
    st["connectedHostFp"] = connectedHostFp_;
    st["targetIp"] = targetIp_;
    st["targetPort"] = static_cast<int>(targetPort_);
    st["pendingApproval"] = clientPendingApproval_;
    st["lastError"] = clientLastError_;
    st["lastErrorCode"] = clientLastErrorCode_;
    st["reconnectAttempt"] = reconnectAttempts_;
    st["reconnectMax"] = kMaxReconnectAttempts;
    const bool blockedError = (clientLastErrorCode_ == QLatin1String("REVOKED") ||
                               clientLastErrorCode_ == QLatin1String("REJECTED") ||
                               clientLastErrorCode_ == QLatin1String("FP_MISMATCH") ||
                               clientLastErrorCode_ == QLatin1String("BAD_SIG") ||
                               clientLastErrorCode_ == QLatin1String("BAD_PIN") ||
                               clientLastErrorCode_ == QLatin1String("PIN_EXPIRED") ||
                               clientLastErrorCode_ == QLatin1String("RATE_LIMITED"));
    st["canReconnect"] = (role_ == Role::Client &&
                          (state_ == LinkConnectionState::ConnectionLost ||
                           state_ == LinkConnectionState::Reconnecting ||
                           (state_ == LinkConnectionState::Disconnected &&
                            clientLastErrorCode_ == QLatin1String("DISCONNECTED_BY_HOST"))) &&
                          !targetIp_.isEmpty() && targetPort_ > 0 && !blockedError);
    st["clientBackgrounded"] = clientBackgrounded_;
    st["deckMask"] = clientDeckMask_;
    st["allowMixer"] = clientAllowMixer_;
    st["allowLibrary"] = clientAllowLibrary_;
    st["allowTransfer"] = false;
    st["transferAvailable"] = false;

    QVariantMap pairing;
    pairing["pin"] = pairingPin_;
    pairing["uri"] = pairingUri_;
    pairing["expiresAtMs"] = pairingExpiresAtMs_;
    pairing["ttlSec"] = std::max<qint64>(0, (pairingExpiresAtMs_ - QDateTime::currentMSecsSinceEpoch()) / 1000);
    pairing["qrSize"] = qrMatrix_.size;
    QVariantList qrFlat;
    qrFlat.reserve(static_cast<int>(qrMatrix_.modules.size()));
    for (auto m : qrMatrix_.modules) qrFlat.append(static_cast<int>(m));
    pairing["qrModules"] = qrFlat;

    QVariantList disc;
    for (const auto& [fp, item] : discovered_) disc.append(item);

    QVariantList ctrls;
    QVariantList pend;
    for (const auto& [id, p] : peersById_) {
      QVariantMap m;
      m["deviceId"] = p->deviceId;
      m["shortFp"] = QString::fromStdString(DeviceIdentity::shortFingerprint(p->pubEd));
      m["name"] = p->name;
      m["ip"] = p->socket ? normalizeIpv4Address(p->socket->peerAddress()) : QString();
      if (m["ip"].toString().isEmpty() && p->socket) m["ip"] = p->socket->peerAddress().toString();
      m["deckMask"] = p->deckMask;
      m["allowMixer"] = p->allowMixer;
      m["allowLibrary"] = p->allowLibrary;
      m["allowTransfer"] = p->allowTransfer;
      m["scratchingMask"] = p->activeScratchMask;
      if (p->pendingApproval) pend.append(m);
      else if (p->authorized) ctrls.append(m);
    }

    QVariantList trustList;
    for (const auto& [id, t] : trusted_) {
      trustList.append(QVariantMap{
        {"deviceId", t.deviceId},
        {"shortFp", QString::fromStdString(DeviceIdentity::shortFingerprint(t.pubEd))},
        {"name", t.name},
        {"deckMask", t.deckMask},
        {"allowMixer", t.allowMixer},
        {"allowLibrary", t.allowLibrary},
        {"allowTransfer", t.allowTransfer},
        {"revoked", t.revoked},
        {"restorePending", t.restorePending},
        {"revocationPending", t.revocationPending},
        {"revocationDurable", t.revocationDurable},
        {"lastSeenMs", t.lastSeenMs}
      });
    }

    QVariantMap lat;
    lat["lastMs"] = latency_.lastMs();
    lat["medianMs"] = latency_.medianMs();
    lat["p95Ms"] = latency_.p95Ms();
    lat["p99Ms"] = latency_.p99Ms();
    lat["jitterMs"] = latency_.jitterMs();
    lat["lossPercent"] = latency_.lossPercent();
    lat["samples"] = static_cast<int>(latency_.sampleCount());
    lat["quality"] = QString::fromLatin1(latency_.qualityLabel());

    emit snapshotReady(st, pairing, disc, ctrls, trustList, pend, lat);
  }

  QString sqlitePath_;
  QString deviceName_;
  sqlite3* db_{nullptr};
  DeviceIdentity identity_{};
  PinRateLimiter rateLimiter_{5, 60};

  Role role_{Role::None};
  LinkOperatingMode mode_{LinkOperatingMode::Standalone};
  LinkConnectionState state_{LinkConnectionState::Disconnected};
  bool requireApproval_{false};

  QTcpServer* tcpServer_{nullptr};
  QUdpSocket* udpSocket_{nullptr};
  QUdpSocket* mdnsSocket_{nullptr};
  QUdpSocket* lanDiscSocket_{nullptr};
  QTimer* heartbeatTimer_{nullptr};
  QTimer* watchdogTimer_{nullptr};
  QTimer* reconnectTimer_{nullptr};

  QString pairingPin_;
  qint64 pairingExpiresAtMs_{0};
  QString pairingUri_;
  QrMatrix qrMatrix_{};
  QVariantMap latestHostState_;

  std::unordered_map<QTcpSocket*, std::shared_ptr<HostPeer>> peersBySocket_;
  std::map<QString, std::shared_ptr<HostPeer>> peersById_;
  std::unordered_map<std::uint32_t, std::shared_ptr<HostPeer>> peersBySid_;
  std::map<QString, TrustedRecord> trusted_;
  std::map<QString, QVariantMap> discovered_;
  std::vector<std::pair<QHostAddress, quint16>> recentProbeSenders_;

  // Client state
  QTcpSocket* clientSocket_{nullptr};
  QByteArray clientRxBuf_;
  QString targetIp_;
  quint16 targetPort_{0};
  QString clientPin_;
  QString expectedHostFp_;
  QString connectedHostName_;
  QString connectedHostFp_;
  QString connectedHostDeviceId_;
  std::array<std::uint8_t, 32> connectedHostPubEd_{};
  EphemeralKeyPair clientEph_{};
  std::array<std::uint8_t, 16> clientNonce_{};
  SessionKeys clientKeys_{};
  std::uint32_t clientSessionId_{0};
  quint16 clientUdpPort_{0};
  bool clientKeysReady_{false};
  std::uint64_t clientTxTcpSeq_{1};
  std::uint64_t clientTxUdpSeq_{1};
  ReplayWindow clientRxTcpReplay_;
  ReplayWindow clientRxUdpReplay_;
  int clientDeckMask_{0x0F};
  bool clientAllowMixer_{true};
  bool clientAllowLibrary_{true};
  bool autoReconnect_{false};
  int reconnectAttempts_{0};
  qint64 clientLastSeenMonoMs_{0};
  int pendingPings_{0};
  int clientActiveScratchMask_{0};
  bool clientBackgrounded_{false};
  bool clientPendingApproval_{false};
  QString clientLastError_;
  QString clientLastErrorCode_;
  LatencyStats latency_;
};

// ============================================================================
// PhantomLinkService Public Thread-Safe Façade
// ============================================================================
PhantomLinkService::PhantomLinkService(const QString& sqlitePath, const QString& deviceName, QObject* parent)
    : QObject(parent) {
  worker_ = new PhantomLinkWorker(sqlitePath, deviceName);
  worker_->moveToThread(&netThread_);
  connect(&netThread_, &QThread::started, worker_, &PhantomLinkWorker::initialize);
  connect(&netThread_, &QThread::finished, worker_, &QObject::deleteLater);

  connect(worker_, &PhantomLinkWorker::snapshotReady, this, &PhantomLinkService::syncCachedSnapshot, Qt::QueuedConnection);
  connect(worker_, &PhantomLinkWorker::remoteStateReceived, this, [this](const QVariantMap& st) {
    if (statusCache_.value("role") != QLatin1String("client") ||
        statusCache_.value("state").toInt() != static_cast<int>(LinkConnectionState::Connected)) return;
    if (st.value("kind") == QLatin1String("delta")) {
      // Deltas intentionally omit expensive waveforms and track metadata.
      // Never replace the complete snapshot with a delta.
      auto decks = remoteStateCache_.value("decks").toList();
      if (remoteStateCache_.value("kind") != QLatin1String("snapshot") || decks.isEmpty()) return;
      for (const auto& incoming : st.value("decks").toList()) {
        const auto patch = incoming.toMap();
        const int id = patch.value("id", -1).toInt();
        if (id < 0 || id >= decks.size()) continue;
        auto deck = decks[id].toMap();
        for (auto it = patch.begin(); it != patch.end(); ++it) deck[it.key()] = it.value();
        decks[id] = deck;
      }
      remoteStateCache_["decks"] = decks;
      for (auto it = st.begin(); it != st.end(); ++it) {
        if (it.key() != QLatin1String("kind") && it.key() != QLatin1String("decks"))
          remoteStateCache_[it.key()] = it.value();
      }
      // Also accept legacy host deltas containing only master and crossfade.
      if (!st.contains("mixer")) {
        auto mixer = remoteStateCache_.value("mixer").toList();
        if (mixer.size() >= 2) {
          if (st.contains("crossfade")) mixer[0] = st.value("crossfade");
          if (st.contains("master")) mixer[1] = st.value("master");
          remoteStateCache_["mixer"] = mixer;
        }
      }
    } else {
      remoteStateCache_ = st;
    }
    emit remoteStateReceived(remoteStateCache_);
  }, Qt::QueuedConnection);
  connect(worker_, &PhantomLinkWorker::remoteLibraryReceived, this, [this](const QVariantList& items, int total) {
    if (statusCache_.value("role") != QLatin1String("client") ||
        statusCache_.value("state").toInt() != static_cast<int>(LinkConnectionState::Connected) ||
        !statusCache_.value("allowLibrary").toBool()) return;
    remoteLibraryCache_ = items;
    emit remoteLibraryReceived(items, total);
  }, Qt::QueuedConnection);
  connect(worker_, &PhantomLinkWorker::transferCompleted, this, &PhantomLinkService::transferCompleted, Qt::QueuedConnection);
  connect(worker_, &PhantomLinkWorker::notice, this, &PhantomLinkService::linkNotice, Qt::QueuedConnection);
  connect(worker_, &PhantomLinkWorker::hostRemoteCommand, this, &PhantomLinkService::hostRemoteCommand, Qt::QueuedConnection);
  connect(worker_, &PhantomLinkWorker::hostRemoteJog, this, &PhantomLinkService::hostRemoteJog, Qt::QueuedConnection);
  connect(worker_, &PhantomLinkWorker::hostScratchForceRelease, this, &PhantomLinkService::hostScratchForceRelease, Qt::QueuedConnection);
  connect(worker_, &PhantomLinkWorker::hostLibraryRequested, this, &PhantomLinkService::hostLibraryRequested, Qt::QueuedConnection);
  connect(worker_, &PhantomLinkWorker::hostTrackLoadRequested, this, &PhantomLinkService::hostTrackLoadRequested, Qt::QueuedConnection);
  connect(worker_, &PhantomLinkWorker::hostTransferRequested, this, &PhantomLinkService::hostTransferRequested, Qt::QueuedConnection);

  statusCache_["state"] = static_cast<int>(LinkConnectionState::Disconnected);
  statusCache_["stateLabel"] = stateToString(LinkConnectionState::Disconnected);
  statusCache_["mode"] = static_cast<int>(LinkOperatingMode::Standalone);
  statusCache_["modeLabel"] = modeToString(LinkOperatingMode::Standalone);
  statusCache_["role"] = QStringLiteral("standalone");
  statusCache_["offline"] = true;
  statusCache_["port"] = 0;

  netThread_.setObjectName(QStringLiteral("PhantomLinkNet"));
  netThread_.start();
}

PhantomLinkService::~PhantomLinkService() {
  if (worker_) {
    QMetaObject::invokeMethod(worker_, "stopSession", Qt::BlockingQueuedConnection);
  }
  netThread_.quit();
  netThread_.wait(3000);
}

void PhantomLinkService::syncCachedSnapshot(const QVariantMap& status,
                                            const QVariantMap& pairing,
                                            const QVariantList& discovered,
                                            const QVariantList& controllers,
                                            const QVariantList& trusted,
                                            const QVariantList& pending,
                                            const QVariantMap& latency) {
  // Clear stale session data before a new pairing or while disconnected.
  if (status.value("role") != QLatin1String("client") ||
      status.value("state").toInt() != static_cast<int>(LinkConnectionState::Connected)) {
    remoteStateCache_.clear();
    remoteLibraryCache_.clear();
  } else if (!status.value("allowLibrary").toBool()) {
    remoteLibraryCache_.clear();
  }
  statusCache_ = status;
  pairingCache_ = pairing;
  discoveredCache_ = discovered;
  controllersCache_ = controllers;
  trustedCache_ = trusted;
  pendingCache_ = pending;
  latencyCache_ = latency;
  emit stateChanged();
  emit discoveredChanged();
  emit peersChanged();
}

QVariantMap PhantomLinkService::status() const { return statusCache_; }
QVariantMap PhantomLinkService::pairingInfo() const { return pairingCache_; }
QVariantList PhantomLinkService::discoveredHosts() const { return discoveredCache_; }
QVariantList PhantomLinkService::connectedControllers() const { return controllersCache_; }
QVariantList PhantomLinkService::trustedDevices() const { return trustedCache_; }
QVariantList PhantomLinkService::pendingApprovals() const { return pendingCache_; }
QVariantMap PhantomLinkService::remoteSessionState() const { return remoteStateCache_; }
QVariantList PhantomLinkService::remoteLibraryItems() const { return remoteLibraryCache_; }
QVariantMap PhantomLinkService::latencyMetrics() const { return latencyCache_; }

void PhantomLinkService::startHost(int operatingMode, const QString& sessionName, quint16 tcpPort, bool requireApproval) {
  QMetaObject::invokeMethod(worker_, "startHost", Qt::QueuedConnection,
                            Q_ARG(int, operatingMode), Q_ARG(QString, sessionName),
                            Q_ARG(quint16, tcpPort), Q_ARG(bool, requireApproval));
}

void PhantomLinkService::stopSession() {
  QMetaObject::invokeMethod(worker_, "stopSession", Qt::QueuedConnection);
}

void PhantomLinkService::refreshPairingPin() {
  QMetaObject::invokeMethod(worker_, "refreshPairingPin", Qt::QueuedConnection);
}

void PhantomLinkService::setRequireApproval(bool require) {
  QMetaObject::invokeMethod(worker_, "setRequireApproval", Qt::QueuedConnection, Q_ARG(bool, require));
}

void PhantomLinkService::approvePending(const QString& deviceId, int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer) {
  QMetaObject::invokeMethod(worker_, "approvePending", Qt::QueuedConnection,
                            Q_ARG(QString, deviceId), Q_ARG(int, deckMask),
                            Q_ARG(bool, allowMixer), Q_ARG(bool, allowLibrary), Q_ARG(bool, allowTransfer));
}

void PhantomLinkService::rejectPending(const QString& deviceId) {
  QMetaObject::invokeMethod(worker_, "rejectPending", Qt::QueuedConnection, Q_ARG(QString, deviceId));
}

void PhantomLinkService::setControllerAssignment(const QString& deviceId, int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer) {
  QMetaObject::invokeMethod(worker_, "setControllerAssignment", Qt::QueuedConnection,
                            Q_ARG(QString, deviceId), Q_ARG(int, deckMask),
                            Q_ARG(bool, allowMixer), Q_ARG(bool, allowLibrary), Q_ARG(bool, allowTransfer));
}

void PhantomLinkService::disconnectController(const QString& deviceId) {
  QMetaObject::invokeMethod(worker_, "disconnectController", Qt::QueuedConnection, Q_ARG(QString, deviceId));
}

void PhantomLinkService::revokeDevice(const QString& deviceId) {
  QMetaObject::invokeMethod(worker_, "revokeDevice", Qt::QueuedConnection, Q_ARG(QString, deviceId));
}

void PhantomLinkService::restoreDevice(const QString& deviceId) {
  QMetaObject::invokeMethod(worker_, "restoreDevice", Qt::QueuedConnection, Q_ARG(QString, deviceId));
}

void PhantomLinkService::startDiscovery() {
  QMetaObject::invokeMethod(worker_, "startDiscovery", Qt::QueuedConnection);
}

void PhantomLinkService::stopDiscovery() {
  QMetaObject::invokeMethod(worker_, "stopDiscovery", Qt::QueuedConnection);
}

void PhantomLinkService::connectManual(const QString& hostIp, quint16 tcpPort, const QString& pin,
                                       const QString& expectedFingerprint, int requestedMode) {
  QMetaObject::invokeMethod(worker_, "connectManual", Qt::QueuedConnection,
                            Q_ARG(QString, hostIp), Q_ARG(quint16, tcpPort), Q_ARG(QString, pin),
                            Q_ARG(QString, expectedFingerprint), Q_ARG(int, requestedMode));
}

void PhantomLinkService::connectFromQrUri(const QString& qrUri, int requestedMode) {
  const auto parsed = parseQrUri(qrUri);
  const QString ip = parsed.value("ip").toString().trimmed();
  const int port = parsed.value("port").toInt();
  if (ip.isEmpty() || port <= 0 || port > 65535) {
    QMetaObject::invokeMethod(
        worker_, "reportClientError", Qt::QueuedConnection,
        Q_ARG(QString, QStringLiteral("INVALID_QR")),
        Q_ARG(QString, QStringLiteral("Invalid Phantom Link pairing URI. Copy the full phantomlink:// link from the Windows host.")));
    return;
  }
  connectManual(ip, static_cast<quint16>(port), parsed.value("pin").toString(),
                parsed.value("fp").toString(), requestedMode);
}

void PhantomLinkService::reconnectNow() {
  QMetaObject::invokeMethod(worker_, "reconnectNow", Qt::QueuedConnection);
}

void PhantomLinkService::notifyApplicationState(bool active) {
  QMetaObject::invokeMethod(worker_, "notifyApplicationState", Qt::QueuedConnection,
                            Q_ARG(bool, active));
}

void PhantomLinkService::sendCommand(const QVariantMap& cmd) {
  QMetaObject::invokeMethod(worker_, "sendCommand", Qt::QueuedConnection, Q_ARG(QVariantMap, cmd));
}

void PhantomLinkService::sendContinuousControl(const QVariantMap& cmd) {
  QMetaObject::invokeMethod(worker_, "sendContinuousControl", Qt::QueuedConnection, Q_ARG(QVariantMap, cmd));
}

void PhantomLinkService::sendJogEvent(int deckIdx, bool touching, double velocity, double bend, qint64 gestureTimestampUs) {
  QMetaObject::invokeMethod(worker_, "sendJogEvent", Qt::QueuedConnection,
                            Q_ARG(int, deckIdx), Q_ARG(bool, touching),
                            Q_ARG(double, velocity), Q_ARG(double, bend),
                            Q_ARG(qint64, gestureTimestampUs));
}

void PhantomLinkService::requestLibraryBrowse(const QString& query, int offset, int limit) {
  QMetaObject::invokeMethod(worker_, "requestLibraryBrowse", Qt::QueuedConnection,
                            Q_ARG(QString, query), Q_ARG(int, offset), Q_ARG(int, limit));
}

void PhantomLinkService::requestTrackLoad(int deckIdx, const QString& canonicalPath) {
  QMetaObject::invokeMethod(worker_, "requestTrackLoad", Qt::QueuedConnection,
                            Q_ARG(int, deckIdx), Q_ARG(QString, canonicalPath));
}

void PhantomLinkService::requestTrackTransfer(const QString& canonicalPath, const QString& saveDir) {
  QMetaObject::invokeMethod(worker_, "requestTrackTransfer", Qt::QueuedConnection,
                            Q_ARG(QString, canonicalPath), Q_ARG(QString, saveDir));
}

void PhantomLinkService::publishHostStateSnapshot(const QVariantMap& fullState) {
  QMetaObject::invokeMethod(worker_, "publishHostStateSnapshot", Qt::QueuedConnection, Q_ARG(QVariantMap, fullState));
}

void PhantomLinkService::publishHostStateDelta(const QVariantMap& deltaState) {
  QMetaObject::invokeMethod(worker_, "publishHostStateDelta", Qt::QueuedConnection, Q_ARG(QVariantMap, deltaState));
}

void PhantomLinkService::sendLibraryResponse(const QString& deviceId, const QVariantMap& response) {
  QMetaObject::invokeMethod(worker_, "sendLibraryResponse", Qt::QueuedConnection,
                            Q_ARG(QString, deviceId), Q_ARG(QVariantMap, response));
}

void PhantomLinkService::sendTransferReply(const QString& deviceId, const QString& canonicalPath, bool allowed, const QString& errorMsg) {
  QMetaObject::invokeMethod(worker_, "sendTransferReply", Qt::QueuedConnection,
                            Q_ARG(QString, deviceId), Q_ARG(QString, canonicalPath),
                            Q_ARG(bool, allowed), Q_ARG(QString, errorMsg));
}

QVariantMap PhantomLinkService::parseQrUri(const QString& uri) {
  QVariantMap m;
  const QUrl url(uri.trimmed());
  if (url.scheme() != QLatin1String("phantomlink")) return m;
  const QUrlQuery q(url);
  m["ip"] = q.queryItemValue(QStringLiteral("ip"));
  m["port"] = q.queryItemValue(QStringLiteral("port")).toInt();
  m["udp"] = q.queryItemValue(QStringLiteral("udp")).toInt();
  m["fp"] = q.queryItemValue(QStringLiteral("fp")).toUpper();
  m["pin"] = q.queryItemValue(QStringLiteral("pin"));
  m["exp"] = q.queryItemValue(QStringLiteral("exp")).toLongLong();
  m["name"] = q.queryItemValue(QStringLiteral("name"));
  return m;
}

QString PhantomLinkService::stateToString(LinkConnectionState st) {
  switch (st) {
    case LinkConnectionState::Disconnected: return QStringLiteral("Disconnected");
    case LinkConnectionState::Discovering: return QStringLiteral("Discovering");
    case LinkConnectionState::Pairing: return QStringLiteral("Pairing");
    case LinkConnectionState::Synchronizing: return QStringLiteral("Synchronizing");
    case LinkConnectionState::Connected: return QStringLiteral("Connected");
    case LinkConnectionState::Reconnecting: return QStringLiteral("Reconnecting");
    case LinkConnectionState::ConnectionLost: return QStringLiteral("Connection Lost");
  }
  return QStringLiteral("Disconnected");
}

QString PhantomLinkService::modeToString(LinkOperatingMode m) {
  switch (m) {
    case LinkOperatingMode::Standalone: return QStringLiteral("Standalone");
    case LinkOperatingMode::RemoteController: return QStringLiteral("Remote Controller");
    case LinkOperatingMode::ExtendedDeck: return QStringLiteral("Extended Deck (C/D)");
    case LinkOperatingMode::Collaborative: return QStringLiteral("Collaborative");
  }
  return QStringLiteral("Standalone");
}

} // namespace djfila

#include "phantom_link.moc"
