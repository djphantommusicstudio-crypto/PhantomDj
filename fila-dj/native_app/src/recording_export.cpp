#include <QUrl>
#include "recording_export.hpp"
#include "android_saf.hpp"
#include "studio_backend.hpp"
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QSaveFile>
#include <QStandardPaths>
#include <QDateTime>
#include <QMetaObject>
#include <QtEndian>
#include <algorithm>
#include <bit>
#include <cmath>

namespace djfila {

QString recordingStorageDirectory() {
#ifdef Q_OS_ANDROID
  // Android scoped storage does not grant arbitrary write access to Music/.
  const QString root=QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  return root.isEmpty() ? QString() : QDir(root).filePath("Recordings");
#else
  const QString root=QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
  return root.isEmpty() ? QString() : QDir(root).filePath("DjFila/Recordings");
#endif
}

namespace {
bool isPrivateRecording(const QString& path) {
  const QString base=QFileInfo(recordingStorageDirectory()).canonicalFilePath();
  const QFileInfo file(path);
  const QString canonical=file.canonicalFilePath();
  return !base.isEmpty() && file.isFile() && file.isReadable() &&
      file.suffix().compare("wav", Qt::CaseInsensitive)==0 &&
      QFileInfo(canonical).absolutePath()==base;
}

bool copyRecording(QIODevice& source,QIODevice& destination,QString& error) {
  // Recorder's RIFF segment size is bounded below 4 GiB. Do not buffer audio
  // in RAM and reject unbounded provider streams.
  constexpr qint64 maxBytes=0xffff0000LL+44;
  qint64 count=0;
  char bytes[65536];
  while (true) {
    const qint64 n=source.read(bytes,sizeof(bytes));
    if (n<0) { error="Recording read failed."; return false; }
    if (!n) break;
    count+=n;
    if (count>maxBytes) { error="Recording exceeds the supported WAV segment size."; return false; }
    if (destination.write(bytes,n)!=n) { error="Recording copy write failed. Check free storage."; return false; }
  }
  if (count<44) { error="Recording is empty or truncated."; return false; }
  return true;
}
} // namespace

QString exportWavCopy(const QString& path,bool normalize,QString& error) {
  error.clear();
  QFile in(path);
  if (!QFileInfo(path).isFile() || !in.open(QIODevice::ReadOnly)) {
    error="Cannot open this recording.";
    return {};
  }
  auto header=in.read(44);
  auto u16=[&](int offset){ return qFromLittleEndian<quint16>(header.constData()+offset); };
  auto u32=[&](int offset){ return qFromLittleEndian<quint32>(header.constData()+offset); };
  if (header.size()!=44 || header.left(4)!="RIFF" || header.mid(8,8)!="WAVEfmt " ||
      header.mid(36,4)!="data" || u32(16)!=16 || u16(22)!=2 || !u32(24) ||
      !((u16(20)==1 && u16(34)==16 && u16(32)==4) ||
        (u16(20)==3 && u16(34)==32 && u16(32)==8)) ||
      quint64(u32(24))*u16(32)!=u32(28) || u32(4)!=36ULL+u32(40)) {
    error="Choose a DjFila stereo PCM16 or float32 recording segment.";
    return {};
  }
  const qint64 align=u16(32), end=in.size(), bytes=(end-44)/align*align;
  if (bytes<=0 || bytes>0xffff0000LL || u32(40)>bytes || (!normalize && bytes==u32(40))) {
    error="No additional complete frames to recover, or the segment is truncated.";
    return {};
  }
  const bool fp=align==8;
  auto sample=[&](const char* data) {
    return fp ? std::bit_cast<float>(qFromLittleEndian<quint32>(data))
              : qFromLittleEndian<qint16>(data)/32768.f;
  };
  double gain=1;
  if (normalize) {
    double peak=0;
    for (qint64 pos=0;pos<bytes;) {
      auto block=in.read(std::min<qint64>(65536,bytes-pos));
      if (block.isEmpty() || block.size()%align) { error="Recording read failed."; return {}; }
      for (int i=0;i<block.size();i+=align/2) {
        float x=sample(block.constData()+i);
        if (!std::isfinite(x)) { error="Invalid floating-point sample."; return {}; }
        peak=std::max(peak,std::abs(double(x)));
      }
      pos+=block.size();
    }
    if (peak>0) gain=std::pow(10.,-1./20)/peak;
    if (!in.seek(44)) { error="Cannot rewind recording."; return {}; }
  }
  qToLittleEndian<quint32>(36+bytes,header.data()+4);
  qToLittleEndian<quint32>(bytes,header.data()+40);
  QFileInfo info(path);
  auto base=info.dir().filePath(info.completeBaseName()+(normalize ? "-normalized" : "-recovered"));
  QTemporaryFile out(base+"-XXXXXX.tmp");
  if (!out.open() || out.write(header)!=44) { error="Cannot create export beside source."; return {}; }
  for (qint64 pos=0;pos<bytes;) {
    auto block=in.read(std::min<qint64>(65536,bytes-pos));
    if (block.isEmpty() || block.size()%align) { error="Recording read failed."; return {}; }
    if (normalize) for (int i=0;i<block.size();i+=align/2) {
      auto* p=block.data()+i;
      double x=sample(p)*gain;
      if (!std::isfinite(x)) { error="Invalid sample."; return {}; }
      if (fp) qToLittleEndian<quint32>(std::bit_cast<quint32>(float(x)),p);
      else qToLittleEndian<qint16>(qint16(std::lround(std::clamp(x,-1.,0.99996)*32768)),p);
    }
    if (out.write(block)!=block.size()) { error="Export write failed. Check disk space."; return {}; }
    pos+=block.size();
  }
  if (!out.flush() || in.size()!=end) { error="Recording changed or storage failed."; return {}; }
  auto destination=base+".wav";
  // QTemporaryFile keeps its native handle open even after close(). On
  // Windows an unrelated QFile::rename can then fail with a sharing error.
  // Use the owning object's atomic same-volume rename, keeping no-overwrite
  // and auto-cleanup behavior; leave the original untouched.
  if (QFileInfo::exists(destination) || !out.rename(destination)) {
    error="Cannot save copy. Check for an existing export. "+out.errorString();
    return {};
  }
  out.setAutoRemove(false);
  return destination;
}

QStringList StudioBackend::privateRecordings() const {
  QStringList files;
  if (!PlatformAudioSession::isAndroidPlatform()) return files;
  const QString dir=recordingStorageDirectory();
  if (dir.isEmpty()) return files;
  for (const auto& file:QDir(dir).entryInfoList({"*.wav","*.WAV"},QDir::Files,QDir::Time)) {
    if (isPrivateRecording(file.absoluteFilePath())) files.append(file.absoluteFilePath());
  }
  return files;
}

void StudioBackend::exportPrivateRecording(const QString& path,bool normalize) {
  if (recorder_.active() || !PlatformAudioSession::isAndroidPlatform() || !isPrivateRecording(path)) {
    emit exportResult(QStringLiteral("Stop recording and choose a valid PHANTOM recording."));
    return;
  }
  exportRecording(QUrl::fromLocalFile(path),normalize);
}

void StudioBackend::preparePrivateRecordingExport(const QString& path) {
  if (recorder_.active() || !PlatformAudioSession::isAndroidPlatform() || !isPrivateRecording(path)) {
    emit exportResult(QStringLiteral("Stop recording and choose a valid PHANTOM recording."));
    return;
  }
  emit recordingExportReady(QFileInfo(path).canonicalFilePath());
}

void StudioBackend::exportRecording(const QUrl& url,bool normalize) {
  if (recorder_.active() ||
      (!PlatformAudioSession::isAndroidPlatform() && !url.isLocalFile())) {
    emit exportResult("Stop recording and choose a local file.");
    return;
  }
  if (!PlatformAudioSession::isAndroidPlatform()) {
    // Keep Windows/Linux existing same-folder recover/normalize workflow.
    indexer_.start([this,path=url.toLocalFile(),normalize] {
      QString error;
      auto result=exportWavCopy(path,normalize,error);
      const QString msg = result.isEmpty() ? error : "Saved "+result;
      QMetaObject::invokeMethod(this,[this,msg] {
        emit exportResult(msg);
      },Qt::QueuedConnection);
    });
    return;
  }
  const QString source=url.isLocalFile() ? url.toLocalFile() : url.toString(QUrl::FullyEncoded);
  const QString base=recordingStorageDirectory();
  if (base.isEmpty() || !QDir().mkpath(base)) {
    emit exportResult(QStringLiteral("PHANTOM private recording storage unavailable."));
    return;
  }
  indexer_.start([this,source,base,normalize] {
    QString error, result;
    if (isPrivateRecording(source)) {
      result=exportWavCopy(source,normalize,error);
    } else {
      // Read only from the user-selected SAF document, never rewrite it.
      // The local working WAV is needed by the fixed-layout repair/normalize
      // algorithm's random access. Temporary source/copy removed on exit.
      QTemporaryDir temp(QDir(base).filePath(".export-XXXXXX"));
      QFile input(source);
      if (!temp.isValid() || !input.open(QIODevice::ReadOnly)) {
        error=QStringLiteral("Unable to open the selected recording.");
      } else {
        const QString local=temp.filePath("source.wav");
        QSaveFile copied(local);
        if (!copied.open(QIODevice::WriteOnly) || !copyRecording(input,copied,error) || !copied.commit()) {
          if (error.isEmpty()) error=QStringLiteral("Cannot prepare the selected recording for export.");
        } else {
          const QString processed=exportWavCopy(local,normalize,error);
          if (!processed.isEmpty()) {
            const QString stamp=QDateTime::currentDateTimeUtc().toString("yyyyMMdd_hhmmss_zzz");
            const QString dest=QDir(base).filePath(QStringLiteral("PHANTOM_%1_%2.wav").arg(
                stamp, normalize ? QStringLiteral("normalized") : QStringLiteral("recovered")));
            if (!QFileInfo::exists(dest) && QFile::rename(processed,dest)) result=dest;
            else error=QStringLiteral("Cannot preserve the processed copy in PHANTOM recordings.");
          }
        }
      }
    }
    // The new private copy is durable even if the system destination picker
    // is cancelled. User chooses a separate output document via SAF next.
    QMetaObject::invokeMethod(this,[this,result,error] {
      if (result.isEmpty()) emit exportResult(error);
      else emit recordingExportReady(result);
    },Qt::QueuedConnection);
  });
}

void StudioBackend::savePreparedRecording(const QString& path,const QUrl& destination) {
  if (recorder_.active() || !PlatformAudioSession::isAndroidPlatform() || !isPrivateRecording(path)) {
    emit exportResult(QStringLiteral("No completed private recording is available."));
    return;
  }
  const QString target=destination.isLocalFile() ? destination.toLocalFile() :
      destination.toString(QUrl::FullyEncoded);
  if (target.isEmpty() || (!destination.isLocalFile() &&
       !target.startsWith(QLatin1String("content://"))) ||
      (destination.isLocalFile() && QFileInfo(target).canonicalFilePath()==QFileInfo(path).canonicalFilePath())) {
    emit exportResult(QStringLiteral("Choose a separate destination document."));
    return;
  }
  indexer_.start([this,path,target,local=destination.isLocalFile()] {
    QFile input(path);
    QString error;
    bool ok=false;
    if (!input.open(QIODevice::ReadOnly)) error=QStringLiteral("Recording is no longer available.");
    else if (local) {
      QSaveFile out(target);
      ok=out.open(QIODevice::WriteOnly) && copyRecording(input,out,error) && out.commit();
    } else {
      // A native Android SaveFile dialog supplies an authorized content URI.
      // SAF providers do not support local atomic rename. Retain the private
      // source even if a provider rejects or partially writes the destination.
      QFile out(target);
      ok=out.open(QIODevice::WriteOnly|QIODevice::Truncate) &&
          copyRecording(input,out,error) && out.flush();
    }
    if (!ok && error.isEmpty()) error=QStringLiteral("Unable to write to the selected destination.");
    const QString msg = ok ? QStringLiteral("Saved recording copy.") :
      error+QStringLiteral(" Private original retained; choose a new destination to retry.");
    QMetaObject::invokeMethod(this,[this,msg] {
      emit exportResult(msg);
    },Qt::QueuedConnection);
  });
}
}
