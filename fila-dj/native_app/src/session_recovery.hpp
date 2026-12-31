#pragma once

#include <QJsonObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QByteArray>
#include <functional>
#include <memory>

namespace djfila {

// GUI-thread only. A single bounded, atomically replaced private checkpoint.
// An unresolved previous run is never overwritten, including on clean exit.
class SessionRecovery final {
public:
  using RecordWriter=std::function<bool(const QString&,const QByteArray&)>;
  explicit SessionRecovery(const QString& directory,RecordWriter writer={});
  ~SessionRecovery();
  bool begin();
  bool pending() const noexcept { return pending_; }
  bool readable() const noexcept { return readable_; }
  bool available() const noexcept { return available_; }
  QVariantList pendingDecks() const;
  qint64 previousPid() const;
  qint64 previousStarted() const;
  QString report() const { return report_; }
  void setExitReason(const QString& reason);
  bool checkpoint(const QVariantList& decks, const QVariantMap& diagnostics);
  // GUI-thread submission, never waits for storage. At most one write in
  // progress plus the newest pending snapshot. Explicit lifecycle methods
  // retain ordered synchronous durability.
  bool scheduleCheckpoint(const QVariantList& decks,const QVariantMap& diagnostics);
  void collectCheckpointResult();
  void flushCheckpoints();
  bool resolve(const QVariantList& decks, const QVariantMap& diagnostics);
  bool markClean();

private:
  QJsonObject record(const QVariantList& decks, const QVariantMap& diagnostics) const;
  bool writeRecord(const QJsonObject& value);
  void generateReport(const QString& reason);
  struct AsyncWriter;
  RecordWriter recordWriter_;
  std::unique_ptr<AsyncWriter> writer_;
  QString path_, reportPath_, report_;
  QJsonObject prior_, current_;
  qint64 started_{};
  bool pending_{}, readable_{}, available_{}, sealed_{};
};

} // namespace djfila
