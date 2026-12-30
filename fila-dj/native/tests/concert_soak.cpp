#include "djfila/audio_engine.hpp"
#include "djfila/multitrack_recorder.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <thread>
using namespace djfila;
using Clock=std::chrono::steady_clock;

// Opt-in wall clock test. No hardware, microphone permissions or speaker output.
int main() {
  namespace fs=std::filesystem;
  constexpr size_t n=256, rate=48000, blocks=3600*rate/n;
  const auto dir=fs::current_path()/("soak-"+std::to_string(Clock::now().time_since_epoch().count()));
  if (fs::space(fs::current_path()).available<3000000000ULL || !fs::create_directory(dir)) return 1;
  AudioEngine engine;
  engine.prepare(rate,n);
  engine.applyMicPreset(0,"Concert Vocals");
  engine.applyMicPreset(1,"Festival Hype");
  std::vector<float> loop(rate);
  for (size_t i=0;i<rate;++i) loop[i]=0.08f*std::sin(6.283185307*110*i/rate);
  for (int d=0;d<4;++d) {
    engine.loadDeckBuffer(d,loop,loop,124);
    engine.setDeckLoop(d,0,rate-1,true);
    engine.deck(d).playing=true;
  }
  std::array<float,n> left{},right{},ml{},mr{},vl{},vr{},a{},b{};
  const float* input[]={a.data(),b.data()};
  EngineOutputs out;
  out.masterL=left.data(); out.masterR=right.data();
  out.musicBusL=ml.data(); out.musicBusR=mr.data();
  out.micBusL=vl.data(); out.micBusR=vr.data();
  MultitrackWavRecorder recorder;
  std::vector<RecorderStemSpec> stems;
  for (std::string name:{"master","music","mic"}) stems.push_back({name,(dir/(name+".wav")).string()});
  if (!recorder.start(rate,WavFormat::Pcm16,stems)) return 2;
  size_t late=0,over=0;
  float peak=0,mic=0;
  auto start=Clock::now();
  for (size_t i=0;i<blocks;++i) {
    const auto deadline=start+std::chrono::nanoseconds((i+1)*n*1000000000ULL/rate);
    const auto t=Clock::now();
    for (size_t j=0;j<n;++j) {
      a[j]=0.05f*std::sin(6.283185307*223*((i*n+j)%rate)/rate);
      b[j]=0.04f*std::cos(6.283185307*337*((i*n+j)%rate)/rate);
    }
    engine.process(input,2,nullptr,nullptr,nullptr,nullptr,out,n);
    recorder.pushStemStereo(0,left.data(),right.data(),n);
    recorder.pushStemStereo(1,ml.data(),mr.data(),n);
    recorder.pushStemStereo(2,vl.data(),vr.data(),n);
    for (size_t j=0;j<n;++j) {
      if (!std::isfinite(left[j]) || !std::isfinite(right[j])) return 3;
      peak=std::max(peak,std::abs(left[j]));
      mic=std::max(mic,std::abs(vl[j]));
    }
    auto finish=Clock::now();
    late+=finish>deadline;
    over+=finish-t>std::chrono::nanoseconds(n*1000000000ULL/rate);
    if (!recorder.active()) return 4;
    std::this_thread::sleep_until(deadline);
    if ((i+1)%112500==0) std::cout<<"blocks="<<i+1<<" seconds="<<std::chrono::duration<double>(Clock::now()-start).count()
      <<" late="<<late<<" overBudget="<<over<<" masterPeak="<<peak<<" micPeak="<<mic<<" drops="<<recorder.status().droppedFrames<<std::endl;
  }
  recorder.stop();
  const auto status=recorder.status();
  bool ok=peak>0 && mic>0 && !status.diskWarning && !status.droppedFrames;
  for (const auto& stem:stems) {
    ok &= fs::file_size(stem.filePath)==44+blocks*n*4;
    fs::remove(stem.filePath);
  }
  fs::remove(dir);
  std::cout<<"recordingBytes="<<status.bytesWritten<<" verified="<<ok<<std::endl;
  return ok?0:5;
}
