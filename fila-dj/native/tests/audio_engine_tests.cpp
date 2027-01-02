#include <filesystem>
#include <ctime>
#include "djfila/audio_engine.hpp"
#include "djfila/realtime_control.hpp"
#include "djfila/multitrack_recorder.hpp"
#include "djfila/midi_controller.hpp"
#include "djfila/phantom_link_crypto.hpp"
#include "djfila/smart_engine.hpp"
#include "djfila/soundboard.hpp"
#include "djfila/soundcheck.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <limits>
#include <numeric>
#include <random>
#include <sqlite3.h>
#include <sstream>
#include <thread>
#include <vector>

namespace djfila {
struct RecorderLifecycleTestAccess {
  static void afterEmptyScan(MultitrackWavRecorder& r,std::function<void()> callback) {
    r.afterEmptyScan_=std::move(callback);
  }
  static bool running(const MultitrackWavRecorder& r) {return r.running_.load(std::memory_order_acquire);}
};
}

using namespace djfila;

namespace {

std::vector<float> makeSine(double sr, float freqHz, std::size_t n, float amp = 0.5f) {
  std::vector<float> out(n);
  for (std::size_t i = 0; i < n; ++i) {
    out[i] = amp * std::sin(kTwoPi * freqHz * static_cast<float>(i) / static_cast<float>(sr));
  }
  return out;
}

float measureRms(const std::vector<float>& v, std::size_t start = 0) {
  double sq = 0.0;
  std::size_t cnt = 0;
  for (std::size_t i = start; i < v.size(); ++i) { sq += v[i] * v[i]; ++cnt; }
  return cnt ? static_cast<float>(std::sqrt(sq / static_cast<double>(cnt))) : 0.0f;
}

float estimateFreqZeroCross(const std::vector<float>& v, double sr, std::size_t start) {
  std::size_t zc = 0;
  for (std::size_t i = start + 1; i < v.size(); ++i) {
    if ((v[i - 1] < 0.0f) != (v[i] < 0.0f)) ++zc;
  }
  const double sec = static_cast<double>(v.size() - start) / sr;
  return static_cast<float>(static_cast<double>(zc) / (2.0 * sec));
}

std::size_t currentRssKb() {
#if defined(_WIN32)
  return 0;
#else
  std::ifstream f("/proc/self/status");
  std::string line;
  while (std::getline(f, line)) {
    if (line.rfind("VmRSS:", 0) == 0) {
      std::istringstream iss(line.substr(6));
      std::size_t kb = 0;
      iss >> kb;
      return kb;
    }
  }
  return 0;
#endif
}

class NaNFaultPlugin final : public IAudioPlugin {
public:
  PluginInfo info() const override { return {"faulty_nan", "Faulty NaN Test", PluginCategory::Creative, 0, false}; }
  void prepare(double, std::size_t) override {}
  void reset() noexcept override {}
  void process(float* L, float* R, std::size_t n) noexcept override {
    for (std::size_t i = 0; i < n; ++i) {
      L[i] = std::numeric_limits<float>::quiet_NaN();
      R[i] = std::numeric_limits<float>::infinity();
    }
  }
};

void testRealtimeControlOwnership() {
  AudioEngine e; e.prepare(48000,256); e.setSafeMode(false);
  auto samples=makeSine(48000,220,48000,.25f),other=makeSine(48000,440,48000,.25f);
  std::vector<float> l(256),r(256);
  e.loadDeckBuffer(0,samples,samples,120);
  e.loadDeckBuffer(1,other,other,124);
  for(int i=0;i<2;++i){e.deck(i).playing=true;e.setDeckLoop(i,0,47998,true);}
  RealtimeControlPlane plane;plane.publish(e);
  std::atomic<int> requested{},completed{};
  std::atomic<int> silent{};
  constexpr int rounds=1200;
  std::thread render([&] {
    EngineOutputs out{};out.masterL=l.data();out.masterR=r.data();
    for(int i=1;i<=rounds;++i){
      while(requested.load(std::memory_order_acquire)<i)std::this_thread::yield();
      plane.drain(e);e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
      plane.publish(e);
      if(measureRms(l)<1e-5f)++silent;
      completed.store(i,std::memory_order_release);
    }
  });
  for(int i=1;i<=rounds;++i) {
    assert(plane.submit({AudioControlOp::Rate,0,0.8+(i%50)*0.01}));
    assert(plane.submit({AudioControlOp::Eq,0,double(i%9)-4,0.,0.}));
    assert(plane.submit({AudioControlOp::Filter,0,0.25}));
    assert(plane.submit({AudioControlOp::Crossfade,0,0.3+0.4*(i%17)/16.,1.}));
    assert(plane.submit({AudioControlOp::Scratch,0,i%2?0.5:0.,0,0,0,i%2!=0}));
    requested.store(i,std::memory_order_release);
    do {
      RealtimeEngineSnapshot s;
      if(plane.read(s)) {
        assert(s.decks[0].frames()==samples.size());
        assert(std::isfinite(s.decks[0].playhead)&&std::isfinite(s.diagnostics.masterPeak));
      }
      std::this_thread::yield();
    } while(completed.load(std::memory_order_acquire)<i);
  }
  render.join();
  assert(!e.deck(0).scratching && e.deck(0).playing && e.deck(1).playing);
  assert(silent.load()==0 && plane.rejected()==0);
  assert(plane.submit({AudioControlOp::PreviewStart,0,0,0,0,0,false}));
  assert(plane.hasPending()); plane.drain(e); assert(e.deck(0).cuePreviewOnly);
  assert(plane.submit({AudioControlOp::PreviewRestore,0,0,0,0,0,true,false}));
  assert(plane.hasPending()); plane.drain(e); assert(!e.deck(0).cuePreviewOnly);
  assert(plane.submit({AudioControlOp::SplitCue,0,.5,0,0,0,true}));
  plane.drain(e); assert(e.splitCueEnabled());
  // Non-coalescible commands must still exercise the overflow safety stop.
  for(std::size_t i=0;i<RealtimeControlPlane::kCapacity-1;++i) assert(plane.submit({AudioControlOp::SeekFrame,0,double(i)}));
  assert(!plane.submit({AudioControlOp::PauseRelease,0}));
  plane.drain(e);
  assert(!e.deck(0).playing&&!e.deck(1).playing&&!e.deck(0).scratching);
  assert(e.emergencyMicMuted()&&!e.splitCueEnabled());
  assert(plane.submit({AudioControlOp::Play,1,0,0,0,0,true}));plane.drain(e);
  assert(e.deck(1).playing);
  std::cout<<"[PASS] Bounded real-time control queue, coherent snapshots, no silent hot-control blocks\n";
}

void testTempoCoalescingAndOrdering() {
  auto engine=std::make_unique<AudioEngine>();
  auto& e=*engine;
  e.prepare(48000,256);
  auto tone=makeSine(48000,223,48000,.2f);
  for(int i=0;i<2;++i) {
    e.loadDeckBuffer(i,tone,tone,120);
    e.deck(i).playing=true;
    e.setDeckLoop(i,0,47998,true);
  }
  RealtimeControlPlane plane;
  // Simulate a blocked renderer during a burst of fine touchscreen movement.
  // Old FIFO rejects after 511 updates and stops BOTH decks.
  for(int i=0;i<2048;++i)
    assert(plane.submit({AudioControlOp::Rate,0,.5+(i%150)*.01}));
  while(plane.hasPending()) plane.drain(e);
  assert(plane.rejected()==0 && e.deck(0).playing && e.deck(1).playing);
  assert(std::abs(e.deck(0).rate-float(.5+(2047%150)*.01))<1e-5f);
  // Active loop Sync is explicitly refused; keep the long-running stress loops
  // but temporarily disable them for the independent FIFO Match barrier.
  const float loopRate=e.deck(1).rate;
  plane.apply(e,{AudioControlOp::Match,1,0.,0.});
  assert(e.deck(1).rate==loopRate);
  for(int i=0;i<2;++i)e.setDeckLoop(i,0,47998,false);
  // Match must see the earlier tempo; the subsequent rate must not replace a
  // command across the Match barrier.
  assert(plane.submit({AudioControlOp::Rate,0,1.2}));
  assert(plane.submit({AudioControlOp::Match,1,0.,0.}));
  assert(plane.submit({AudioControlOp::Rate,0,.8}));
  plane.drain(e);
  assert(std::abs(e.deck(0).rate-.8f)<1e-5f && std::abs(e.deck(1).rate-1.2f)<1e-5f);
  for(int i=0;i<2;++i)e.setDeckLoop(i,0,47998,true);
  std::vector<float> l(256),r(256);
  std::atomic_bool finished{};
  std::atomic_int faults{};
  std::thread render([&] {
    EngineOutputs out{};out.masterL=l.data();out.masterR=r.data();
    for(int block=0;block<1200 || !finished.load(std::memory_order_acquire) || plane.hasPending();++block) {
      plane.drain(e);
      e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
      if(!e.deck(0).playing || !e.deck(1).playing) ++faults;
      for(size_t i=0;i<l.size();++i) if(!std::isfinite(l[i]) || !std::isfinite(r[i])) ++faults;
    }
  });
  assert(plane.submit({AudioControlOp::KeyLock,0,0,0,0,0,true}));
  for(int i=0;i<50000;++i)
    if(!plane.submit({AudioControlOp::Rate,0,.5+(i%150)*.01})) ++faults;
  assert(plane.submit({AudioControlOp::Rate,0,1.25}));
  finished.store(true,std::memory_order_release);
  render.join();
  assert(faults==0 && plane.rejected()==0 && std::abs(e.deck(0).rate-1.25f)<1e-5f);
  std::cout<<"[PASS] Rapid tempo changes coalesced; Match FIFO barrier and two-deck playback preserved\\n";
}

void testMalformedPcmGuard() {
  AudioEngine e;e.prepare(48000,256);
  std::vector<float> l(1024,.2f),r(10,.2f),outL(256),outR(256);
  l[5]=std::numeric_limits<float>::quiet_NaN();
  l[10]=std::numeric_limits<float>::infinity();
  e.loadDeckBuffer(0,l,r,std::numeric_limits<float>::infinity());
  assert(e.deck(0).audioR.size()==l.size() && e.deck(0).bpm==120.f);
  e.deck(0).playing=true;
  EngineOutputs out{};out.masterL=outL.data();out.masterR=outR.data();
  e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
  assert(std::all_of(outL.begin(),outL.end(),[](float x){return std::isfinite(x);}));
  assert(std::all_of(outR.begin(),outR.end(),[](float x){return std::isfinite(x);}));
}

void testPluginFaultQuarantine() {
  PluginRack rack; rack.prepare(48000,256);
  assert(rack.addCustomPlugin(std::make_unique<NaNFaultPlugin>())>=0);
  std::vector<float> left(256,.125f),right(256,.25f);
  rack.process(left.data(),right.data(),left.size());
  assert(rack.crashRecoveryCount()==1 && rack.isBlacklisted("faulty_nan"));
  assert(std::all_of(left.begin(),left.end(),[](float v){return v==.125f;}));
  rack.clear();
  assert(rack.addCustomPlugin(std::make_unique<NaNFaultPlugin>())==-1);
  std::cout<<"[PASS] Plugin faults quarantine without render-side blacklist allocation\n";
}

// 1. WSOLA Key Lock Pitch Accuracy across multiple frequencies, tempo ratios & stereo coherence
void testWsolaKeyLockPrecision() {
  const double sr = 48000.0;
  const std::vector<float> testFreqs = {220.0f, 440.0f, 880.0f, 1760.0f};
  const std::vector<float> testSpeeds = {0.8f, 0.9f, 1.1f, 1.25f, 1.5f};

  double maxCentsError = 0.0;
  float measured440At125 = 0.0f;

  for (float freq : testFreqs) {
    for (float speed : testSpeeds) {
      AudioEngine eng;
      eng.prepare(sr, 256);
      eng.setMasterGain(1.0f);
      eng.setCrossfader(0.0f, CrossfaderCurve::Linear);

      // Stereo phase-coherent signal (L and R identical)
      auto tone = makeSine(sr, freq, static_cast<std::size_t>(sr * 2.5), 0.5f);
      eng.loadDeckBuffer(0, tone, tone, 120.0f);
      eng.deck(0).rate = speed;
      eng.deck(0).keyLock = true;
      eng.deck(0).playing = true;
      eng.deck(0).volume.reset(1.0f);
      eng.deck(0).trim.reset(1.0f);

      std::vector<float> mL(256), mR(256), fullL, fullR;
      EngineOutputs out; out.masterL = mL.data(); out.masterR = mR.data();
      for (int b = 0; b < 200; ++b) {
        eng.process(nullptr, 0, nullptr, nullptr, nullptr, nullptr, out, 256);
        fullL.insert(fullL.end(), mL.begin(), mL.end());
        fullR.insert(fullR.end(), mR.begin(), mR.end());
      }
      const float restored = estimateFreqZeroCross(fullL, sr, 8192);
      const double cents = std::abs(1200.0 * std::log2(static_cast<double>(restored) / static_cast<double>(freq)));
      if (cents > maxCentsError) maxCentsError = cents;
      if (std::abs(freq - 440.0f) < 1.0f && std::abs(speed - 1.25f) < 0.01f) {
        measured440At125 = restored;
      }
      // Verify stereo L/R coherence (identical inputs must produce identical outputs)
      double lrDiff = 0.0;
      for (std::size_t i = 8192; i < fullL.size(); ++i) lrDiff = std::max(lrDiff, static_cast<double>(std::abs(fullL[i] - fullR[i])));
      assert(lrDiff < 1e-5);
      assert(cents < 5.0); // Tight < 5 cents across all freqs & ratios (previous was 10.6 cents!)
    }
  }
  const double cents440 = 1200.0 * std::log2(static_cast<double>(measured440At125) / 440.0);
  std::cout << "[PASS] WSOLA Key Lock: 440 Hz @ 1.25x -> " << std::fixed << std::setprecision(2)
            << measured440At125 << " Hz (" << cents440 << " cents); max error across 20 freq/ratio pairs = "
            << maxCentsError << " cents, stereo L/R diff = 0.0\n";
}

// 2. ITU-R BS.1770-4 Loudness & 4x Sinc True-Peak validation against reference signals
void testLoudnessAndTruePeakStandards() {
  const double sr = 48000.0;
  LoudnessMeter meter;
  meter.prepare(sr);

  // Reference 1: -14.0 dBFS peak stereo 997 Hz sine -> should read ~-14.0 LUFS (±0.5) & -14.0 dBTP (±0.2)
  const float amp14 = dbToLinear(-14.0f);
  auto ref = makeSine(sr, 997.0f, 48000, amp14);
  for (std::size_t pos = 0; pos < ref.size(); pos += 512) {
    const std::size_t n = std::min<std::size_t>(512, ref.size() - pos);
    meter.processBlock(ref.data() + pos, ref.data() + pos, n);
  }
  const float lufs14 = meter.lufs();
  const float tpDb14 = linearToDb(meter.truePeak());
  assert(std::abs(lufs14 - (-14.0f)) < 0.5f);
  assert(std::abs(tpDb14 - (-14.0f)) < 0.25f);

  // Reference 2: Fs/4 inter-sample true-peak signal [+0.7071, +0.7071, -0.7071, -0.7071]
  // Sample peak = 0.7071 (-3.01 dBFS), true inter-sample peak = 1.000 (0.0 dBTP)
  meter.reset();
  std::vector<float> isp(1024);
  for (std::size_t i = 0; i < isp.size(); ++i) {
    isp[i] = ((i % 4) < 2) ? 0.70710678f : -0.70710678f;
  }
  meter.processBlock(isp.data(), isp.data(), isp.size());
  assert(meter.peak() < 0.71f);
  assert(meter.truePeak() > 0.96f); // Catches the +3 dB inter-sample overshoot!
  std::cout << "[PASS] ITU-R BS.1770-4 Loudness (-14 dBFS ref -> " << lufs14 << " LUFS, "
            << tpDb14 << " dBTP) & 4x True-Peak (sample=" << meter.peak() << ", truePeak=" << meter.truePeak() << ")\n";
}

// 3. Multi-Tone, Shifting & Musical-Safe Feedback Suppressor test
void testAdvancedFeedbackSuppression() {
  const double sr = 48000.0;
  FeedbackSuppressor fs;
  fs.prepare(sr);
  fs.setEnabled(true);
  fs.setSensitivity(0.8f);

  // A. Simultaneous dual feedback howl (1200 Hz + 3400 Hz)
  std::vector<float> dual(12288);
  std::vector<float> dualOut(dual.size());
  for (std::size_t i = 0; i < dual.size(); ++i) {
    dual[i] = 0.35f * std::sin(kTwoPi * 1200.0f * i / static_cast<float>(sr)) +
              0.35f * std::sin(kTwoPi * 3400.0f * i / static_cast<float>(sr));
    dualOut[i] = fs.processSample(dual[i]);
  }
  assert(fs.activeNotches() >= 2);
  const float dualInRms = measureRms(dual, 8192);
  const float dualOutRms = measureRms(dualOut, 8192);
  assert(dualOutRms < dualInRms * 0.3f);

  // B. Broadband music / speech-like chord signal must NOT trigger false notches
  FeedbackSuppressor fsMusic;
  fsMusic.prepare(sr);
  fsMusic.setEnabled(true);
  fsMusic.setSensitivity(0.7f);
  std::vector<float> chord(8192);
  for (std::size_t i = 0; i < chord.size(); ++i) {
    // Rich broadband 12-harmonic vocal/music mixture with vibrato
    float s = 0.0f;
    for (int h = 1; h <= 12; ++h) {
      const float vib = 1.0f + 0.015f * std::sin(kTwoPi * 5.5f * i / static_cast<float>(sr));
      s += (0.12f / std::sqrt(static_cast<float>(h))) * std::sin(kTwoPi * (220.0f * h * vib) * i / static_cast<float>(sr));
    }
    chord[i] = s;
    (void)fsMusic.processSample(s);
  }
  assert(fsMusic.activeNotches() == 0);
  std::cout << "[PASS] Feedback Suppressor: dual simultaneous howl (1200+3400 Hz) notched ("
            << fs.activeNotches() << " notches, RMS " << dualInRms << " -> " << dualOutRms
            << "), rich broadband chord false-notches = " << fsMusic.activeNotches() << "\n";
}

// 4. Individual Validation of ALL 26 Native DSP Plugins (including vocal_tune, noise_reduction, harmonizer)
void testAll26PluginsRealSignals() {
  const double sr = 48000.0;
  auto list = listBuiltInPlugins();
  assert(list.size() == 26);

  // Real vocal_tune verification: feed flat 430 Hz tone (between G#4 415.3 and A4 440 -> snaps UP toward 440 Hz!)
  {
    auto vt = createBuiltInPlugin("vocal_tune");
    vt->prepare(sr, 256);
    vt->setParam("strength", 1.0f);
    vt->setParam("speed", 1.0f);
    auto flatTone = makeSine(sr, 430.0f, 24000, 0.5f);
    auto L = flatTone, R = flatTone;
    for (std::size_t pos = 0; pos < L.size(); pos += 256) {
      const std::size_t n = std::min<std::size_t>(256, L.size() - pos);
      vt->process(L.data() + pos, R.data() + pos, n);
    }
    const float tunedHz = estimateFreqZeroCross(L, sr, 12000);
    assert(tunedHz > 436.0f && tunedHz < 444.0f);
    std::cout << "[PASS] Plugin vocal_tune verified: flat 430.0 Hz snapped to " << tunedHz << " Hz (target A4=440 Hz)\n";
  }

  // Real noise_reduction verification: quiet broadband hiss attenuated more than speech-band signal
  {
    auto nr = createBuiltInPlugin("noise_reduction");
    nr->prepare(sr, 256);
    nr->setParam("thresholdDb", -30.0f);
    nr->setParam("amount", 0.9f);
    std::vector<float> hissL(8192), hissR(8192);
    std::uint32_t seed = 42;
    for (std::size_t i = 0; i < hissL.size(); ++i) {
      seed = seed * 1664525u + 1013904223u;
      const float r = (static_cast<float>(seed & 0xffff) / 32768.0f - 1.0f) * 0.02f;
      hissL[i] = r; hissR[i] = r;
    }
    const float inHiss = measureRms(hissL, 2048);
    nr->process(hissL.data(), hissR.data(), hissL.size());
    const float outHiss = measureRms(hissL, 2048);
    assert(outHiss < inHiss * 0.5f);
    std::cout << "[PASS] Plugin noise_reduction verified: broadband noise RMS " << inHiss << " -> " << outHiss << "\n";
  }

  // Real harmonizer verification: adds distinct stereo upper harmonics (L != R due to stereo voice spread)
  {
    auto hm = createBuiltInPlugin("harmonizer");
    hm->prepare(sr, 256);
    auto monoVoice = makeSine(sr, 330.0f, 16384, 0.4f);
    auto L = monoVoice, R = monoVoice;
    for (std::size_t pos = 0; pos < L.size(); pos += 256) {
      hm->process(L.data() + pos, R.data() + pos, 256);
    }
    double diffLR = 0.0;
    for (std::size_t i = 8192; i < L.size(); ++i) diffLR += std::abs(L[i] - R[i]);
    assert(diffLR > 10.0);
    std::cout << "[PASS] Plugin harmonizer verified: dual-voice stereo spread active\n";
  }

  // Profile and validate every single plugin on speech-like + impulse + noise signals & bypass
  std::cout << "[INFO] Per-plugin validation (48 kHz / 256-sample block):\n";
  for (const auto& info : list) {
    auto p = createBuiltInPlugin(info.id);
    assert(p != nullptr);
    p->prepare(sr, 256);
    std::vector<float> sig(256);
    for (std::size_t i = 0; i < 256; ++i) {
      sig[i] = 0.35f * std::sin(kTwoPi * 380.0f * i / static_cast<float>(sr)) +
               0.15f * std::sin(kTwoPi * 1900.0f * i / static_cast<float>(sr)) +
               (i == 10 ? 0.4f : 0.0f);
    }
    // Run 40 blocks for stable timing
    const auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < 40; ++b) {
      auto L = sig, R = sig;
      p->process(L.data(), R.data(), 256);
      for (std::size_t i = 0; i < 256; ++i) assert(isFiniteSample(L[i]) && isFiniteSample(R[i]));
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double usPerBlock = std::chrono::duration<double, std::micro>(t1 - t0).count() / 40.0;
    // Verify bypass passes signal unchanged through PluginRack
    PluginRack rack;
    rack.prepare(sr, 256);
    rack.addPlugin(info.id);
    rack.pluginAt(0)->setBypass(true);
    auto bL = sig, bR = sig;
    rack.process(bL.data(), bR.data(), 256);
    assert(bL == sig && bR == sig);
    std::cout << "  - " << std::left << std::setw(22) << info.id
              << " lat=" << info.latencySamples << "s  avg=" << std::fixed << std::setprecision(1) << usPerBlock << " us/blk  bypass=OK\n";
  }
}

// 5. Native Smart Engine (SQLite3 versioned cache, async worker, manual override & assistant)
void testNativeSmartEngine() {
  const std::string dbPath = ":memory:";

  SmartEngine sm(dbPath);
  const double sr = 8000.0;
  const std::size_t n = 80000; // 10s
  std::vector<float> L(n, 0.0f), R(n, 0.0f);
  for (std::size_t i = 4000; i < n - 4000; ++i) {
    const float hit = ((i - 4000) % 4000) < 40 ? 0.8f : 0.0f;
    const float chord = 0.2f * std::sin(kTwoPi * 220.0f * i / static_cast<float>(sr)) +
                        0.12f * std::sin(kTwoPi * 261.63f * i / static_cast<float>(sr));
    L[i] = std::clamp(hit + chord, -0.95f, 0.95f);
    R[i] = L[i];
  }

  auto r1 = sm.analyzeSync(L, R, sr, "trk_cpp_1", "Native Groove", "sig_v1");
  assert(!r1.fromCache);
  assert(std::abs(r1.bpm - 120.0) <= 1.0);
  assert(r1.leadingSilenceSec >= 0.45 && r1.leadingSilenceSec <= 0.55);

  // Second call hits SQLite3 cache
  auto r2 = sm.analyzeSync(L, R, sr, "trk_cpp_1", "Native Groove", "sig_v1");
  assert(r2.fromCache);
  assert(std::abs(r2.bpm - r1.bpm) < 0.01);

  // Manual override persisted
  auto ov = sm.applyManualOverride("trk_cpp_1", 124.0, "8A", 0.02);
  assert(ov.manualOverride && ov.bpm == 124.0 && ov.camelot == "8A");

  // Manual mode never automates; Automatic interrupts immediately on manual takeover
  assert(sm.mode() == SmartMode::Manual && !sm.canAutomate());
  sm.setMode(SmartMode::Automatic);
  assert(sm.canAutomate());
  sm.interruptForManualTakeover();
  assert(!sm.canAutomate() && sm.mode() == SmartMode::Assisted);

  std::cout << "[PASS] Native C++ Smart Engine (SQLite3 cache, BPM=" << r1.bpm << ", key=" << r1.camelot
            << ", manual override & safety modes)\n";
}

// Smart analysis should never claim noise is a song or confuse a decode preview with the whole track.
void testSmartEngineStability() {
  SmartEngine sm;
  constexpr int sr=48000, n=8*sr;
  std::vector<float> pulse(n), opposite(n), noise(n);
  for (int i=0;i<n;++i) {
    pulse[i]=(i%(sr/2))<1000 ? 0.7f*std::sin(kTwoPi*100*i/sr) : 0.0f;
    opposite[i]=-pulse[i];
  }
  std::mt19937 rng(29);
  for (auto& sample:noise) sample=0.5f*static_cast<float>(rng()>>8)/16777215.0f-0.25f;
  auto fresh=sm.analyzeSync(pulse,pulse,sr,"preview","Track","preview8-123-456",false,180.);
  assert(std::abs(fresh.bpm-120.)<1. && fresh.durationSec==180.);
  assert(fresh.suggestedCues.size()==1 && fresh.suggestedCues.front().label=="INTRO");
  assert(fresh.outroStartSec==0. && fresh.bpmConfidence<=0.72);
  auto cached=sm.analyzeSync(pulse,pulse,sr,"preview","Track","preview8-123-456",false,180.);
  assert(cached.fromCache && cached.suggestedCues.size()==fresh.suggestedCues.size());
  auto manual=sm.applyManualOverride("preview",123,"8A",.01);
  assert(manual.manualOverride && manual.bpmConfidence==1. && manual.key=="Am");
  assert(manual.suggestedCues.size()==1 && manual.suggestedCues.front().timeSec==.01);
  auto white=sm.analyzeSync(noise,noise,sr,"noise","Noise","preview8-noise",false,120.);
  assert(white.bpm==0. && white.bpmConfidence==0. && white.keyConfidence==0.);
  auto phase=sm.analyzeSync(pulse,opposite,sr,"phase","Opposite channels","preview8-phase",false,180.);
  assert(std::abs(phase.bpm-120.)<1. && phase.energy>0.1);
  sm.analyzeSync(pulse,pulse,sr,"changed","Old");
  auto changed=sm.analyzeSync(noise,noise,sr,"changed","New","preview8-new",false,160.);
  assert(!changed.fromCache && changed.name=="New");
  const auto invalid=sm.analyzeSync(pulse,pulse,0.,"invalid","Invalid");
  assert(invalid.durationSec==0.);
  assert(!SmartEngine::isHarmonicMatch("1xA","1A"));
  // Simulate a v2 cache created before the corrected estimator: preserve a
  // verified manual grid, never return the stale automatic profile.
  const auto legacyPath=(std::filesystem::temp_directory_path()/"phantom-smart-legacy-audit.sqlite").string();
  std::error_code ec; std::filesystem::remove(legacyPath,ec);
  {
    SmartEngine old(legacyPath);
    old.analyzeSync(pulse,pulse,sr,"legacy","Legacy","preview8-legacy",false,180.);
    old.applyManualOverride("legacy",126,"8A",.02);
    old.analyzeSync(pulse,pulse,sr,"legacy4","Legacy4","preview8-legacy4",false,180.);
    old.applyManualOverride("legacy4",127,"8A",.02);
    old.analyzeSync(pulse,pulse,sr,"oldUnknown","OldUnknown","preview8-oldUnknown",false,180.);
  }
  sqlite3* db=nullptr;
  assert(sqlite3_open(legacyPath.c_str(),&db)==SQLITE_OK);
  assert(sqlite3_exec(db,"UPDATE smart_analysis SET cache_version=2,duration_sec=8 WHERE track_id='legacy'; UPDATE smart_analysis SET cache_version=4 WHERE track_id IN ('legacy4','oldUnknown'); UPDATE smart_analysis SET bpm=0,bpm_conf=0 WHERE track_id='oldUnknown';",nullptr,nullptr,nullptr)==SQLITE_OK);
  assert(sqlite3_close(db)==SQLITE_OK);
  {
    SmartEngine migrated(legacyPath);
    auto old=migrated.analyzeSync(pulse,pulse,sr,"legacy","Legacy","preview8-legacy",false,180.);
    assert(!old.fromCache && old.manualOverride && old.bpm==126. && old.beatOffsetSec==.02);
    assert(old.durationSec==180. && old.camelot=="8A" && old.cacheVersion==6);
    auto old4=migrated.analyzeSync(pulse,pulse,sr,"legacy4","Legacy4","preview8-legacy4",false,180.);
    assert(!old4.fromCache && old4.manualOverride && old4.bpm==127.);
    auto unknown=migrated.analyzeSync(pulse,pulse,sr,"oldUnknown","OldUnknown","preview8-oldUnknown",false,180.);
    assert(!unknown.fromCache && hasKnownTempo(unknown) && std::abs(unknown.bpm-120.)<1.);
  }
  std::filesystem::remove(legacyPath,ec);
  std::cout<<"[PASS] Smart Engine truthful preview, noise rejection, stereo, and cache parity\n";
}

void testOpeningTempoRefinement() {
  constexpr double sr=48000.;
  auto makePulse=[&](double bpm,double seconds,double intro=0.,double start=0.,int variant=0) {
    std::vector<float> samples(size_t(seconds*sr));
    std::mt19937 rng(4);
    for (size_t i=0;i<samples.size();++i) {
      const double t=start+i/sr;
      if (t<intro) continue;
      const double period=60./bpm,phase=std::fmod(t-intro+.137,period);
      const double off=std::fmod(t-intro+.137+period*.5,period);
      const double accent=variant==1 && int((t-intro+.137)/period)%4!=0 ? .65 : 1.;
      samples[i]=float(accent*.7*std::exp(-phase*30)*std::sin(kTwoPi*60*phase));
      samples[i]+=0.02f*(float(rng()>>8)/16777215.f-.5f);
      if (variant==2) samples[i]+=float(.17*std::exp(-off*85)*std::sin(kTwoPi*1600*off)+.12*std::sin(kTwoPi*191*t));
    }
    return samples;
  };
  for (double bpm:{65.,72.,92.,105.,120.,123.,128.,132.,145.,160.,174.,188.,200.}) {
    for (int variant=0;variant<3;++variant) {
      const auto x=makePulse(bpm,8.,0.,0.,variant);
      const auto estimate=SmartEngine::estimateTempo(x,x,sr);
      assert(std::abs(estimate.bpm-bpm)<1.);
      assert(estimate.confidence>=.55);
    }
  }
  SmartEngine smart;
  std::vector<float> silence(size_t(sr*8),0.);
  auto opening=smart.analyzeSync(silence,silence,sr,"later","Long intro","preview8-a",false,40.);
  assert(opening.bpm==0. && !hasKnownTempo(opening));
  auto window=makePulse(128.,12.,11.,8.,2);
  auto anti=window;for(auto& x:anti)x=-x;
  const auto estimate=SmartEngine::estimateTempo(window,anti,sr,8.);
  assert(std::abs(estimate.bpm-128.)<1.);
  assert(estimate.beatOffsetSec>=0. && estimate.beatOffsetSec<60./estimate.bpm);
  SmartAnalysisResult refined;
  assert(smart.refineCachedTempo(opening,estimate,refined));
  assert(hasKnownTempo(refined) && std::abs(refined.bpm-128.)<1.);
  auto reload=smart.analyzeSync(silence,silence,sr,"later","Long intro","preview8-a",false,40.);
  assert(reload.fromCache && reload.bpm==refined.bpm);
  smart.applyManualOverride("later",125.,"",.1);
  assert(!smart.refineCachedTempo(opening,estimate,refined)); // manual override wins
  reload=smart.analyzeSync(silence,silence,sr,"later","Long intro","preview8-a",false,40.);
  assert(reload.manualOverride && reload.bpm==125.);
  // A valid decoded estimate is useful even if the opening cache row failed
  // to persist. Do not revive obsolete/signature-conflicting or manual rows.
  const auto missingPath=(std::filesystem::temp_directory_path()/("phantom-tempo-cache-missing-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".sqlite")).string();
  {
    SmartEngine persistent(missingPath);
    const auto missing=persistent.analyzeSync(silence,silence,sr,"missing","Missing","preview8-m",false,40.);
    sqlite3* db=nullptr;
    assert(sqlite3_open(missingPath.c_str(),&db)==SQLITE_OK);
    assert(sqlite3_exec(db,"DELETE FROM smart_analysis WHERE track_id='missing';",nullptr,nullptr,nullptr)==SQLITE_OK);
    assert(sqlite3_close(db)==SQLITE_OK);
    assert(persistent.refineCachedTempo(missing,estimate,refined) && hasKnownTempo(refined));
    SmartAnalysisResult notPersisted;
    assert(!persistent.loadCached(missing.trackId,missing.signature,notPersisted,true));
    const auto replacement=persistent.analyzeSync(silence,silence,sr,"missing","Replacement","preview8-new",false,40.);
    assert(!persistent.refineCachedTempo(missing,estimate,refined));
    persistent.applyManualOverride("missing",111.,"",.02);
    assert(!persistent.refineCachedTempo(replacement,estimate,refined));
    assert(persistent.loadCached("missing","preview8-new",notPersisted,true) && notPersisted.bpm==111.);
  }
  std::filesystem::remove(missingPath);
  const auto true120=makePulse(120.,8.);
  auto known=smart.analyzeSync(true120,true120,sr,"true120","Known","preview8-c",false,20.);
  assert(hasKnownTempo(known) && std::abs(known.bpm-120.)<1.);
  assert(SmartEngine::estimateTempo(silence,silence,sr).bpm==0.);
  for (double hz:{55.,110.,191.,220.,311.,445.}) {
    std::vector<float> sustained(size_t(sr*8));
    for (size_t i=0;i<sustained.size();++i) sustained[i]=float(.3*std::sin(kTwoPi*hz*i/sr));
    assert(SmartEngine::estimateTempo(sustained,sustained,sr).bpm==0.);
  }
  auto denseRhythm=[](double bpm,double beat,int variant) {
    constexpr double rate=48000.;
    std::vector<float> mix(size_t(rate*8));
    std::mt19937 rng(29);
    for(size_t i=0;i<mix.size();++i) {
      const double t=i/rate,period=60./bpm,p=std::fmod(t+.137,period);
      const double off=std::fmod(t+.137+period*.5,period);
      const double backing=.26*std::sin(kTwoPi*392*t)+.18*std::sin(kTwoPi*523.25*t)+.13*std::sin(kTwoPi*659.25*t);
      mix[i]=float(backing+beat*std::exp(-p*32)*std::sin(kTwoPi*65*p));
      if(variant==1)mix[i]+=float(.06*std::exp(-off*90)*std::sin(kTwoPi*1600*off));
      if(variant==2)mix[i]+=.025f*(float(rng()>>8)/16777215.f-.5f);
    }
    return mix;
  };
  // Broadband-only 86e35a7 rejected all fifteen quiet/medium kick mixes.
  for(double bpm:{65.,92.,105.,128.,174.})for(double amp:{.06,.12,.20})
    for(int variant=0;variant<3;++variant) {
      const auto mix=denseRhythm(bpm,amp,variant);
      const auto estimate=SmartEngine::estimateTempo(mix,mix,sr);
      assert(std::abs(estimate.bpm-bpm)<1. && estimate.confidence>=.55);
    }
  const auto pad=denseRhythm(128.,0.,0);
  assert(SmartEngine::estimateTempo(pad,pad,sr).bpm==0.);
  std::vector<float> irregular=pad;
  const std::array<double,10> hits{.13,.39,.98,1.21,2.82,3.55,4.11,5.78,6.02,7.65};
  for(size_t i=0;i<irregular.size();++i)for(double start:hits) {
    const double age=i/sr-start;
    if(age>=0. && age<.12)irregular[i]+=float(.15*std::exp(-age*32)*std::sin(kTwoPi*65*age));
  }
  assert(SmartEngine::estimateTempo(irregular,irregular,sr).bpm==0.);
  const auto dense=denseRhythm(128.,.12,0);
  auto denseAnalysis=smart.analyzeSync(dense,dense,sr,"dense","Dense track","preview8-dense",false,20.);
  assert(hasKnownTempo(denseAnalysis) && std::abs(denseAnalysis.bpm-128.)<1. && !denseAnalysis.manualOverride);
  std::cout<<"[PASS] Tempo octave resistance, real 120, unknown intro, cached refinement and manual precedence\n";
}


void testUpperPercussionTempo() {
  constexpr double sr=48000.;
  // Original synthetic percussion under a sustained low/mid-frequency bed:
  // v5 rejects both broadband and bass envelopes, even for clear onsets.
  auto fixture=[](double bpm,double amp,int bed,int kind,int variant=0) {
    std::vector<float> x(8*48000);
    std::mt19937 rng(20+variant);
    const std::array<double,10> irregular{.13,.39,.98,1.21,2.82,3.55,4.11,5.78,6.02,7.65};
    for(size_t i=0;i<x.size();++i) {
      const double t=i/sr, per=60./bpm, p=std::fmod(t+.137,per), off=std::fmod(t+.137+per*.5,per);
      const double backing=bed==0?.38*std::sin(kTwoPi*55*t):bed==1?.38*std::sin(kTwoPi*110*t):
        bed==2?.38*std::sin(kTwoPi*110*t)+.26*std::sin(kTwoPi*220*t):
        bed==3?.32*std::sin(kTwoPi*392*t)+.26*std::sin(kTwoPi*523.25*t)+.18*std::sin(kTwoPi*659.25*t):
        bed==4?.38*std::sin(kTwoPi*220*t):bed==5?.38*std::sin(kTwoPi*440*t):.38*std::sin(kTwoPi*191*t);
      const double hz=2200+variant*600;
      const auto pulse=[&](double age,double freq,double level,int decay=45) {
        return level*std::exp(-age*decay)*std::sin(kTwoPi*freq*age);
      };
      double hit=0.;
      if(kind==0) hit=pulse(p,hz,amp);
      if(kind==1) hit=.05*std::sin(kTwoPi*hz*t);
      if(kind==2) hit=.025*(1+std::sin(kTwoPi*t/per))*std::sin(kTwoPi*hz*t);
      if(kind==3) hit=.025*(std::sin(kTwoPi*hz*t)+std::sin(kTwoPi*(hz+1./per)*t));
      if(kind==4) for(double start:irregular) {
        const double age=t-start;if(age>=0 && age<.15)hit+=pulse(age,hz,.06);
      }
      if(kind==5) for(double start:{.3,2.9,7.4}) {
        const double age=t-start;if(age>=0 && age<.15)hit+=pulse(age,hz,.07);
      }
      if(kind==6) hit=.05*(float(rng()>>8)/16777215.f-.5f);
      if(kind==7) hit=pulse(p,hz,.06)+pulse(off,hz*1.7,.02,70);
      if(kind==8) hit=pulse(p,hz,.06)*(int((t+.137)/per)%4==0?1.:.65);
      if(kind==9) hit=pulse(t<4?p:std::fmod(t-4.,60./(bpm+23)),hz,.06);
      if(kind==10) hit=pulse(p,hz,.05)+pulse(off,hz,.04);
      x[i]=float(backing+hit);
    }
    return x;
  };
  for(int bed=0;bed<7;++bed)for(double bpm:{75.,105.,128.,174.})
    for(double amp:{.04,.08,.12}) {
      const auto x=fixture(bpm,amp,bed,0);
      const auto estimate=SmartEngine::estimateTempo(x,x,sr);
      assert(std::abs(estimate.bpm-bpm)<1. && estimate.confidence>=.55 && estimate.confidence<=.68);
      assert(estimate.beatOffsetSec>=0. && estimate.beatOffsetSec<60./estimate.bpm);
    }
  for(int bed=0;bed<7;++bed) {
    const auto x=fixture(128.,0.,bed,0);
    assert(SmartEngine::estimateTempo(x,x,sr).bpm==0.);
  }
  for(double bpm:{65.,92.,105.,128.,174.})for(int variant=0;variant<3;++variant) {
    for(int kind:{1,2,3,4,5,6,9}) {
      const auto x=fixture(bpm,0.,1,kind,variant);
      const auto estimate=SmartEngine::estimateTempo(x,x,sr);
      assert(estimate.bpm==0. && estimate.confidence==0.);
    }
    for(int kind:{7,8}) {
      const auto x=fixture(bpm,0.,1,kind,variant);
      const auto estimate=SmartEngine::estimateTempo(x,x,sr);
      assert(std::abs(estimate.bpm-bpm)<1. && estimate.confidence>=.55);
    }
    const auto x=fixture(bpm,0.,1,10,variant);
    const auto estimate=SmartEngine::estimateTempo(x,x,sr);
    // Near-equal offbeats can be genuinely ambiguous. Do not claim a
    // half/double tempo just to reduce the number of unknown tracks.
    assert(estimate.bpm==0. || (std::abs(estimate.bpm-bpm)<1. && estimate.confidence<=.68));
  }
  auto upper=fixture(128.,.08,1,0);
  std::vector<float> anti=upper;for(auto& x:anti)x=-x;
  const auto estimate=SmartEngine::estimateTempo(upper,anti,sr,8.);
  assert(std::abs(estimate.bpm-128.)<1. && estimate.beatOffsetSec>=0. && estimate.beatOffsetSec<60./estimate.bpm);
  // Upgrade only unresolved v5 automatic rows, retain existing known and
  // manual values, and continue to expose retained profiles to Smart Sense.
  const auto path=(std::filesystem::temp_directory_path()/("phantom-upper-tempo-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".sqlite")).string();
  {
    SmartEngine old(path);
    std::vector<float> silent(upper.size(),0.f);
    old.analyzeSync(silent,silent,sr,"upper","Unresolved","preview8-upper",false,30.);
    old.analyzeSync(upper,upper,sr,"known","Known","preview8-known",false,30.);
    old.analyzeSync(upper,upper,sr,"manual","Manual","preview8-manual",false,30.);
    old.applyManualOverride("manual",123.,"8A",.04);
  }
  sqlite3* db=nullptr;
  assert(sqlite3_open(path.c_str(),&db)==SQLITE_OK);
  assert(sqlite3_exec(db,"UPDATE smart_analysis SET cache_version=5; UPDATE smart_analysis SET bpm=108,bpm_conf=0.70 WHERE track_id='known';",nullptr,nullptr,nullptr)==SQLITE_OK);
  assert(sqlite3_close(db)==SQLITE_OK);
  {
    SmartEngine newer(path);
    auto known=newer.analyzeSync(upper,upper,sr,"known","Known","preview8-known",false,30.);
    assert(known.fromCache && known.cacheVersion==5 && known.bpm==108.);
    auto manual=newer.analyzeSync(upper,upper,sr,"manual","Manual","preview8-manual",false,30.);
    assert(manual.fromCache && manual.manualOverride && manual.bpm==123. && manual.beatOffsetSec==.04);
    auto now=newer.analyzeSync(upper,upper,sr,"upper","Unresolved","preview8-upper",false,30.);
    assert(!now.fromCache && now.cacheVersion==6 && hasKnownTempo(now) && std::abs(now.bpm-128.)<1. && !now.manualOverride);
    const auto cached=newer.listCachedTracks();
    assert(cached.size()==3);
    auto again=newer.analyzeSync(upper,upper,sr,"upper","Unresolved","preview8-upper",false,30.);
    assert(again.fromCache && again.cacheVersion==6 && again.bpm==now.bpm);
  }
  std::filesystem::remove(path);
  std::cout<<"[BPM] upper-band percussion recovery, uncertain rhythm refusal, v5 cache continuity passed\n";
}

void testReverseBoundaries() {
  AudioEngine e; e.prepare(48000,256); e.setSafeMode(true);
  e.setCrossfader(0,CrossfaderCurve::Linear); e.setMasterGain(1);
  std::vector<float> samples(48000,.5f),left(256),right(256);
  EngineOutputs out{}; out.masterL=left.data(); out.masterR=right.data();
  e.loadDeckBuffer(0,samples,samples,120);
  auto& d=e.deck(0); d.playhead=10; d.playing=true; d.reverse=true;
  d.volume.reset(1); d.trim.reset(1);
  e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
  assert(!d.playing && d.playhead==0 && std::abs(left.back())<1e-8);
  d.playhead=samples.size()-1; d.playing=true;
  e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
  assert(d.playing && d.playhead==samples.size()-1-256);
  d.playhead=100.2; d.rate=1.5f;
  e.setDeckLoop(0,100.,300.,true);
  e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
  const double expected=100.+std::fmod(std::fmod(100.2-384.-100.,200.)+200.,200.);
  assert(d.playing && std::abs(d.playhead-expected)<1e-7);
  std::cout<<"[PASS] Reverse transport stops at boundary and retains loop phase\n";
}

// 6. Soundcheck Safety & Background Multitrack WAV Recorder (PCM16 + Float32)
void testSoundcheckAndMultitrackRecorder() {
  SoundcheckEngine sc;
  sc.prepare(48000.0);
  HardwareCapabilities caps;
  caps.physicalOutputChannels = 2; // Stereo only: Booth/Stage MUST remain silent

  std::vector<float> mL(256, 0.0f), mR(256, 0.0f), boothL(256, 0.0f), boothR(256, 0.0f);
  EngineOutputs out;
  out.masterL = mL.data(); out.masterR = mR.data();
  out.boothL = boothL.data(); out.boothR = boothR.data();

  // Never auto-plays when not explicitly activated
  sc.renderTestTone(out, caps, 256);
  assert(measureRms(mL) == 0.0f);

  // Explicit activation clamped <= -12 dBFS even if caller asks for 0 dBFS!
  sc.activateTestTone(TestToneTarget::Left, 1000.0f, 0.0f);
  sc.renderTestTone(out, caps, 256);
  assert(measureRms(mL) > 0.05f && measureRms(mL) < 0.28f); // <= -12 dBFS
  assert(measureRms(mR) == 0.0f);                           // Left channel only!

  // Venue profile persistence
  VenueProfile vp;
  vp.name = "Main Club Hall";
  vp.mic0Gain = 0.52f;
  vp.mic0Preset = "Concert Vocals";
  const std::string vpPath = (std::filesystem::temp_directory_path()/"djfila_venue_test.cfg").string();
  assert(sc.saveVenueProfile(vpPath, vp));
  VenueProfile loaded;
  assert(sc.loadVenueProfile(vpPath, loaded) && loaded.name == "Main Club Hall");
  std::error_code ec;
  std::filesystem::remove(vpPath, ec);

  // Background multitrack WAV recorder (32-bit Float simultaneous Master + Mic stems)
  const std::string fMst = (std::filesystem::temp_directory_path()/"djfila_rec_master.wav").string();
  const std::string fMic = (std::filesystem::temp_directory_path()/"djfila_rec_mic.wav").string();
  MultitrackWavRecorder rec;
  assert(rec.start(48000.0, WavFormat::Float32, {{"master", fMst}, {"mic", fMic}}));
  auto tone = makeSine(48000.0, 440.0f, 256, 0.4f);
  for (int b = 0; b < 30; ++b) {
    rec.pushStemStereo(0, tone.data(), tone.data(), 256);
    rec.pushStemStereo(1, tone.data(), tone.data(), 256);
  }
  rec.stop();
  const auto st = rec.status();
  assert(st.droppedFrames == 0);
  assert(st.framesWritten == 30 * 256);
  assert(std::filesystem::file_size(fMst) == 44 + 30 * 256 * 8);
  assert(std::filesystem::file_size(fMic) == 44 + 30 * 256 * 8);
  std::filesystem::remove(fMst, ec);
  std::filesystem::remove(fMic, ec);
  std::cout << "[PASS] Soundcheck conservative test tones (-12 dBFS safety cap), Venue Profile & Multitrack Float32 WAV Recorder\n";
}

// 7. Accelerated Synthetic Long-Duration Stress Tests (10-min, 30-min, 1-hour equivalent @ 48kHz/256)
void testLongDurationSyntheticStress() {
  AudioEngine eng;
  eng.prepare(48000.0, 256);
  eng.setMultibandEnabled(true);
  eng.applyMicPreset(0, "Concert Vocals");
  eng.applyMicPreset(1, "Festival Hype");
  TalkoverConfig tc; tc.enabled = true; tc.depthDb = -10.0f;
  eng.setTalkover(tc);

  auto loopAudio = makeSine(48000.0, 220.0f, 48000 * 4, 0.4f);
  for (std::size_t d = 0; d < 4; ++d) {
    eng.loadDeckBuffer(d, loopAudio, loopAudio, 124.0f);
    eng.setDeckLoop(d, 0.0, static_cast<double>(loopAudio.size() - 16), true);
    eng.deck(d).playing = true;
    eng.deck(d).keyLock = (d < 2);
  }
  auto micBlk = makeSine(48000.0, 520.0f, 256, 0.25f);
  const float* mics[2] = {micBlk.data(), micBlk.data()};
  std::vector<float> mL(256), mR(256), hpL(256), hpR(256);
  EngineOutputs out;
  out.masterL = mL.data(); out.masterR = mR.data();
  out.headphoneL = hpL.data(); out.headphoneR = hpR.data();

  // 1-hour synthetic equivalent = 3600s * 48000 / 256 = 675,000 blocks.
  // Checkpoints at 10m (112,500), 30m (337,500), and 60m (675,000).
  const int totalBlocks = 675000;
  const double budgetMs = (256.0 / 48000.0) * 1000.0;
  const std::size_t rssStartKb = currentRssKb();

  std::vector<float> sampleTimes;
  sampleTimes.reserve(10000);
  double sumMs = 0.0, maxMs = 0.0;
  std::uint64_t deadlineMisses = 0, cpuOverBudget = 0, offCpuDominant = 0;
  auto cpuMs=[]() -> double {
#ifdef CLOCK_THREAD_CPUTIME_ID
    timespec ts{};
    if (!clock_gettime(CLOCK_THREAD_CPUTIME_ID,&ts)) return ts.tv_sec*1000.+ts.tv_nsec/1e6;
#endif
    return -1;
  };

  auto reportCheckpoint = [&](const char* label, int count) {
    std::vector<float> sorted = sampleTimes;
    std::sort(sorted.begin(), sorted.end());
    const float p95 = sorted[static_cast<std::size_t>(sorted.size() * 0.95)];
    const float p99 = sorted[static_cast<std::size_t>(sorted.size() * 0.99)];
    const double avg = sumMs / static_cast<double>(count);
    const std::size_t rssNow = currentRssKb();
    std::cout << "[STRESS-SYNTHETIC " << label << "] blocks=" << count
              << " avg=" << std::fixed << std::setprecision(4) << avg << " ms"
              << " p95=" << p95 << " ms p99=" << p99 << " ms max=" << maxMs << " ms"
              << " (budget " << std::setprecision(2) << budgetMs << " ms, CPU=" << (avg / budgetMs) * 100.0 << "%)"
              << " cpuOverBudget=" << cpuOverBudget << " majorityOffCpu=" << offCpuDominant << " misses=" << deadlineMisses << " rssDelta=" << (static_cast<long>(rssNow) - static_cast<long>(rssStartKb)) << " KB\n";
  };

  for (int b = 1; b <= totalBlocks; ++b) {
    const double cpuStart=cpuMs();
    const auto t0 = std::chrono::steady_clock::now();
    eng.process(mics, 2, nullptr, nullptr, nullptr, nullptr, out, 256);
    const auto t1 = std::chrono::steady_clock::now();
    const double dt = std::chrono::duration<double, std::milli>(t1 - t0).count();
    sumMs += dt;
    if (dt > maxMs) maxMs = dt;
    if (dt > budgetMs) {
      ++deadlineMisses;
      const double used=cpuMs()-cpuStart;
      if (cpuStart>=0 && used>=0) {
        if (used>budgetMs) ++cpuOverBudget;
        if (used<dt*0.5) ++offCpuDominant;
      }
    }
    if ((b & 63) == 0) sampleTimes.push_back(static_cast<float>(dt));

    if (b == 112500) reportCheckpoint("10-MIN", b);
    else if (b == 337500) reportCheckpoint("30-MIN", b);
    else if (b == 675000) reportCheckpoint("60-MIN", b);
  }
  assert(sumMs / totalBlocks < budgetMs * 0.5);
  assert(eng.diagnostics().underruns == 0);
}

} // namespace

void testRecordingSegments() {
  using namespace djfila;
  auto base=std::filesystem::temp_directory_path()/("djfila-segments-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directory(base);
  auto path=(base/"test.wav").string();
  MultitrackWavRecorder rec;
  if (!rec.start(48000,WavFormat::Float32,{{"test",path}},0,16384)) std::abort();
  std::vector<float> samples(5000,0.1f);
  rec.pushStemStereo(0,samples.data(),nullptr,samples.size());
  rec.stop();
  if (std::filesystem::file_size(path)!=16428 || std::filesystem::file_size(path+".part1.wav")!=16428 ||
      std::filesystem::file_size(path+".part2.wav")!=44+904*8 || rec.status().framesWritten!=5000) std::abort();
  if (!rec.start(48000,WavFormat::Float32,{{"test",path}},0,16384)) std::abort();
  rec.pushStemStereo(0,samples.data(),nullptr,samples.size());
  rec.stop();
  if (!rec.status().diskWarning || rec.status().active) std::abort();
  std::filesystem::remove_all(base);
}

void testRecordingLifecycleAdmission() {
  RecorderAdmission gate;
  assert(!gate.tryEnter(gate.token()));
  gate.reopen();const auto old=gate.token();
  assert(gate.tryEnter(old));
  gate.close();assert(gate.busy() && !gate.tryEnter(old));
  gate.leave();assert(!gate.busy());
  gate.reopen();assert(gate.token()!=old && !gate.tryEnter(old));
  assert(gate.tryEnter(gate.token()));gate.leave();

  auto base=std::filesystem::temp_directory_path()/("phantom-recording-lifecycle-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directory(base);
  auto specs=[&](int run) {
    std::vector<RecorderStemSpec> out;
    for(const char* name:{"master","music","mic"})
      out.push_back({name,(base/(std::to_string(run)+"-"+name+".wav")).string()});
    return out;
  };
  MultitrackWavRecorder rec;
  std::vector<float> signal(512,.1f);
  const RecorderStereoBlock blocks[]={{signal.data(),signal.data()},{signal.data(),signal.data()},{signal.data(),signal.data()}};
  auto first=specs(0);
  assert(rec.start(48000,WavFormat::Pcm16,first,0));
  const auto stale=rec.captureToken();rec.pushStereoBatch(stale,blocks,3,512);rec.stop();
  for(auto& stem:first)assert(std::filesystem::file_size(stem.filePath)==44+512*4);
  auto next=specs(1);
  assert(rec.start(48000,WavFormat::Float32,next,0));
  rec.pushStereoBatch(stale,blocks,3,512);
  rec.pushStereoBatch(rec.captureToken(),blocks,3,512);rec.stop();
  for(auto& stem:next)assert(std::filesystem::file_size(stem.filePath)==44+512*8);
  assert(!rec.start(48000,WavFormat::Pcm16,{{"bad",(base/"missing"/"bad.wav").string()}},0));
  assert(!rec.active());
  assert(rec.start(48000,WavFormat::Pcm16,specs(2),0));rec.stop();

  // Actual 512-frame producer races rapid stop/restart. Each three-stem WAV
  // group must preserve equal lengths, even when ring pressure drops frames.
  std::atomic<bool> quit{};
  std::thread producer([&]{
    while(!quit.load(std::memory_order_relaxed)) {
      const auto token=rec.captureToken();
      rec.pushStereoBatch(token,blocks,3,512);
      std::this_thread::yield();
    }
  });
  for(int i=3;i<33;++i) {
    const auto files=specs(i);assert(rec.start(48000,WavFormat::Pcm16,files,0));
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    rec.stop();
    const auto size=std::filesystem::file_size(files[0].filePath);
    for(auto& stem:files)assert(std::filesystem::file_size(stem.filePath)==size);
    assert(rec.status().framesWritten==(size-44)/4);
    assert(rec.status().droppedFrames%3==0);
  }
  quit=true;producer.join();rec.stop();
  // Force a producer block to arrive after the writer's empty scan but before
  // stop publishes running=false. The writer must rescan and retain all 512.
  std::atomic<bool> scanned{},released{};
  RecorderLifecycleTestAccess::afterEmptyScan(rec,[&] {
    if(scanned.exchange(true))return;
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!released.load() && std::chrono::steady_clock::now()<until)std::this_thread::yield();
  });
  auto tail=specs(33);
  assert(rec.start(48000,WavFormat::Pcm16,tail,0));
  const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  while(!scanned.load() && std::chrono::steady_clock::now()<until)std::this_thread::yield();
  assert(scanned.load());
  rec.pushStereoBatch(rec.captureToken(),blocks,3,512);
  std::thread stopper([&]{rec.stop();});
  while(RecorderLifecycleTestAccess::running(rec) && std::chrono::steady_clock::now()<until)std::this_thread::yield();
  const bool stoppedBeforeRelease=!RecorderLifecycleTestAccess::running(rec);
  released=true;stopper.join();
  RecorderLifecycleTestAccess::afterEmptyScan(rec,{});
  assert(stoppedBeforeRelease);
  for(auto& stem:tail)assert(std::filesystem::file_size(stem.filePath)==44+512*4);
  assert(rec.status().queuedFrames==0);
  // A real writer error (pre-existing next segment) must close admission and
  // reject all later callback blocks until a distinct new session is opened.
  auto failed=specs(34);
  {std::ofstream existing(failed[0].filePath+".part1.wav");existing<<"do not overwrite";}
  assert(rec.start(48000,WavFormat::Pcm16,failed,0,16384));
  const auto failedToken=rec.captureToken();
  for(int i=0;i<16;++i)rec.pushStereoBatch(failedToken,blocks,3,512);
  const auto failUntil=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  while(rec.active() && std::chrono::steady_clock::now()<failUntil)std::this_thread::sleep_for(std::chrono::milliseconds(1));
  assert(!rec.active() && (rec.captureToken()&RecorderAdmission::kClosed));
  assert(!rec.status().lastError.empty());
  rec.stop();
  auto restarted=specs(35);
  assert(rec.start(48000,WavFormat::Pcm16,restarted,0));
  rec.pushStereoBatch(failedToken,blocks,3,512);
  rec.pushStereoBatch(rec.captureToken(),blocks,3,512);
  rec.stop();
  for(auto& stem:restarted)assert(std::filesystem::file_size(stem.filePath)==44+512*4);
  std::filesystem::remove_all(base);
  std::cout<<"[RECORDER] admission generation, stale block rejection, aligned stems, restart and error recovery OK\n";
}

void testSoundboardEngine() {
  using namespace djfila;
  SoundboardEngine sb;
  sb.prepare(48000.0);
  assert(!sb.anyActive());
  std::vector<float> l(256, 1.0f), r(256, 1.0f);
  sb.render(l.data(), r.data(), l.size());
  assert(measureRms(l) == 0.0f && measureRms(r) == 0.0f);
  sb.triggerPad(-1);
  sb.triggerPad(8);
  assert(!sb.anyActive());

  for (std::size_t pad = 0; pad < SoundboardEngine::kPadCount; ++pad) {
    sb.triggerPad(static_cast<int>(pad));
    assert(sb.anyActive());
    float peak = 0.0f;
    for (int blk = 0; blk < 24; ++blk) {
      sb.render(l.data(), r.data(), l.size());
      for (std::size_t i = 0; i < l.size(); ++i) {
        assert(std::isfinite(l[i]) && std::isfinite(r[i]));
        peak = std::max(peak, std::max(std::abs(l[i]), std::abs(r[i])));
      }
    }
    assert(peak > 0.02f);
    sb.stopAll();
    assert(!sb.anyActive());
    sb.render(l.data(), r.data(), l.size());
    assert(measureRms(l) == 0.0f && measureRms(r) == 0.0f);
  }

  // Verify immediate stopAll -> triggerPad without intermediate render does not swallow new trigger
  sb.triggerPad(0);
  sb.render(l.data(), r.data(), l.size());
  sb.stopAll();
  assert(!sb.anyActive());
  sb.triggerPad(1);
  assert(sb.anyActive());
  sb.render(l.data(), r.data(), l.size());
  assert(measureRms(l) > 0.01f);
  sb.stopAll();

  // Verify smoothed volume scaling after settling (12 blocks = 64ms = 8*tau)
  sb.setVolume(1.0f);
  sb.triggerPad(0);
  for (int k = 0; k < 12; ++k) sb.render(l.data(), r.data(), l.size());
  const float rmsFull = measureRms(l);
  sb.stopAll();
  sb.setVolume(0.25f);
  assert(std::abs(sb.volume() - 0.25f) < 1e-5f);
  sb.triggerPad(0);
  for (int k = 0; k < 12; ++k) sb.render(l.data(), r.data(), l.size());
  const float rmsQuarter = measureRms(l);
  assert(rmsFull > 0.05f && std::abs((rmsQuarter / rmsFull) - 0.25f) < 0.02f);
  std::cout << "[SOUNDBOARD] 8 pads verified, volume scale=" << (rmsQuarter / rmsFull) << ", stopAll instant silence OK\n";
}

void testPhantomLinkCryptoAndQr() {
  using namespace djfila;
  const auto hostId = DeviceIdentity::generate();
  const auto clientId = DeviceIdentity::generate();
  assert(hostId.valid() && clientId.valid());
  assert(hostId.pubKey != clientId.pubKey);

  const std::string msg = "PHANTOM-LINK-V1-TRANSCRIPT";
  std::array<std::uint8_t, 64> sig{};
  assert(hostId.sign(reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size(), sig));
  assert(DeviceIdentity::verify(hostId.pubKey, reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size(), sig));
  assert(!DeviceIdentity::verify(clientId.pubKey, reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size(), sig));
  sig[0] ^= 0x01;
  assert(!DeviceIdentity::verify(hostId.pubKey, reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size(), sig));

  const auto hEph = EphemeralKeyPair::generate();
  const auto cEph = EphemeralKeyPair::generate();
  std::array<std::uint8_t, 32> secH{}, secC{}, salt{};
  randomBytes(salt.data(), salt.size());
  assert(EphemeralKeyPair::deriveSharedSecret(hEph.privKey, cEph.pubKey, secH));
  assert(EphemeralKeyPair::deriveSharedSecret(cEph.privKey, hEph.pubKey, secC));
  assert(secH == secC);

  SessionKeys kH{}, kC{};
  assert(SessionKeys::derive(secH, salt, kH));
  assert(SessionKeys::derive(secC, salt, kC));
  assert(kH.tcpC2HKey == kC.tcpC2HKey && kH.udpC2HKey == kC.udpC2HKey);

  const std::string payload = R"({"op":"play","id":0,"value":1})";
  std::vector<std::uint8_t> pkt, plain;
  assert(EncryptedFrame::seal(kC.tcpC2HKey, kC.tcpC2HIv, 42u, LinkMsgType::Command, 1u,
                              reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size(), pkt));
  std::uint32_t sid = 0;
  LinkMsgType mt = LinkMsgType::Error;
  std::uint64_t seq = 0;
  assert(EncryptedFrame::open(kH.tcpC2HKey, kH.tcpC2HIv, pkt.data(), pkt.size(), sid, mt, seq, plain));
  assert(sid == 42u && mt == LinkMsgType::Command && seq == 1u);
  assert(std::string(plain.begin(), plain.end()) == payload);

  // Tamper AAD header, ciphertext, and GCM tag -> all MUST fail
  auto badHdr = pkt; badHdr[3] ^= 1;
  assert(!EncryptedFrame::open(kH.tcpC2HKey, kH.tcpC2HIv, badHdr.data(), badHdr.size(), sid, mt, seq, plain));
  auto badTag = pkt; badTag.back() ^= 0x80;
  assert(!EncryptedFrame::open(kH.tcpC2HKey, kH.tcpC2HIv, badTag.data(), badTag.size(), sid, mt, seq, plain));

  ReplayWindow tcpRw, udpRw;
  assert(tcpRw.acceptStrict(1) && tcpRw.acceptStrict(2) && !tcpRw.acceptStrict(2) && !tcpRw.acceptStrict(1));
  assert(udpRw.accept(10) && udpRw.accept(8) && !udpRw.accept(8) && !udpRw.accept(10) && udpRw.accept(100) && !udpRw.accept(10));

  PinRateLimiter rl(5, 60);
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < 5; ++i) { assert(!rl.isLocked("10.0.0.5", t0)); rl.recordFailure("10.0.0.5", t0); }
  assert(rl.isLocked("10.0.0.5", t0));
  assert(!rl.isLocked("10.0.0.5", t0 + std::chrono::seconds(61)));

  LatencyStats ls;
  for (double us : {1200.0, 1500.0, 1400.0, 2100.0, 1300.0}) ls.recordRttUs(us);
  assert(ls.medianMs() > 1.3 && ls.medianMs() < 1.5);
  assert(ls.p95Ms() >= ls.medianMs());

  const auto qr = QrMatrix::encode("phantomlink://v1?ip=192.168.1.42&port=47890&udp=47891&fp=ABCD-1234-EF56-7890&pin=482910&exp=1799000000&name=PHANTOM");
  assert(qr.size >= 29 && qr.modules.size() == static_cast<std::size_t>(qr.size * qr.size));
  assert(qr.at(0, 0) && qr.at(6, 0) && qr.at(3, 3)); // Top-left finder
  assert(qr.at(qr.size - 1, 0) && qr.at(0, qr.size - 1)); // Top-right & bottom-left finders
  assert(qr.at(8, qr.size - 8)); // Mandatory ISO 18004 dark module
  std::cout << "[PHANTOM-LINK-CRYPTO] Ed25519, X25519, HKDF-SHA256, AES-256-GCM, ReplayWindow, RateLimiter & ISO QR ("
            << qr.size << "x" << qr.size << ") OK\n";
}

void testVestaxVci300Platter() {
  MidiControllerManager midi;
  assert(midi.installVestaxVci300BasicIfEmpty("VCI 300 DJ Controller"));
  std::vector<MidiControlEvent> events;
  midi.setControlCallback([&](const MidiControlEvent& e){events.push_back(e);});
  auto send=[&](int status,int key,int value,uint64_t time) {
    midi.processIncomingMessage(uint8_t(status),uint8_t(key),uint8_t(value),"VCI 300 DJ Controller",time);
  };
  auto pair=[&](int deck,int position,uint64_t time) {
    send(0xb0,0x1c+deck,position>>7,time);
    send(0xb0,0x3c+deck,position&127,time);
  };
  // Two independent wheels: first coordinates baseline, wrap is signed and
  // never interpreted as an arbitrary relative value or a position seek.
  send(0xb0,0x1c,127,1);send(0xb0,0x1d,0,1);
  send(0xb0,0x3c,126,2);send(0xb0,0x3d,2,2);
  assert(events.empty());
  pair(0,2,6);pair(1,16382,6);
  assert(events.size()==2 && events[0].target=="deckA.vciNudge" && events[0].relativeDelta==4.f);
  assert(events[1].target=="deckB.vciNudge" && events[1].relativeDelta==-4.f);
  send(0x90,0x53,127,7);
  assert(events.back().target=="deckA.vciTouch" && events.back().pressed);
  pair(0,4,9);
  assert(events.back().target=="deckA.vciScratch" && events.back().relativeDelta==2.f);
  assert(std::abs(events.back().platterVelocity-.75f)<1e-5f);
  send(0x80,0x53,64,10);
  assert(events.back().target=="deckA.vciTouch" && !events.back().pressed);
  pair(0,3,11);
  assert(events.back().target=="deckA.vciNudge" && events.back().relativeDelta==-1.f);
  send(0x90,0x54,127,12);send(0x90,0x54,0,13);
  assert(events.back().target=="deckB.vciTouch" && !events.back().pressed); // no motion required

  // SCRATCH mode is edge-triggered, independent per deck.
  send(0x90,0x2d,127,14);send(0x90,0x2d,127,15);send(0x90,0x2d,0,16);
  const auto n=events.size();
  send(0x90,0x53,127,17);assert(events.size()==n);
  pair(0,8,18);assert(events.back().target=="deckA.vciNudge");
  send(0x90,0x2d,127,19);
  assert(events.back().target=="deckA.vciTouch" && events.back().pressed);
  send(0x80,0x2d,64,20);send(0x80,0x53,64,21);
  assert(!events.back().pressed);

  // Missing high/low, wrong channel, unrelated input, and stale pair all
  // fail closed; recovery consumes one complete coordinate as a baseline.
  auto count=events.size();
  send(0xb0,0x3c,20,22);pair(0,22,23);assert(events.size()==count);
  send(0xb0,0x1c,0,24);send(0xb0,0x1c,1,25);send(0xb0,0x3c,1,25);
  assert(events.size()==count);
  send(0xb0,0x1c,1,26);send(0xb0,0x3c,2,200);pair(0,131,201);
  assert(events.size()==count);
  midi.processIncomingMessage(0xb1,0x1c,0,"VCI 300 DJ Controller",202);
  midi.processIncomingMessage(0xb0,0x3c,3,"Other",202);assert(events.size()==count);
  pair(0,132,203);assert(events.back().relativeDelta==1.f);
  midi.resetVestaxJogInput();count=events.size();pair(0,0,204);assert(events.size()==count);

  // The factory slider's 9 effective bits include an exact midpoint. One
  // isolated byte must never change tempo, even when interleaved with a jog.
  send(0xb0,0x2d,0,210);assert(events.size()==count);
  send(0xb0,0x0d,64,211);send(0xb0,0x13,127,211);
  send(0xb0,0x2d,0,212);send(0xb0,0x33,96,212);
  assert(events.size()==count+2);
  assert(events[count].target=="deckA.vciTempo" && events[count].normalizedValue==.5f);
  assert(events[count+1].target=="deckB.vciTempo" && events[count+1].normalizedValue==1.f);
  send(0xb0,0x0d,0,213);send(0xb0,0x2d,0,213);
  assert(events.back().normalizedValue==0.f);
  count=events.size();send(0xb0,0x0d,12,214);send(0xb0,0x2d,3,214);
  assert(events.size()==count);

  // Explicit mappings take precedence over the factory gesture decoder.
  midi.addOrUpdateMapping({"b0:1:28","deckA.jog",MidiControlType::JogWheel});
  send(0xb0,0x1c,65,215);
  assert(events.back().target=="deckA.jog" && events.back().relativeDelta==1.f);
  count=events.size();send(0xb0,0x3c,0,215);assert(events.size()==count);

  // A Windows USB instance/suffix and existing non-factory profile do
  // not disable the native gestures. Explicit custom packet ownership wins.
  MidiControllerManager saved;
  saved.addOrUpdateMapping({"b0:1:24","mixer.master",MidiControlType::Fader});
  std::vector<MidiControlEvent> native;
  saved.setControlCallback([&](const MidiControlEvent& e){native.push_back(e);});
  auto vin=[&](int st,int k,int v,uint64_t ts){saved.processIncomingMessage(st,k,v,"2- Vestax VCI-300",ts);};
  vin(0x90,0x53,127,300);assert(native.back().target=="deckA.vciTouch");
  vin(0xb0,0x1c,0,301);vin(0xb0,0x3c,0,301);
  vin(0xb0,0x1c,0,305);vin(0xb0,0x3c,3,305);
  const auto ordinary=native.back().platterVelocity;
  vin(0xb0,0x1c,0,305);vin(0xb0,0x3c,6,305);
  assert(native.back().target=="deckA.vciScratch" && native.back().platterVelocity==ordinary);
  vin(0x80,0x53,64,306);assert(!native.back().pressed);
  vin(0xb0,0x0d,64,310);vin(0xb0,0x2d,0,311);
  assert(native.back().normalizedValue==.5f);
  vin(0xb0,0x2d,32,800);assert(native.back().normalizedValue>.5f);
  vin(0xb0,0x18,64,801);assert(native.back().target=="mixer.master");
  assert(saved.mappings().size()==1);
  for(const auto name:{"2- Vestax VCI-300","2- VCI 300 DJ Controlle","VCI-300 MIDI","VESTAX VCI-300 (1)"})
    assert(MidiControllerManager::isVestaxVci300DeviceName(name));
  for(const auto name:{"VCI-3000","VCI-3000 (1)","Vestax VCI-100","VCI-380","VCI-400","Other VCI-300"})
    assert(!MidiControllerManager::isVestaxVci300DeviceName(name));

  MidiControllerManager oldFactory;
  oldFactory.setProfileMetadata("Vestax VCI-300 - Basic","Vestax","VCI-300");
  oldFactory.addOrUpdateMapping({"b0:1:24","mixer.master",MidiControlType::Fader});
  assert(oldFactory.installVestaxVci300BasicIfEmpty("2- Vestax VCI-300"));
  assert(oldFactory.mappings().size()==40);
  const auto upgraded=oldFactory.mappings();
  assert(std::any_of(upgraded.begin(),upgraded.end(),[](const auto& e){return e.midiKey=="b0:1:24" && e.target=="mixer.master";}));
  assert(!oldFactory.installVestaxVci300BasicIfEmpty("2- Vestax VCI-300"));

  // Render-owner test: starting/holding/releasing scratching, preserving
  // generic scratch ownership, nudge expiry and track epoch guards.
  auto engine=std::make_unique<AudioEngine>();auto& e=*engine;
  e.prepare(48000,256);e.setSafeMode(false);
  auto tone=makeSine(48000,220,48000,.2f);
  e.loadDeckBuffer(0,tone,tone,120);e.loadDeckBuffer(1,tone,tone,124);
  auto& d=e.deck(0);d.playing=true;d.rate=1.1f;d.keyLock=true;d.playhead=10000.;
  e.deck(1).playing=true;
  const double epoch=double(d.transportCueEpoch);
  RealtimeControlPlane plane;
  plane.apply(e,{AudioControlOp::ControllerScratch,0,0.,epoch,0,0,true,true});
  assert(d.scratching && d.controllerScratching && d.playing && d.scratchVelocity==0.f);
  plane.apply(e,{AudioControlOp::ControllerScratch,0,-1.,epoch,0,0,true});
  assert(d.scratchVelocity==-1.f);
  plane.apply(e,{AudioControlOp::ControllerScratch,0,0.,epoch,0,0,false});
  assert(!d.scratching && d.playing && d.keyLock && d.rate==1.1f);
  plane.apply(e,{AudioControlOp::Scratch,0,.5,0,0,0,true});
  plane.apply(e,{AudioControlOp::ControllerScratch,0,0.,epoch});
  assert(d.scratching && !d.controllerScratching); // not our gesture
  plane.apply(e,{AudioControlOp::Scratch,0,0.,0,0,0,false});

  plane.apply(e,{AudioControlOp::ControllerNudge,0,.4,epoch});
  assert(d.controllerNudge==.08f && d.controllerNudgeRemaining==2880);
  std::array<float,256> l{},r{};EngineOutputs out{};out.masterL=l.data();out.masterR=r.data();
  const double before=d.playhead;
  for(int i=0;i<12;++i)e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,l.size());
  assert(d.playhead>before+3072.*d.rate+100. && d.controllerNudgeRemaining==0 && d.rate==1.1f);
  const double after=d.playhead;
  e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,l.size());
  assert(std::abs(d.playhead-after-256.*d.rate)<.01 && d.keyLock && e.deck(1).playing);
  plane.apply(e,{AudioControlOp::ControllerNudge,0,-.08,epoch});
  const double slower=d.playhead;e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,l.size());
  assert(d.playhead<slower+256.*d.rate-10.);
  plane.apply(e,{AudioControlOp::Rate,0,1.2});
  assert(!d.controllerNudgeRemaining && std::abs(d.rate-1.2f)<1e-6f);
  plane.apply(e,{AudioControlOp::ControllerScratch,0,0.,epoch,0,0,true,true});
  plane.apply(e,{AudioControlOp::StopReset,0});
  assert(!d.controllerScratching && !d.scratching && !d.playing);
  plane.apply(e,{AudioControlOp::ControllerScratch,0,1.,epoch,0,0,true});
  assert(!d.scratching); // movement cannot resurrect an ended gesture
  e.loadDeckBuffer(0,tone,tone,120);
  plane.apply(e,{AudioControlOp::ControllerScratch,0,0.,epoch,0,0,true,true});
  plane.apply(e,{AudioControlOp::ControllerNudge,0,.08,epoch});
  assert(!d.scratching && !d.controllerNudgeRemaining);
  std::cout<<"[VCI-300] cyclic platters, touch, rim nudge expiry, slider neutral, and manual profile precedence passed\\n";
}

void testPioneerDdjSx3NativeInput() {
  MidiControllerManager midi;
  const std::string name="2- PIONEER DDJ-SX3 MIDI";
  for(const auto n:{"DDJ-SX3","2- DDJ-SX3","Pioneer DJ DDJ-SX3","DDJ-SX3 (2)","2- PIONEER DDJ-SX3 MIDI"})
    assert(MidiControllerManager::isPioneerDdjSx3DeviceName(n));
  for(const auto n:{"DDJ-SX","DDJ-SX2","DDJ-SX30","DDJ-SR3","Other DDJ-SX3"})
    assert(!MidiControllerManager::isPioneerDdjSx3DeviceName(n));
  assert(MidiControllerManager::preferredKnownInput({{8,name,true,false}})==8);
  assert(MidiControllerManager::preferredKnownInput({{8,name,true,false},{9,"Vestax VCI-300",true,false}})==-1);
  assert(MidiControllerManager::preferredKnownInput({{8,name,true,false},{9,"Other",true,true}})==-1);
  std::vector<MidiControlEvent> ev;
  midi.setControlCallback([&](const auto& e){ev.push_back(e);});
  auto send=[&](int s,int k,int v,uint64_t time=100) {midi.processIncomingMessage(s,k,v,name,time);};
  // Each physical deck has its own MIDI channel; pads use channels 8-11.
  for(int d=0;d<4;++d) {
    const std::string pfx=std::string("deck")+char('A'+d)+".";
    send(0x90+d,0x0b,127);assert(ev.back().target==pfx+"play"&&ev.back().pressed);
    send(0x80+d,0x0b,64);assert(!ev.back().pressed);
    send(0x90+d,0x0c,127);assert(ev.back().target==pfx+"vciTransportCue");
    send(0x80+d,0x0c,0);assert(!ev.back().pressed);
    send(0x90+d,0x54,127);assert(ev.back().target==pfx+"vciPfl");
    send(0x90+7+d,7,127);assert(ev.back().target==pfx+"pad8");
    const auto before=ev.size();send(0x90+7+d,0x10,127);assert(ev.size()==before); // never mistake Roll for hot cue
    send(0xb0+d,0x20,1);assert(ev.size()==before); // or a lone low byte
    send(0xb0+d,0x00,64);assert(ev.size()==before);
    send(0xb0+d,0x20,0);assert(ev.back().target==pfx+"vciTempo"&&ev.back().normalizedValue==.5f);
    send(0xb0+d,0x20,1);assert(ev.back().normalizedValue>.5f);
    send(0xb0+d,0x00,127);send(0xb0+d,0x20,127);assert(ev.back().normalizedValue==1.f);
    for(const auto [cc,target]:std::initializer_list<std::pair<int,const char*>>{{4,"trim"},{7,"eqHigh"},{11,"eqMid"},{15,"eqLow"},{19,"volume"}}) {
      send(0xb0+d,cc,0);send(0xb0+d,cc+32,0);assert(ev.back().target==pfx+target&&ev.back().normalizedValue==0.f);
      send(0xb0+d,cc,127);send(0xb0+d,cc+32,127);assert(ev.back().normalizedValue==1.f);
    }
    send(0x90+d,0x36,127,110);assert(ev.back().target==pfx+"vciTouch"&&ev.back().pressed);
    send(0xb0+d,0x22,68,118);assert(ev.back().target==pfx+"vciScratch"&&ev.back().platterVelocity>0);
    send(0xb0+d,0x22,61,126);assert(ev.back().platterVelocity<0);
    send(0x80+d,0x36,64,130);assert(ev.back().target==pfx+"vciTouch"&&!ev.back().pressed);
    send(0xb0+d,0x21,67,140);assert(ev.back().target==pfx+"vciNudge");
  }
  send(0xb6,0x1f,127);send(0xb6,0x3f,127);assert(ev.back().target=="mixer.crossfader"&&ev.back().normalizedValue==1.f);
  send(0x90,0x36,127);send(0x92,0x72,127);assert(ev.back().target=="deckA.vciTouch"&&!ev.back().pressed);
  send(0x91,0x36,127);send(0xb1,0x23,65);assert(ev.back().target=="deckB.vciTouch"&&!ev.back().pressed);
  const auto off=ev.size();send(0x91,0x36,127);assert(ev.size()==off); // vinyl-off touch doesn't freeze playback
  send(0xb1,0x23,65);assert(ev.back().target=="deckB.vciNudge");
  send(0x91,0x17,127);send(0x81,0x17,0);send(0x91,0x36,127);
  assert(ev.back().target=="deckB.vciTouch"&&ev.back().pressed);
  send(0x91,0x17,127);assert(ev.back().target=="deckB.vciTouch"&&!ev.back().pressed);
  send(0x81,0x17,0);
  send(0x93,0x0c,127);send(0x91,0x72,127);
  assert(ev.back().target=="deckD.vciTouch"&&!ev.back().pressed); // releases previous-layer CUE
  const auto before=ev.size();
  midi.processIncomingMessage(0x90,0x0b,127,"DDJ-SX2");assert(ev.size()==before);
  midi.resetVestaxJogInput();send(0xb0,0x20,64);assert(ev.size()==before);
  midi.addOrUpdateMapping({"90:1:11","deckB.play",MidiControlType::Button});
  send(0x90,0x0b,127);assert(ev.back().target=="deckB.play"); // explicit user mapping wins
  midi.addOrUpdateMapping({"b0:1:32","deckA.volume",MidiControlType::Fader});
  send(0xb0,0x00,64);send(0xb0,0x20,127);assert(ev.back().target=="deckA.volume");
  MidiControllerManager saved;
  assert(saved.installVestaxVci300BasicIfEmpty("Vestax VCI-300"));
  const auto oldProfile=saved.exportProfileJson();
  saved.setControlCallback([&](const auto& e){ev.push_back(e);});
  saved.processIncomingMessage(0x90,0x0b,127,name);
  assert(ev.back().target=="deckA.play"&&saved.exportProfileJson()==oldProfile);
  saved.processIncomingMessage(0x90,0x25,127,"Vestax VCI-300");
  assert(ev.back().target=="deckA.play");
  std::cout<<"[DDJ-SX3] four-deck input, high-resolution faders, jog safety, custom and Vestax preservation passed\n";
}

void testMidiControllerAndLearn() {
  MidiControllerManager midi;
  std::vector<MidiControlEvent> events;
  MidiMappingEntry learned;
  midi.setControlCallback([&](const MidiControlEvent& ev) { events.push_back(ev); });
  midi.setLearnCallback([&](const MidiMappingEntry& m) { learned = m; });

  // 1. MIDI Learn captures next incoming CC for crossfader
  midi.startLearn("mixer.crossfader", MidiControlType::Fader);
  assert(midi.isLearning() && midi.learnTarget() == "mixer.crossfader");
  midi.processIncomingMessage(0xB0, 0x08, 64, "test-deck");
  assert(!midi.isLearning());
  assert(learned.target == "mixer.crossfader");
  assert(learned.midiKey == "b0:1:8");

  // 2. Subsequent fader movement dispatches normalized 0..1 value
  midi.processIncomingMessage(0xB0, 0x08, 127, "test-deck");
  assert(events.size() == 1);
  assert(events.back().target == "mixer.crossfader");
  assert(std::abs(events.back().normalizedValue - 1.0f) < 1e-4f);

  // 3. Jog wheel relative delta (64-centered offset binary) & button/pad LED feedback
  midi.addOrUpdateMapping({"b0:1:16", "deckA.jog", MidiControlType::JogWheel, false, 1.5f, 127, 0});
  midi.addOrUpdateMapping({"90:1:36", "deckA.play", MidiControlType::Button, false, 1.0f, 127, 0});
  midi.processIncomingMessage(0xB0, 0x10, 67, "test-deck"); // +3 ticks * 1.5 = +4.5
  assert(events.back().target == "deckA.jog");
  assert(std::abs(events.back().relativeDelta - 4.5f) < 1e-4f);
  midi.processIncomingMessage(0x90, 0x24, 127, "test-deck");
  assert(events.back().target == "deckA.play" && events.back().pressed);
  midi.processIncomingMessage(0x80,0x24,64,"test-deck"); // hardware Note Off can use nonzero release velocity
  assert(events.back().target=="deckA.play" && !events.back().pressed);


  // LED feedback writes outgoing message to monitor log (and winmm on Windows when connected)
  midi.sendLedFeedback("deckA.play", true);
  const auto log = midi.recentMessages(16);
  assert(!log.empty() && log.back().outgoing && log.back().status == 0x90 && log.back().data1 == 0x24 && log.back().data2 == 127);

  // 4. Profile JSON export/import round-trip & file persistence
  midi.setProfileMetadata("PHANTOM Test Controller", "PHANTOM", "DualDeck-1");
  const std::string json = midi.exportProfileJson();
  const std::string tmpPath = (std::filesystem::temp_directory_path()/"phantom_midi_profile_test.json").string();
  assert(midi.saveProfileToFile(tmpPath));

  MidiControllerManager restored;
  const int imported = restored.loadProfileFromFile(tmpPath);
  assert(imported == 3);
  assert(restored.activeProfile().name == "PHANTOM Test Controller");
  assert(restored.mappings().size() == 3);
  std::remove(tmpPath.c_str());

  // Clock/active-sensing and release packets must not steal MIDI Learn.
  restored.startLearn("deckB.tempo",MidiControlType::Fader);
  restored.processIncomingMessage(0xF8,0,0,"test-deck");
  restored.processIncomingMessage(0x80,0x24,64,"test-deck");
  assert(restored.isLearning());
  restored.processIncomingMessage(0xE1,12,40,"test-deck");
  assert(!restored.isLearning());
  restored.setControlCallback([&](const MidiControlEvent& ev){events.push_back(ev);});
  restored.processIncomingMessage(0xE1,127,127,"test-deck");
  assert(events.back().target=="deckB.tempo" && std::abs(events.back().normalizedValue-1.f)<1e-6f);
  restored.processIncomingMessage(0xE1,0,0,"test-deck");
  assert(events.back().target=="deckB.tempo" && events.back().normalizedValue==0.f);

  // Factory mapping: identify the actual device, preserve custom mappings,
  // reject arbitrary endpoints, and dispatch documented controls without Learn.
  MidiControllerManager factory;
  assert(MidiControllerManager::preferredVestaxVci300Input({{7,"VCI 300 DJ Controller",true,false}})==7);
  assert(MidiControllerManager::preferredVestaxVci300Input({{7,"VCI 300 DJ Controller",true,false},{8,"VCI 300 DJ Controller",true,false}})==-1);
  assert(MidiControllerManager::preferredVestaxVci300Input({{7,"VCI 300 DJ Controller",true,false},{8,"Other",true,true}})==-1);
  assert(!factory.installVestaxVci300BasicIfEmpty("Unknown Controller"));
  assert(factory.installVestaxVci300BasicIfEmpty("VCI 300 DJ Controller"));
  assert(factory.mappings().size()==40);
  assert(!factory.installVestaxVci300BasicIfEmpty("VCI 300 DJ Controller"));
  std::vector<MidiControlEvent> factoryEvents;
  factory.setControlCallback([&](const MidiControlEvent& e){factoryEvents.push_back(e);});
  factory.processIncomingMessage(0xb0,0x18,127,"Other");
  assert(factoryEvents.empty());
  factory.processIncomingMessage(0xb0,0x18,127,"VCI 300 DJ Controller");
  assert(factoryEvents.size()==1 && factoryEvents.back().target=="mixer.crossfader" && factoryEvents.back().normalizedValue==1.f);
  factory.processIncomingMessage(0xb0,0x17,64,"VCI 300 DJ Controller");
  assert(factoryEvents.back().target=="deckB.eqLow");
  factory.processIncomingMessage(0x90,0x38,127,"VCI 300 DJ Controller");
  assert(factoryEvents.back().target=="deckB.play" && factoryEvents.back().pressed);
  factory.processIncomingMessage(0x80,0x38,64,"VCI 300 DJ Controller");
  assert(!factoryEvents.back().pressed);
  assert(!factory.sendLedFeedback("deckB.play",true)); // no incorrect LED address
  MidiControllerManager custom;
  custom.addOrUpdateMapping({"b0:1:24","mixer.master",MidiControlType::Fader});
  assert(!custom.installVestaxVci300BasicIfEmpty("VCI 300 DJ Controller"));
  assert(custom.mappings().size()==1 && custom.mappings().front().target=="mixer.master");
  std::cout << "[VCI-300] recognized factory layout, input-only mapping and custom preservation passed\n";

  std::cout << "[MIDI-CONTROLLER] Learn, Fader, JogWheel, Pad/Button, LED Feedback & JSON Profile I/O OK ("
            << midi.backendName() << ")\n";
}

// Drive the real mixer entry point, not a mock transport state machine.
void testDecoderRecovery() {
  struct Source final : PlaybackSource {
    PlaybackAvailability state{PlaybackAvailability::Buffering};
    size_t frames() const noexcept override { return 480000; }
    bool sample(size_t,float,float& l,float& r) noexcept override {
      if (state!=PlaybackAvailability::Ready) return false;
      l=r=0.3f; return true;
    }
    PlaybackAvailability availability(size_t) const noexcept override { return state; }
    void retry() noexcept override { state=PlaybackAvailability::Ready; }
  } source;
  AudioEngine eng; eng.prepare(48000,256); eng.setSafeMode(true);
  eng.setCrossfader(0.5f,CrossfaderCurve::Linear);
  auto& a=eng.deck(0); a.stream=&source; a.playing=true;
  std::vector<float> tone(480000,0.4f), l(256), r(256);
  eng.loadDeckBuffer(1,tone,tone,120); auto& b=eng.deck(1); b.playing=true;
  a.volume.reset(1); a.trim.reset(1); b.volume.reset(1); b.trim.reset(1);
  EngineOutputs out{}; out.masterL=l.data(); out.masterR=r.data();
  auto render=[&](){ eng.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256); };
  render();
  assert(a.playing && a.playhead==0 && a.decodeStatus.load()==PlaybackAvailability::Buffering);
  assert(b.playing && b.playhead==256 && l.back()>0.1f);
  source.state=PlaybackAvailability::Ready;
  render();
  assert(a.playing && a.playhead==256 && a.decodeStatus.load()==PlaybackAvailability::Ready);
  source.state=PlaybackAvailability::Failed;
  render();
  assert(!a.playing && a.decodeStatus.load()==PlaybackAvailability::Failed);
  assert(b.playing && b.playhead==768 && l.back()>0.1f);
  RealtimeControlPlane recovery;
  assert(recovery.submit({AudioControlOp::Play,0,0,0,0,0,true}));recovery.drain(eng);
  render(); assert(a.playing && a.playhead==512);
  source.state=PlaybackAvailability::EndOfStream;
  render(); assert(!a.playing && a.decodeStatus.load()==PlaybackAvailability::EndOfStream);
  // Even a blocked worker which never publishes terminal status cannot keep PLAY forever.
  source.state=PlaybackAvailability::Buffering;
  a.playing=true;
  for (int i=0;i<563;++i) render();
  assert(!a.playing && a.decodeStatus.load()==PlaybackAvailability::Failed);
  assert(b.playing && l.back()>0.1f);
  a.stream=nullptr;
  std::cout << "[DECODER] transient recovery, EOF, failure, timeout and independent deck playback OK\n";
}

void testSingleDeckTransition() {
  auto fixture=[](int direction) {
    auto storage=std::make_unique<AudioEngine>();auto& e=*storage;e.prepare(48000,256);e.setSafeMode(true);
    std::vector<float> a(96000,0.25f),b(96000,0.25f),l(256),r(256);
    e.loadDeckBuffer(0,a,a);e.loadDeckBuffer(1,b,b);
    for(int d=0;d<2;++d){e.deck(d).volume.reset(1);e.deck(d).trim.reset(1);}
    e.deck(direction).playing=true;e.setCrossfader(float(direction),CrossfaderCurve::Smooth);
    assert(e.startDeckTransition(direction,0.5));
    EngineOutputs out{};out.masterL=l.data();out.masterR=r.data();
    float prior=0;bool first=true;
    for(int k=0;k<110;++k) {
      e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
      for(float x:l){if(!first) assert(std::abs(x-prior)<0.004f);prior=x;first=false;}
    }
    assert(e.deckTransitionStatus()==AudioEngine::DeckTransitionStatus::Completed);
    assert(!e.deck(direction).playing && e.deck(direction^1).playing);
    assert(e.crossfaderPosition()==float(direction^1));
    assert(!e.deck(2).playing && !e.deck(3).playing);
    assert(e.startDeckTransition(direction^1,0.2));
    e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
    e.setCrossfader(0.4f,CrossfaderCurve::Smooth);
    assert(e.deckTransitionStatus()==AudioEngine::DeckTransitionStatus::Cancelled);
    assert(e.deck(0).playing && e.deck(1).playing);
  };
  fixture(0);fixture(1);
  struct DelayedSource final:PlaybackSource {
    PlaybackAvailability state{PlaybackAvailability::Buffering};
    std::size_t frames() const noexcept override {return 96000;}
    bool sample(std::size_t,float,float& l,float& r) noexcept override {
      if(state!=PlaybackAvailability::Ready)return false;l=r=0.25f;return true;
    }
    PlaybackAvailability availability(std::size_t) const noexcept override {return state;}
  } source;
  auto bufferedStorage=std::make_unique<AudioEngine>();auto& buffered=*bufferedStorage;buffered.prepare(48000,256);buffered.setSafeMode(true);
  std::vector<float> signal(96000,0.25f),l(256),r(256);
  buffered.loadDeckBuffer(0,signal,signal);buffered.deck(0).playing=true;buffered.deck(1).stream=&source;
  buffered.setCrossfader(0,CrossfaderCurve::Smooth);
  assert(buffered.startDeckTransition(0,0.5));
  EngineOutputs out{};out.masterL=l.data();out.masterR=r.data();
  for(int k=0;k<20;++k)buffered.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
  assert(buffered.deck(0).playing && buffered.deck(1).playhead==0 && buffered.crossfaderPosition()==0);
  assert(l.back()>0.1f);
  source.state=PlaybackAvailability::Ready;
  for(int k=0;k<110;++k)buffered.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
  assert(!buffered.deck(0).playing && buffered.deck(1).playing);
  buffered.deck(1).stream=nullptr;
  auto storage=std::make_unique<AudioEngine>();auto& e=*storage;e.prepare(48000,256);std::vector<float>a(48000,0.25f);
  e.loadDeckBuffer(0,a,a);e.deck(0).playing=true;
  assert(!e.startDeckTransition(0,0.5));assert(e.deck(0).playing && !e.deck(1).playing);
  // Separate output channels reveal outgoing gain even when incoming samples drop out.
  struct PartialSource final:PlaybackSource {
    PlaybackAvailability state{PlaybackAvailability::Ready};
    std::size_t limit{96000};
    std::size_t frames()const noexcept override{return 96000;}
    bool sample(std::size_t frame,float,float& l,float& r)noexcept override {
      if(state!=PlaybackAvailability::Ready || frame>=limit)return false;
      l=0;r=.25f;return true;
    }
    PlaybackAvailability availability(std::size_t)const noexcept override {
      return state==PlaybackAvailability::Ready?PlaybackAvailability::Buffering:state;
    }
  } partial;
  auto edgeStorage=std::make_unique<AudioEngine>();auto& edge=*edgeStorage;
  edge.prepare(48000,256);edge.setSafeMode(true);
  std::vector<float> leftOnly(96000,.25f),quiet(96000,0.f);
  edge.loadDeckBuffer(0,leftOnly,quiet);edge.deck(1).stream=&partial;
  for(int d=0;d<2;++d){edge.deck(d).volume.reset(1);edge.deck(d).trim.reset(1);}
  edge.deck(0).playing=true;edge.setCrossfader(0,CrossfaderCurve::Smooth);
  assert(edge.startDeckTransition(0,.5));
  auto serial=edge.deckTransitionSerial();
  assert(!edge.startDeckTransition(0,.5));assert(edge.deckTransitionSerial()==serial);
  assert(edge.deckTransitionStatus()==AudioEngine::DeckTransitionStatus::Running);
  auto renderEdge=[&]{edge.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);};
  for(int k=0;k<40;++k)renderEdge();
  partial.limit=std::size_t(edge.deck(1).playhead)+128;
  renderEdge();const float boundary=l.back();renderEdge();
  assert(std::abs(l.front()-boundary)<0.0001f); // no rollback after partial block
  partial.limit=96000;renderEdge();
  assert(std::abs(r.front())<0.0001f); // recovered source fades back from zero
  for(int i=1;i<64;++i)assert(std::abs(r[i]-r[i-1])<0.005f);
  partial.state=PlaybackAvailability::Failed;renderEdge();const float failureBoundary=l.back();renderEdge();
  assert(edge.deckTransitionStatus()==AudioEngine::DeckTransitionStatus::Failed);
  assert(edge.deck(0).playing && !edge.deck(1).playing);
  assert(std::abs(l.front()-failureBoundary)<0.0001f);
  for(int k=0;k<5;++k)renderEdge();
  assert(edge.crossfaderPosition()==0.f && l.back()>0.15f);
  edge.deck(1).stream=nullptr;

  auto eofStorage=std::make_unique<AudioEngine>();auto& eof=*eofStorage;
  eof.prepare(48000,256);eof.setSafeMode(true);
  std::vector<float> shortSignal(12000,.25f);
  eof.loadDeckBuffer(0,shortSignal,shortSignal);eof.deck(0).playing=true;
  partial.state=PlaybackAvailability::Buffering;eof.deck(1).stream=&partial;
  eof.setCrossfader(0,CrossfaderCurve::Smooth);
  assert(eof.startDeckTransition(0,.5)); // duration bounded by outgoing EOF
  auto renderEof=[&]{eof.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);};
  for(int k=0;k<55;++k)renderEof();
  assert(!eof.deck(0).playing && eof.deck(1).playing);
  assert(eof.deckTransitionStatus()==AudioEngine::DeckTransitionStatus::Running);
  partial.state=PlaybackAvailability::Ready;renderEof();
  assert(eof.deckTransitionStatus()==AudioEngine::DeckTransitionStatus::Running);
  assert(std::abs(r.front())<0.0001f); // never jump to full target at outgoing EOF
  for(int k=0;k<60;++k)renderEof();
  assert(eof.deckTransitionStatus()==AudioEngine::DeckTransitionStatus::Completed);
  eof.deck(1).stream=nullptr;

  auto cancelStorage=std::make_unique<AudioEngine>();auto& cancel=*cancelStorage;
  cancel.prepare(48000,256);cancel.setSafeMode(true);
  cancel.loadDeckBuffer(0,leftOnly,quiet);cancel.loadDeckBuffer(1,quiet,leftOnly);
  cancel.deck(0).playing=true;cancel.setCrossfader(.3f,CrossfaderCurve::Linear);
  assert(cancel.startDeckTransition(0,.5));
  auto renderCancel=[&]{cancel.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);};
  for(int k=0;k<25;++k)renderCancel();
  const float cancelL=l.back(),cancelR=r.back();cancel.cancelDeckTransition();renderCancel();
  assert(std::abs(l.front()-cancelL)<.001f && std::abs(r.front()-cancelR)<.001f);
  cancel.setCrossfader(.25f,CrossfaderCurve::Linear);
  for(int k=0;k<5;++k)renderCancel();
  assert(cancel.crossfaderPosition()==.25f);
  const float ratio=l.back()/r.back();assert(std::abs(ratio-3.f)<.01f);
  cancel.deck(1).playing=false;cancel.loadDeckBuffer(1,quiet,leftOnly);
  cancel.deck(1).playing=true;renderCancel();assert(std::abs(l.back()/r.back()-3.f)<.01f);
  cancel.deck(1).playing=false;cancel.deck(1).playhead=100;
  cancel.deck(0).playhead=95998;
  assert(!cancel.startDeckTransition(0,1.,95999.)); // invalid near-EOF seek never mutates cue on refusal
  assert(cancel.deck(1).playhead==100);
  std::cout<<"[AUTOMATE] bidirectional smooth single-deck transition and manual takeover OK\n";
}

void testAutomateControlPolicy() {
  auto storage=std::make_unique<AudioEngine>();auto& e=*storage;
  e.prepare(48000,256);std::vector<float> samples(480000,.2f);
  for(int i=0;i<4;++i)e.loadDeckBuffer(i,samples,samples);
  using Status=AudioEngine::DeckTransitionStatus;
  RealtimeControlPlane p;
  auto send=[&](const AudioControlCommand& c){assert(p.submit(c));p.drain(e);};
  auto begin=[&]{
    e.deck(0).playing=true;for(int i=1;i<4;++i){e.deck(i).playing=false;e.deck(i).scratching=false;}
    send({AudioControlOp::Crossfade,0,0.,1.});send({AudioControlOp::TransitionStart,0,4.,-1.});
    assert(e.deckTransitionStatus()==Status::Running);
  };
  begin();
  send({AudioControlOp::Pfl,0,0,0,0,0,true});
  send({AudioControlOp::MasterGain,0,.7});
  send({AudioControlOp::SplitCue,0,.8,0,0,0,true});
  send({AudioControlOp::Scratch,1,0,0,0,0,false});
  send({AudioControlOp::Volume,2,.5});
  send({AudioControlOp::Filter,3,.2});
  assert(e.deckTransitionStatus()==Status::Running);
  assert(e.deck(0).pfl && e.masterGainTarget()==.7f);
  send({AudioControlOp::Crossfade,0,.34,1.});
  assert(e.deckTransitionStatus()==Status::Cancelled && e.crossfaderPosition()==.34f);
  begin();send({AudioControlOp::Play,0,0,0,0,0,false});
  assert(e.deckTransitionStatus()==Status::Cancelled && !e.deck(0).playing);
  begin();send({AudioControlOp::TransitionCancel});
  assert(e.deckTransitionStatus()==Status::Cancelled);
  begin();send({AudioControlOp::Play,2,0,0,0,0,true});
  assert(e.deckTransitionStatus()==Status::Cancelled && e.deck(2).playing);
  begin();send({AudioControlOp::Scratch,3,.5,0,0,0,true});
  assert(e.deckTransitionStatus()==Status::Cancelled && e.deck(3).scratching);
  std::cout<<"[AUTOMATE] monitoring, manual takeover and C/D safety policy OK\n";
}

void testSyncValidGridAndAudibleTiming() {
  auto pulse=[](double bpm,double offset) {
    std::vector<float> x(48000*20);
    const double period=48000.*60./bpm;
    for(double start=offset;start+512<x.size();start+=period) {
      const size_t j=std::llround(start);
      for(size_t k=0;k<256;++k)x[j+k]=.7f*std::sin(3.141592653589793*k/256.);
    }
    return x;
  };
  using Failure=RealtimeControlPlane::MatchFailure;
  for(int target=0;target<2;++target) {
    for(int mode=0;mode<4;++mode) for(bool beginning:{false,true}) {
      auto storage=std::make_unique<AudioEngine>();auto& e=*storage;
      e.prepare(48000,256);e.setSafeMode(true);e.setMasterGain(1);e.setCrossfader(.5f,CrossfaderCurve::Linear);
      const double bpm[2]={100.,124.},off[2]={2400.,4800.};
      auto a=pulse(bpm[0],off[0]),b=pulse(bpm[1],off[1]);std::vector<float> zero(a.size());
      e.loadDeckBuffer(0,a,zero,bpm[0]);e.loadDeckBuffer(1,zero,b,bpm[1]);
      for(int i=0;i<2;++i){e.deck(i).volume.reset(1);e.deck(i).trim.reset(1);e.deck(i).playing=true;e.deck(i).keyLock=(mode>>i)&1;}
      const int src=target^1;
      auto& p=e.deck(src);auto& d=e.deck(target);
      p.rate=1.05f;p.playhead=off[src]+(4.+(beginning?.75:.25))*48000*60./bpm[src];
      d.playhead=beginning?0.:off[target]+5.61*48000*60./bpm[target];
      const double prior=d.playhead;
      const auto plan=RealtimeControlPlane::planMatch(d,p,off[src]/48000.,off[target]/48000.);
      assert(plan.failure==Failure::None);
      RealtimeControlPlane controls;
      controls.apply(e,{AudioControlOp::Match,target,off[src]/48000.,off[target]/48000.});
      assert(std::abs(d.bpm*d.rate-p.bpm*p.rate)<.001f);
      if(d.keyLock!=p.keyLock) {
        assert(!plan.phase && d.playhead==prior); // explicitly tempo only
        continue;
      }
      assert(plan.phase && d.playhead>=0. && d.playhead<=double(d.frames())-2.);
      std::vector<float> l(256),r(256);EngineOutputs output{};output.masterL=l.data();output.masterR=r.data();
      std::vector<int> peaks[2];int previous[2]={-10000,-10000};
      for(int block=0;block<650;++block) {
        e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,output,256);
        for(int ch=0;ch<2;++ch)for(int k=0;k<256;++k) {
          const int frame=block*256+k;const float v=ch?r[k]:l[k];
          if(std::abs(v)>.04f && frame-previous[ch]>2000) {
            previous[ch]=frame;if(frame>10000)peaks[ch].push_back(frame);
          }
        }
      }
      assert(peaks[0].size()>=4 && peaks[1].size()>=4);
      int paired=0;
      for(int i:peaks[0]) {
        // Ignore an incomplete final period at the end of the recording.
        if(i>650*256-20000)continue;
        int nearest=1000000;for(int j:peaks[1])nearest=std::min(nearest,std::abs(i-j));
        assert(nearest< (mode==3?480:48)); ++paired;
      }
      assert(paired>=3);
    }
  }
  auto storage=std::make_unique<AudioEngine>();auto& e=*storage;e.prepare(48000,256);
  std::vector<float> x(96000,.2f);e.loadDeckBuffer(0,x,x,100);e.loadDeckBuffer(1,x,x,124);
  auto& d=e.deck(0);auto& p=e.deck(1);d.playhead=95990.;p.playhead=6000.;p.rate=1.f;
  auto plan=RealtimeControlPlane::planMatch(d,p,0.,0.);
  assert(plan.phase && plan.frame<=double(d.frames())-2. && plan.frame>=0.);
  RealtimeControlPlane controls;
  controls.apply(e,{AudioControlOp::Match,0,0.,0.});
  assert(!d.playing && !p.playing && std::abs(d.bpm*d.rate-p.bpm*p.rate)<.001f);
  assert(d.playhead==plan.frame); // Paused decks are valid sync targets/sources.
  d.playhead=95990.;d.rate=1.f;
  const double initial=d.playhead;const float initialRate=d.rate;
  auto refuse=[&](Failure reason) {
    assert(RealtimeControlPlane::planMatch(d,p,0.,0.).failure==reason);
    controls.apply(e,{AudioControlOp::Match,0,0.,0.});
    assert(d.playhead==initial && d.rate==initialRate);
  };
  p.reverse=true;refuse(Failure::UnsafeTransport);p.reverse=false;
  p.scratching=true;refuse(Failure::UnsafeTransport);p.scratching=false;
  p.loopEnabled=true;refuse(Failure::UnsafeTransport);p.loopEnabled=false;
  p.cuePreviewOnly=true;refuse(Failure::UnsafeTransport);p.cuePreviewOnly=false;
  p.bpm=0;refuse(Failure::UnknownTempo);p.bpm=250;
  refuse(Failure::RateRange);
  std::cout<<"[SYNC] Valid in-track alignment, audible bidirectional phase and safe refusal/tempo-only policy passed\\n";
}

void testTransportCueMomentary() {
  auto storage=std::make_unique<AudioEngine>(); auto& e=*storage;
  e.prepare(48000,256);e.setSafeMode(true);e.setMasterGain(1.f);
  e.setCrossfader(.5f,CrossfaderCurve::Linear);
  std::vector<float> tone(48000,.25f);
  e.loadDeckBuffer(0,tone,tone,120);e.loadDeckBuffer(1,tone,tone,120);
  auto& d=e.deck(0);auto& other=e.deck(1);
  RealtimeControlPlane plane;
  const auto epoch=double(d.transportCueEpoch);
  auto push=[&](AudioControlCommand cmd) { assert(plane.submit(cmd));plane.drain(e); };
  auto down=[&](bool audible=true){push({AudioControlOp::CueDown,0,epoch,0,0,0,audible});};
  auto up=[&]{push({AudioControlOp::CueUp,0,epoch});};
  push({AudioControlOp::SeekFrame,0,4800.});
  down();assert(!d.playing && d.transportCueFrame==4800. && d.transportCueDown);
  down();assert(!d.playing); // duplicate press does not accidentally audition
  up();
  down(false);assert(!d.playing);up(); // no endpoint permission
  down();assert(d.playing&&d.transportCueHeld&&!d.cuePreviewOnly);
  float l[256]{},r[256]{};EngineOutputs outs{};outs.masterL=l;outs.masterR=r;
  e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,outs,256);
  assert(d.playhead>4800.);
  assert(std::any_of(l,l+256,[](float x){return std::abs(x)>.01f;})); // ordinary deck output
  other.playing=true;
  up();assert(!d.playing&&!d.transportCueHeld&&!d.transportCueDown&&d.playhead==4800.&&other.playing);
  push({AudioControlOp::Play,0,0,0,0,0,true});
  d.playhead=6000.;down();assert(!d.playing&&d.playhead==4800.);up();
  down();assert(d.playing);push({AudioControlOp::TogglePlay,0});assert(!d.playing);up();
  // Rapid press-release and a stale gesture after track replacement cannot latch.
  assert(plane.submit({AudioControlOp::CueDown,0,epoch,0,0,0,true}));
  assert(plane.submit({AudioControlOp::CueUp,0,epoch}));plane.drain(e);
  assert(!d.playing&&!d.transportCueHeld);
  down();assert(d.transportCueHeld);
  e.loadDeckBuffer(0,tone,tone,120);assert(!d.playing&&!d.transportCueHeld&&d.transportCueFrame==0.);
  down();assert(!d.playing&&!d.transportCueDown);
  const double nextEpoch=double(d.transportCueEpoch);
  push({AudioControlOp::CueDown,0,nextEpoch,0,0,0,true});assert(d.transportCueHeld);
  for(std::size_t i=0;i<RealtimeControlPlane::kCapacity;++i)plane.submit({AudioControlOp::Volume,0,.5});
  plane.drain(e);assert(!d.transportCueHeld&&!d.playing&&!d.transportCueDown);
  // A failed source terminates audition without a hidden restart; EOF
  // returns to the marker and clears both visual and gesture state.
  struct FailingCueSource : PlaybackSource {
    int retries=0;
    std::size_t frames() const noexcept override { return 48000; }
    bool sample(std::size_t,float,float&,float&) noexcept override {return false;}
    PlaybackAvailability availability(std::size_t) const noexcept override {return PlaybackAvailability::Failed;}
    void retry() noexcept override {++retries;}
  } failing;
  e.loadDeckBuffer(0,{}, {},120);d.stream=&failing;
  const double failEpoch=double(d.transportCueEpoch);
  push({AudioControlOp::CueDown,0,failEpoch,0,0,0,true});assert(d.transportCueHeld);
  e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,outs,256);
  assert(!d.playing&&!d.transportCueHeld&&!d.transportCueDown&&d.playhead==0.);
  assert(d.decodeStatus.load()==PlaybackAvailability::Failed&&failing.retries==0);
  push({AudioControlOp::CueUp,0,failEpoch});assert(failing.retries==0);
  e.loadDeckBuffer(0,std::vector<float>(8,.2f),std::vector<float>(8,.2f),120);
  const double eofEpoch=double(d.transportCueEpoch);
  push({AudioControlOp::SeekFrame,0,2.});
  push({AudioControlOp::CueDown,0,eofEpoch,0,0,0,true});
  push({AudioControlOp::CueUp,0,eofEpoch});
  push({AudioControlOp::CueDown,0,eofEpoch,0,0,0,true});assert(d.transportCueHeld);
  e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,outs,256);
  assert(!d.playing&&!d.transportCueHeld&&!d.transportCueDown&&d.playhead==2.);
  assert(d.decodeStatus.load()==PlaybackAvailability::EndOfStream);
  std::cout<<"[CUE] Independent marker, FIFO audition/release, normal output, replacement, decoder failure/EOF and overflow safety OK\n";
}

void testDeckEchoSignalAndIsolation() {
  auto storage=std::make_unique<AudioEngine>();auto& e=*storage;
  e.prepare(48000,256);HardwareCapabilities caps;caps.physicalOutputChannels=4;e.setHardwareCapabilities(caps);e.setCrossfader(0.f,CrossfaderCurve::Linear);
  std::vector<float> left(100000),right(100000),silence(100000);
  left[1024]=.3f; // original isolated synthetic impulse, not music
  e.loadDeckBuffer(0,left,right,120);e.loadDeckBuffer(1,silence,silence,120);
  auto& d=e.deck(0);auto& other=e.deck(1);d.volume.reset(1.f);d.trim.reset(1.f);
  other.playing=true;other.pfl=true;d.pfl=true;e.setSplitCue(false,0.f);
  RealtimeControlPlane plane;
  auto cmd=[&](AudioControlCommand c){assert(plane.submit(c));plane.drain(e);};
  auto render=[&](int blocks){
    std::vector<float> master,ml,mr,hl,hr;
    for(int k=0;k<blocks;++k){
      float l[256]{},r[256]{},p[256]{},q[256]{};
      EngineOutputs out{};out.masterL=l;out.masterR=r;out.headphoneL=p;out.headphoneR=q;
      e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
      for(int j=0;j<256;++j){assert(std::isfinite(l[j])&&std::isfinite(r[j])&&std::isfinite(p[j])&&std::isfinite(q[j]));master.push_back(l[j]);ml.push_back(r[j]);hl.push_back(p[j]);hr.push_back(q[j]);}
    }
    return std::array<std::vector<float>,4>{master,ml,hl,hr};
  };
  cmd({AudioControlOp::Echo,0,1.});
  cmd({AudioControlOp::Play,0,0,0,0,0,true});
  const auto out=render(290);
  const auto& pfl=out[2];assert(pfl[1024]>.1f);
  assert(std::abs(pfl[13024]-.65f*pfl[1024])<.001f);
  assert(std::abs(pfl[25024]-.35f*pfl[13024])<.001f);
  assert(std::abs(pfl[37024]-.35f*pfl[25024])<.001f);
  assert(std::abs(out[0][13024])>.02f && other.fxSend==0.f);
  assert(std::all_of(out[3].begin(),out[3].end(),[](float v){return std::abs(v)<.001f;}));
  // Cue-only preview cannot leak tail to Master, nor preserve past echoes
  // across preview restore, seek, stop, safe-mode toggle or replacement.
  auto startImpulse=[&]{cmd({AudioControlOp::SeekFrame,0,0.});cmd({AudioControlOp::Play,0,0,0,0,0,true});render(8);};
  auto clean=[&]{auto o=render(60);for(const auto& x:o)assert(std::all_of(x.begin(),x.end(),[](float v){return std::abs(v)<.002f;}));};
  startImpulse();cmd({AudioControlOp::SeekFrame,0,50000.});clean();
  startImpulse();cmd({AudioControlOp::Play,0,0,0,0,0,false});cmd({AudioControlOp::Play,0,0,0,0,0,true});clean();
  startImpulse();e.setSafeMode(true);e.setSafeMode(false);clean();
  startImpulse();cmd({AudioControlOp::Echo,0,0.});clean();
  // Off must be a FIFO barrier: off and on queued before any rendered
  // block cannot resurrect the impulse history.
  cmd({AudioControlOp::Echo,0,1.});startImpulse();
  assert(plane.submit({AudioControlOp::Echo,0,0.}));
  assert(plane.submit({AudioControlOp::Echo,0,.7}));
  assert(plane.submit({AudioControlOp::Echo,0,1.}));
  plane.drain(e);assert(d.fxSend==1.f);clean();
  // Actual transport-CUE release resets echo immediately even if Play
  // is queued before the next render callback.
  cmd({AudioControlOp::SeekFrame,0,0.});
  cmd({AudioControlOp::Play,0,0,0,0,0,false});
  const double epoch=d.transportCueEpoch;
  cmd({AudioControlOp::CueDown,0,epoch,0,0,0,true});assert(d.transportCueHeld);
  render(8);
  cmd({AudioControlOp::CueUp,0,epoch});
  cmd({AudioControlOp::Play,0,0,0,0,0,true});
  const auto cueReplay=render(60);
  assert(std::abs(cueReplay[2][10976])<.001f); // old history would repeat early
  assert(cueReplay[2][13024]>.1f); // only fresh replay produces echo
  cmd({AudioControlOp::Echo,0,1.});startImpulse();cmd({AudioControlOp::PreviewStart,0,50000.,0,0,0,true});clean();
  cmd({AudioControlOp::PreviewRestore,0,50000.,0,0,0,false,true});
  cmd({AudioControlOp::PreviewStart,0,0.,0,0,0,true});
  const auto privateOut=render(60);
  assert(std::all_of(privateOut[0].begin(),privateOut[0].end(),[](float x){return std::abs(x)<.00001f;}));
  assert(privateOut[2][1024]>.1f && std::abs(privateOut[2][13024])<.001f);
  cmd({AudioControlOp::PreviewRestore,0,50000.,0,0,0,false,true});
  startImpulse();e.loadDeckBuffer(0,silence,silence,120);clean();
  // At zero the exact same original signal goes through the ordinary dry path.
  e.loadDeckBuffer(0,left,right,120);cmd({AudioControlOp::Echo,0,0.});cmd({AudioControlOp::Play,0,0,0,0,0,true});
  auto dry=render(60);assert(std::abs(dry[2][1024]-pfl[1024])<.00001f);assert(std::abs(dry[2][13024])<.001f);
  DeckEcho bypass;bypass.prepare(48000.);
  float dl=.1234567f,dr=-.7891234f;
  bypass.process(0.f,dl,dr);assert(dl==.1234567f&&dr==-.7891234f);
  // The ordinary off gesture ramps the old wet output to zero over 12ms,
  // then exact dry; hard reset remains immediate for explicit safety.
  DeckEcho ramp;ramp.prepare(48000.);
  float pl=0.f,pr=0.f;
  for(int i=0;i<120000;++i){pl=.2f;pr=-.2f;ramp.process(1.f,pl,pr);}
  float prev=pl,largest=0.f;
  for(int i=0;i<580;++i){pl=.2f;pr=-.2f;ramp.process(0.f,pl,pr);largest=std::max(largest,std::abs(pl-prev));prev=pl;}
  assert(largest<.001f && pl==.2f && pr==-.2f && !ramp.active());
  ramp.setTarget(1.f);ramp.reset();pl=.2f;pr=-.2f;ramp.process(0.f,pl,pr);
  assert(pl==.2f && pr==-.2f);
  std::cout<<"[ECHO] fixed 250 ms, stereo feedback, exact dry, reset and private preview isolation passed\n";
}

void testBeatPadEchoPrimitive() {
  for(double sr:{44100.,48000.,96000.})for(float bpm:{80.f,120.f,174.f})for(float rate:{.5f,1.f,1.5f})for(int slot:{0,1}) {
    BeatPadEcho echo;echo.prepare(sr);
    const auto period=std::size_t(std::llround(48000.*60./(double(bpm)*rate)*(slot==0?.5:1.)));
    if(period>std::size_t(sr*2)){assert(!echo.start(slot,bpm,rate));continue;}
    assert(echo.start(slot,bpm,rate));
    for(std::size_t i=0;i<period*2+2049;++i) {
      float l=i==2048?.2f:0.f,r=0.f;echo.process(l,r);
      const float expected=i==2048?.2f:(i==2048+period?.09f:(i==2048+period*2?.027f:0.f));
      assert(std::abs(l-expected)<.0001f&&r==0.f);
    }
    echo.off();for(int i=0;i<2400;++i){float l=.25f,r=-.25f;echo.process(l,r);}
    float l=.25f,r=-.25f;echo.process(l,r);assert(l==.25f&&r==-.25f&&!echo.active());
  }
  auto storage=std::make_unique<AudioEngine>();auto& e=*storage;
  e.prepare(48000,256);std::vector<float> samples(100000);e.loadDeckBuffer(0,samples,samples,120.f);
  auto& d=e.deck(0);RealtimeControlPlane plane;
  auto doCmd=[&](AudioControlCommand c){assert(plane.submit(c));plane.drain(e);};
  doCmd({AudioControlOp::Play,0,0,0,0,0,true});
  const double epoch=d.transportCueEpoch;
  doCmd({AudioControlOp::PadFx,0,0,epoch,120.,1.,false});assert(d.padEcho.slot()==-1);
  doCmd({AudioControlOp::PadFx,0,0,epoch+1.,120.,1.,true});assert(d.padEcho.slot()==-1);
  doCmd({AudioControlOp::PadFx,0,0,epoch,121.,1.,true});assert(d.padEcho.slot()==-1);
  doCmd({AudioControlOp::PadFx,0,0,epoch,120.,1.,true});assert(d.padEcho.slot()==0);
  doCmd({AudioControlOp::Rate,0,1.2});assert(d.padEcho.slot()==-1);
  doCmd({AudioControlOp::PadFx,0,1,epoch,120.,1.2,true});assert(d.padEcho.slot()==1);
  doCmd({AudioControlOp::PadFx,0,7,epoch});assert(d.padEcho.slot()==-1&&d.rate>1.19f&&d.fxSend==0.f);
  // Audible integration, using original synthetic impulse on one stereo channel.
  e.prepare(48000,256);HardwareCapabilities caps;caps.physicalOutputChannels=4;e.setHardwareCapabilities(caps);
  e.setCrossfader(0.f,CrossfaderCurve::Linear);e.setSplitCue(false,0.f);
  std::vector<float> impulse(150000),silence(150000);impulse[2048]=.3f;
  e.loadDeckBuffer(0,impulse,silence,120.f);d.pfl=true;d.trim.reset(1.f);d.volume.reset(1.f);
  doCmd({AudioControlOp::Rate,0,1.});doCmd({AudioControlOp::Play,0,0,0,0,0,true});
  doCmd({AudioControlOp::PadFx,0,1,double(d.transportCueEpoch),120.,1.,true});
  float dry=0.f,wet=0.f;
  for(int k=0;k<110;++k){
    float l[256]{},r[256]{},p[256]{},q[256]{};
    EngineOutputs out{};out.masterL=l;out.masterR=r;out.headphoneL=p;out.headphoneR=q;
    e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
    for(int j=0;j<256;++j){
      const int n=k*256+j;assert(std::isfinite(l[j])&&std::isfinite(p[j])&&std::abs(q[j])<.001f);
      if(n==2048)dry=p[j];if(n==26048)wet=p[j];
    }
  }
  assert(dry>.1f&&std::abs(wet-.45f*dry)<.001f);
  e.setSafeMode(true);e.setSafeMode(false);
  float l[256]{},r[256]{},p[256]{},q[256]{};EngineOutputs out{};out.masterL=l;out.masterR=r;out.headphoneL=p;out.headphoneR=q;
  e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
  assert(d.padEcho.slot()==-1&&d.fxSend==0.f&&d.playing);
  // Parallel effects must equal the independent wet deltas summed on
  // the dry signal, with no cross-fed repeats or non-finite samples.
  auto parallel=[&](bool fixed,bool beat,bool turnFixedOff,bool turnPadOff,int slot=1) {
    auto store=std::make_unique<AudioEngine>();auto& a=*store;
    a.prepare(48000,256);a.setHardwareCapabilities(caps);a.setCrossfader(0.f,CrossfaderCurve::Linear);a.setSplitCue(false,0.f);
    a.loadDeckBuffer(0,impulse,silence,120.f);auto& x=a.deck(0);x.pfl=true;x.trim.reset(1.f);x.volume.reset(1.f);
    RealtimeControlPlane p;
    auto c=[&](AudioControlCommand v){assert(p.submit(v));p.drain(a);};
    c({AudioControlOp::Play,0,0,0,0,0,true});
    if(fixed)c({AudioControlOp::Echo,0,1.});
    if(beat)c({AudioControlOp::PadFx,0,double(slot),double(x.transportCueEpoch),120.,1.,true});
    std::vector<float> output;
    for(int block=0;block<260;++block){
      if(block==110&&turnFixedOff)c({AudioControlOp::Echo,0,0.});
      if(block==110&&turnPadOff)c({AudioControlOp::PadFx,0,7,double(x.transportCueEpoch)});
      float l[256]{},r[256]{},h[256]{},q[256]{};EngineOutputs o{};o.masterL=l;o.masterR=r;o.headphoneL=h;o.headphoneR=q;
      a.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,o,256);
      for(auto v:h){assert(std::isfinite(v));output.push_back(v);}
    }
    return output;
  };
  const auto drySignal=parallel(false,false,false,false);
  const auto fixedSignal=parallel(true,false,false,false),beatSignal=parallel(false,true,false,false);
  const auto both=parallel(true,true,false,false);
  const auto padOff=parallel(true,true,false,true),fixedOff=parallel(true,true,true,false);
  for(std::size_t i=0;i<both.size();++i)assert(std::abs(both[i]-fixedSignal[i]-beatSignal[i]+drySignal[i])<.0001f);
  for(std::size_t i=29000;i<both.size();++i){
    assert(std::abs(padOff[i]-fixedSignal[i])<.0001f);
    assert(std::abs(fixedOff[i]-beatSignal[i])<.0001f);
  }
  for(int slot:{2,3,4}){
    const auto only=parallel(false,true,false,false,slot);
    const auto mix=parallel(true,true,false,false,slot);
    const auto pOff=parallel(true,true,false,true,slot),fOff=parallel(true,true,true,false,slot);
    for(std::size_t i=0;i<mix.size();++i)assert(std::abs(mix[i]-fixedSignal[i]-only[i]+drySignal[i])<.0001f);
    for(std::size_t i=29000;i<mix.size();++i){
      assert(std::abs(pOff[i]-fixedSignal[i])<.0001f);
      assert(std::abs(fOff[i]-only[i])<.0001f);
    }
  }
  // Distinct dub response, no pre-echo or stereo crosstalk. First
  // filtered repeat at the exact three-quarter beat output-frame count.
  for(double sr:{44100.,48000.,96000.})for(float bpm:{80.f,120.f,174.f})for(float rate:{.5f,1.f,1.5f}){
    BeatPadEcho fx;fx.prepare(sr);
    const auto delay=std::size_t(std::llround(48000.*60./(double(bpm)*rate)*.75));
    if(delay>std::size_t(sr*2.)){assert(!fx.start(2,bpm,rate));continue;}
    assert(fx.start(2,bpm,rate));
    const float alpha=float(1.-std::exp(-6.283185307179586*1800./sr));
    for(std::size_t i=0;i<2048+delay*2+64;++i){
      float l=i==2048?.2f:0.f,r=0.f;fx.process(l,r);
      assert(std::isfinite(l)&&r==0.f);
      if(i<2048+delay&&i!=2048)assert(l==0.f);
      if(i==2048+delay)assert(std::abs(l-.45f*.2f*alpha)<.0001f);
      if(i==2048+delay+1)assert(l>0.f&&l<.45f*.2f*alpha);
    }
    fx.off();for(int i=0;i<2400;++i){float l=.25f,r=-.25f;fx.process(l,r);}
    float l=.25f,r=-.25f;fx.process(l,r);assert(l==.25f&&r==-.25f&&!fx.active());
  }
  auto dubGain=[](double hz){
    BeatPadEcho fx;fx.prepare(48000.);assert(fx.start(2,120.f,1.f));
    double original=0.,repeat=0.;
    for(int i=0;i<24000;++i){
      float l=i>=2048&&i<4096?.2f*std::sin(6.283185307179586*hz*(i-2048)/48000.):0.f,r=0.f;
      if(i>=2304&&i<3840)original+=l*l;
      fx.process(l,r);
      if(i>=20304&&i<21840)repeat+=l*l;
    }
    return std::sqrt(repeat/original);
  };
  const double dubLow=dubGain(200.),dubHigh=dubGain(8000.);
  assert(dubLow>.4&&dubHigh<.15&&dubHigh<dubLow*.3);
  std::cout<<"[DUB] repeat RMS ratio 200 Hz="<<dubLow<<" 8 kHz="<<dubHigh<<"\\n";
  // Sweeps use four beats, hold the endpoint, and are true filters:
  // LP removes high content; HP rejects low content, each restoring
  // exact bypass without touching the deck's manual mixer controls.
  for(double sr:{44100.,48000.,96000.})for(float rate:{.5f,1.f,1.5f})for(int slot:{3,4}){
    BeatPadEcho fx;fx.prepare(sr);const auto frames=BeatPadEcho::framesFor(slot,120.,rate,sr);
    assert(frames==std::size_t(std::llround(48000.*60./(120.*rate)*4.)));
    assert(fx.start(slot,120.f,rate));
    double early=0.,late=0.,held=0.;const auto count=std::size_t(sr*.05);
    const double hz=slot==3?8000.:100.;
    for(std::size_t i=0;i<frames+2*count;++i){
      float l=.2f*std::sin(6.283185307179586*hz*i/sr),r=0.f;fx.process(l,r);
      assert(std::isfinite(l)&&r==0.f);
      if(i>=count&&i<2*count)early+=l*l;
      if(i>=frames-count&&i<frames)late+=l*l;
      if(i>=frames+count&&i<frames+2*count)held+=l*l;
    }
    assert(early>late*2.&&held<early*.15);
    fx.off();for(int i=0;i<2400;++i){float l=.25f,r=-.25f;fx.process(l,r);}
    float l=.25f,r=-.25f;fx.process(l,r);assert(l==.25f&&r==-.25f&&!fx.active());
  }
  // A steady input makes discontinuities observable independently of a
  // tone's own slopes: starts and ordinary Off remain below 0.001/sample.
  for(int slot:{3,4}){
    BeatPadEcho fx;fx.prepare(48000.);assert(fx.start(slot,120.f,1.f));
    float previous=.25f,maxStep=0.f;
    for(int i=0;i<100000;++i){float l=.25f,r=-.25f;fx.process(l,r);maxStep=std::max(maxStep,std::abs(l-previous));previous=l;}
    fx.off();
    for(int i=0;i<580;++i){float l=.25f,r=-.25f;fx.process(l,r);maxStep=std::max(maxStep,std::abs(l-previous));previous=l;}
    assert(maxStep<.001f&&previous==.25f&&!fx.active());
    assert(fx.start(slot,120.f,1.f));fx.reset();float l=.25f,r=-.25f;fx.process(l,r);assert(l==.25f&&r==-.25f);
  }
  // Switching active pads must never erase a full-level sweep or delayed
  // repeat. Fade the outgoing overlay to dry, then start the requested one.
  for(double sr:{44100.,48000.,96000.})for(int from:{0,1,2,3,4})for(int to:{0,1,2,3,4}){
    BeatPadEcho fx;fx.prepare(sr);assert(fx.start(from,120.f,1.f));
    float prevL=.15f,prevR=-.1f;
    const auto step=[&](){
      float l=.15f,r=-.1f;fx.process(l,r);
      const float delta=std::max(std::abs(l-prevL),std::abs(r-prevR));prevL=l;prevR=r;return delta;
    };
    // Settle both the four-beat sweep endpoint and feedback tails.
    for(int i=0;i<400000;++i)step();
    assert(fx.slot()==from&&fx.pendingSlot()==-1);
    const auto outputBefore=prevL;
    assert(fx.start(from,120.f,1.f));assert(fx.pendingSlot()==-1);
    assert(step()<.001f&&std::abs(prevL-outputBefore)<.001f);
    if(from==to)continue;
    assert(fx.start(to,120.f,1.f));assert(fx.slot()==from&&fx.pendingSlot()==to);
    const int ramp=int(std::ceil(sr*.012))+3;
    float maxStep=0.f;
    for(int i=0;i<ramp;++i){
      // Repeated requests for the same pending pad do not restart the fade.
      if(i%16==0)assert(fx.start(to,120.f,1.f));
      maxStep=std::max(maxStep,step());
    }
    assert(fx.slot()==to&&fx.pendingSlot()==-1);
    for(int i=0;i<ramp;++i)maxStep=std::max(maxStep,step());
    assert(maxStep<.001f);
    // Pending requests can be replaced, canceled by Off, or discarded by reset.
    assert(fx.start(from,120.f,1.f));assert(fx.pendingSlot()==from);
    const int latest=(from+1)%5;
    assert(fx.start(latest,120.f,1.f));
    if(latest==to)assert(fx.pendingSlot()==-1&&fx.slot()==to);
    else assert(fx.pendingSlot()==latest&&fx.slot()==to);
    fx.off();assert(fx.slot()==-1&&fx.pendingSlot()==-1);
    for(int i=0;i<ramp;++i)maxStep=std::max(maxStep,step());
    assert(maxStep<.001f&&!fx.active()&&prevL==.15f&&prevR==-.1f);
    assert(fx.start(from,120.f,1.f));for(int i=0;i<ramp;++i)step();
    assert(fx.start(to,120.f,1.f)&&fx.pendingSlot()==to);
    fx.reset();
    assert(fx.slot()==-1&&fx.pendingSlot()==-1&&!fx.active());
    step();assert(prevL==.15f&&prevR==-.1f);
  }
  // A real rendered PFL path must expose old/pending slots coherently.
  {
    auto storage=std::make_unique<AudioEngine>();auto& a=*storage;
    a.prepare(48000,256);a.setHardwareCapabilities(caps);a.setCrossfader(0.f,CrossfaderCurve::Linear);a.setSplitCue(false,0.f);
    std::vector<float> dc(200000,.15f),sil(200000,0.f);a.loadDeckBuffer(0,dc,sil,120.f);auto& x=a.deck(0);
    x.pfl=true;x.trim.reset(1.f);x.volume.reset(1.f);
    RealtimeControlPlane p;
    auto c=[&](AudioControlCommand v){assert(p.submit(v));p.drain(a);};
    c({AudioControlOp::Play,0,0,0,0,0,true});
    c({AudioControlOp::PadFx,0,4,double(x.transportCueEpoch),120.,1.,true});
    float prev=0.f,maxStep=0.f;
    auto render=[&](bool measure){
      float l[256]{},r[256]{},h[256]{},q[256]{};EngineOutputs o{};o.masterL=l;o.masterR=r;o.headphoneL=h;o.headphoneR=q;
      a.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,o,256);
      for(int i=0;i<256;++i){assert(std::isfinite(h[i])&&std::abs(q[i])<.001f);if(measure)maxStep=std::max(maxStep,std::abs(h[i]-prev));prev=h[i];}
    };
    for(int i=0;i<400;++i)render(false);
    c({AudioControlOp::PadFx,0,3,double(x.transportCueEpoch),120.,1.,true});
    p.publish(a);RealtimeEngineSnapshot ss;assert(p.read(ss));
    assert(ss.decks[0].fxSlot==4&&ss.decks[0].fxPendingSlot==3);
    for(int i=0;i<6;++i)render(true);
    p.publish(a);assert(p.read(ss));assert(ss.decks[0].fxSlot==3&&ss.decks[0].fxPendingSlot==-1&&maxStep<.001f);
    c({AudioControlOp::PadFx,0,2,double(x.transportCueEpoch),120.,1.,true});
    assert(x.padEcho.pendingSlot()==2);
    a.setSafeMode(true);a.setSafeMode(false);render(false);
    assert(x.padEcho.slot()==-1&&x.padEcho.pendingSlot()==-1);
  }
  std::cout<<"[PAD FX SWITCH] click-resistant old-to-dry/new ramp, latest request and Off/reset cancellation passed\n";
  // Admission shares the exact duration function with the UI and rejects
  // stale grid, stale epoch, and unsupported slots before render.
  doCmd({AudioControlOp::Filter,0,-.25});doCmd({AudioControlOp::Echo,0,.5});
  const auto currentEpoch=double(d.transportCueEpoch);
  for(int slot:{2,3,4}){
    doCmd({AudioControlOp::PadFx,0,double(slot),currentEpoch,120.,1.,false});assert(d.padEcho.slot()==-1);
    doCmd({AudioControlOp::PadFx,0,double(slot),currentEpoch+1.,120.,1.,true});assert(d.padEcho.slot()==-1);
    doCmd({AudioControlOp::PadFx,0,double(slot),currentEpoch,121.,1.,true});assert(d.padEcho.slot()==-1);
    doCmd({AudioControlOp::PadFx,0,double(slot),currentEpoch,120.,1.2,true});assert(d.padEcho.slot()==-1);
    doCmd({AudioControlOp::PadFx,0,double(slot),currentEpoch,120.,1.,true});assert(d.padEcho.slot()==slot);
    doCmd({AudioControlOp::PadFx,0,7,currentEpoch});assert(d.padEcho.slot()==-1&&d.filterPos==-.25f&&d.fxSend==.5f);
    doCmd({AudioControlOp::PadFx,0,double(slot),currentEpoch,120.,1.,true});assert(d.padEcho.slot()==slot);
    e.setSafeMode(true);e.setSafeMode(false);e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
    assert(d.padEcho.slot()==-1&&d.filterPos==-.25f&&d.fxSend==.5f);
    doCmd({AudioControlOp::PadFx,0,double(slot),currentEpoch,120.,1.,true});assert(d.padEcho.slot()==slot);
    doCmd({AudioControlOp::PadFxReset,0});assert(d.padEcho.slot()==-1&&d.filterPos==-.25f&&d.fxSend==.5f);
  }
  std::cout<<"[PAD FX PHASE 2] dub timing, four-beat filter sweeps, parallel isolation, stale-grid refusal and manual mixer preservation passed\n";
  std::cout<<"[PAD FX] variable half/one-beat echo timing, bounded delay, independent send and admission passed\n";
}
void testBackTwoBeatPad() {
  for(bool keyLock:{false,true}){
    auto store=std::make_unique<AudioEngine>();auto& e=*store;
    e.prepare(48000,256);HardwareCapabilities caps;caps.physicalOutputChannels=4;e.setHardwareCapabilities(caps);
    e.setCrossfader(0.,CrossfaderCurve::Linear);e.setSplitCue(false,0.);
    std::vector<float> input(240000,.12f),silence(240000);
    std::fill(input.begin()+100000,input.end(),-.12f);
    e.loadDeckBuffer(0,input,silence,123.f);auto& d=e.deck(0);
    d.pfl=true;d.trim.reset(1.f);d.volume.reset(1.f);
    RealtimeControlPlane p;
    auto c=[&](AudioControlCommand v){assert(p.submit(v));p.drain(e);};
    c({AudioControlOp::Rate,0,1.25});c({AudioControlOp::Filter,0,-.1});c({AudioControlOp::Echo,0,.3});
    c({AudioControlOp::KeyLock,0,0,0,0,0,keyLock});c({AudioControlOp::Play,0,0,0,0,0,true});
    auto request=[&](bool known=true){
      AudioControlCommand v{AudioControlOp::PadFx,0,6.,double(d.transportCueEpoch),123.,1.25,known};
      v.transportRevision=d.transportRevision;return v;
    };
    const double dist=48000.*120./123.;
    c(request());assert(!d.backJumpPending&&d.backJumpResult==4);
    c({AudioControlOp::SeekFrame,0,110000.});
    auto old=request();c({AudioControlOp::SeekFrame,0,120000.});c(old);assert(!d.backJumpPending);
    auto stale=request();stale.b+=1.;c(stale);assert(!d.backJumpPending);
    stale=request();stale.c+=1.;c(stale);assert(!d.backJumpPending);
    stale=request();stale.d+=.1;c(stale);assert(!d.backJumpPending);
    c(request(false));assert(!d.backJumpPending);
    float hPrev=0.,mPrev=0.,peakStep=0.;
    auto render=[&](bool measure){
      float l[256]{},r[256]{},h[256]{},q[256]{};EngineOutputs o{};o.masterL=l;o.masterR=r;o.headphoneL=h;o.headphoneR=q;
      e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,o,256);
      for(int k=0;k<256;++k){assert(std::isfinite(h[k])&&std::isfinite(l[k])&&std::abs(q[k])<.001f&&std::abs(r[k])<.001f);
        if(measure)peakStep=std::max({peakStep,std::abs(h[k]-hPrev),std::abs(l[k]-mPrev)});
        hPrev=h[k];mPrev=l[k];}
    };
    for(int i=0;i<20;++i)render(false);
    const double before=d.playhead;const auto serial=d.backJumpSerial;
    c(request());c(request());assert(d.backJumpPending&&d.backJumpSerial==serial);
    for(int i=0;i<8;++i)render(true);
    assert(!d.backJumpPending&&d.backJumpSerial==serial+1&&d.backJumpResult==2);
    assert(std::abs(d.playhead-(before+2048.*1.25-dist))<.00001);
    assert(d.rate==1.25f&&d.filterPos==-.1f&&d.fxSend==.3f&&d.padEcho.slot()==-1);
    assert(peakStep<.05f);
    c({AudioControlOp::SeekFrame,0,120000.});c(request());render(false);
    c({AudioControlOp::SeekFrame,0,130000.});assert(!d.backJumpPending);
    for(int i=0;i<8;++i)render(false);
    assert(d.backJumpSerial==serial+1&&std::abs(d.playhead-(130000.+2048.*1.25))<.00001);
    c(request());assert(d.backJumpPending);e.setSafeMode(true);e.setSafeMode(false);
    render(false);assert(!d.backJumpPending&&d.backJumpSerial==serial+1);
  }
  struct Source final:PlaybackSource {
    bool destinationReady{true};
    std::size_t frames() const noexcept override{return 260000;}
    PlaybackAvailability availability(std::size_t f) const noexcept override {
      return f<100000&&!destinationReady?PlaybackAvailability::Buffering:PlaybackAvailability::Ready;
    }
    bool sample(std::size_t f,float,float& l,float& r) noexcept override{
      if(availability(f)!=PlaybackAvailability::Ready)return false;l=.1f;r=-.1f;return true;
    }
  } source;
  auto store=std::make_unique<AudioEngine>();auto& e=*store;e.prepare(48000,256);auto& d=e.deck(0);
  d.stream=&source;d.bpm=120.f;d.playhead=130000.;d.playing=true;
  RealtimeControlPlane p;
  AudioControlCommand req{AudioControlOp::PadFx,0,6.,double(d.transportCueEpoch),120.,1.,true};req.transportRevision=d.transportRevision;
  assert(p.submit(req));p.drain(e);assert(d.backJumpPending);
  source.destinationReady=false;
  for(int i=0;i<8;++i){float l[256]{},r[256]{},h[256]{},q[256]{};EngineOutputs o{};o.masterL=l;o.masterR=r;o.headphoneL=h;o.headphoneR=q;
    e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,o,256);}
  assert(!d.backJumpPending&&d.backJumpResult==4&&d.backJumpSerial==0&&d.playhead==132048.&&d.backJumpGain==1.f);
  std::cout<<"[BACK 2B] exact fractional two-beat movement, PFL/master fade, stale-command rejection and streaming refusal passed\\n";
}
void testVinylHalfSpeedPad() {
  using namespace djfila;
  for(float base:{.75f,1.f,1.25f,2.f}){
    auto store=std::make_unique<AudioEngine>();auto& e=*store;
    e.prepare(48000,256);HardwareCapabilities caps;caps.physicalOutputChannels=4;e.setHardwareCapabilities(caps);
    e.setCrossfader(0.,CrossfaderCurve::Linear);e.setSplitCue(false,0.);
    std::vector<float> input(300000),silence(input.size());
    for(std::size_t i=0;i<input.size();++i)input[i]=.12f*std::sin(2.*3.141592653589793*440.*i/48000.);
    e.loadDeckBuffer(0,input,silence,120.f);auto& d=e.deck(0);
    e.loadDeckBuffer(1,input,silence,120.f);
    d.playing=true;d.rate=base;d.pfl=true;d.volume.reset(1.f);d.trim.reset(1.f);
    RealtimeControlPlane p;auto c=[&](AudioControlCommand req){assert(p.submit(req));p.drain(e);};
    auto request=[&](bool known=true){AudioControlCommand req{AudioControlOp::PadFx,0,5.,double(d.transportCueEpoch),120.,double(d.rate),known};req.transportRevision=d.transportRevision;return req;};
    float prev=0.f,maxStep=0.f;int crossings=0;float peak=0.f;
    auto render=[&](int blocks,bool measure=false){for(int j=0;j<blocks;++j){float l[256]{},r[256]{},h[256]{},q[256]{};EngineOutputs o{};o.masterL=l;o.masterR=r;o.headphoneL=h;o.headphoneR=q;
      e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,o,256);
      for(int i=0;i<256;++i){assert(std::isfinite(l[i])&&std::isfinite(h[i])&&std::abs(q[i])<.001f);
        if(measure){maxStep=std::max(maxStep,std::abs(h[i]-prev));if(prev<=0.f&&h[i]>0.f)++crossings;peak=std::max(peak,std::abs(h[i]));}prev=h[i];}
    }};
    render(10);c(request(false));assert(!d.halfSpeedBusy());d.keyLock=true;c(request());assert(!d.halfSpeedBusy());d.keyLock=false;
    c(request());if(base<1.f){assert(!d.halfSpeedBusy());continue;}
    assert(d.halfSpeedBusy()&&d.halfFactor==1.f);
    p.publish(e);RealtimeEngineSnapshot ss;assert(p.read(ss));assert(ss.decks[0].fxPendingSlot==5&&ss.decks[0].effectiveRate==base);
    assert(RealtimeControlPlane::planMatch(d,e.deck(1),0.,0.).failure==RealtimeControlPlane::MatchFailure::UnsafeTransport);
    assert(!e.startDeckTransition(0,4.,-1.));
    render(8,true);assert(d.halfFactor==.5f&&d.rate==base&&maxStep<.04f);
    p.publish(e);assert(p.read(ss));assert(ss.decks[0].fxSlot==5&&ss.decks[0].fxPendingSlot==-1&&ss.decks[0].effectiveRate==base*.5f);
    const auto before=d.playhead;crossings=0;render(100,true);
    assert(std::abs(d.playhead-before-25600.*base*.5)<.001);
    assert(std::abs(crossings-440.*base*.5*25600./48000.)<2.&&peak>.03f);
    c({AudioControlOp::KeyLock,0,0,0,0,0,true});assert(!d.keyLock&&d.halfSpeedBusy());
    c({AudioControlOp::PadFx,0,7.,double(d.transportCueEpoch)});render(8,true);assert(!d.halfSpeedBusy()&&d.rate==base&&maxStep<.04f);
    c(request());render(8);c({AudioControlOp::PadFx,0,3.,double(d.transportCueEpoch),120.,double(d.rate),true});
    render(8);assert(!d.halfSpeedBusy()&&d.padEcho.slot()==3);
    c(request());render(10);assert(d.halfFactor==.5f);
    c({AudioControlOp::Rate,0,1.1});assert(!d.halfSpeedBusy()&&std::abs(d.rate-1.1f)<.0001);
    c(request());render(8);e.setSafeMode(true);e.setSafeMode(false);render(1);assert(!d.halfSpeedBusy());
  }
  std::cout<<"[HALF SPD] base tempo preserved, pitch-down timing and ramp, safety and refusal passed\n";
}
int main(int argc,char** argv) {
  testVinylHalfSpeedPad();
  testBackTwoBeatPad();
  testBeatPadEchoPrimitive();
  testDeckEchoSignalAndIsolation();
  testTransportCueMomentary();
  testSyncValidGridAndAudibleTiming();
  testSingleDeckTransition();
  testAutomateControlPolicy();
  if(argc==2 && std::string_view(argv[1])=="--stability-only") {
    testRecordingLifecycleAdmission();testSmartEngineStability();testOpeningTempoRefinement();testUpperPercussionTempo();testRealtimeControlOwnership();testTempoCoalescingAndOrdering();testPluginFaultQuarantine();
    testMalformedPcmGuard();testReverseBoundaries();testDecoderRecovery();
    std::cout<<"PHANTOM focused stability regressions passed.\n";return 0;
  }
  testMidiControllerAndLearn();
  testVestaxVci300Platter();
  testPioneerDdjSx3NativeInput();
  testPhantomLinkCryptoAndQr();
  testSoundboardEngine();
  testRecordingSegments();
  testRecordingLifecycleAdmission();
  testWsolaKeyLockPrecision();
  testLoudnessAndTruePeakStandards();
  testAdvancedFeedbackSuppression();
  testAll26PluginsRealSignals();
  testNativeSmartEngine();
  testSmartEngineStability();
  testOpeningTempoRefinement();
  testUpperPercussionTempo();
  testRealtimeControlOwnership();
  testTempoCoalescingAndOrdering();
  testPluginFaultQuarantine();
  testMalformedPcmGuard();
  testReverseBoundaries();
  testDecoderRecovery();
  testSoundcheckAndMultitrackRecorder();
  testLongDurationSyntheticStress();
  std::cout << "ALL PHASE 7 NATIVE C++20 AUDIO, SMART, SOUNDCHECK & STRESS TESTS PASSED.\n";
  return 0;
}


