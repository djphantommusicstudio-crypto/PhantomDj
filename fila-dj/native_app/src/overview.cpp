#include "overview.hpp"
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
    QChar best(48);
    for (qsizetype j=i;j<std::min(i+16,peaks.size());++j)
      if ((peaks[j].unicode()&15)>(best.unicode()&15)) best=peaks[j];
    small.append(best);
  }
  return small;
}
void save(const QString& file,const QByteArray& content) {
  QSaveFile out(file);
  if (out.open(QIODevice::WriteOnly) && out.write(content)==content.size()) out.commit();
}
}

Overview Overview::compute(const QString& path,size_t frames,const std::atomic_bool& cancel) {
  Overview result;
  if (cancel || frames<2) return result;
  QFileInfo fi(path);
  auto key=path.toUtf8()+'\0'+QByteArray::number(fi.size())+'-'+QByteArray::number(fi.lastModified().toMSecsSinceEpoch());
  auto hash=QCryptographicHash::hash(key,QCryptographicHash::Sha256).toHex();
  QDir cache(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)+"/wave-v2");
  if (!cache.mkpath(".")) return result;
  QString stem=cache.filePath(QString::fromLatin1(hash));
  QFile prior(stem+".peaks");
  QString cover=stem+".jpg";
  if (QFileInfo(cover).isFile()) result.cover=QUrl::fromLocalFile(cover).toString();
  const auto bins=std::clamp<size_t>(frames/480,1,65536);
  if (prior.size()==qint64(bins) && prior.open(QIODevice::ReadOnly)) {
    result.detail=QString::fromLatin1(prior.read(bins));
    result.small=reduce(result.detail);
    return result;
  }
#if defined(Q_OS_ANDROID)
#if defined(DJFILA_HAS_LIBAV)
  // In-process bounded libav* overview generation on Android (zero external ffmpeg process).
  LocalDecoder dec;
  if (!dec.open(path)) return result;
  QString detail(bins, QChar(48));
  std::vector<float> buf(4096 * 2);
  float low = 0.0f, mid = 0.0f;
  size_t framePos = 0;
  while (!cancel && framePos < frames) {
    const int got = dec.read(qint64(framePos), buf.data(), 4096);
    if (got <= 0) break;
    for (int i = 0; i < got && framePos < frames; ++i, ++framePos) {
      const float l = buf[2 * i], r = buf[2 * i + 1];
      if (!std::isfinite(l) || !std::isfinite(r)) continue;
      const float mono = 0.5f * (l + r);
      const float peak = std::max(std::abs(l), std::abs(r));
      const float x = (std::abs(mono) < 0.25f * peak) ? (std::abs(l) >= std::abs(r) ? l : r) : mono;
      low += 0.028f * (x - low);
      mid += 0.33f * (x - mid);
      const float a = std::abs(low), b = std::abs(mid - low), c = std::abs(x - mid);
      const int band = a > b && a > c ? 0 : (b > c ? 1 : 2);
      const auto bin = std::min<qsizetype>(static_cast<qsizetype>(bins - 1),
          static_cast<qsizetype>((static_cast<std::uint64_t>(framePos) * static_cast<std::uint64_t>(bins)) / static_cast<std::uint64_t>(frames)));
      const int amp = int(std::min(15.f, peak * 22.f));
      if (amp > ((detail.at(bin).unicode() - 48) & 15)) detail[bin] = QChar(48 + 16 * band + amp);
    }
  }
  if (!cancel && framePos > 0) {
    result.detail = detail;
    result.small = reduce(detail);
    save(prior.fileName(), detail.toLatin1());
  }
#endif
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
  if (cancel) return result;
  QProcess proc;
  proc.setStandardErrorFile(QProcess::nullDevice());
  // Decode stereo at 12 kHz so opposite-phase stereo channels do not cancel to silence.
  proc.start(program,input+QStringList{"-map","0:a:0","-vn","-ac","2","-ar","12000","-f","f32le","pipe:1"});
  if (!proc.waitForStarted()) return result;
  QString detail(bins,QChar(48));
  float low=0,mid=0;
  size_t n=0;
  QByteArray residual;
  while (proc.state()!=QProcess::NotRunning || proc.bytesAvailable()) {
    if (cancel) { proc.kill(); proc.waitForFinished(); return result; }
    if (!proc.bytesAvailable()) proc.waitForReadyRead(100);
    residual.append(proc.read(65536));
    qsizetype pos=0;
    for (;pos+8<=residual.size();pos+=8,++n) {
      float l, r;
      std::memcpy(&l,residual.constData()+pos,4);
      std::memcpy(&r,residual.constData()+pos+4,4);
      if (!std::isfinite(l) || !std::isfinite(r)) continue;
      const float mono=0.5f*(l+r);
      const float peak=std::max(std::abs(l),std::abs(r));
      const float x=(std::abs(mono)<0.25f*peak) ? (std::abs(l)>=std::abs(r) ? l : r) : mono;
      low+=0.1f*(x-low);
      mid+=0.66f*(x-mid);
      const float a=std::abs(low),b=std::abs(mid-low),c=std::abs(x-mid);
      const int band=a>b && a>c ? 0 : (b>c ? 1 : 2);
      const auto bin=std::min<qsizetype>(static_cast<qsizetype>(bins-1),
          static_cast<qsizetype>((static_cast<std::uint64_t>(n)*4ULL*static_cast<std::uint64_t>(bins))/static_cast<std::uint64_t>(frames)));
      const int amp=int(std::min(15.f,peak*22.f));
      if (amp>((detail.at(bin).unicode()-48)&15)) detail[bin]=QChar(48+16*band+amp);
    }
    residual.remove(0,pos);
  }
  if (n && proc.exitCode()==0 && proc.exitStatus()==QProcess::NormalExit) {
    result.detail=detail;
    result.small=reduce(detail);
    save(prior.fileName(),detail.toLatin1());
  }
  return result;
#endif
}
}
