#include "overview.hpp"
#include "wave_band_bin.hpp"
#ifdef DJFILA_HAS_LIBAV
#include "local_decoder.hpp"
#endif
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QDateTime>
#if !defined(Q_OS_ANDROID)
#include <QProcess>
#endif
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace djfila {
namespace {
QString reduce(const QString& peaks) {
  QString small;
  small.reserve((peaks.size()+15)/16);
  for (qsizetype i=0;i<peaks.size();i+=16) {
    QChar best(32); // uncovered tail is absent, not scanned silence
    for (qsizetype j=i;j<std::min(i+16,peaks.size());++j) {
      const auto sample=peaks[j];
      if(sample.unicode()>=48 && (best.unicode()<48 || (sample.unicode()&15)>(best.unicode()&15)))best=sample;
    }
    small.append(best);
  }
  return small;
}
// 85ms is enough for common codec padding while remaining far below a
// missing musical section. Only clean end-of-stream can use this tolerance.
constexpr size_t maxCleanEofShortfall=4096;
bool acceptableCoverage(size_t declared,size_t covered) {
  return covered>0 && covered<=declared && declared-covered<=maxCleanEofShortfall;
}
void save(const QString& file,const QByteArray& content) {
  QSaveFile out(file);
  if (out.open(QIODevice::WriteOnly) && out.write(content)==content.size()) out.commit();
}
}

Overview Overview::compute(const QString& path,size_t frames,const std::atomic_bool& cancel) {
  Overview result;
  auto interrupted=[&] { if (!cancel.load()) return false; result.cancelled=true; return true; };
  if (interrupted() || frames<2) return result;
  QFileInfo fi(path);
  auto key=path.toUtf8()+'\0'+QByteArray::number(fi.size())+'-'+QByteArray::number(fi.lastModified().toMSecsSinceEpoch());
  auto hash=QCryptographicHash::hash(key,QCryptographicHash::Sha256).toHex();
  QDir cache(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)+"/wave-v3");
  if (!cache.mkpath(".")) return result;
  QString stem=cache.filePath(QString::fromLatin1(hash));
  QFile prior(stem+".peaks");
  QString cover=stem+".jpg";
  if (QFileInfo(cover).isFile()) result.cover=QUrl::fromLocalFile(cover).toString();
  const auto bins=std::clamp<size_t>(frames/480,1,65536);
  // One atomic v3 file records both the requested time coordinate and exact
  // decoded coverage. Unscanned tail marker ' ' has zero display amplitude,
  // unlike '0' which is a measured silent bin. Reject malformed/stale payload.
  if (prior.size()>qint64(bins) && prior.size()<=qint64(bins+64) && prior.open(QIODevice::ReadOnly)) {
    const auto header=prior.readLine(64).trimmed().split(':');
    bool declaredOk=false,coveredOk=false;
    const auto declared=header.size()==2?header[0].toULongLong(&declaredOk):0;
    const auto covered=header.size()==2?header[1].toULongLong(&coveredOk):0;
    const auto bytes=prior.read(bins+1);
    if(!interrupted() && declaredOk && coveredOk && declared==frames && covered<=frames &&
        acceptableCoverage(frames,size_t(covered)) && bytes.size()==qint64(bins)) {
      const size_t coveredBins=size_t((uint64_t(covered)*bins+frames-1)/frames);
      bool valid=true;
      for(size_t i=0;i<bins;++i) {
        const char c=bytes.at(qsizetype(i));
        if(i<coveredBins ? (c<48||c>95) : c!=32){valid=false;break;}
      }
      if(valid){result.coveredFrames=size_t(covered);result.detail=QString::fromLatin1(bytes);
        result.small=reduce(result.detail);return result;}
    }
  }
  if (result.cancelled || interrupted()) return result;
  prior.close(); // allow atomic replacement of a stale v3 file on Windows
  auto publish=[&](QString detail,size_t covered) {
    if(interrupted() || !acceptableCoverage(frames,covered))return;
    const size_t coveredBins=size_t((uint64_t(covered)*bins+frames-1)/frames);
    for(size_t i=coveredBins;i<bins;++i)detail[qsizetype(i)]=QChar(32);
    result.coveredFrames=covered;
    result.detail=detail;result.small=reduce(detail);
    const auto header=QByteArray::number(qulonglong(frames))+":"+QByteArray::number(qulonglong(covered))+"\n";
    save(prior.fileName(),header+detail.toLatin1());
  };
#if defined(DJFILA_HAS_LIBAV)
#if !defined(Q_OS_ANDROID)
  // Portable Windows installations bundle libav DLLs, not the ffmpeg CLI.
  // Preserve the existing desktop artwork/12 kHz path when the CLI exists.
  if (QStandardPaths::findExecutable("ffmpeg").isEmpty()) {
#endif
  // Bounded in-process generation on Android and clean desktop installs.
  LocalDecoder dec;
  if (!dec.open(path)) return result;
  QString detail(bins, QChar(48));
  std::vector<float> buf(4096 * 2);
  WaveBandBin bandBin(48000.);
  qsizetype activeBin=-1;
  auto finishBin=[&] {if(activeBin>=0)detail[activeBin]=QChar(48+bandBin.encoded());bandBin.clearBin();};
  size_t framePos = 0;
  bool invalid=false, cleanEof=false;
  while (framePos < frames) {
    if(interrupted())return result;
    const int got = dec.read(qint64(framePos), buf.data(), 4096);
    if (got <= 0) {cleanEof=got==0;break;}
    for (int i = 0; i < got && framePos < frames; ++i, ++framePos) {
      const float l = buf[2 * i], r = buf[2 * i + 1];
      if(!std::isfinite(l)||!std::isfinite(r)){invalid=true;continue;}
      const auto bin = std::min<qsizetype>(static_cast<qsizetype>(bins - 1),
          static_cast<qsizetype>((static_cast<std::uint64_t>(framePos) * static_cast<std::uint64_t>(bins)) / static_cast<std::uint64_t>(frames)));
      if(bin!=activeBin){finishBin();activeBin=bin;}
      bandBin.add(l,r);
    }
  }
  // A small clean EOF discrepancy can be normal compressed priming/padding.
  // Errors, cancellation and a material missing interval stay provisional.
  if (!interrupted() && !invalid && (framePos==frames || cleanEof)) {
    finishBin();publish(detail,framePos);
  }
  return result;
#if !defined(Q_OS_ANDROID)
  }
#endif
#endif
#if defined(Q_OS_ANDROID)
  return result;
#else
  const auto program=QStandardPaths::findExecutable("ffmpeg");
  if (program.isEmpty()) return result;
  const QStringList input={"-nostdin","-v","error","-protocol_whitelist","file",
    "-format_whitelist","mp3,wav,flac,aac,mov,mp4,m4a,3gp,3g2,mj2,ogg,aiff,matroska,webm,wv,ape,au",
    "-threads","1","-i",path};
  if (result.cover.isEmpty()) {
    QProcess artwork;
    artwork.setStandardErrorFile(QProcess::nullDevice());
    artwork.start(program,input+QStringList{"-map","0:v:0","-frames:v","1","-vf",
      "scale=320:320:force_original_aspect_ratio=decrease","-c:v","mjpeg","-f","image2pipe","pipe:1"});
    if (artwork.waitForFinished(5000) && artwork.exitCode()==0 && artwork.bytesAvailable()<=524288) {
      auto jpg=artwork.readAllStandardOutput();
      if (jpg.startsWith(QByteArray::fromHex("ffd8"))) {
        save(cover,jpg);
        if (QFileInfo::exists(cover)) result.cover=QUrl::fromLocalFile(cover).toString();
      }
    }
  }
  if (interrupted()) return result;
  QProcess proc;
  proc.setStandardErrorFile(QProcess::nullDevice());
  // Decode stereo at 12 kHz so opposite-phase stereo channels do not cancel to silence.
  proc.start(program,input+QStringList{"-map","0:a:0","-vn","-ac","2","-ar","12000","-f","f32le","pipe:1"});
  if (!proc.waitForStarted()) return result;
  QString detail(bins,QChar(48));
  WaveBandBin bandBin(12000.);
  qsizetype activeBin=-1;
  auto finishBin=[&] {if(activeBin>=0)detail[activeBin]=QChar(48+bandBin.encoded());bandBin.clearBin();};
  size_t n=0;
  bool invalid=false;
  QByteArray residual;
  while (proc.state()!=QProcess::NotRunning || proc.bytesAvailable()) {
    if (interrupted()) { proc.kill(); proc.waitForFinished(); return result; }
    if (!proc.bytesAvailable()) proc.waitForReadyRead(100);
    residual.append(proc.read(65536));
    qsizetype pos=0;
    for (;pos+8<=residual.size();pos+=8,++n) {
      float l, r;
      std::memcpy(&l,residual.constData()+pos,4);
      std::memcpy(&r,residual.constData()+pos+4,4);
      if(n>=((frames+3)/4))continue;
      if(!std::isfinite(l)||!std::isfinite(r)){invalid=true;continue;}
      const auto bin=std::min<qsizetype>(static_cast<qsizetype>(bins-1),
          static_cast<qsizetype>((static_cast<std::uint64_t>(n)*4ULL*static_cast<std::uint64_t>(bins))/static_cast<std::uint64_t>(frames)));
      if(bin!=activeBin){finishBin();activeBin=bin;}
      bandBin.add(l,r);
    }
    residual.remove(0,pos);
  }
  if (!interrupted() && !invalid && residual.isEmpty() && proc.exitCode()==0 && proc.exitStatus()==QProcess::NormalExit) {
    finishBin();
    // FFmpeg 12 kHz is on the same 48 kHz timeline (up to 3-frame rounding).
    // Extra decoded padding is deliberately outside the requested geometry.
    publish(detail,n>=((frames+3)/4)?frames:n*4);
  }
  return result;
#endif
}
}

