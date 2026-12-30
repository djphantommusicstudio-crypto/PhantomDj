#include "wav_reader.hpp"
#include <QtEndian>
#include <algorithm>
#include <bit>
#include <cmath>

namespace djfila {
bool WavReader::open(const QString& path) {
  file_.setFileName(path);
  if (!file_.open(QIODevice::ReadOnly) || file_.isSequential()) return false;
  const auto header = file_.read(12);
  if (header.size() != 12 || !header.startsWith("RIFF") || header.mid(8) != "WAVE") return false;
  const qint64 end = 8LL + qFromLittleEndian<quint32>(header.constData() + 4);
  if (end > file_.size()) return false;

  qint64 dataBytes = -1;
  for (qint64 position = 12; position + 8 <= end;) {
    if (!file_.seek(position)) return false;
    const auto chunk = file_.read(8);
    if (chunk.size() != 8) return false;
    const qint64 size = qFromLittleEndian<quint32>(chunk.constData() + 4);
    const qint64 payload = position + 8;
    if (size > end - payload) return false;
    if (chunk.startsWith("fmt ") && !channels_) {
      if (size < 16) return false;
      const auto fmt = file_.read(16);
      if (fmt.size() != 16) return false;
      const auto* p = fmt.constData();
      format_ = qFromLittleEndian<quint16>(p);
      channels_ = qFromLittleEndian<quint16>(p + 2);
      const auto rate = qFromLittleEndian<quint32>(p + 4);
      alignment_ = qFromLittleEndian<quint16>(p + 12);
      bits_ = qFromLittleEndian<quint16>(p + 14);
      const bool pcm = format_ == 1 && (bits_ == 8 || bits_ == 16 || bits_ == 24 || bits_ == 32);
      if ((!pcm && !(format_ == 3 && bits_ == 32)) || channels_ < 1 || channels_ > 2 ||
          rate < 8000 || rate > 192000 || alignment_ != channels_ * (bits_ / 8)) return false;
      rate_ = int(rate);
    } else if (chunk.startsWith("data") && dataBytes < 0) {
      offset_ = payload;
      dataBytes = size;
    }
    if (channels_ && dataBytes >= 0) break;
    position = payload + size + (size & 1);
  }
  if (!channels_ || dataBytes <= 0 || dataBytes % alignment_) return false;
  inputFrames_ = dataBytes / alignment_;
  return true;
}

float WavReader::sample(const uchar* p) const {
  if (format_ == 3) {
    const float value = std::bit_cast<float>(qFromLittleEndian<quint32>(p));
    return std::isfinite(value) ? std::clamp(value, -1.f, 1.f) : 0.f;
  }
  if (bits_ == 8) return (int(*p) - 128) / 128.f;
  if (bits_ == 16) return qFromLittleEndian<qint16>(p) / 32768.f;
  if (bits_ == 24) {
    const int value = p[0] | (int(p[1]) << 8) | (int(p[2]) << 16);
    return ((value ^ 0x800000) - 0x800000) / 8388608.f;
  }
  return float(qFromLittleEndian<qint32>(p) / 2147483648.);
}

int WavReader::read(qint64 firstFrame, int count, std::vector<float>& output) {
  if (firstFrame < 0 || count <= 0 || count > 8 * 48000 + 1 || firstFrame >= outputFrames()) return 0;
  count = int(std::min<qint64>(count, outputFrames() - firstFrame));
  const qint64 from = firstFrame * rate_ / 48000;
  const qint64 until = std::min(inputFrames_, (firstFrame + count - 1) * rate_ / 48000 + 2);
  const qint64 bytes = (until - from) * alignment_;
  if (!file_.seek(offset_ + from * alignment_)) return -1;
  const auto raw = file_.read(bytes);
  if (raw.size() != bytes) return -1;
  output.resize(2 * size_t(count));
  for (int i = 0; i < count; ++i) {
    const qint64 position = (firstFrame + i) * rate_;
    const qint64 source = position / 48000;
    const auto* current = reinterpret_cast<const uchar*>(raw.constData()) + (source - from) * alignment_;
    const auto* next = source + 1 < until ? current + alignment_ : current;
    const float fraction = float(position % 48000) / 48000.f;
    for (int ch = 0; ch < channels_; ++ch) {
      const int byte = ch * (bits_ / 8);
      output[2*i+ch] = std::lerp(sample(current + byte), sample(next + byte), fraction);
    }
    if (channels_ == 1) output[2*i+1] = output[2*i];
  }
  return count;
}
}
