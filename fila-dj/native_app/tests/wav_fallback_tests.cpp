#include "media.hpp"
#include <QCoreApplication>
#include <QDataStream>
#include <QTemporaryDir>
#include <QtEndian>
#include <bit>
#include <cmath>
#include <iostream>

using djfila::Media;

bool fixture(const QString& file,int bits,bool floating,int channels,int rate) {
  QFile f(file);
  if (!f.open(QIODevice::WriteOnly)) return false;
  const int frames=9*rate, bytes=frames*channels*(bits/8);
  QDataStream h(&f);
  h.setByteOrder(QDataStream::LittleEndian);
  h.writeRawData("RIFF",4); h<<quint32(48+bytes);
  h.writeRawData("WAVEJUNK",8); h<<quint32(3); h.writeRawData("abc",4);
  h.writeRawData("fmt ",4); h<<quint32(16)<<quint16(floating?3:1)<<quint16(channels)<<quint32(rate)
    <<quint32(rate*channels*(bits/8))<<quint16(channels*(bits/8))<<quint16(bits);
  h.writeRawData("data",4); h<<quint32(bytes);
  QByteArray data(bytes,0);
  for (int i=0;i<frames;++i) for(int ch=0;ch<channels;++ch) {
    const double x=(ch?-1:1)*0.5*std::sin(2*3.141592653589793*93*i/rate);
    auto* p=data.data()+(i*channels+ch)*(bits/8);
    if (floating) qToLittleEndian(std::bit_cast<quint32>(float(x)),p);
    else if (bits==8) *p=char(std::lround(x*128)+128);
    else if (bits==16) qToLittleEndian(qint16(std::lround(x*32768)),p);
    else if (bits==24) {
      const auto value=quint32(std::lround(x*8388608.));
      for(int k=0;k<3;++k) p[k]=char(value>>(8*k));
    } else qToLittleEndian(qint32(std::llround(x*2147483648.)),p);
  }
  return f.write(data)==bytes;
}

int main(int argc,char** argv) {
  QCoreApplication app(argc,argv);
  QTemporaryDir dir;
  if (!dir.isValid()) return 1;
  for (int mode=0;mode<5;++mode) {
    const int bits=mode<4 ? 8*(mode+1) : 32;
    const int rate=mode%2 ? 96000 : 44100;
    const int channels=mode%2 ? 2 : 1;
    auto path=dir.filePath("片.wav");
    if (!fixture(path,bits,mode==4,channels,rate)) return 2;
    Media media(path);
    if (!media.prepare() || media.frames()!=432000) return 3;
    media.start();
    for (size_t start:{size_t(0),Media::chunk-1,Media::chunk+79,size_t(117)}) {
      float l{},r{};
      for(size_t i=start;i<start+120;++i) {
        // Crossing into a cold window can legitimately starve the callback.
        int attempts=0;
        while (!media.sample(i,0,l,r)) {
          if (++attempts>=500) { std::cerr<<"Decoder timeout at frame "<<i<<std::endl; return 4; }
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const double expected=0.5*std::sin(2*3.141592653589793*93*i/48000);
        if (std::abs(l-expected)>(bits==8?0.004:0.0001) || std::abs(r-(channels==1?l:-l))>0.0001) return 5;
      }
    }
  }
  // Cached opening window remains playable, even if the backing file
  // disappears before decoding a second window. Explicit retry can recover it.
  auto recoverPath=dir.filePath("recover.wav");
  if (!fixture(recoverPath,16,false,1,48000)) return 10;
  Media recover(recoverPath);
  if (!recover.prepare() || !QFile::remove(recoverPath)) return 11;
  recover.start();
  float l{},r{};
  auto target=Media::chunk+100;
  for (int i=0;i<500 && recover.availability(target)!=djfila::PlaybackAvailability::Failed;++i) {
    recover.sample(target,0,l,r);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  if (recover.availability(target)!=djfila::PlaybackAvailability::Failed || recover.failures<3) return 12;
  if (!recover.sample(100,0,l,r)) return 13;
  if (!fixture(recoverPath,16,false,1,48000)) return 14;
  recover.retry();
  bool recovered=false;
  for (int i=0;i<500 && !recovered;++i) {
    recovered=recover.sample(target,0,l,r);
    if (!recovered) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  if (!recovered || !std::isfinite(l) || recover.availability(recover.frames())!=djfila::PlaybackAvailability::EndOfStream) return 15;

  auto path=dir.filePath("bad.wav");
  if (!fixture(path,16,false,1,44100)) return 6;
  QFile bad(path);
  if (!bad.open(QIODevice::ReadWrite) || !bad.seek(32) || bad.write("\x06\x00",2)!=2) return 7;
  bad.close();
  if (Media(path).prepare()) return 8;
  if (!bad.resize(70) || Media(path).prepare()) return 9;
  std::cout<<"WAV fallback passed five encodings, two rates, window boundaries, reverse seeks and invalid input.\n";
}
