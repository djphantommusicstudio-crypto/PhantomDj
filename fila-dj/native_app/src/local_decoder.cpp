#include "local_decoder.hpp"
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <numeric>
#include <vector>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mathematics.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}

namespace djfila {
namespace {
constexpr AVRational outputTime{1,48000};
constexpr int ioBytes=32768;
constexpr const char* formats="mp3,wav,flac,aac,mov,mp4,m4a,3gp,3g2,mj2,ogg,aiff,matroska,webm,wv,ape,au";
int readFile(void* opaque,uint8_t* data,int size) {
  auto bytes=static_cast<QFile*>(opaque)->read(reinterpret_cast<char*>(data),size);
  return bytes>0 ? int(bytes) : bytes==0 ? AVERROR_EOF : AVERROR(EIO);
}
int64_t seekFile(void* opaque,int64_t offset,int mode) {
  auto& file=*static_cast<QFile*>(opaque);
  mode &= ~AVSEEK_FORCE;
  if (mode==AVSEEK_SIZE) return file.size();
  if (mode!=SEEK_SET && mode!=SEEK_CUR && mode!=SEEK_END) return AVERROR(EINVAL);
  const qint64 base=mode==SEEK_CUR ? file.pos() : mode==SEEK_END ? file.size() : 0;
  if (base<0 || offset < -base || offset>std::numeric_limits<qint64>::max()-base)
    return AVERROR(EINVAL);
  return file.seek(base+offset) ? file.pos() : AVERROR(EIO);
}
int denyNestedInput(AVFormatContext*,AVIOContext**,const char*,int,AVDictionary**) {
  return AVERROR(EACCES);
}
void collectTags(AVDictionary* dictionary,QVariantMap& tags) {
  for (auto name:{"artist","title","genre","album"}) {
    if (auto* item=av_dict_get(dictionary,name,nullptr,0))
      tags[name]=QString::fromUtf8(item->value).left(4096);
  }
}
}

struct LocalDecoder::Impl {
  QFile file;
  AVFormatContext* format{};
  AVIOContext* io{};
  AVCodecContext* codec{};
  SwrContext* resampler{};
  AVPacket* packet{};
  AVFrame* decoded{};
  int audioStream{-1};
  bool draining{}, alignTimestamp{};
  qint64 cursor{};
  std::vector<float> converted;
  size_t consumed{};
  ~Impl() {
    av_packet_free(&packet);
    av_frame_free(&decoded);
    swr_free(&resampler);
    avcodec_free_context(&codec);
    avformat_close_input(&format);
    if (io) av_freep(&io->buffer);
    avio_context_free(&io);
  }

  bool open(const QString& path) {
    file.setFileName(path);
    if (!file.open(QIODevice::ReadOnly) || file.isSequential()) return false;
    format=avformat_alloc_context();
    if (!format) return false;
    auto* buffer=static_cast<unsigned char*>(av_malloc(ioBytes));
    if (!buffer) return false;
    io=avio_alloc_context(buffer,ioBytes,0,&file,readFile,nullptr,seekFile);
    if (!io) { av_free(buffer); return false; }
    format->pb=io;
    format->flags |= AVFMT_FLAG_CUSTOM_IO;
    format->io_open=denyNestedInput;
    AVDictionary* options=nullptr;
    av_dict_set(&options,"format_whitelist",formats,0);
    av_dict_set(&options,"protocol_whitelist","file",0);
    const int opened=avformat_open_input(&format,nullptr,nullptr,&options);
    av_dict_free(&options);
    if (opened<0 || avformat_find_stream_info(format,nullptr)<0) return false;
    const AVCodec* decoder=nullptr;
    audioStream=av_find_best_stream(format,AVMEDIA_TYPE_AUDIO,-1,-1,&decoder,0);
    if (audioStream<0 || !decoder) return false;
    codec=avcodec_alloc_context3(decoder);
    auto stream=format->streams[audioStream];
    if (!codec || avcodec_parameters_to_context(codec,stream->codecpar)<0) return false;
    codec->thread_count=1;
    codec->pkt_timebase=stream->time_base;
    codec->err_recognition=AV_EF_EXPLODE;
    if (avcodec_open2(codec,decoder,nullptr)<0 || codec->sample_rate<=0 ||
        codec->ch_layout.nb_channels<=0 || codec->ch_layout.nb_channels>64) return false;
    AVChannelLayout stereo=AV_CHANNEL_LAYOUT_STEREO;
    if (swr_alloc_set_opts2(&resampler,&stereo,AV_SAMPLE_FMT_FLT,48000,&codec->ch_layout,
                            codec->sample_fmt,codec->sample_rate,0,nullptr)<0 ||
        swr_init(resampler)<0) return false;
    packet=av_packet_alloc();
    decoded=av_frame_alloc();
    return packet && decoded;
  }

  int receive() {
    for (;;) {
      int status=avcodec_receive_frame(codec,decoded);
      if (status!=AVERROR(EAGAIN)) return status;
      if (draining) return AVERROR_EOF;
      do {
        av_packet_unref(packet);
        status=av_read_frame(format,packet);
      } while (status>=0 && packet->stream_index!=audioStream);
      if (status==AVERROR_EOF) {
        draining=true;
        status=avcodec_send_packet(codec,nullptr);
      } else if (status>=0) {
        if (packet->flags & AV_PKT_FLAG_CORRUPT) return AVERROR_INVALIDDATA;
        status=avcodec_send_packet(codec,packet);
      }
      if (status<0) return status;
    }
  }

  int convert() {
    av_frame_unref(decoded);
    auto status=receive();
    bool flush=status==AVERROR_EOF;
    if (status<0 && !flush) return -1;
    int samples=flush ? 0 : decoded->nb_samples;
    const uint8_t** input=flush ? nullptr : const_cast<const uint8_t**>(decoded->extended_data);
    std::array<const uint8_t*,64> alignedInput{};
    if (!flush && alignTimestamp) {
      auto stream=format->streams[audioStream];
      const auto stamp=decoded->best_effort_timestamp;
      if (stamp==AV_NOPTS_VALUE) return -1;
      const auto origin=stream->start_time==AV_NOPTS_VALUE ? 0 : stream->start_time;
      if (codec->codec_id==AV_CODEC_ID_FLAC) {
        // The resampler starts at phase zero after a seek. FLAC timestamps
        // are exact native sample positions, but a decoded frame need not
        // begin on the global 48-kHz sample grid (e.g. 44.1 -> 48 kHz).
        // Advance to the next common grid boundary before feeding the
        // resampler. Existing two-second preroll then primes the filter.
        const AVRational inputTime{1,codec->sample_rate};
        const qint64 sourceFrame=av_rescale_q(stamp-origin,stream->time_base,inputTime);
        if (sourceFrame<0 || samples<0) return -1;
        const int period=codec->sample_rate/std::gcd(codec->sample_rate,48000);
        const int skip=int((period-(sourceFrame%period))%period);
        if (sourceFrame>std::numeric_limits<qint64>::max()-skip) return -1;
        if (skip>=samples) {
          // This decoded frame ends before the boundary; align on next frame.
          converted.clear();
          consumed=0;
          return 1;
        }
        cursor=av_rescale_q(sourceFrame+skip,inputTime,outputTime);
        if (skip) {
          const auto sampleFormat=static_cast<AVSampleFormat>(decoded->format);
          const int bytesPerSample=av_get_bytes_per_sample(sampleFormat);
          const int channels=decoded->ch_layout.nb_channels;
          if (bytesPerSample<=0 || channels<=0 || channels>64 || !input) return -1;
          const bool planar=av_sample_fmt_is_planar(sampleFormat);
          const int planes=planar ? channels : 1;
          const size_t byteSkip=size_t(skip)*bytesPerSample*(planar ? 1 : channels);
          for (int plane=0;plane<planes;++plane) {
            if (!input[plane]) return -1;
            alignedInput[plane]=input[plane]+byteSkip;
          }
          input=alignedInput.data();
          samples-=skip;
        }
      } else {
        cursor=av_rescale_q(stamp-origin,stream->time_base,outputTime);
      }
      alignTimestamp=false;
    }
    const int capacity=swr_get_out_samples(resampler,samples);
    if (capacity<0 || capacity>480000) return -1;
    converted.resize(size_t(capacity)*2);
    auto* output=reinterpret_cast<uint8_t*>(converted.data());
    const int produced=swr_convert(resampler,&output,capacity,input,samples);
    if (produced<0) return -1;
    converted.resize(size_t(produced)*2);
    consumed=0;
    return produced ? 1 : flush ? 0 : 1;
  }

  bool reposition(qint64 target) {
    auto stream=format->streams[audioStream];
    auto origin=stream->start_time==AV_NOPTS_VALUE ? 0 : stream->start_time;
    auto preroll=std::max<qint64>(0,target-2*48000);
    auto timestamp=origin+av_rescale_q(preroll,outputTime,stream->time_base);
    if (av_seek_frame(format,audioStream,timestamp,AVSEEK_FLAG_BACKWARD)<0) return false;
    avcodec_flush_buffers(codec);
    swr_close(resampler);
    if (swr_init(resampler)<0) return false;
    converted.clear();
    consumed=0;
    cursor=0;
    alignTimestamp=preroll!=0;
    draining=false;
    return true;
  }
};

LocalDecoder::LocalDecoder():impl_(std::make_unique<Impl>()) {}
LocalDecoder::~LocalDecoder()=default;
bool LocalDecoder::open(const QString& path) { return impl_->open(path); }

QVariantMap LocalDecoder::metadata() const {
  auto& d=*impl_;
  const auto stream=d.format->streams[d.audioStream];
  double seconds=stream->duration!=AV_NOPTS_VALUE ? stream->duration*av_q2d(stream->time_base)
    : double(d.format->duration)/AV_TIME_BASE;
  QVariantMap tags;
  collectTags(stream->metadata,tags);
  collectTags(d.format->metadata,tags);
  return {{"duration",seconds},{"tags",tags}};
}

int LocalDecoder::read(qint64 frame,float* destination,int count) {
  auto& d=*impl_;
  if (frame<0 || count<1 || !destination) return -1;
  if (frame!=d.cursor && !d.reposition(frame)) return -1;
  int written=0;
  while (written<count) {
    if (d.consumed==d.converted.size()/2) {
      const int status=d.convert();
      if (status<=0) return status<0 ? -1 : written;
    }
    if (d.cursor>frame+written) return -1;
    auto available=d.converted.size()/2-d.consumed;
    auto skip=size_t(std::min<qint64>(available,frame+written-d.cursor));
    d.consumed+=skip;
    d.cursor+=skip;
    auto take=std::min<size_t>(available-skip,count-written);
    if (take) std::memcpy(destination+2*written,d.converted.data()+2*d.consumed,take*2*sizeof(float));
    d.consumed+=take;
    d.cursor+=take;
    written+=int(take);
  }
  return written;
}
}
