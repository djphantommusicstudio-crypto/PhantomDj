#include <QUrl>
#include "recording_export.hpp"
#include "studio_backend.hpp"
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QTemporaryFile>
#include <QtEndian>
#include <algorithm>
#include <bit>
#include <cmath>

namespace djfila {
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
  const auto temporary=out.fileName();
  out.close();
  if (QFileInfo::exists(destination) || !QFile::rename(temporary,destination)) { error="Cannot save copy. Check for an existing export."; return {}; }
  out.setAutoRemove(false);
  return destination;
}

void StudioBackend::exportRecording(const QUrl& url,bool normalize) {
  if (recorder_.active() || !url.isLocalFile()) {
    emit exportResult("Stop recording and choose a local file.");
    return;
  }
  indexer_.start([this,path=url.toLocalFile(),normalize] {
    QString error;
    auto result=exportWavCopy(path,normalize,error);
    emit exportResult(result.isEmpty() ? error : "Saved "+result);
  });
}
}
