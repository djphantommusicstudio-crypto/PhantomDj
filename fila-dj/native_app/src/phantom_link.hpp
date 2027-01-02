#pragma once

#include "djfila/phantom_link_crypto.hpp"

#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QThread>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <memory>

namespace djfila {

// Connection lifecycle states required by Phantom Link UI & telemetry.
enum class LinkConnectionState : int {
  Disconnected = 0,
  Discovering = 1,
  Pairing = 2,
  Synchronizing = 3,
  Connected = 4,
  Reconnecting = 5,
  ConnectionLost = 6
};

// Phantom Link operating modes.
enum class LinkOperatingMode : int {
  Standalone = 0,
  RemoteController = 1,
  ExtendedDeck = 2,
  Collaborative = 3
};

class PhantomLinkWorker;

// Thread-safe façade living on the UI/StudioBackend thread.
// All sockets, OpenSSL encryption, mDNS/DNS-SD discovery, heartbeats, and watchdogs
// run inside a dedicated networking QThread (never blocking audio or UI threads).
class PhantomLinkService : public QObject {
  Q_OBJECT

public:
  explicit PhantomLinkService(const QString& sqlitePath, const QString& deviceName = QString(), QObject* parent = nullptr);
  ~PhantomLinkService() override;

  // Identity & current state snapshot for QML / C++ callers
  QVariantMap status() const;
  QVariantMap pairingInfo() const;
  QVariantList discoveredHosts() const;
  QVariantList connectedControllers() const;
  QVariantList trustedDevices() const;
  QVariantList pendingApprovals() const;
  QVariantMap remoteSessionState() const;
  QVariantList remoteLibraryItems() const;
  QVariantMap latencyMetrics() const;

  // Host operations
  void startHost(int operatingMode, const QString& sessionName = QString(), quint16 tcpPort = 0, bool requireApproval = false);
  void stopSession();
  void refreshPairingPin();
  void setRequireApproval(bool require);
  void approvePending(const QString& deviceId, int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer);
  void rejectPending(const QString& deviceId);
  void setControllerAssignment(const QString& deviceId, int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer);
  void disconnectController(const QString& deviceId);
  void revokeDevice(const QString& deviceId);
  void restoreDevice(const QString& deviceId);

  // Client / Mobile Controller operations
  void startDiscovery();
  void stopDiscovery();
  void connectManual(const QString& hostIp, quint16 tcpPort, const QString& pin,
                     const QString& expectedFingerprint = QString(), int requestedMode = 1);
  void connectFromQrUri(const QString& qrUri, int requestedMode = 1);
  void reconnectNow();
  void notifyApplicationState(bool active);
  void sendCommand(const QVariantMap& cmd);
  void sendContinuousControl(const QVariantMap& cmd);
  void sendJogEvent(int deckIdx, bool touching, double velocity, double bend, qint64 gestureTimestampUs = 0);
  void requestLibraryBrowse(const QString& query = QString(), int offset = 0, int limit = 50);
  void requestTrackLoad(int deckIdx, const QString& canonicalPath);
  void requestTrackTransfer(const QString& canonicalPath, const QString& saveDir);

  // Host state push (called by StudioBackend on its thread; dispatched asynchronously to net thread)
  void publishHostStateSnapshot(const QVariantMap& fullState);
  void publishHostStateDelta(const QVariantMap& deltaState);
  void sendLibraryResponse(const QString& deviceId, const QVariantMap& response);
  void sendTransferReply(const QString& deviceId, const QString& canonicalPath, bool allowed, const QString& errorMsg);

  // Parse a phantomlink://v1?... QR URI into {ip, port, udp, fp, pin, exp, name}
  static QVariantMap parseQrUri(const QString& uri);
  static QString stateToString(LinkConnectionState st);
  static QString modeToString(LinkOperatingMode m);

signals:
  void stateChanged();
  void discoveredChanged();
  void peersChanged();
  void remoteStateReceived(const QVariantMap& state);
  void remoteLibraryReceived(const QVariantList& items, int total);
  void transferCompleted(const QString& savedPath, const QString& sha256Hex, bool ok, const QString& error);
  void linkNotice(const QString& message);

  // Emitted on Host when an authorized remote controller sends validated actions
  void hostRemoteCommand(const QString& deviceId, const QVariantMap& cmd);
  void hostRemoteJog(const QString& deviceId, int deckIdx, bool touching, double velocity, double bend);
  void hostScratchForceRelease(int deckIdx);
  void hostLibraryRequested(const QString& deviceId, const QString& query, int offset, int limit);
  void hostTrackLoadRequested(const QString& deviceId, int deckIdx, const QString& canonicalPath);
  void hostTransferRequested(const QString& deviceId, const QString& canonicalPath);

private:
  void syncCachedSnapshot(const QVariantMap& status,
                          const QVariantMap& pairing,
                          const QVariantList& discovered,
                          const QVariantList& controllers,
                          const QVariantList& trusted,
                          const QVariantList& pending,
                          const QVariantMap& latency);

  QThread netThread_;
  PhantomLinkWorker* worker_{nullptr};

  mutable QVariantMap statusCache_;
  mutable QVariantMap pairingCache_;
  mutable QVariantList discoveredCache_;
  mutable QVariantList controllersCache_;
  mutable QVariantList trustedCache_;
  mutable QVariantList pendingCache_;
  mutable QVariantMap remoteStateCache_;
  mutable QVariantList remoteLibraryCache_;
  mutable QVariantMap latencyCache_;
};

} // namespace djfila
