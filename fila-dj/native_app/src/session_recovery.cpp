#include "session_recovery.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSysInfo>
#include <cmath>

namespace djfila {
namespace {
constexpr qint64 kMaxCheckpointBytes=64*1024;
constexpr qint64 kMaxReportBytes=8*1024;
constexpr double kMaxFrames=1.0e12;
const QStringList& diagnosticKeys() {
  static const QStringList keys={
    "sampleRate","bufferSize","outputSampleRate","outputSampleFormat",
    "outputBufferBytes","lateRefills","renderDeadlineMisses","maxRefillGapMicros",
    "editConflicts","controlQueueRejected","decoderStalls","decoderErrors",
    "underruns","sinkUnderruns","overruns","safeMode","lastTempoDeck","lastTempoRate"
  };
  return keys;
}
bool number(const QJsonValue& v,double lo,double hi) {
  return v.isDouble() && std::isfinite(v.toDouble()) && v.toDouble()>=lo && v.toDouble()<=hi;
}
bool valid(const QJsonObject& o) {
  if (o.value("schema").toInt()!=1 || !o.value("running").isBool() ||
      !number(o.value("pid"),1,4294967295.) || !number(o.value("started"),1,9.0e15) ||
      !o.value("decks").isArray() || o.value("decks").toArray().size()>4 ||
      !o.value("diagnostics").isObject()) return false;
  unsigned seen{};
  for (const auto& v:o.value("decks").toArray()) {
    if (!v.isObject()) return false;
    const auto d=v.toObject();
    if (!number(d.value("id"),0,3) || d.value("id").toDouble()!=d.value("id").toInt()) return false;
    const unsigned mask=1u << d.value("id").toInt();
    if (seen&mask) return false;
    seen|=mask;
    const QString path=d.value("path").toString();
    if (path.isEmpty() || path.size()>4096 || !QDir::isAbsolutePath(path) ||
        path.contains(QChar(0)) || !number(d.value("count"),1,kMaxFrames) ||
        !number(d.value("frame"),0,d.value("count").toDouble()) ||
        !number(d.value("rate"),0.5,2) || !d.value("keyLock").isBool()) return false;
  }
  return true;
}
bool atomicWrite(const QString& destination,const QByteArray& bytes,qint64 limit) {
  if (bytes.isEmpty() || bytes.size()>limit || !QDir().mkpath(QFileInfo(destination).absolutePath())) return false;
  QSaveFile file(destination);
  file.setDirectWriteFallback(false);
  if (!file.open(QIODevice::WriteOnly)) return false;
  if (file.write(bytes)!=bytes.size()) { file.cancelWriting(); return false; }
  return file.commit();
}
QByteArray boundedRead(const QString& path,qint64 limit) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size()>limit) return {};
  const auto bytes=file.read(limit+1);
  return bytes.size()<=limit ? bytes : QByteArray{};
}
}

SessionRecovery::SessionRecovery(const QString& directory)
  :path_(QDir(directory).filePath("session-v1.json")),
   reportPath_(QDir(directory).filePath("last-report.txt")) {}

bool SessionRecovery::begin() {
  if (started_>0) return available_;
  started_=QDateTime::currentMSecsSinceEpoch();
  report_=QString::fromUtf8(boundedRead(reportPath_,kMaxReportBytes));
  if (QFileInfo::exists(path_)) {
    prior_=QJsonDocument::fromJson(boundedRead(path_,kMaxCheckpointBytes)).object();
    readable_=valid(prior_);
    pending_=!readable_ || prior_.value("running").toBool();
    if (pending_) {
      available_=true;
      generateReport("Unclean exit; operating-system reason unavailable.");
      return true;
    }
  }
  return checkpoint({},{});
}

QVariantList SessionRecovery::pendingDecks() const {
  return pending_ && readable_ ? prior_.value("decks").toArray().toVariantList() : QVariantList{};
}
qint64 SessionRecovery::previousPid() const {
  return pending_ && readable_ ? prior_.value("pid").toInteger() : 0;
}
qint64 SessionRecovery::previousStarted() const {
  return pending_ && readable_ ? prior_.value("started").toInteger() : 0;
}
QJsonObject SessionRecovery::record(const QVariantList& decks,const QVariantMap& diagnostics) const {
  QJsonObject redacted;
  for (const auto& key:diagnosticKeys()) {
    const auto v=QJsonValue::fromVariant(diagnostics.value(key));
    if (v.isBool() || (v.isDouble() && std::isfinite(v.toDouble()))) redacted.insert(key,v);
  }
  QJsonObject value={{"schema",1},{"running",true},{"started",started_},
          {"pid",QCoreApplication::applicationPid()},{"version",QCoreApplication::applicationVersion()},
          {"decks",QJsonArray::fromVariantList(decks)},{"diagnostics",redacted}};
#ifdef PHANTOM_RECOVERY_BUILD_CODE
  value.insert("buildCode",PHANTOM_RECOVERY_BUILD_CODE);
#endif
  return value;
}
bool SessionRecovery::writeRecord(const QJsonObject& value) {
  if (!valid(value) || !atomicWrite(path_,QJsonDocument(value).toJson(QJsonDocument::Compact),kMaxCheckpointBytes)) {
    available_=false;
    return false;
  }
  current_=value;
  available_=true;
  return true;
}
bool SessionRecovery::checkpoint(const QVariantList& decks,const QVariantMap& diagnostics) {
  if (pending_) return false;
  const auto value=record(decks,diagnostics);
  return value==current_ ? true : writeRecord(value);
}
bool SessionRecovery::resolve(const QVariantList& decks,const QVariantMap& diagnostics) {
  if (!pending_ || !writeRecord(record(decks,diagnostics))) return false;
  pending_=false;
  readable_=false;
  prior_={};
  return true;
}
bool SessionRecovery::markClean() {
  if (pending_ || current_.isEmpty()) return false;
  auto value=current_;
  value.insert("running",false);
  return writeRecord(value);
}
void SessionRecovery::setExitReason(const QString& reason) {
  if (pending_ && readable_ && !reason.isEmpty()) generateReport(reason);
}
void SessionRecovery::generateReport(const QString& reason) {
  report_=QStringLiteral("PHANTOM local recovery report\nNo track names, paths, or external account data.\n");
  if (!readable_) {
    report_+=QStringLiteral("Checkpoint unreadable or unsupported. Original retained until explicit discard.\n");
  } else {
    report_+=QStringLiteral("Previous run: %1 UTC\nApp version: %2\nExit: %3\n")
      .arg(QDateTime::fromMSecsSinceEpoch(previousStarted(),Qt::UTC).toString(Qt::ISODate),
           prior_.value("version").toString().left(64),
           reason.left(256));
    if (prior_.value("buildCode").isDouble()) report_+=QStringLiteral("Android build: %1\n").arg(prior_.value("buildCode").toInt());
    for (const auto& v:prior_.value("decks").toArray()) {
      const auto d=v.toObject();
      report_+=QStringLiteral("Deck %1: frame %2, tempo %3, Key Lock %4\n")
        .arg(QChar('A'+d.value("id").toInt()))
        .arg(d.value("frame").toDouble(),0,'f',0)
        .arg(d.value("rate").toDouble(),0,'f',3)
        .arg(d.value("keyLock").toBool() ? "on" : "off");
    }
    const auto diag=prior_.value("diagnostics").toObject();
    for (const auto& key:diagnosticKeys()) {
      const auto v=diag.value(key);
      if (v.isBool()) report_+=key+QStringLiteral(": ")+(v.toBool() ? "true" : "false")+'\n';
      else if (v.isDouble() && std::isfinite(v.toDouble()))
        report_+=key+QStringLiteral(": ")+QString::number(v.toDouble(),'g',16)+'\n';
    }
  }
  // OS/Qt identification is useful without exposing the device's unique identifiers.
  report_+=QStringLiteral("Current platform: %1 / %2, Qt %3\n")
    .arg(QSysInfo::productType(),QSysInfo::productVersion(),QString::fromLatin1(qVersion()));
  atomicWrite(reportPath_,report_.toUtf8(),kMaxReportBytes);
}

} // namespace djfila
