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
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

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

struct SessionRecovery::AsyncWriter {
  const QString path;
  const RecordWriter write;
  std::mutex mutex;
  std::condition_variable wake;
  std::optional<QJsonObject> pending,active,durable;
  std::optional<bool> completion;
  bool stop{};
  std::thread worker;

  AsyncWriter(QString file,RecordWriter function):path(std::move(file)),write(std::move(function)),
    worker([this]{run();}) {}
  ~AsyncWriter() {
    { std::lock_guard lock(mutex);stop=true; }
    wake.notify_one();
    if (worker.joinable()) worker.join();
  }
  void run() {
    for (;;) {
      QJsonObject value;
      {
        std::unique_lock lock(mutex);
        wake.wait(lock,[this]{return stop || pending.has_value();});
        if (!pending && stop) return;
        value=std::move(*pending);pending.reset();active=value;
      }
      bool ok=false;
      try { ok=write(path,QJsonDocument(value).toJson(QJsonDocument::Compact)); }
      catch (...) { ok=false; }
      {
        std::lock_guard lock(mutex);
        if (ok) durable=value;
        completion=ok;
        active.reset();
      }
      wake.notify_all();
    }
  }
  void enqueue(const QJsonObject& value,const QJsonObject& current,bool available) {
    {
      std::lock_guard lock(mutex);
      // A repeated latest value while another record is active must also
      // supersede any newer pending record (e.g. a seek back).
      if (active && *active==value) {pending.reset();return;}
      if (pending && *pending==value) return;
      if (!active && !pending && available && current==value && !completion) return;
      pending=value;
    }
    wake.notify_one();
  }
  void collect(QJsonObject& current,bool& available) {
    std::lock_guard lock(mutex);
    if (!completion.has_value()) return;
    if (durable) {current=*durable;durable.reset();}
    available=*completion;
    completion.reset();
  }
  void flush() {
    std::unique_lock lock(mutex);
    wake.wait(lock,[this]{return !active && !pending;});
  }
};

SessionRecovery::SessionRecovery(const QString& directory,RecordWriter writer)
  :recordWriter_(writer ? std::move(writer) : RecordWriter([](const QString& file,const QByteArray& bytes) {
      return atomicWrite(file,bytes,kMaxCheckpointBytes);
    })),
   path_(QDir(directory).filePath("session-v1.json")),
   reportPath_(QDir(directory).filePath("last-report.txt")) {}
SessionRecovery::~SessionRecovery() {
  // No GUI event loop or render callback should wait here: this object is
  // destroyed after the backend/application loop. Drain before destroying
  // the worker so no stale running marker can follow a clean marker.
  flushCheckpoints();
  writer_.reset();
}
void SessionRecovery::collectCheckpointResult() {
  if (writer_) writer_->collect(current_,available_);
}
void SessionRecovery::flushCheckpoints() {
  if (writer_) writer_->flush();
  collectCheckpointResult();
}
bool SessionRecovery::scheduleCheckpoint(const QVariantList& decks,const QVariantMap& diagnostics) {
  if (pending_ || sealed_ || started_<=0) return false;
  collectCheckpointResult();
  const auto value=record(decks,diagnostics);
  if (!valid(value)) return false;
  if (!writer_) writer_=std::make_unique<AsyncWriter>(path_,recordWriter_);
  writer_->enqueue(value,current_,available_);
  return true; // queued, not a claim of durable completion
}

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
  if (!valid(value) || !recordWriter_(path_,QJsonDocument(value).toJson(QJsonDocument::Compact))) {
    available_=false;
    return false;
  }
  current_=value;
  available_=true;
  return true;
}
bool SessionRecovery::checkpoint(const QVariantList& decks,const QVariantMap& diagnostics) {
  if (pending_ || sealed_) return false;
  flushCheckpoints();
  const auto value=record(decks,diagnostics);
  return value==current_ ? true : writeRecord(value);
}
bool SessionRecovery::resolve(const QVariantList& decks,const QVariantMap& diagnostics) {
  if (!pending_) return false;
  flushCheckpoints(); // pending sessions cannot enqueue a periodic write
  if (!writeRecord(record(decks,diagnostics))) return false;
  pending_=false;
  readable_=false;
  prior_={};
  return true;
}
bool SessionRecovery::markClean() {
  if (pending_ || sealed_) return false;
  sealed_=true; // reject any later running checkpoint after clean shutdown starts
  flushCheckpoints(); // main calls after the event loop and backend teardown
  if (current_.isEmpty()) return false;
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
