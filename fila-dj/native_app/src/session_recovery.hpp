#pragma once

#include <QJsonObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace djfila {

// GUI-thread only. A single bounded, atomically replaced private checkpoint.
// An unresolved previous run is never overwritten, including on clean exit.
class SessionRecovery final {
public:
  explicit SessionRecovery(const QString& directory);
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
  bool resolve(const QVariantList& decks, const QVariantMap& diagnostics);
  bool markClean();

private:
  QJsonObject record(const QVariantList& decks, const QVariantMap& diagnostics) const;
  bool writeRecord(const QJsonObject& value);
  void generateReport(const QString& reason);
  QString path_, reportPath_, report_;
  QJsonObject prior_, current_;
  qint64 started_{};
  bool pending_{}, readable_{}, available_{};
};

} // namespace djfila
