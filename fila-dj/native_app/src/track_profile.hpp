#pragma once
#include <QString>
#include <QVariantMap>
#include <algorithm>
#include <cmath>
#include <vector>

namespace djfila {
// Estimate sustained changes from decoded peaks. Never use these markers as
// verified transport commands. Resolution degrades on very long recordings.
inline QVariantMap trackProfile(const QString& peaks,double seconds) {
  QVariantMap result;
  if (peaks.size()<2 || !(seconds>0)) return result;
  const int cells=std::clamp(int(seconds*2),1,256);
  std::vector<double> envelope(cells);
  std::vector<double> onset(peaks.size());
  double previous=0;
  for (qsizetype i=0;i<peaks.size();++i) {
    double amp=(peaks[i].unicode()&15)/15.;
    envelope[i*cells/peaks.size()]+=amp*amp;
    onset[i]=std::max(0.,amp-previous);
    previous=amp;
  }
  QVariantList curve;
  double maximum=0;
  for (double& e:envelope) {
    e=std::min(1.,std::sqrt(e*cells/peaks.size()));
    maximum=std::max(maximum,e);
    curve.append(e);
  }
  result["curve"]=curve;
  if (maximum<0.05) return result;
  auto time=[&](int index){return index*seconds/cells;};
  int first=0,last=cells-1;
  while (first<last && envelope[first]<0.15*maximum) ++first;
  while (last>first && envelope[last]<0.15*maximum) --last;
  result["entry"]=time(first);
  result["exit"]=time(last+1);
  int width=std::max(2,int(std::round(cells*3/seconds)));
  double rise=maximum*0.25,fall=rise;
  for (int i=first+width;i<=last-width;++i) {
    double change=0;
    for (int j=0;j<width;++j) change+=(envelope[i+j]-envelope[i-j-1])/width;
    if (change>rise) { rise=change; result["drop"]=time(i); }
    if (-change>fall) { fall=-change; result["breakdown"]=time(i); }
  }
  // Normalized onset autocorrelation per 12 s window. Decline to guess
  // when peak density or the time resolution cannot support a local tempo.
  const double hz=peaks.size()/seconds;
  if (hz<40 || seconds<12) return result;
  QVariantList tempo;
  const int span=int(12*hz);
  for (int base=0;base+span<=int(peaks.size());base+=span) {
    double best=0;
    int period=0;
    for (int lag=int(std::ceil(hz*60/180));lag<=int(hz*60/75);++lag) {
      double a=0,b=0,c=0;
      for (int i=base+lag;i<base+span;++i) {
        double x=onset[i],y=onset[i-lag];
        a+=x*x; b+=y*y; c+=x*y;
      }
      if (a<0.3 || b<0.3) continue;
      double score=c/std::sqrt(a*b);
      if (score>best) { best=score; period=lag; }
    }
    if (period && best>=0.38)
      tempo.append(QVariantMap{{"seconds",base/hz},{"bpm",60*hz/period},{"confidence",best}});
  }
  result["tempo"]=tempo;
  return result;
}
}
