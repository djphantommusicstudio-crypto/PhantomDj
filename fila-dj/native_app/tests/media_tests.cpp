#include "media.hpp"
#ifdef DJFILA_HAS_LIBAV
#include "local_decoder.hpp"
#endif
#include <algorithm>
#include <array>
#include <vector>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QProcess>
#include <QStandardPaths>
#include <QFile>
#include <QDataStream>
#include <cmath>
#include <iostream>
using namespace djfila;
int main(int argc,char** argv) {
  QCoreApplication app(argc,argv);
  QTemporaryDir dir;
  if (!dir.isValid()) return 1;
  const auto ffmpeg=QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if (ffmpeg.isEmpty()) { std::cerr<<"ffmpeg fixture generator is missing from PATH\n"; return 2; }
  for (QString ext:QStringList{"wav","mp3","flac","aac","m4a","ogg","opus","aiff"}) {
    QString file=dir.filePath(QStringLiteral("\u97f3.")+ext);
    QStringList args={"-nostdin","-v","error","-f","lavfi","-i",
      "sine=frequency=437:duration=19:sample_rate=44100","-metadata","title=Fixture"};
    if (ext=="mp3") args << "-q:a" << "3";
    QProcess generator;
    generator.start(ffmpeg,args<<file);
    if (!generator.waitForStarted() || !generator.waitForFinished(30000) ||
        generator.exitStatus()!=QProcess::NormalExit || generator.exitCode()!=0) {
      std::cerr<<"ffmpeg fixture failed ("<<ext.toStdString()<<"): "<<generator.errorString().toStdString()
               <<" exit="<<generator.exitCode()<<" "<<generator.readAllStandardError().toStdString()<<"\n";
      return 2;
    }
#ifdef DJFILA_HAS_LIBAV
    if (ext=="flac") {
      // Compare non-integer-grid random seeks to the same file decoded
      // continuously from frame 0. No comparison to a separately generated
      // waveform (whose starting filter transient can differ).
      LocalDecoder sequential, random;
      if (!sequential.open(file) || !random.open(file)) return 18;
      constexpr int total=18*48000;
      std::vector<float> reference(size_t(total)*2);
      for (int pos=0;pos<total;) {
        const int count=std::min(4096,total-pos);
        if (sequential.read(pos,reference.data()+2*size_t(pos),count)!=count) return 19;
        pos+=count;
      }
      std::array<float,2048> window{};
      for (const int target:{17*48000+123,7*48000+229,14*48000+17,48000+13}) {
        constexpr int count=1024;
        if (random.read(target,window.data(),count)!=count) {
          std::cerr<<"FLAC random seek could not read at "<<target<<"\n"; return 20;
        }
        for (int i=0;i<count*2;++i) {
          const float expected=reference[2*size_t(target)+i];
          if (!std::isfinite(window[i]) || std::abs(window[i]-expected)>0.001f) {
            std::cerr<<"FLAC continuous/seek mismatch at "<<target<<" sample "<<i
                     <<" got "<<window[i]<<" expected "<<expected<<"\n"; return 21;
          }
        }
      }
    }
#endif
    Media media(file);
    std::cout<<ext.toStdString()<<std::endl;
    const bool prepared=media.prepare();
    if (!prepared || media.frames()<18*48000 || media.frames()>21*48000) {
      std::cerr<<"prepare/duration failed: "<<ext.toStdString()<<" ready="<<prepared<<" frames="<<media.frames()<<"\n"; return 3;
    }
    float l{},r{};
    if (media.sample(17*48000,0,l,r) || !media.stalls) {
      std::cerr<<"initial cache miss expectation failed: "<<ext.toStdString()<<"\n"; return 4;
    }
    media.start();
    for (int i=0;i<500 && !media.sample(17*48000+12,0,l,r);++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    float peak=0;
    for (int i=0;i<480;++i) {
      const bool available=media.sample(17*48000+i,0,l,r);
      if (!available || !std::isfinite(l) || std::abs(l-r)>0.01) {
        std::cerr<<"sample failed: "<<ext.toStdString()<<" index="<<i<<" available="<<available<<" state="<<int(media.availability(17*48000+i))<<" L="<<l<<" R="<<r<<"\n"; return 5;
      }
      peak=std::max(peak,std::abs(l));
      if ((ext=="wav" || ext=="flac") && std::abs(l-media.left[i])>0.001) {
        std::cerr<<"lossless seek phase failed: "<<ext.toStdString()<<" index="<<i<<" measured="<<l<<" reference="<<media.left[i]<<" difference="<<std::abs(l-media.left[i])<<"\n"; return 6;
      }
    }
    if (peak<0.03) {std::cerr<<"decoded peak below threshold: "<<ext.toStdString()<<" peak="<<peak<<"\n";return 7;}
    if (media.availability(media.frames())!=PlaybackAvailability::EndOfStream) {std::cerr<<"EOF state failed: "<<ext.toStdString()<<"\n";return 14;}
  }
  // Sparse 3 GiB PCM file. A whole-file decoder would need multiple GiB.
  QFile large(dir.filePath("large.wav"));
  if (!large.open(QIODevice::WriteOnly)) return 10;
  constexpr quint32 bytes=3u*1024*1024*1024;
  QDataStream h(&large);
  h.setByteOrder(QDataStream::LittleEndian);
  h.writeRawData("RIFF",4);
  h<<quint32(bytes+36);
  h.writeRawData("WAVEfmt ",8);
  h<<quint32(16)<<quint16(1)<<quint16(2)<<quint32(48000)<<quint32(192000)<<quint16(4)<<quint16(16);
  h.writeRawData("data",4);
  h<<bytes;
  if (!large.resize(qint64(bytes)+44)) return 11;
  large.close();
  Media sparse(large.fileName());
  if (!sparse.prepare() || sparse.frames()!=bytes/4 || sparse.left.size()!=Media::chunk) return 12;
  float sl{},sr{};
  sparse.sample(bytes/4-48000,0,sl,sr);
  sparse.start();
  for (int i=0;i<1000 && !sparse.sample(bytes/4-48000,0,sl,sr);++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  if (!sparse.sample(bytes/4-48000,0,sl,sr) || sl!=0 || sr!=0) return 13;
  if (!large.resize(44+4*qint64(Media::chunk))) return 15;
  const auto unavailableFrame=size_t(bytes/4-3*Media::chunk);
  bool terminal=false;
  for (int i=0;i<500 && !terminal;++i) {
    if (sparse.sample(unavailableFrame,0,sl,sr)) return 16;
    auto state=sparse.availability(unavailableFrame);
    terminal=state==PlaybackAvailability::Failed || state==PlaybackAvailability::EndOfStream;
    if (!terminal) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  if (!terminal) return 17;
  QFile bad(dir.filePath("broken.mp3"));
  if (!bad.open(QIODevice::WriteOnly)) return 8;
  bad.write("invalid"); bad.close();
  return Media(bad.fileName()).prepare()?9:0;
}
