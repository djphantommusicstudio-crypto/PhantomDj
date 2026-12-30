#include "djfila/multitrack_recorder.hpp"
#include <array>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;

std::uint32_t read32(const std::array<unsigned char,44>& header, size_t offset) {
  std::uint32_t value=0;
  for (size_t i=0;i<4;++i) value |= std::uint32_t(header[offset+i])<<(8*i);
  return value;
}

void verify(const fs::path& file, std::uint64_t expectedBytes) {
  std::array<unsigned char,44> header{};
  std::ifstream input(file,std::ios::binary);
  input.read(reinterpret_cast<char*>(header.data()),header.size());
  if (!input || fs::file_size(file)!=expectedBytes+44 || read32(header,4)!=expectedBytes+36 ||
      read32(header,40)!=expectedBytes)
    throw std::runtime_error("RIFF header or payload size mismatch");
}

int main() {
  constexpr std::uint64_t limit=0xffff0000ULL;
  constexpr std::uint64_t totalBytes=(1ULL<<32)+65536;
  if (fs::space(".").available<totalBytes+(2ULL<<30)) return 2;
  auto directory=fs::path("rollover-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  if (!fs::create_directory(directory)) return 3;
  struct Cleanup { fs::path directory; ~Cleanup(){std::error_code ec;fs::remove_all(directory,ec);} } cleanup{directory};
  auto file=directory/"rollover.wav";
  djfila::MultitrackWavRecorder recorder;
  if (!recorder.start(48000,djfila::WavFormat::Float32,{{"master",file.string()}})) return 4;
  std::array<float,4096> samples;
  samples.fill(0.125f);
  for (std::uint64_t frames=0;frames<totalBytes/8;frames+=samples.size()) {
    while (recorder.active() && recorder.status().queuedFrames>24000)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (!recorder.active()) return 5;
    recorder.pushStemStereo(0,samples.data(),samples.data(),samples.size());
  }
  recorder.stop();
  auto status=recorder.status();
  if (status.diskWarning || status.droppedFrames || status.framesWritten!=totalBytes/8) return 6;
  verify(file,limit);
  verify(file.string()+".part1.wav",totalBytes-limit);
  std::cout<<"payloadBytes="<<totalBytes<<" firstSegment="<<limit<<" secondSegment="<<totalBytes-limit
           <<" frames="<<status.framesWritten<<" dropped="<<status.droppedFrames<<std::endl;
}
