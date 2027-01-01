#pragma once

#include "djfila/dsp_primitives.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace djfila {

// Decoder/index worker only. Preserve the existing six-bit waveform encoding:
// low four bits are the absolute stereo peak, upper two bits the coarse
// frequency-energy winner (0 bass, 1 mid/vocal-range, 2 treble).
// This is not a voice classifier. Separate channels avoid cancellation.
class WaveBandBin {
  struct Channel {
    BiquadFilter low, midLo, midHi, high;
    explicit Channel(double rate) {
      using T=BiquadFilter::Type;
      low.setParams(T::LowPass,rate,220.f,.707f);
      midLo.setParams(T::HighPass,rate,220.f,.707f);
      midHi.setParams(T::LowPass,rate,2500.f,.707f);
      high.setParams(T::HighPass,rate,2500.f,.707f);
    }
    std::array<float,3> sample(float x) noexcept {
      return {low.process(x),midHi.process(midLo.process(x)),high.process(x)};
    }
  };
  Channel left_,right_;
  std::array<double,3> energy_{};
  float peak_{};
public:
  explicit WaveBandBin(double rate):left_(rate),right_(rate){}
  // Accumulate independent stereo energy; filter history is retained across
  // bins so a bin edge cannot manufacture a transient. Keep absolute peak.
  void add(float l,float r) noexcept {
    if(!std::isfinite(l)||!std::isfinite(r))return;
    peak_=std::max({peak_,std::abs(l),std::abs(r)});
    // Spectral labeling only: constrain malformed out-of-range PCM to keep
    // recursive filter state finite. The display peak above still saturates.
    const auto a=left_.sample(std::clamp(l,-8.f,8.f));
    const auto b=right_.sample(std::clamp(r,-8.f,8.f));
    for(int i=0;i<3;++i)energy_[i]+=double(a[i])*a[i]+double(b[i])*b[i];
  }
  unsigned encoded() const noexcept {
    const unsigned amp=unsigned(std::min(15.f,peak_*22.f));
    if(!amp)return 0;
    const unsigned band=unsigned(std::max_element(energy_.begin(),energy_.end())-energy_.begin());
    return 16*band+amp;
  }
  void clearBin() noexcept {energy_={};peak_=0.f;}
};

} // namespace djfila

