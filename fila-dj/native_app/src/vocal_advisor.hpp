#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace djfila {
// 50 ms at 48 kHz. Called after the live microphone queue has been fed.
// Advisory only. No references to a rack, mixer, or automatic control.
struct VocalAdvisor {
  float noiseDb=-60, levelDb=-100, pitchHz=0, correlation=0;
  bool voiced=false, sibilance=false;
  void push(const float* data,size_t count) {
    for (size_t i=0;i<count;++i) {
      samples[used++]=std::isfinite(data[i]) ? std::clamp(data[i],-1.f,1.f) : 0;
      if (used==samples.size()) { analyze(); used=0; }
    }
  }
 private:
  std::array<float,2400> samples{};
  size_t used{};
  void analyze() {
    float energy=0,delta=0,last=0;
    std::array<float,400> down{};
    for (size_t i=0;i<samples.size();++i) {
      float x=samples[i];
      energy+=x*x;
      delta+=(x-last)*(x-last);
      down[i/6]+=x/6;
      last=x;
    }
    levelDb=10*std::log10(std::max(1e-10f,energy/samples.size()));
    pitchHz=correlation=0;
    voiced=sibilance=false;
    if (levelDb>std::max(-58.f,noiseDb+9)) {
      sibilance=delta>energy*0.55f;
      std::array<float,117> scores{};
      for (int lag=12;lag<=116;++lag) {
        float dot=0,xx=0,yy=0;
        for (int i=116;i<400;++i) {
          float x=down[i],y=down[i-lag];
          dot+=x*y; xx+=x*x; yy+=y*y;
        }
        scores[lag]=dot/std::sqrt(std::max(1e-16f,xx*yy));
        correlation=std::max(correlation,scores[lag]);
      }
      for (int lag=13;lag<116;++lag) {
        float l=scores[lag-1],m=scores[lag],r=scores[lag+1];
        if (m<0.7f || m<correlation*0.96f || m<=l || m<r || sibilance) continue;
        pitchHz=8000/(lag+0.5f*(l-r)/(l-2*m+r));
        voiced=true;
        break;
      }
    }
    if (!voiced && !sibilance)
      noiseDb=std::clamp(noiseDb+(levelDb-noiseDb)*(levelDb<noiseDb ? 0.1f : 0.015f),-90.f,-25.f);
  }
};
}
