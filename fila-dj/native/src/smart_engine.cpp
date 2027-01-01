#include "djfila/smart_engine.hpp"
#include "djfila/dsp_primitives.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace djfila {

namespace {

constexpr int kSmartCacheVersion = 6;

const std::array<const char*, 12> kNoteNames = {
  "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};
const std::array<const char*, 12> kCamelotMajor = {
  "8B", "3B", "10B", "5B", "12B", "4B", "9B", "6B", "1B", "11B", "7B", "2B"
};
const std::array<const char*, 12> kCamelotMinor = {
  "5A", "12A", "7A", "2A", "9A", "4A", "11A", "6A", "1A", "8A", "3A", "10A"
};

bool parseCamelotCode(const std::string& s, int& num, char& letter) {
  if (s.size() < 2 || s.size() > 3) return false;
  letter = s.back();
  if (letter != 'A' && letter != 'B') return false;
  if (!std::all_of(s.begin(),s.end()-1,[](char c){return c>='0' && c<='9';})) return false;
  try {
    num = std::stoi(s.substr(0, s.size() - 1));
  } catch (...) {
    return false;
  }
  return num >= 1 && num <= 12;
}

double detectBpmEnvelope(const float* mono, std::size_t n, double sr, double& beatOffsetOut, double& confidenceOut, bool strictUpperAttacks=false) {
  beatOffsetOut = confidenceOut = 0.0;
  if (n < static_cast<std::size_t>(sr * 1.5)) return 0.0;
  const std::size_t hop = std::max<std::size_t>(64, static_cast<std::size_t>(std::round(sr * 0.0125)));
  const std::size_t nFrames = n / hop;
  if (nFrames < 32) return 0.0;

  std::vector<float> energy(nFrames, 0.0f);
  for (std::size_t f = 0; f < nFrames; ++f) {
    double sq = 0.0;
    const std::size_t start = f * hop;
    const std::size_t end = std::min(n, start + hop);
    for (std::size_t i = start; i < end; ++i) sq += static_cast<double>(mono[i] * mono[i]);
    energy[f] = static_cast<float>(std::sqrt(sq / static_cast<double>(std::max<std::size_t>(1, end - start))));
  }
  // A single 12.5 ms RMS cell can beat against a steady bass/synth
  // fundamental and invent rhythmic modulation. Overlap-average four cells
  // (50 ms) and require a material relative onset before claiming tempo.
  const auto rawEnergy=energy;
  for (std::size_t f=0;f<nFrames;++f) {
    double sum=0.;int count=0;
    for (int j=-1;j<=2;++j) {
      const auto at=static_cast<std::ptrdiff_t>(f)+j;
      if (at>=0 && at<static_cast<std::ptrdiff_t>(nFrames)) {
        const double e=rawEnergy[std::size_t(at)];
        sum+=e*e;++count;
      }
    }
    energy[f]=float(std::sqrt(sum/count));
  }
  std::vector<float> onset(nFrames, 0.0f);
  float maxOnset = 0.0f;
  for (std::size_t f = 1; f < nFrames; ++f) {
    onset[f] = std::max(0.0f, energy[f] - energy[f - 1]);
    if (onset[f] > maxOnset) maxOnset = onset[f];
  }
  if (maxOnset < std::max(1e-4f,(strictUpperAttacks?.12f:.075f) * *std::max_element(energy.begin(),energy.end()))) return 0.0;

  // Spread an onset across adjacent analysis hops before correlation. At
  // 12.5 ms resolution e.g. 128 BPM is 37.5 hops: the unsmoothed integer
  // correlation otherwise prefers the exactly aligned 75-hop half tempo.
  const auto rawOnset=onset;
  constexpr std::array<float,5> weights{1.f/9,2.f/9,3.f/9,2.f/9,1.f/9};
  for (std::size_t f=0; f<nFrames; ++f) {
    onset[f]=0.f;
    for (int j=-2;j<=2;++j) {
      const auto at=static_cast<std::ptrdiff_t>(f)+j;
      if (at>=0 && at<static_cast<std::ptrdiff_t>(nFrames))
        onset[f]+=rawOnset[std::size_t(at)]*weights[std::size_t(j+2)];
    }
  }

  const std::size_t minLag = std::max<std::size_t>(1, static_cast<std::size_t>(sr * 60.0 / 200.0 / hop));
  const std::size_t maxLag = std::min<std::size_t>(nFrames - 1, std::max<std::size_t>(minLag + 1, static_cast<std::size_t>(sr * 60.0 / 60.0 / hop)));
  // Positive-only onset autocorrelation gives even random noise a tempo.
  // Remove the DC onset baseline and normalize overlap energy.
  const double mean = std::accumulate(onset.begin(), onset.end(), 0.0) / nFrames;
  auto ac = [&](std::size_t lag) {
    double xy = 0.0, xx = 0.0, yy = 0.0;
    for (std::size_t f = lag; f < nFrames; ++f) {
      const double x = onset[f] - mean, y = onset[f - lag] - mean;
      xy += x*y; xx += x*x; yy += y*y;
    }
    return xx > 1e-10 && yy > 1e-10 ? xy/std::sqrt(xx*yy) : 0.0;
  };

  std::size_t bestLag = 0;
  double bestScore = 0.0;
  for (std::size_t lag = minLag; lag <= maxLag; ++lag) {
    if (nFrames < lag*4) continue;
    const double sc = ac(lag);
    if (sc > bestScore + 1e-6) { bestScore = sc; bestLag = lag; }
  }
  if (bestScore < 0.38 || bestLag == 0) return 0.0;
  // Prefer a shorter credible harmonic period, not an arbitrary nearby
  // correlation shoulder. Strong alternating accents can genuinely imply
  // half-time, so require meaningful support at the shorter period.
  for (std::size_t lag = minLag; lag < bestLag; ++lag) {
    const double harmonic=double(bestLag)/double(lag);
    if (std::abs(harmonic-std::round(harmonic))>0.09 || harmonic<1.8) continue;
    const double sc=ac(lag);
    if (sc>=std::max(0.38,bestScore*0.76) &&
        (lag==minLag || sc>=ac(lag-1)) && sc>=ac(lag+1)) {
      bestLag=lag;bestScore=sc;break;
    }
  }
  double fracLag = static_cast<double>(bestLag);
  if (bestLag > minLag && bestLag < maxLag) {
    const double s0 = ac(bestLag - 1), s1 = bestScore, s2 = ac(bestLag + 1);
    const double denom = s0 - 2.0 * s1 + s2;
    if (std::abs(denom) > 1e-12) {
      fracLag = std::clamp(bestLag + 0.5 * (s0 - s2) / denom, static_cast<double>(minLag), static_cast<double>(maxLag));
    }
  }
  const double periodSec = (fracLag * static_cast<double>(hop)) / sr;
  const double bpm = periodSec > 0.0 ? std::round((60.0 / periodSec) * 100.0) / 100.0 : 0.0;

  if (strictUpperAttacks) {
    // Neither a search-boundary shoulder nor sporadic correlated pulses
    // establish a beat. Require repeated distinct attacks across the grid.
    if ((bestLag==minLag && bestScore<ac(bestLag-1)) ||
        (bestLag==maxLag && bestLag+1<nFrames && bestScore<ac(bestLag+1))) return 0.;
    const auto peak=std::max_element(rawOnset.begin(),rawOnset.end());
    const double phase=double(peak-rawOnset.begin());
    const double radius=fracLag*.20;
    std::array<std::vector<double>,2> parity;
    int count=0,present=0;
    for (int beat=int(std::ceil((radius-phase)/fracLag)); phase+beat*fracLag+radius<double(nFrames-1); ++beat) {
      const auto center=phase+beat*fracLag;
      const auto lo=std::size_t(std::ceil(center-radius));
      const auto hi=std::size_t(std::floor(center+radius));
      const double level=std::accumulate(rawOnset.begin()+lo,rawOnset.begin()+hi+1,0.);
      ++count;
      if (level>=.20f*(*peak)) {++present;parity[std::abs(beat)%2].push_back(level);}
    }
    if (present<6 || present*4<count*3) return 0.;
    // Distinct alternating attack strengths may indicate half tempo.
    // Summed attack energy avoids false alternation from hop quantization.
    // An ambiguous high-band-only candidate is safer left unknown.
    if (bpm>=120. && parity[0].size()>=3 && parity[1].size()>=3) {
      std::array<double,2> median{},spread{};
      for(int p=0;p<2;++p) {
        auto& levels=parity[p];std::sort(levels.begin(),levels.end());
        median[p]=levels[levels.size()/2];
        spread[p]=(levels[levels.size()*4/5]-levels[levels.size()/5])/median[p];
      }
      const double ratio=std::min(median[0],median[1])/std::max(median[0],median[1]);
      if (ratio<.85 && spread[0]<.25 && spread[1]<.25) return 0.;
    }
  }
  confidenceOut = std::clamp(bestScore, 0.0, 1.0);
  if (bpm > 0.0) {
    const double beatSec = 60.0 / bpm;
    // Use unsmoothed RMS edges for phase; the overlapping correlation
    // envelope must not shift the reported beat earlier by two hops.
    float rawPeak=0.f;
    for (std::size_t f=1;f<nFrames;++f)
      rawPeak=std::max(rawPeak,rawEnergy[f]-rawEnergy[f-1]);
    for (std::size_t f = 1; f < nFrames; ++f) {
      if (rawPeak>0.f && rawEnergy[f]-rawEnergy[f-1] >= rawPeak * 0.35f) {
        const double t0 = static_cast<double>(f * hop) / sr;
        beatOffsetOut = std::fmod(t0, beatSec);
        if (beatOffsetOut < 0.0) beatOffsetOut += beatSec;
        break;
      }
    }
  }
  return bpm;
}

// A full-band RMS envelope can hide a regular kick beneath a louder
// sustained synth/chord. Only when full-band detection is unknown, inspect a
// low-frequency transient envelope with the same onset, repetition and
// octave guards. This is analysis-worker work, never the render path.
double detectBpmSlice(const float* mono,std::size_t n,double sr,double& offset,double& confidence) {
  const double broadband=detectBpmEnvelope(mono,n,sr,offset,confidence);
  if(broadband>0.)return broadband;
  BiquadFilter high,low1,low2;
  high.setParams(BiquadFilter::Type::HighPass,sr,30.f,.707f);
  low1.setParams(BiquadFilter::Type::LowPass,sr,150.f,.707f);
  low2.setParams(BiquadFilter::Type::LowPass,sr,150.f,.707f);
  std::vector<float> band(n);
  for(std::size_t i=0;i<n;++i)band[i]=low2.process(low1.process(high.process(mono[i])));
  double bassOffset=0.,bassConfidence=0.;
  const double bass=detectBpmEnvelope(band.data(),n,sr,bassOffset,bassConfidence);
  // A single band is weaker evidence: preserve unknown unless it supplies
  // a strong periodic rhythm, and never label it as a confirmed beat grid.
  if(bass>0. && bassConfidence>=0.55) {
    offset=bassOffset;confidence=std::min(0.72,bassConfidence);return bass;
  }
  // Both previous envelopes are inconclusive. Isolate upper percussion
  // beneath louder sustained bass/chords, reusing the analysis scratch buffer.
  // Stronger attack/repetition/ambiguity guards are exclusive to this fallback.
  if(sr>=12000.) {
    BiquadFilter upper1,upper2;
    upper1.setParams(BiquadFilter::Type::HighPass,sr,1400.f,.707f);
    upper2.setParams(BiquadFilter::Type::HighPass,sr,1400.f,.707f);
    for(std::size_t i=0;i<n;++i)band[i]=upper2.process(upper1.process(mono[i]));
    // Discard filter startup ringing; restore the actual slice-relative phase.
    const auto skip=std::size_t(sr*.05);
    if(n>skip) {
      double upperOffset=0.,upperConfidence=0.;
      const double upper=detectBpmEnvelope(band.data()+skip,n-skip,sr,upperOffset,upperConfidence,true);
      if(upper>0. && upperConfidence>=.70) {
        offset=std::fmod(double(skip)/sr+upperOffset,60./upper);
        confidence=std::min(.68,upperConfidence);return upper;
      }
    }
  }
  offset=confidence=0.;
  return 0.;
}

double detectKeyMono(const float* mono, std::size_t n, double sr, std::string& keyOut, std::string& camelotOut) {
  keyOut.clear(); camelotOut.clear();
  if (n < 1024 || sr < 4000.0) return 0.0;
  // Goertzel chroma across octaves 2..6 (60 Hz - 2100 Hz)
  std::array<double, 12> chroma{};
  const std::size_t win = std::min<std::size_t>(n, 4096);
  const std::size_t frames = std::max<std::size_t>(1, std::min<std::size_t>(8, n / win));
  const std::size_t stride = frames > 1 ? (n - win) / (frames - 1) : 0;
  std::vector<double> window(win);
  for (std::size_t i=0;i<win;++i) window[i]=0.5-0.5*std::cos(kTwoPi*i/(win-1));

  for (int pc = 0; pc < 12; ++pc) {
    for (int oct = 2; oct <= 6; ++oct) {
      const int midi = (oct + 1) * 12 + pc;
      const double freq = 440.0 * std::pow(2.0, (midi - 69) / 12.0);
      if (freq < 65.0 || freq > sr * 0.42) continue;
      const double coeff = 2.0 * std::cos(kTwoPi * freq / sr);
      for (std::size_t f = 0; f < frames; ++f) {
        const float* p = mono + f * stride;
        double s1 = 0.0, s2 = 0.0;
        for (std::size_t i = 0; i < win; ++i) {
          const double s0 = static_cast<double>(p[i]) * window[i] + coeff * s1 - s2;
          s2 = s1; s1 = s0;
        }
        chroma[pc] += std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - coeff * s1 * s2));
      }
    }
  }

  const double total = std::accumulate(chroma.begin(), chroma.end(), 0.0);
  if (total < 1e-4) return 0.0;
  const double concentration = *std::max_element(chroma.begin(),chroma.end()) / (total/12.0);
  // Diffuse, noise-like spectra cannot support a confident musical key.
  if (concentration < 1.45) return 0.0;
  const std::array<double,12> major{6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88};
  const std::array<double,12> minor{6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17};
  double best=-1.0, runner=-1.0;
  int root=0; bool isMinor=false;
  const double mean=total/12.0;
  for (int pc=0;pc<12;++pc) for (int mode=0;mode<2;++mode) {
    const auto& profile=mode ? minor : major;
    const double pmean=std::accumulate(profile.begin(),profile.end(),0.0)/12.0;
    double xy=0,xx=0,yy=0;
    for (int k=0;k<12;++k) {
      const double a=chroma[(pc+k)%12]-mean,b=profile[k]-pmean;
      xy+=a*b; xx+=a*a; yy+=b*b;
    }
    const double score=xx*yy>1e-10 ? xy/std::sqrt(xx*yy) : 0.0;
    if (score>best) { runner=best; best=score; root=pc; isMinor=mode!=0; }
    else if (score>runner) runner=score;
  }
  if (best<0.40 || best-runner<0.035) return 0.0;
  keyOut = std::string(kNoteNames[root]) + (isMinor ? "m" : "");
  camelotOut = isMinor ? kCamelotMinor[root] : kCamelotMajor[root];
  return std::clamp(0.35 + best*0.28 + (best-runner)*0.40,0.0,0.78);
}

bool openingOnly(const SmartAnalysisResult& r) { return r.signature.rfind("preview8-",0)==0 && r.durationSec>8.01; }

void rebuildSuggestions(SmartAnalysisResult& r) {
  r.suggestedCues.clear(); r.suggestedLoops.clear();
  if (!(r.durationSec>0) || !(r.bpm>0) || r.bpmConfidence<0.38) return;
  const double start=std::clamp(r.beatOffsetSec,0.0,r.durationSec);
  r.suggestedCues.push_back({"INTRO",start});
  const double barSec=240.0/r.bpm;
  if (openingOnly(r)) {
    // Never pretend an eight-second decode revealed a later drop/outro.
    if (start+barSec*4<=8.0) r.suggestedLoops.push_back({"Intro 4-Bar",start,start+barSec*4});
    return;
  }
  r.suggestedCues.insert(r.suggestedCues.end(), {
    {"BUILD",r.introEndSec*0.6},{"DROP",r.introEndSec},
    {"BREAK",r.durationSec*0.5},{"OUTRO",r.outroStartSec}
  });
  const double at=std::min(r.durationSec,start+barSec*4.0);
  if (at>start) r.suggestedLoops.push_back({"Intro 4-Bar",start,at});
  const double end=std::min(r.durationSec,r.outroStartSec+barSec*4.0);
  if (end>r.outroStartSec) r.suggestedLoops.push_back({"Outro 4-Bar",r.outroStartSec,end});
}

void setManualKey(SmartAnalysisResult& r,const std::string& camelot) {
  for (int i=0;i<12;++i) for (bool minor:{false,true}) {
    if (camelot==(minor?kCamelotMinor[i]:kCamelotMajor[i])) {
      r.camelot=camelot; r.key=std::string(kNoteNames[i])+(minor?"m":""); r.keyConfidence=1.0;
      return;
    }
  }
}

} // namespace

SmartEngine::SmartEngine(const std::string& dbPath) {
  initDb(dbPath);
  worker_ = std::thread(&SmartEngine::workerLoop, this);
}

SmartEngine::~SmartEngine() {
  {
    std::lock_guard<std::mutex> lk(queueMutex_);
    stopWorker_ = true;
  }
  queueCv_.notify_all();
  if (worker_.joinable()) worker_.join();
  std::lock_guard<std::mutex> dlk(dbMutex_);
  if (db_) { sqlite3_close(db_); db_ = nullptr; }
}

void SmartEngine::initDb(const std::string& dbPath) {
  std::lock_guard<std::mutex> lk(dbMutex_);
  if (sqlite3_open(dbPath.c_str(), &db_) != SQLITE_OK) {
    if (db_) sqlite3_close(db_);
    db_ = nullptr;
    return;
  }
  sqlite3_busy_timeout(db_,100);
  const char* sql =
    "CREATE TABLE IF NOT EXISTS smart_analysis ("
    " track_id TEXT PRIMARY KEY,"
    " name TEXT, signature TEXT, cache_version INTEGER, manual_override INTEGER,"
    " duration_sec REAL, bpm REAL, tempo_var REAL, beat_offset REAL,"
    " key_name TEXT, camelot TEXT, energy REAL, lufs REAL, dr_db REAL,"
    " rec_gain_db REAL, lead_sil REAL, trail_sil REAL, intro_end REAL, outro_start REAL,"
    " vocal_pres REAL, bass_pres REAL, bpm_conf REAL, key_conf REAL"
    ");";
  sqlite3_exec(db_, sql, nullptr, nullptr, nullptr);
}

bool SmartEngine::loadCached(const std::string& trackId, const std::string& signature, SmartAnalysisResult& out, bool allowLegacyManual) {
  std::lock_guard<std::mutex> lk(dbMutex_);
  if (!db_ || trackId.empty()) return false;
  const char* sql =
    "SELECT name, signature, cache_version, manual_override, duration_sec, bpm, tempo_var,"
    " beat_offset, key_name, camelot, energy, lufs, dr_db, rec_gain_db, lead_sil, trail_sil,"
    " intro_end, outro_start, vocal_pres, bass_pres, bpm_conf, key_conf "
    "FROM smart_analysis WHERE track_id = ?;";
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
  sqlite3_bind_text(st, 1, trackId.c_str(), -1, SQLITE_TRANSIENT);
  bool found = false;
  if (sqlite3_step(st) == SQLITE_ROW) {
    const int ver = sqlite3_column_int(st, 2);
    const char* sigPtr = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
    const std::string cachedSig = sigPtr ? sigPtr : "";
    // Version 6 only adds a fallback for unresolved tempos; a valid v5
    // estimate keeps exactly the same meaning and need not be reanalyzed.
    // Unknown v5 automatic profiles must be measured again. Manual overrides
    // (including key-only adjustments) retain the existing migration path.
    const bool manual=sqlite3_column_int(st,3)!=0;
    const double cachedBpm=sqlite3_column_double(st,5),cachedConfidence=sqlite3_column_double(st,20);
    const bool v5Known=ver==5 && std::isfinite(cachedBpm) && cachedBpm>=40. && cachedBpm<=260. &&
        (manual || (std::isfinite(cachedConfidence) && cachedConfidence>=.38));
    if ((ver == kSmartCacheVersion || v5Known ||
         (allowLegacyManual && (ver == 2 || ver == 3 || ver == 4 || ver == 5) && manual)) &&
        (signature.empty() || cachedSig == signature)) {
      out = SmartAnalysisResult{};
      out.trackId = trackId;
      out.name = reinterpret_cast<const char*>(sqlite3_column_text(st, 0)) ? reinterpret_cast<const char*>(sqlite3_column_text(st, 0)) : "";
      out.signature = cachedSig;
      out.cacheVersion = ver;
      out.manualOverride = sqlite3_column_int(st, 3) != 0;
      out.durationSec = sqlite3_column_double(st, 4);
      out.bpm = sqlite3_column_double(st, 5);
      out.tempoVarianceBpm = sqlite3_column_double(st, 6);
      out.isVariableTempo = out.tempoVarianceBpm > 2.5;
      out.beatOffsetSec = sqlite3_column_double(st, 7);
      out.key = reinterpret_cast<const char*>(sqlite3_column_text(st, 8)) ? reinterpret_cast<const char*>(sqlite3_column_text(st, 8)) : "";
      out.camelot = reinterpret_cast<const char*>(sqlite3_column_text(st, 9)) ? reinterpret_cast<const char*>(sqlite3_column_text(st, 9)) : "";
      out.energy = sqlite3_column_double(st, 10);
      out.lufs = sqlite3_column_double(st, 11);
      out.dynamicRangeDb = sqlite3_column_double(st, 12);
      out.recommendedGainDb = sqlite3_column_double(st, 13);
      out.leadingSilenceSec = sqlite3_column_double(st, 14);
      out.trailingSilenceSec = sqlite3_column_double(st, 15);
      out.introEndSec = sqlite3_column_double(st, 16);
      out.outroStartSec = sqlite3_column_double(st, 17);
      out.vocalPresence = sqlite3_column_double(st, 18);
      out.bassPresence = sqlite3_column_double(st, 19);
      out.bpmConfidence = sqlite3_column_double(st, 20);
      out.keyConfidence = sqlite3_column_double(st, 21);
      out.fromCache = true;
      if (!hasKnownTempo(out)) {
        out.bpm=0.;out.bpmConfidence=0.;out.beatOffsetSec=0.;
      }
      rebuildSuggestions(out);
      found = true;
    }
  }
  sqlite3_finalize(st);
  return found;
}

void SmartEngine::saveToDb(const SmartAnalysisResult& r) {
  std::lock_guard<std::mutex> lk(dbMutex_);
  if (!db_ || r.trackId.empty()) return;
  const char* sql =
    "INSERT OR REPLACE INTO smart_analysis VALUES "
    "(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);";
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return;
  sqlite3_bind_text(st, 1, r.trackId.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 2, r.name.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 3, r.signature.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(st, 4, kSmartCacheVersion);
  sqlite3_bind_int(st, 5, r.manualOverride ? 1 : 0);
  sqlite3_bind_double(st, 6, r.durationSec);
  sqlite3_bind_double(st, 7, r.bpm);
  sqlite3_bind_double(st, 8, r.tempoVarianceBpm);
  sqlite3_bind_double(st, 9, r.beatOffsetSec);
  sqlite3_bind_text(st, 10, r.key.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 11, r.camelot.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_double(st, 12, r.energy);
  sqlite3_bind_double(st, 13, r.lufs);
  sqlite3_bind_double(st, 14, r.dynamicRangeDb);
  sqlite3_bind_double(st, 15, r.recommendedGainDb);
  sqlite3_bind_double(st, 16, r.leadingSilenceSec);
  sqlite3_bind_double(st, 17, r.trailingSilenceSec);
  sqlite3_bind_double(st, 18, r.introEndSec);
  sqlite3_bind_double(st, 19, r.outroStartSec);
  sqlite3_bind_double(st, 20, r.vocalPresence);
  sqlite3_bind_double(st, 21, r.bassPresence);
  sqlite3_bind_double(st, 22, r.bpmConfidence);
  sqlite3_bind_double(st, 23, r.keyConfidence);
  sqlite3_step(st);
  sqlite3_finalize(st);
}

SmartAnalysisResult SmartEngine::analyzeSync(
    const std::vector<float>& L,
    const std::vector<float>& R,
    double sampleRate,
    const std::string& trackId,
    const std::string& name,
    const std::string& signature,
    bool force, double sourceDurationSec) {
  SmartAnalysisResult res, legacy;
  if (!trackId.empty() && loadCached(trackId, signature, legacy,true) &&
      (legacy.cacheVersion==kSmartCacheVersion || (legacy.cacheVersion==5 && hasKnownTempo(legacy))) && !force) return legacy;
  if (!std::isfinite(sampleRate) || sampleRate<4000 || sampleRate>384000) return res;

  const std::size_t n = L.size();
  const std::vector<float>& Rref = R.size() == n ? R : L;
  res.trackId = trackId;
  res.name = name;
  res.signature = signature;
  const double analyzedSec=static_cast<double>(n)/sampleRate;
  res.durationSec = std::isfinite(sourceDurationSec) ? std::max(analyzedSec,sourceDurationSec) : analyzedSec;
  if (n == 0) return res;

  std::vector<float> mono(n);
  double sqSum = 0.0, leftSq=0.0, rightSq=0.0;
  for (std::size_t i = 0; i < n; ++i) {
    if (!std::isfinite(L[i]) || !std::isfinite(Rref[i])) return res;
    const float m = 0.5f * (L[i] + Rref[i]);
    mono[i] = m;
    sqSum += static_cast<double>(m * m);
    leftSq += static_cast<double>(L[i])*L[i];
    rightSq += static_cast<double>(Rref[i])*Rref[i];
  }
  const double stereoSq=0.5*(leftSq+rightSq);
  // Do not classify audible stereo as silence just because L/R cancel in mono.
  if (sqSum<0.4*stereoSq) {
    mono=leftSq>=rightSq ? L : Rref;
    sqSum=std::max(leftSq,rightSq);
  }
  res.energy = std::min(1.0, std::sqrt(stereoSq / static_cast<double>(n)) * 2.5);

  // Silence bounds (-48 dBFS)
  std::size_t sStart = 0;
  while (sStart < n && std::abs(mono[sStart]) < 0.004f) ++sStart;
  std::size_t sEnd = n - 1;
  while (sEnd > sStart && std::abs(mono[sEnd]) < 0.004f) --sEnd;
  res.leadingSilenceSec = static_cast<double>(sStart) / sampleRate;
  res.trailingSilenceSec = openingOnly(res) ? 0.0 : static_cast<double>(n - 1 - sEnd) / sampleRate;

  // ITU-R BS.1770 Loudness
  LoudnessMeter meter;
  meter.prepare(sampleRate);
  for (std::size_t pos = 0; pos < n; pos += 512) {
    const std::size_t blk = std::min<std::size_t>(512, n - pos);
    meter.processBlock(L.data() + pos, Rref.data() + pos, blk);
  }
  res.lufs = meter.lufs();
  res.recommendedGainDb = res.lufs > -60.0 ? std::clamp(-14.0 - res.lufs, -6.0, 6.0) : 0.0;

  // Dynamic range estimate (400ms frame spread)
  const std::size_t flen = std::max<std::size_t>(256, static_cast<std::size_t>(sampleRate * 0.4));
  std::vector<double> fDb;
  for (std::size_t pos = 0; pos < n; pos += flen) {
    const std::size_t end = std::min(n, pos + flen);
    double fs = 0.0;
    for (std::size_t i = pos; i < end; ++i) fs += static_cast<double>(mono[i] * mono[i]);
    const double r = std::sqrt(fs / static_cast<double>(end - pos));
    if (r > 1e-4) fDb.push_back(20.0 * std::log10(r));
  }
  if (fDb.size() >= 2) {
    std::sort(fDb.begin(), fDb.end());
    res.dynamicRangeDb = std::max(0.0, fDb[(fDb.size() * 95) / 100] - fDb[(fDb.size() * 20) / 100]);
  }

  // BPM + variable-tempo check across 3 windows
  double rhythmConfidence=0;
  res.bpm = detectBpmSlice(mono.data(), n, sampleRate, res.beatOffsetSec,rhythmConfidence);
  if (analyzedSec >= 9.0) {
    std::vector<double> local;
    const std::size_t wLen = n / 3;
    for (std::size_t w = 0; w < 3; ++w) {
      double dummy = 0.0, localConfidence=0.0;
      const double lb = detectBpmSlice(mono.data() + w * wLen, wLen, sampleRate, dummy,localConfidence);
      if (lb > 0.0) local.push_back(lb);
    }
    if (local.size() >= 2) {
      const auto [mn, mx] = std::minmax_element(local.begin(), local.end());
      res.tempoVarianceBpm = *mx - *mn;
      res.isVariableTempo = res.tempoVarianceBpm > 2.5;
    }
  }
  res.bpmConfidence = res.bpm > 0.0 ? std::clamp(rhythmConfidence-res.tempoVarianceBpm*0.04,0.0,openingOnly(res)?0.72:0.95) : 0.0;

  // Musical Key + Camelot
  res.keyConfidence=detectKeyMono(mono.data(), n, sampleRate, res.key, res.camelot);

  // Band presence (Low < 220 Hz vs Vocal Mid 300-3400 Hz)
  BiquadFilter lp, bp;
  lp.setParams(BiquadFilter::Type::LowPass, sampleRate, 220.0f, 0.707f);
  bp.setParams(BiquadFilter::Type::BandPass, sampleRate, 1400.0f, 0.7f);
  double lowSq = 0.0, midSq = 0.0;
  for (std::size_t i = 0; i < n; ++i) {
    const float lo = lp.process(mono[i]);
    const float mi = bp.process(mono[i]);
    lowSq += static_cast<double>(lo * lo);
    midSq += static_cast<double>(mi * mi);
  }
  const double totSq = std::max(1e-9, sqSum);
  res.bassPresence = std::sqrt(lowSq / static_cast<double>(n));
  res.vocalPresence = std::clamp(midSq / totSq, 0.0, 1.0);

  // Derive only the structures supported by the analyzed coverage.
  if (!openingOnly(res)) {
    res.introEndSec=std::min(res.durationSec*0.25,std::max(4.0,res.leadingSilenceSec+8.0));
    res.outroStartSec=std::max(res.durationSec*0.72,res.durationSec-std::max(8.0,res.durationSec*0.18));
  }
  if (legacy.manualOverride) {
    if (std::isfinite(legacy.bpm) && legacy.bpm>=40 && legacy.bpm<=260) {
      res.bpm=legacy.bpm; res.bpmConfidence=1.0;
      res.beatOffsetSec=std::clamp(legacy.beatOffsetSec,0.0,60.0/res.bpm);
      res.manualOverride=true;
    }
    if (legacy.keyConfidence==1.0) { setManualKey(res,legacy.camelot); res.manualOverride=true; }
  }
  if (!hasKnownTempo(res)) {
    res.bpm=0.;res.bpmConfidence=0.;res.beatOffsetSec=0.;
  }
  rebuildSuggestions(res);

  if (!trackId.empty()) saveToDb(res);
  return res;
}

TempoEstimate SmartEngine::estimateTempo(const std::vector<float>& L,
    const std::vector<float>& R,double sr,double windowStartSec) {
  TempoEstimate result;
  if (!std::isfinite(sr) || sr<4000 || sr>384000 ||
      !std::isfinite(windowStartSec) || windowStartSec<0 || L.empty()) return result;
  const auto n=L.size();
  const auto& Rref=R.size()==n ? R : L;
  std::vector<float> mono(n);
  double monoEnergy=0,leftEnergy=0,rightEnergy=0;
  for (std::size_t i=0;i<n;++i) {
    if (!std::isfinite(L[i]) || !std::isfinite(Rref[i])) return {};
    mono[i]=0.5f*(L[i]+Rref[i]);
    monoEnergy+=double(mono[i])*mono[i];
    leftEnergy+=double(L[i])*L[i];rightEnergy+=double(Rref[i])*Rref[i];
  }
  if (monoEnergy<0.4*0.5*(leftEnergy+rightEnergy)) mono=leftEnergy>=rightEnergy ? L : Rref;
  result.bpm=detectBpmSlice(mono.data(),n,sr,result.beatOffsetSec,result.confidence);
  if (result.bpm>0.) {
    const double beat=60./result.bpm;
    result.beatOffsetSec=std::fmod(windowStartSec+result.beatOffsetSec,beat);
  }
  return result;
}

bool SmartEngine::refineCachedTempo(const SmartAnalysisResult& opening,
    const TempoEstimate& estimate,SmartAnalysisResult& refined) {
  if (opening.manualOverride || hasKnownTempo(opening) ||
      !std::isfinite(estimate.bpm) || estimate.bpm<40. || estimate.bpm>260. ||
      !std::isfinite(estimate.confidence) || estimate.confidence<0.55 ||
      !std::isfinite(estimate.beatOffsetSec)) return false;
  refined=opening;
  refined.bpm=estimate.bpm;
  // Later windows still estimate tempo rather than certifying a full-track grid.
  refined.bpmConfidence=std::min(0.72,estimate.confidence);
  refined.beatOffsetSec=std::clamp(estimate.beatOffsetSec,0.,60./estimate.bpm);
  refined.tempoVarianceBpm=std::isfinite(estimate.varianceBpm) ? std::max(0.,estimate.varianceBpm) : 0.;
  refined.isVariableTempo=refined.tempoVarianceBpm>2.5;
  if (refined.isVariableTempo) refined.bpmConfidence=std::min(0.55,refined.bpmConfidence);
  refined.cacheVersion=kSmartCacheVersion;
  refined.fromCache=false;
  rebuildSuggestions(refined);
  if (opening.trackId.empty()) return true;
  std::lock_guard<std::mutex> lk(dbMutex_);
  if (!db_) return true;
  // A manual edit or file/signature replacement racing this worker must win.
  // Update only this exact cache version's still-unresolved automatic record.
  sqlite3_stmt* st=nullptr;
  const char* sql="UPDATE smart_analysis SET bpm=?,bpm_conf=?,beat_offset=?,tempo_var=? "
      "WHERE track_id=? AND signature=? AND cache_version=? AND manual_override=0 "
      "AND (bpm<=0 OR bpm_conf<0.38);";
  // Failure to persist is not a failure to measure. The GUI still verifies
  // the source generation and manual state before using an in-memory result.
  if (sqlite3_prepare_v2(db_,sql,-1,&st,nullptr)!=SQLITE_OK) return true;
  sqlite3_bind_double(st,1,refined.bpm);
  sqlite3_bind_double(st,2,refined.bpmConfidence);
  sqlite3_bind_double(st,3,refined.beatOffsetSec);
  sqlite3_bind_double(st,4,refined.tempoVarianceBpm);
  sqlite3_bind_text(st,5,opening.trackId.c_str(),-1,SQLITE_TRANSIENT);
  sqlite3_bind_text(st,6,opening.signature.c_str(),-1,SQLITE_TRANSIENT);
  sqlite3_bind_int(st,7,kSmartCacheVersion);
  const int status=sqlite3_step(st);
  const bool changed=status==SQLITE_DONE && sqlite3_changes(db_)>0;
  sqlite3_finalize(st);
  if (changed) return true;
  // Distinguish a known competing record from missing/failed cache storage.
  // Never create or overwrite cache data on the fallback path.
  const char* lookup="SELECT signature,manual_override,bpm,bpm_conf FROM smart_analysis WHERE track_id=?;";
  if (sqlite3_prepare_v2(db_,lookup,-1,&st,nullptr)!=SQLITE_OK) return true;
  sqlite3_bind_text(st,1,opening.trackId.c_str(),-1,SQLITE_TRANSIENT);
  bool conflict=false;
  if (sqlite3_step(st)==SQLITE_ROW) {
    const auto* signature=reinterpret_cast<const char*>(sqlite3_column_text(st,0));
    const double bpm=sqlite3_column_double(st,2), confidence=sqlite3_column_double(st,3);
    conflict=opening.signature!=(signature?signature:"") || sqlite3_column_int(st,1)!=0 ||
      (std::isfinite(bpm) && bpm>=40. && bpm<=260. && confidence>=0.38);
  }
  sqlite3_finalize(st);
  // Existing known/manual result wins and can be loaded by the caller.
  // An unavailable store, missing row, or failed auto-cache update cannot
  // suppress a credible estimate for the still-current playback source.
  return !conflict;
}

void SmartEngine::analyzeAsync(
    std::vector<float> L,
    std::vector<float> R,
    double sampleRate,
    std::string trackId,
    std::string name,
    std::string signature,
    std::function<void(SmartAnalysisResult)> onDone) {
  {
    std::lock_guard<std::mutex> lk(queueMutex_);
    jobs_.push({std::move(L), std::move(R), sampleRate, std::move(trackId), std::move(name), std::move(signature), std::move(onDone)});
  }
  queueCv_.notify_one();
}

void SmartEngine::workerLoop() {
  while (true) {
    Job job;
    {
      std::unique_lock<std::mutex> lk(queueMutex_);
      queueCv_.wait(lk, [&] { return stopWorker_ || !jobs_.empty(); });
      if (stopWorker_ && jobs_.empty()) return;
      job = std::move(jobs_.front());
      jobs_.pop();
    }
    auto res = analyzeSync(job.L, job.R, job.sampleRate, job.trackId, job.name, job.signature, false);
    if (job.callback) job.callback(std::move(res));
  }
}

SmartAnalysisResult SmartEngine::applyManualOverride(
    const std::string& trackId, double bpm, const std::string& camelot, double beatOffsetSec) {
  SmartAnalysisResult r;
  loadCached(trackId, "", r,true);
  r.trackId = trackId;
  r.cacheVersion=kSmartCacheVersion;
  if (std::isfinite(bpm) && bpm>=40 && bpm<=260) { r.bpm = bpm; r.bpmConfidence = 1.0; }
  if (!camelot.empty()) setManualKey(r,camelot);
  if (std::isfinite(beatOffsetSec) && beatOffsetSec >= 0.0 && r.bpm>0) r.beatOffsetSec = std::min(beatOffsetSec,60.0/r.bpm);
  r.manualOverride = true;
  r.fromCache = false;
  rebuildSuggestions(r);
  saveToDb(r);
  return r;
}

std::vector<SmartAnalysisResult> SmartEngine::listCachedTracks() {
  std::vector<SmartAnalysisResult> out;
  std::lock_guard<std::mutex> lk(dbMutex_);
  if (!db_) return out;
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(db_, "SELECT track_id, name, bpm, camelot, energy, lufs,signature,bpm_conf,key_conf FROM smart_analysis WHERE cache_version=? OR (cache_version=5 AND bpm BETWEEN 40 AND 260 AND (manual_override!=0 OR bpm_conf>=0.38));", -1, &st, nullptr) != SQLITE_OK) {
    return out;
  }
  sqlite3_bind_int(st,1,kSmartCacheVersion);
  while (sqlite3_step(st) == SQLITE_ROW) {
    SmartAnalysisResult r;
    const char* id = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
    const char* nm = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
    const char* cam = reinterpret_cast<const char*>(sqlite3_column_text(st, 3));
    r.trackId = id ? id : "";
    r.name = nm ? nm : "";
    r.bpm = sqlite3_column_double(st, 2);
    r.camelot = cam ? cam : "";
    r.energy = sqlite3_column_double(st, 4);
    r.lufs = sqlite3_column_double(st, 5);
    const char* sig = reinterpret_cast<const char*>(sqlite3_column_text(st,6));
    r.signature=sig?sig:""; r.bpmConfidence=sqlite3_column_double(st,7); r.keyConfidence=sqlite3_column_double(st,8);
    out.push_back(std::move(r));
  }
  sqlite3_finalize(st);
  return out;
}

void SmartEngine::setMode(SmartMode mode) noexcept {
  mode_.store(mode, std::memory_order_relaxed);
  if (mode == SmartMode::Automatic) manualTakeover_.store(false, std::memory_order_relaxed);
}

void SmartEngine::interruptForManualTakeover() noexcept {
  manualTakeover_.store(true, std::memory_order_relaxed);
  if (mode_.load(std::memory_order_relaxed) == SmartMode::Automatic) {
    mode_.store(SmartMode::Assisted, std::memory_order_relaxed);
  }
}

bool SmartEngine::isHarmonicMatch(const std::string& camelotA, const std::string& camelotB) {
  int nA = 0, nB = 0;
  char lA = 0, lB = 0;
  if (!parseCamelotCode(camelotA, nA, lA) || !parseCamelotCode(camelotB, nB, lB)) return false;
  int diff = std::abs(nA - nB);
  if (diff > 6) diff = 12 - diff;
  return lA == lB ? (diff <= 1) : (diff == 0);
}

std::vector<NextTrackRecommendation> SmartEngine::recommendNextTracks(
    const SmartAnalysisResult& active,
    const std::vector<SmartAnalysisResult>& library,
    const std::string& progression) {
  std::vector<NextTrackRecommendation> out;
  for (const auto& c : library) {
    if (!active.trackId.empty() && c.trackId == active.trackId) continue;
    int score = 0;
    std::string reason;
    const bool harm = active.keyConfidence>=0.4 && c.keyConfidence>=0.4 && isHarmonicMatch(active.camelot, c.camelot);
    if (harm) { score += 42; reason += "Harmonic " + c.camelot + "; "; }
    double deltaPct = 100.0;
    if (active.bpm > 0.0 && c.bpm > 0.0 && active.bpmConfidence>=0.38 && c.bpmConfidence>=0.38) {
      for (double mult : {1.0, 2.0, 0.5}) {
        deltaPct = std::min(deltaPct, std::abs(c.bpm * mult - active.bpm) / active.bpm * 100.0);
      }
      if (deltaPct <= 8.0) {
        score += static_cast<int>(std::round(35.0 * (1.0 - deltaPct / 10.0)));
        reason += "BPM match; ";
      }
    }
    const double eDiff = c.energy - active.energy;
    if ((progression == "build" && eDiff >= 0.02) ||
        (progression == "cooldown" && eDiff <= -0.02) ||
        (progression == "maintain" && std::abs(eDiff) <= 0.15)) {
      score += 23;
      reason += "Energy fit";
    }
    out.push_back({c, std::clamp(score, 0, 100), harm, deltaPct, reason});
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
    if (a.score!=b.score) return a.score>b.score;
    return a.track.trackId<b.track.trackId;
  });
  return out;
}

TransitionPlan SmartEngine::planTransition(const SmartAnalysisResult& fromTrack, const SmartAnalysisResult& toTrack, int bars) {
  TransitionPlan p;
  p.bars = std::max(1, bars);
  const double bpm = fromTrack.bpm > 0.0 ? fromTrack.bpm : (toTrack.bpm > 0.0 ? toTrack.bpm : 124.0);
  p.durationSec = (240.0 / bpm) * p.bars;
  p.exitSec = fromTrack.outroStartSec > 0.0 ? fromTrack.outroStartSec : std::max(0.0, fromTrack.durationSec - p.durationSec);
  p.entrySec = toTrack.beatOffsetSec;
  p.harmonic = fromTrack.keyConfidence>=0.4 && toTrack.keyConfidence>=0.4 && isHarmonicMatch(fromTrack.camelot, toTrack.camelot);
  p.vocalCollision = (fromTrack.vocalPresence >= 0.35 && toTrack.vocalPresence >= 0.35);
  p.bassCollision = (fromTrack.bassPresence > 0.12 && toTrack.bassPresence > 0.12);
  p.gainMatchDb = std::clamp(fromTrack.lufs - toTrack.lufs, -6.0, 6.0);
  p.style = p.vocalCollision ? "filter" : (p.harmonic ? "fade" : "cut");
  p.eqAdvice = p.bassCollision ? "Cut incoming Bass -12 dB during first half, swap at midpoint" : "Gradual EQ blend";
  if (p.vocalCollision) p.eqAdvice += "; Vocal collision risk — dip outgoing Mid -6 dB";
  return p;
}

} // namespace djfila

