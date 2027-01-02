#include "djfila/midi_controller.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

namespace djfila {

namespace {

uint64_t nowMs() {
  using namespace std::chrono;
  return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

std::string jsonEscape(const std::string& in) {
  std::string out;
  out.reserve(in.size() + 8);
  for (char c : in) {
    switch (c) {
      case '\\': out += "\\\\"; break;
      case '"':  out += "\\\""; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:   out.push_back(c); break;
    }
  }
  return out;
}

bool extractJsonString(const std::string& obj, const std::string& field, std::string& out) {
  const std::string needle = "\"" + field + "\"";
  std::size_t pos = obj.find(needle);
  if (pos == std::string::npos) return false;
  pos = obj.find(':', pos + needle.size());
  if (pos == std::string::npos) return false;
  pos = obj.find('"', pos + 1);
  if (pos == std::string::npos) return false;
  ++pos;
  std::string val;
  while (pos < obj.size()) {
    char c = obj[pos++];
    if (c == '\\' && pos < obj.size()) {
      char esc = obj[pos++];
      if (esc == 'n') val.push_back('\n');
      else if (esc == 't') val.push_back('\t');
      else val.push_back(esc);
      continue;
    }
    if (c == '"') {
      out = val;
      return true;
    }
    val.push_back(c);
  }
  return false;
}

bool extractJsonBool(const std::string& obj, const std::string& field, bool& out) {
  const std::string needle = "\"" + field + "\"";
  std::size_t pos = obj.find(needle);
  if (pos == std::string::npos) return false;
  pos = obj.find(':', pos + needle.size());
  if (pos == std::string::npos) return false;
  ++pos;
  while (pos < obj.size() && (obj[pos] == ' ' || obj[pos] == '\t')) ++pos;
  if (obj.compare(pos, 4, "true") == 0) { out = true; return true; }
  if (obj.compare(pos, 5, "false") == 0) { out = false; return true; }
  return false;
}

bool extractJsonFloat(const std::string& obj, const std::string& field, float& out) {
  const std::string needle = "\"" + field + "\"";
  std::size_t pos = obj.find(needle);
  if (pos == std::string::npos) return false;
  pos = obj.find(':', pos + needle.size());
  if (pos == std::string::npos) return false;
  ++pos;
  while (pos < obj.size() && (obj[pos] == ' ' || obj[pos] == '\t')) ++pos;
  char* endPtr = nullptr;
  const float v = std::strtof(obj.c_str() + pos, &endPtr);
  if (endPtr == obj.c_str() + pos) return false;
  out = v;
  return true;
}

} // namespace

struct MidiControllerManager::PlatformHandles {
#ifdef _WIN32
  HMIDIIN inHandle{nullptr};
  HMIDIOUT outHandle{nullptr};
  std::string inName;
  std::string outName;
  struct Packet { DWORD_PTR bytes{}, timestamp{}; };
  static constexpr unsigned kQueueSize=2048;
  std::array<Packet,kQueueSize> queue{};
  std::atomic<unsigned> write{0}, read{0};
  std::atomic<std::uint64_t> received{0}, dropped{0};
  std::uint64_t handledDrops{}; // application-thread owner only
  std::atomic<HMIDIIN> acceptedInput{nullptr};

  static void CALLBACK midiInProc(HMIDIIN handle, UINT msg, DWORD_PTR instance,
                                 DWORD_PTR bytes, DWORD_PTR timestamp) {
    // WinMM forbids calling multimedia APIs from its callback. Do not acquire
    // the mapping mutex, allocate strings, save profiles, or call QObject code
    // here: midiInStop/Close can wait for this callback to return.
    if ((msg!=MIM_DATA && msg!=MIM_MOREDATA && msg!=MIM_ERROR) || !instance) return;
    auto* self=reinterpret_cast<PlatformHandles*>(instance);
    if (self->acceptedInput.load(std::memory_order_acquire)!=handle) return;
    self->received.fetch_add(1,std::memory_order_relaxed);
    if(msg==MIM_ERROR){self->dropped.fetch_add(1,std::memory_order_release);return;}
    const auto w=self->write.load(std::memory_order_relaxed);
    const auto next=(w+1)%kQueueSize;
    if (next==self->read.load(std::memory_order_acquire)) {
      self->dropped.fetch_add(1,std::memory_order_release);
      return;
    }
    self->queue[w]={bytes,timestamp};
    self->write.store(next,std::memory_order_release);
  }

  void closeInput() {
    acceptedInput.store(nullptr,std::memory_order_release);
    if (inHandle) {
      midiInStop(inHandle);
      midiInClose(inHandle);
      inHandle=nullptr;
      inName.clear();
    }
    read.store(write.load(std::memory_order_acquire),std::memory_order_release);
  }
  bool pop(Packet& out) {
    const auto r=read.load(std::memory_order_relaxed);
    if (r==write.load(std::memory_order_acquire)) return false;
    out=queue[r];
    read.store((r+1)%kQueueSize,std::memory_order_release);
    return true;
  }
#else
  bool virtualInputOpen{false};
  bool virtualOutputOpen{false};
#endif
};

MidiControllerManager::MidiControllerManager()
  : handles_(new PlatformHandles()) {
  refreshDevices();
}

MidiControllerManager::~MidiControllerManager() {
  closeAllDevices();
  delete handles_;
  handles_ = nullptr;
}

bool MidiControllerManager::isVestaxVci300DeviceName(const std::string& name) {
  std::string key;
  for (unsigned char c:name) if (std::isalnum(c)) key.push_back(char(std::tolower(c)));
  // WinMM may prepend a numeric USB instance and append a port suffix.
  // Accept only explicit model tokens and known/truncated descriptor suffixes.
  const auto first=key.find_first_not_of("0123456789");
  if(first==std::string::npos)return false;
  key.erase(0,first);
  if(key.starts_with("vestax"))key.erase(0,6);
  if(!key.starts_with("vci300"))return false;
  key.erase(0,6);
  if(key.starts_with("mkii"))key.erase(0,4);
  if(key.starts_with("djcontroller"))key.erase(0,12);
  else if(key=="djcontrolle" || key=="djcontroll" || key=="djcontrol")return true;
  bool portSuffix=false;
  if(key.starts_with("midi")){key.erase(0,4);portSuffix=true;}
  if(key.starts_with("port")){key.erase(0,4);portSuffix=true;}
  if(key.empty())return true;
  if(key.find_first_not_of("0123456789")!=std::string::npos)return false;
  // A bare trailing digit would admit VCI-3000. Require that the digits
  // come from the explicit port suffix or a matching parenthesized instance.
  if(portSuffix)return true;
  const auto left=name.rfind('('),right=name.rfind(')');
  if(left==std::string::npos || right==std::string::npos || right<=left)return false;
  std::string instance;
  for(size_t x=left+1;x<right;++x)if(std::isdigit(static_cast<unsigned char>(name[x])))instance.push_back(name[x]);
  return key==instance;
}

bool MidiControllerManager::isPioneerDdjSx3DeviceName(const std::string& name) {
  std::string key;
  for (unsigned char c:name) if (std::isalnum(c)) key.push_back(char(std::tolower(c)));
  const auto first=key.find_first_not_of("0123456789");
  if(first==std::string::npos)return false;
  key.erase(0,first);
  if(key.starts_with("pioneerdj"))key.erase(0,9);
  else if(key.starts_with("pioneer"))key.erase(0,7);
  if(!key.starts_with("ddjsx3"))return false;
  key.erase(0,6);
  bool port=false;
  if(key.starts_with("midi")){key.erase(0,4);port=true;}
  if(key.starts_with("port")){key.erase(0,4);port=true;}
  if(key.empty())return true;
  if(key.find_first_not_of("0123456789")!=std::string::npos)return false;
  if(port)return true;
  const auto left=name.rfind('('),right=name.rfind(')');
  if(left==std::string::npos || right==std::string::npos || right<=left)return false;
  std::string instance;
  for(size_t x=left+1;x<right;++x)if(std::isdigit(static_cast<unsigned char>(name[x])))instance.push_back(name[x]);
  return key==instance;
}

int MidiControllerManager::preferredKnownInput(const std::vector<MidiDeviceInfo>& devices) {
  int found=-1;
  for(const auto& d:devices) {
    if(!d.isInput)continue;
    if(d.connected)return -1;
    if(isVestaxVci300DeviceName(d.name)||isPioneerDdjSx3DeviceName(d.name)) {
      if(found>=0)return -1;
      found=d.id;
    }
  }
  return found;
}

int MidiControllerManager::preferredVestaxVci300Input(const std::vector<MidiDeviceInfo>& devices) {
  int found=-1;
  for (const auto& d:devices) {
    if (!d.isInput) continue;
    if (d.connected) return -1; // never replace an open input
    if (isVestaxVci300DeviceName(d.name)) {
      if (found>=0) return -1; // ambiguous identical controllers
      found=d.id;
    }
  }
  return found;
}

bool MidiControllerManager::installVestaxVci300BasicIfEmpty(const std::string& deviceName) {
  if (!isVestaxVci300DeviceName(deviceName)) return false;
  std::lock_guard<std::mutex> lock(mu_);
  const bool factory=profileName_=="Vestax VCI-300 - Basic" && profileVendor_=="Vestax" && profileModel_=="VCI-300";
  if (!byKey_.empty() && !factory) return false;
  const auto oldSize=byKey_.size();
  resetVestaxJogLocked();
  profileName_="Vestax VCI-300 - Basic";
  profileVendor_="Vestax";
  profileModel_="VCI-300";
  learning_=false;learnTarget_.clear();
  // Factory MIDI data, independently mapped to PHANTOM's existing actions.
  // Reference: https://github.com/mixxxdj/mixxx/wiki/Vestax-Vci-300
  auto add=[&](uint8_t status,uint8_t number,std::string target,MidiControlType type) {
    const auto key=makeMidiKey(status,number);
    // Migrate old factory profiles additively, never overwrite Learn.
    if(!byKey_.contains(key) && ((status&0xf0)!=0x90 || !byKey_.contains(makeMidiKey(0x80,number))))
      byKey_.emplace(key,MidiMappingEntry{key,std::move(target),type,false,1.f,0,0});
  };
  using T=MidiControlType;
  add(0xb0,0x18,"mixer.crossfader",T::Fader);
  add(0xb0,0x19,"mixer.cueMix",T::Knob);
  for (int i=0;i<2;++i) {
    const std::string deck=i==0?"deckA.":"deckB.";
    const uint8_t volume=i==0?0x0c:0x12, eq=i==0?0x0f:0x15;
    const uint8_t play=i==0?0x25:0x38, sync=i==0?0x29:0x3c, pad=i==0?0x2a:0x3d;
    add(0xb0,volume,deck+"volume",T::Fader);
    add(0xb0,eq,deck+"eqHigh",T::Knob);
    add(0xb0,eq+1,deck+"eqMid",T::Knob);
    add(0xb0,eq+2,deck+"eqLow",T::Knob);
    add(0x90,play,deck+"play",T::Button);
    add(0x90,sync,deck+"sync",T::Button);
    add(0xb0,i==0?0x0e:0x14,deck+"trim",T::Knob);
    add(0x90,i==0?0x24:0x37,deck+"vciTransportCue",T::Button);
    add(0x90,i==0?0x26:0x39,deck+"vciKeyLock",T::Button);
    add(0x90,i==0?0x36:0x49,deck+"vciPfl",T::Button);
    add(0x90,i==0?0x33:0x46,deck+"vciLoop",T::Button);
    add(0x90,i==0?0x27:0x3a,deck+"vciBendDown",T::Button);
    add(0x90,i==0?0x28:0x3b,deck+"vciBendUp",T::Button);
    for(int j=0;j<3;++j) {
      add(0x90,pad+j,deck+"pad"+std::to_string(j+1),T::Pad);
      add(0x90,(i==0?0x2e:0x41)+j,deck+"vciLoopOut"+std::to_string(j+1),T::Button);
    }
  }
  return byKey_.size()!=oldSize;
}

std::uint64_t MidiControllerManager::receivedInputPackets() const noexcept {
#ifdef _WIN32
  return handles_->received.load(std::memory_order_relaxed);
#else
  return 0;
#endif
}
std::uint64_t MidiControllerManager::droppedInputPackets() const noexcept {
#ifdef _WIN32
  return handles_->dropped.load(std::memory_order_relaxed);
#else
  return 0;
#endif
}
std::string MidiControllerManager::inputError() const {
  std::lock_guard<std::mutex> lock(mu_);
  return inputError_;
}

std::string MidiControllerManager::makeMidiKey(uint8_t status, uint8_t data1) {
  const int channel = static_cast<int>(status & 0x0Fu) + 1;
  // Pitch bend has two value bytes, no controller number. Keep one learn key
  // regardless of the low 7 bits of the fader position.
  if ((status & 0xF0u)==0xE0u) data1=0;
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%x:%d:%u",
                static_cast<unsigned>(status), channel, static_cast<unsigned>(data1));
  return std::string(buf);
}

bool MidiControllerManager::parseMidiKey(const std::string& key, uint8_t& statusOut, uint8_t& data1Out) {
  unsigned st = 0, ch = 0, d1 = 0;
  if (std::sscanf(key.c_str(), "%x:%u:%u", &st, &ch, &d1) != 3) return false;
  if (st > 0xFFu || ch < 1u || ch > 16u || d1 > 127u) return false;
  statusOut = static_cast<uint8_t>(st);
  data1Out = static_cast<uint8_t>(d1);
  return true;
}

const char* MidiControllerManager::controlTypeName(MidiControlType t) noexcept {
  switch (t) {
    case MidiControlType::Button:   return "button";
    case MidiControlType::Fader:    return "fader";
    case MidiControlType::Knob:     return "knob";
    case MidiControlType::JogWheel: return "jog";
    case MidiControlType::Pad:      return "pad";
  }
  return "knob";
}

MidiControlType MidiControllerManager::parseControlType(const std::string& s) noexcept {
  if (s == "button") return MidiControlType::Button;
  if (s == "fader")  return MidiControlType::Fader;
  if (s == "jog")    return MidiControlType::JogWheel;
  if (s == "pad")    return MidiControlType::Pad;
  return MidiControlType::Knob;
}

void MidiControllerManager::refreshDevices() {
  std::lock_guard<std::mutex> lock(mu_);
  inputs_.clear();
  outputs_.clear();
#ifdef _WIN32
  UINT inputId=static_cast<UINT>(-1),outputId=static_cast<UINT>(-1);
  if (handles_->inHandle && midiInGetID(handles_->inHandle,&inputId)!=MMSYSERR_NOERROR)
    inputId=static_cast<UINT>(-1);
  if (handles_->outHandle && midiOutGetID(handles_->outHandle,&outputId)!=MMSYSERR_NOERROR)
    outputId=static_cast<UINT>(-1);
  const UINT numIn = midiInGetNumDevs();
  for (UINT i = 0; i < numIn; ++i) {
    MIDIINCAPSA caps{};
    if (midiInGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
      MidiDeviceInfo info;
      info.id = static_cast<int>(i);
      info.name = caps.szPname;
      info.isInput = true;
      info.connected = (handles_->inHandle != nullptr && inputId==i && handles_->inName == info.name);
      inputs_.push_back(std::move(info));
    }
  }
  const UINT numOut = midiOutGetNumDevs();
  for (UINT i = 0; i < numOut; ++i) {
    MIDIOUTCAPSA caps{};
    if (midiOutGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
      MidiDeviceInfo info;
      info.id = static_cast<int>(i);
      info.name = caps.szPname;
      info.isInput = false;
      info.connected = (handles_->outHandle != nullptr && outputId==i && handles_->outName == info.name);
      outputs_.push_back(std::move(info));
    }
  }
  if (handles_->inHandle && std::none_of(inputs_.begin(),inputs_.end(),[](const auto& d){return d.connected;})) {
    handles_->closeInput();
    resetVestaxJogLocked();
  }
  if (handles_->outHandle && std::none_of(outputs_.begin(),outputs_.end(),[](const auto& d){return d.connected;})) {
    midiOutClose(handles_->outHandle);
    handles_->outHandle=nullptr;
    handles_->outName.clear();
  }
#endif
}

bool MidiControllerManager::pollHardwareInput() {
#ifdef _WIN32
  // Called regularly by the owning application. Copy the packet/name under
  // the mutex, but invoke registered callbacks after releasing it.
  for (unsigned i=0;i<PlatformHandles::kQueueSize;++i) {
    PlatformHandles::Packet packet;
    std::string name;
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (!handles_->inHandle) break;
      const auto dropped=handles_->dropped.load(std::memory_order_acquire);
      if (dropped!=handles_->handledDrops) {
        handles_->handledDrops=dropped;
        // A lost MSB, LSB or touch release makes the entire queued gesture
        // suspect. Discard unread packets and rebaseline; caller releases
        // its owned gestures before processing any new packets.
        handles_->read.store(handles_->write.load(std::memory_order_acquire),std::memory_order_release);
        resetVestaxJogLocked();
        return true;
      }
      if (!handles_->pop(packet)) break;
      name=handles_->inName;
    }
    processIncomingMessage(static_cast<uint8_t>(packet.bytes & 0xFFu),
        static_cast<uint8_t>((packet.bytes >> 8) & 0x7Fu),
        static_cast<uint8_t>((packet.bytes >> 16) & 0x7Fu),
        name.empty() ? "winmm" : name,static_cast<uint64_t>(packet.timestamp));
  }
#endif
  return false;
}

std::vector<MidiDeviceInfo> MidiControllerManager::inputDevices() const {
  std::lock_guard<std::mutex> lock(mu_);
  return inputs_;
}

std::vector<MidiDeviceInfo> MidiControllerManager::outputDevices() const {
  std::lock_guard<std::mutex> lock(mu_);
  return outputs_;
}

bool MidiControllerManager::openInputDevice(int deviceId) {
  std::lock_guard<std::mutex> lock(mu_);
#ifdef _WIN32
  inputError_.clear();
  if (deviceId < 0 || static_cast<UINT>(deviceId) >= midiInGetNumDevs()) {
    inputError_="MIDI input is no longer available.";
    return false;
  }
  handles_->closeInput();
  handles_->received.store(0,std::memory_order_relaxed);
  handles_->dropped.store(0,std::memory_order_relaxed);
  handles_->handledDrops=0;
  resetVestaxJogLocked();
  for (auto& d : inputs_) d.connected=false;
  HMIDIIN h = nullptr;
  MMRESULT res = midiInOpen(&h, static_cast<UINT>(deviceId),
                                  reinterpret_cast<DWORD_PTR>(&PlatformHandles::midiInProc),
                                  reinterpret_cast<DWORD_PTR>(handles_),
                                  CALLBACK_FUNCTION | MIDI_IO_STATUS);
  if(res==MMSYSERR_INVALFLAG) {
    h=nullptr;
    res=midiInOpen(&h,static_cast<UINT>(deviceId),
        reinterpret_cast<DWORD_PTR>(&PlatformHandles::midiInProc),
        reinterpret_cast<DWORD_PTR>(handles_),CALLBACK_FUNCTION);
  }
  if (res != MMSYSERR_NOERROR || !h) {
    char error[MAXERRORLENGTH]{};
    midiInGetErrorTextA(res,error,MAXERRORLENGTH);
    inputError_=std::string("MIDI input open failed: ")+(error[0]?error:std::to_string(res));
    return false;
  }
  handles_->inHandle = h;
  MIDIINCAPSA caps{};
  if (midiInGetDevCapsA(static_cast<UINT>(deviceId), &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
    handles_->inName = caps.szPname;
  }
  handles_->acceptedInput.store(h,std::memory_order_release);
  const auto startResult=midiInStart(h);
  if (startResult!=MMSYSERR_NOERROR) {
    char error[MAXERRORLENGTH]{};
    midiInGetErrorTextA(startResult,error,MAXERRORLENGTH);
    inputError_=std::string("MIDI input start failed: ")+(error[0]?error:std::to_string(startResult));
    handles_->closeInput();
    return false;
  }
  for (auto& d : inputs_) d.connected = (d.id == deviceId);
  return true;
#else
  (void)deviceId;
  return false;
#endif
}

bool MidiControllerManager::openOutputDevice(int deviceId) {
  std::lock_guard<std::mutex> lock(mu_);
#ifdef _WIN32
  if (deviceId < 0 || static_cast<UINT>(deviceId) >= midiOutGetNumDevs()) return false;
  if (handles_->outHandle) {
    midiOutClose(handles_->outHandle);
    handles_->outHandle = nullptr;
    handles_->outName.clear();
  }
  for (auto& d : outputs_) d.connected=false;
  HMIDIOUT h = nullptr;
  const MMRESULT res = midiOutOpen(&h, static_cast<UINT>(deviceId), 0, 0, CALLBACK_NULL);
  if (res != MMSYSERR_NOERROR || !h) return false;
  handles_->outHandle = h;
  MIDIOUTCAPSA caps{};
  if (midiOutGetDevCapsA(static_cast<UINT>(deviceId), &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
    handles_->outName = caps.szPname;
  }
  for (auto& d : outputs_) d.connected = (d.id == deviceId);
  return true;
#else
  (void)deviceId;
  return false;
#endif
}

void MidiControllerManager::closeAllDevices() {
  std::lock_guard<std::mutex> lock(mu_);
  resetVestaxJogLocked();
#ifdef _WIN32
  handles_->closeInput();
  if (handles_->outHandle) {
    midiOutClose(handles_->outHandle);
    handles_->outHandle = nullptr;
    handles_->outName.clear();
  }
#endif
  for (auto& d : inputs_) d.connected = false;
  for (auto& d : outputs_) d.connected = false;
}

bool MidiControllerManager::hasOpenInput() const {
  std::lock_guard<std::mutex> lock(mu_);
#ifdef _WIN32
  return handles_->inHandle != nullptr;
#else
  return handles_->virtualInputOpen;
#endif
}

bool MidiControllerManager::hasOpenOutput() const {
  std::lock_guard<std::mutex> lock(mu_);
#ifdef _WIN32
  return handles_->outHandle != nullptr;
#else
  return handles_->virtualOutputOpen;
#endif
}

std::string MidiControllerManager::backendName() const {
#ifdef _WIN32
  return "Windows Multimedia MIDI (winmm)";
#else
  return "Portable MIDI Engine (no OS hardware driver bound)";
#endif
}

void MidiControllerManager::setControlCallback(ControlCallback cb) {
  std::lock_guard<std::mutex> lock(mu_);
  onControl_ = std::move(cb);
}

void MidiControllerManager::setMonitorCallback(MonitorCallback cb) {
  std::lock_guard<std::mutex> lock(mu_);
  onMonitor_ = std::move(cb);
}

void MidiControllerManager::setLearnCallback(LearnCallback cb) {
  std::lock_guard<std::mutex> lock(mu_);
  onLearn_ = std::move(cb);
}

void MidiControllerManager::setPlatformSendCallback(PlatformSendCallback cb) {
  std::lock_guard<std::mutex> lock(mu_);
  platformSend_ = std::move(cb);
}

void MidiControllerManager::startLearn(const std::string& targetAction, MidiControlType type) {
  std::lock_guard<std::mutex> lock(mu_);
  resetVestaxJogLocked();
  learning_ = !targetAction.empty();
  learnTarget_ = targetAction;
  learnType_ = type;
}

void MidiControllerManager::cancelLearn() {
  std::lock_guard<std::mutex> lock(mu_);
  learning_ = false;
  learnTarget_.clear();
}

bool MidiControllerManager::isLearning() const {
  std::lock_guard<std::mutex> lock(mu_);
  return learning_;
}

std::string MidiControllerManager::learnTarget() const {
  std::lock_guard<std::mutex> lock(mu_);
  return learnTarget_;
}

void MidiControllerManager::addOrUpdateMapping(const MidiMappingEntry& entry) {
  if (entry.midiKey.empty() || entry.target.empty()) return;
  std::lock_guard<std::mutex> lock(mu_);
  resetVestaxJogLocked();
  byKey_[entry.midiKey] = entry;
}

bool MidiControllerManager::removeMapping(const std::string& midiKey) {
  std::lock_guard<std::mutex> lock(mu_);
  resetVestaxJogLocked();
  return byKey_.erase(midiKey) > 0;
}

void MidiControllerManager::clearMappings() {
  std::lock_guard<std::mutex> lock(mu_);
  resetVestaxJogLocked();
  byKey_.clear();
}

std::vector<MidiMappingEntry> MidiControllerManager::mappings() const {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<MidiMappingEntry> out;
  out.reserve(byKey_.size());
  for (const auto& kv : byKey_) out.push_back(kv.second);
  std::sort(out.begin(), out.end(),
            [](const MidiMappingEntry& a, const MidiMappingEntry& b) { return a.midiKey < b.midiKey; });
  return out;
}

void MidiControllerManager::setProfileMetadata(const std::string& name, const std::string& vendor, const std::string& model) {
  std::lock_guard<std::mutex> lock(mu_);
  resetVestaxJogLocked();
  profileName_ = name;
  profileVendor_ = vendor;
  profileModel_ = model;
}

MidiProfile MidiControllerManager::activeProfile() const {
  MidiProfile p;
  std::lock_guard<std::mutex> lock(mu_);
  p.name = profileName_;
  p.vendor = profileVendor_;
  p.model = profileModel_;
  p.mappings.reserve(byKey_.size());
  for (const auto& kv : byKey_) p.mappings.push_back(kv.second);
  std::sort(p.mappings.begin(), p.mappings.end(),
            [](const MidiMappingEntry& a, const MidiMappingEntry& b) { return a.midiKey < b.midiKey; });
  return p;
}

std::string MidiControllerManager::exportProfileJson() const {
  const MidiProfile p = activeProfile();
  std::ostringstream oss;
  oss << "{\n"
      << "  \"format\": \"phantom-midi-profile-v1\",\n"
      << "  \"name\": \"" << jsonEscape(p.name) << "\",\n"
      << "  \"vendor\": \"" << jsonEscape(p.vendor) << "\",\n"
      << "  \"model\": \"" << jsonEscape(p.model) << "\",\n"
      << "  \"mappings\": [\n";
  for (std::size_t i = 0; i < p.mappings.size(); ++i) {
    const auto& m = p.mappings[i];
    oss << "    {\"midiKey\":\"" << jsonEscape(m.midiKey)
        << "\",\"target\":\"" << jsonEscape(m.target)
        << "\",\"type\":\"" << controlTypeName(m.type)
        << "\",\"invert\":" << (m.invert ? "true" : "false")
        << ",\"sensitivity\":" << m.sensitivity
        << ",\"ledOn\":" << static_cast<int>(m.ledOnVelocity)
        << ",\"ledOff\":" << static_cast<int>(m.ledOffVelocity)
        << "}" << (i + 1 < p.mappings.size() ? "," : "") << "\n";
  }
  oss << "  ]\n}\n";
  return oss.str();
}

int MidiControllerManager::importProfileJson(const std::string& json) {
  std::string name, vendor, model;
  std::vector<MidiMappingEntry> parsed;

  extractJsonString(json, "name", name);
  extractJsonString(json, "vendor", vendor);
  extractJsonString(json, "model", model);

  const std::size_t arrPos = json.find("\"mappings\"");
  if (arrPos != std::string::npos) {
    std::size_t pos = json.find('[', arrPos);
    const std::size_t endArr = json.find(']', pos == std::string::npos ? arrPos : pos);
    while (pos != std::string::npos && endArr != std::string::npos && pos < endArr) {
      const std::size_t objStart = json.find('{', pos);
      if (objStart == std::string::npos || objStart >= endArr) break;
      const std::size_t objEnd = json.find('}', objStart);
      if (objEnd == std::string::npos || objEnd > endArr) break;
      const std::string obj = json.substr(objStart, objEnd - objStart + 1);

      MidiMappingEntry e;
      std::string typeStr;
      if (extractJsonString(obj, "midiKey", e.midiKey) && extractJsonString(obj, "target", e.target)) {
        if (extractJsonString(obj, "type", typeStr)) e.type = parseControlType(typeStr);
        extractJsonBool(obj, "invert", e.invert);
        extractJsonFloat(obj, "sensitivity", e.sensitivity);
        float ledOn = 127.0f, ledOff = 0.0f;
        if (extractJsonFloat(obj, "ledOn", ledOn)) {
          e.ledOnVelocity = static_cast<uint8_t>(std::clamp(ledOn, 0.0f, 127.0f));
        }
        if (extractJsonFloat(obj, "ledOff", ledOff)) {
          e.ledOffVelocity = static_cast<uint8_t>(std::clamp(ledOff, 0.0f, 127.0f));
        }
        parsed.push_back(std::move(e));
      }
      pos = objEnd + 1;
    }
  }

  std::lock_guard<std::mutex> lock(mu_);
  if (!parsed.empty()) resetVestaxJogLocked();
  if (!name.empty()) profileName_ = name;
  if (!vendor.empty()) profileVendor_ = vendor;
  if (!model.empty()) profileModel_ = model;
  for (const auto& m : parsed) byKey_[m.midiKey] = m;
  return static_cast<int>(parsed.size());
}

bool MidiControllerManager::saveProfileToFile(const std::string& filePath) const {
  std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  const std::string json = exportProfileJson();
  out.write(json.data(), static_cast<std::streamsize>(json.size()));
  return out.good();
}

int MidiControllerManager::loadProfileFromFile(const std::string& filePath) {
  std::ifstream in(filePath, std::ios::binary);
  if (!in) return 0;
  std::ostringstream oss;
  oss << in.rdbuf();
  return importProfileJson(oss.str());
}

void MidiControllerManager::resetVestaxJogInput() {
  std::lock_guard<std::mutex> lock(mu_);
  resetVestaxJogLocked();
}

// VCI-300 sends an absolute cyclic 14-bit platter position in two CCs,
// not a 7-bit relative encoder. Its top sensor and mode button are notes.
// Hardware data: https://github.com/mixxxdj/mixxx/wiki/Vestax-Vci-300
// and Mixxx's VCI-300 controller documentation (1600 steps/revolution).
// Implementation is independent of that project's script and uses PHANTOM's
// own transport commands, without sending speculative LED messages.
bool MidiControllerManager::decodeVestaxControlsLocked(uint8_t status,uint8_t data1,uint8_t data2,
                                                  uint64_t time,MidiControlEvent& event) {
  constexpr uint8_t high[2]={0x1c,0x1d},low[2]={0x3c,0x3d};
  constexpr uint8_t touch[2]={0x53,0x54},mode[2]={0x2d,0x40};
  constexpr uint8_t pitchHigh[2]={0x0d,0x13},pitchLow[2]={0x2d,0x33};
  if(status!=0xb0 && status!=0x90 && status!=0x80) return false;
  for(int d=0;d<2;++d) {
    if(status==0xb0 && (data1==pitchHigh[d] || data1==pitchLow[d])) {
      // Unlike the platter, the physical slider is absolute (9 effective
      // bits). The low CC uses its two most significant value bits.
      if(byKey_.contains(makeMidiKey(0xb0,pitchHigh[d])) ||
         byKey_.contains(makeMidiKey(0xb0,pitchLow[d])))return false;
      auto& fader=vestaxJogs_[d];
      if(data1==pitchHigh[d]) {
        fader.pitchHigh=data2<=127?data2:-1;
        fader.pitchHighTime=time;
        return true;
      }
      const int highValue=fader.pitchHigh;
      if(highValue<0 || data2>127 || (data2&31) || time<fader.pitchHighTime)return true;
      // An unchanged high byte need not be retransmitted. Keep it for fine
      // steps until disconnect, reprofile, packet loss, or a new high byte.
      const int value=(highValue<<2)|(data2>>5);
      // The factory slider's midpoint is an exact neutral, with unequal
      // endpoint step counts (256 below, 255 above).
      const float signedSpeed=float(value-256)/float(value<=256?256:255);
      event.target=d==0?"deckA.vciTempo":"deckB.vciTempo";
      event.type=MidiControlType::Fader;event.normalizedValue=.5f*(1.f+signedSpeed);
      return true;
    }
    const bool isCc=status==0xb0;
    if(isCc ? (data1!=high[d] && data1!=low[d]) : (data1!=touch[d] && data1!=mode[d]))continue;
    // A custom mapping of any half, touch, or mode key owns that deck's
    // complete platter gesture. Never interpret half of a user's mapping.
    if(byKey_.contains(makeMidiKey(0xb0,high[d])) || byKey_.contains(makeMidiKey(0xb0,low[d])) ||
       byKey_.contains(makeMidiKey(0x90,touch[d])) || byKey_.contains(makeMidiKey(0x80,touch[d])) ||
       byKey_.contains(makeMidiKey(0x90,mode[d])) || byKey_.contains(makeMidiKey(0x80,mode[d]))) return false;
    auto& jog=vestaxJogs_[d];
    const char* prefix=d==0?"deckA.":"deckB.";
    if(data2>127) {
      jog.high=jog.position=-1;
      return true;
    }
    if(!isCc) {
      const bool pressed=status==0x90 && data2>0;
      if(data1==touch[d]) {
        if(jog.touched==pressed)return true;
        jog.touched=pressed;
        // Do not use a partial coordinate straddling a touch edge.
        if(jog.high>=0) jog.position=-1;
        jog.high=-1;
        if(jog.scratchMode) {
          event.target=std::string(prefix)+"vciTouch";
          event.type=MidiControlType::Button;event.pressed=pressed;
        }
      } else {
        const bool toggle=pressed && !jog.scratchButtonDown;
        jog.scratchButtonDown=pressed;
        if(toggle) {
          jog.scratchMode=!jog.scratchMode;
          if(jog.touched) {
            event.target=std::string(prefix)+"vciTouch";
            event.type=MidiControlType::Button;event.pressed=jog.scratchMode;
          }
        }
      }
      return true;
    }
    if(data1==high[d]) {
      // A second high byte without its low byte means an incomplete pair.
      if(jog.high>=0)jog.position=-1;
      jog.high=data2;jog.highTime=time;
      return true;
    }
    if(jog.high<0 || time<jog.highTime || time-jog.highTime>100) {
      jog.high=jog.position=-1;
      return true;
    }
    const int position=(jog.high<<7)|data2;
    jog.high=-1;
    const int previous=jog.position;
    const uint64_t previousTime=jog.positionTime;
    jog.position=position;jog.positionTime=time;
    if(previous<0)return true; // first coordinate (or after loss) is a baseline
    int delta=position-previous;
    if(delta>=8192)delta-=16384;
    else if(delta< -8192)delta+=16384;
    if(!delta || std::abs(delta)>512 || time<previousTime)return true;
    const bool scratch=jog.scratchMode && jog.touched;
    event.target=std::string(prefix)+(scratch?"vciScratch":"vciNudge");
    event.type=MidiControlType::JogWheel;event.pressed=true;
    event.relativeDelta=float(delta);
    // 1600 counts/revolution at 33 1/3 RPM = 8/9 counts/ms.
    // Bound both timer jitter and playback velocity; no discontinuous seek.
    const auto elapsed=time-previousTime;
    // Two independently delivered USB pairs can share one WinMM millisecond.
    // Reuse the previous measured interval rather than treating it as 1 ms.
    if(elapsed>0)jog.lastInterval=std::clamp<uint64_t>(elapsed,1,20);
    const auto dt=elapsed>0?jog.lastInterval:std::max<uint64_t>(2,jog.lastInterval);
    event.platterVelocity=std::clamp(float(delta)/(float(dt)*(8.f/9.f)),-4.f,4.f);
    return true;
  }
  return false;
}

// DDJ-SX3 official MIDI Message List v1.00, pages 1-5:
// https://downloads.support.alphatheta.com/software_info/dj-controllers/DDJ-SX3/DDJ-SX3_MIDI_Message_List_E1.pdf
// Built-in input map is separate from the persisted user map and Vestax.
// Only documented messages for supported functions are interpreted.
bool MidiControllerManager::decodePioneerSx3ControlsLocked(uint8_t status,uint8_t data1,uint8_t data2,
    uint64_t time,bool ignoreSavedVestax,MidiControlEvent& event) {
  const auto kind=status&0xf0;
  const int channel=status&0x0f;
  if(data1>127||data2>127)return true;
  auto overridden=[&](uint8_t st,uint8_t k) {
    if(ignoreSavedVestax)return false;
    return byKey_.contains(makeMidiKey(st,k)) ||
      ((st&0xf0)==0x90 && byKey_.contains(makeMidiKey(0x80 | (st&0x0f),k)));
  };
  const bool note=kind==0x90||kind==0x80;
  const bool pressed=kind==0x90&&data2>0;
  auto prefix=[](int d){return std::string("deck")+char('A'+d)+".";};
  auto emitNote=[&](int d,const std::string& action,MidiControlType type=MidiControlType::Button) {
    event.target=prefix(d)+action;event.type=type;event.pressed=pressed;
    event.normalizedValue=pressed?float(data2)/127.f:0.f;
  };
  auto fader=[&](int& msb,uint8_t high,const std::string& target,MidiControlType type) {
    if(overridden(status,high)||overridden(status,high+32))return false;
    if(data1==high) {msb=data2;return true;}
    if(msb<0)return true;
    const int value=(msb<<7)|data2;
    event.target=target;event.type=type;
    // Exact neutral for a physically centered 14-bit control.
    event.normalizedValue=value<=8192 ? float(value)/16384.f : .5f+.5f*float(value-8192)/8191.f;
    return true;
  };
  if(kind==0xb0&&channel==6&&(data1==0x1f||data1==0x3f))
    return fader(sx3CrossMsb_,0x1f,"mixer.crossfader",MidiControlType::Fader);
  if(note&&channel>=7&&channel<=10&&data1<8) {
    if(overridden(0x90|channel,data1))return false;
    emitNote(channel-7,"pad"+std::to_string(data1+1),MidiControlType::Pad);return true;
  }
  if(channel>=4)return false;
  auto& d=sx3_[channel];
  if(kind==0xb0) {
    constexpr uint8_t high[]={0x00,0x04,0x07,0x0b,0x0f,0x13};
    constexpr const char* targets[]={"vciTempo","trim","eqHigh","eqMid","eqLow","volume"};
    for(size_t i=0;i<6;++i)if(data1==high[i]||data1==high[i]+32)
      return fader(d.msb[i],high[i],prefix(channel)+targets[i],(i==0||i==5)?MidiControlType::Fader:MidiControlType::Knob);
  }
  const bool jogOverride=overridden(0xb0|channel,0x22)||overridden(0xb0|channel,0x23)||
      overridden(0xb0|channel,0x21)||overridden(0x90|channel,0x36)||overridden(0x90|channel,0x67)||overridden(0x90|channel,0x17);
  // SHIFT + SLIP is the SX3 vinyl mode toggle (official hardware diagram).
  // It is independent of a held touch and never starts a scratch implicitly.
  if(note&&data1==0x17) {
    if(jogOverride)return false;
    const bool toggle=pressed&&!d.vinylButtonDown;
    d.vinylButtonDown=pressed;
    if(toggle) {
      d.vinylMode=!d.vinylMode;
      if(!d.vinylMode&&d.touched) {
        d.touched=false;d.lastMotion=0;
        event.target=prefix(channel)+"vciTouch";event.type=MidiControlType::Button;event.pressed=false;
      }
    }
    return true;
  }
  if(note&&(data1==0x36||data1==0x67)) {
    if(jogOverride)return false;
    // SHIFT touch is not scratch initiation; accept its release if the
    // DJ pressed SHIFT while holding the platter.
    if(pressed&&(data1==0x67||!d.vinylMode))return true;
    if(d.touched==pressed)return true;
    d.touched=pressed;d.lastMotion=0;d.interval=8;
    emitNote(channel,"vciTouch");return true;
  }
  if(kind==0xb0&&(data1==0x21||data1==0x22||data1==0x23)) {
    if(jogOverride)return false;
    const int delta=int(data2)-64;
    if(!delta)return true;
    // Vinyl-off movement must not retain a previous vinyl touch hold.
    if(data1==0x23)d.vinylMode=false;
    else if(data1==0x22)d.vinylMode=true;
    if(data1==0x23&&d.touched) {
      d.touched=false;d.lastMotion=0;
      event.target=prefix(channel)+"vciTouch";event.type=MidiControlType::Button;event.pressed=false;
      return true;
    }
    if(d.lastMotion&&time<d.lastMotion)return true;
    if(d.lastMotion&&time>d.lastMotion)d.interval=std::clamp<uint64_t>(time-d.lastMotion,2,30);
    d.lastMotion=time;
    event.target=prefix(channel)+(d.touched&&data1==0x22?"vciScratch":"vciNudge");
    event.type=MidiControlType::JogWheel;event.pressed=true;
    event.relativeDelta=float(delta);
    // Relative count rate has no documented physical RPM conversion;
    // conservative bounded velocity until calibrated on the actual controller.
    event.platterVelocity=std::clamp(float(delta)*.25f*8.f/float(d.interval),-4.f,4.f);
    return true;
  }
  if(note&&data1==0x72) {
    if(overridden(0x90|channel,data1))return false;
    const int other=channel^2;
    // A deck-layer change also ends a held transport CUE or nudge on
    // the previous layer, even when the platter was never touched.
    if(pressed) {
      sx3_[other].touched=false;sx3_[other].lastMotion=0;
      event.target=prefix(other)+"vciTouch";event.type=MidiControlType::Button;event.pressed=false;
    }
    return true;
  }
  if(!note||overridden(0x90|channel,data1))return false;
  switch(data1) {
    case 0x0b:emitNote(channel,"play");return true;
    case 0x0c:emitNote(channel,"vciTransportCue");return true;
    case 0x5d:emitNote(channel,"sync");return true;
    case 0x1a:emitNote(channel,"vciKeyLock");return true;
    case 0x54:emitNote(channel,"vciPfl");return true;
    case 0x14:emitNote(channel,"vciLoop");return true;
    default:return false;
  }
}

void MidiControllerManager::processIncomingMessage(uint8_t status, uint8_t data1, uint8_t data2,
                                                   const std::string& deviceName,
                                                   uint64_t timestampMs) {
  const MidiMessage msg{status, data1, data2, timestampMs ? timestampMs : nowMs(), deviceName, false};
  const uint8_t msgType = status & 0xF0u;
  const bool isNoteOff = (msgType == 0x80u) || (msgType == 0x90u && data2 == 0);
  const bool channelMessage = msgType>=0x80u && msgType<=0xE0u;
  const std::string key = makeMidiKey(status, data1);

  MonitorCallback monCb;
  LearnCallback learnCb;
  ControlCallback ctrlCb;
  MidiMappingEntry learnedEntry;
  bool didLearn = false;
  MidiControlEvent ctrlEvent;
  bool emitCtrl = false;

  {
    std::lock_guard<std::mutex> lock(mu_);
    appendMonitorLocked(msg);
    monCb = onMonitor_;

    const bool namedVciProfile=profileName_=="Vestax VCI-300 - Basic" && profileVendor_=="Vestax" && profileModel_=="VCI-300";
    const bool sx3Device=isPioneerDdjSx3DeviceName(deviceName);
    const bool matchesProfile=!namedVciProfile || isVestaxVci300DeviceName(deviceName);
    if (matchesProfile && learning_ && channelMessage && !isNoteOff) {
      learnedEntry.midiKey = key;
      learnedEntry.target = learnTarget_;
      learnedEntry.type = learnType_;
      byKey_[key] = learnedEntry;
      learning_ = false;
      learnTarget_.clear();
      learnCb = onLearn_;
      didLearn = true;
    } else if ((matchesProfile||sx3Device) && !learning_ && channelMessage) {
      // Raw WinMM timestamps (including zero) are relative to the current
      // device open. Do not mix those with a wall-clock substitute.
#ifdef _WIN32
      const auto controlTime=timestampMs;
#else
      const auto controlTime=timestampMs?timestampMs:msg.timestampMs;
#endif
      if((sx3Device && decodePioneerSx3ControlsLocked(status,data1,data2,controlTime,namedVciProfile,ctrlEvent)) ||
         (isVestaxVci300DeviceName(deviceName) && decodeVestaxControlsLocked(status,data1,data2,controlTime,ctrlEvent))) {
        if(!ctrlEvent.target.empty()) {
          ctrlEvent.deviceName=deviceName;ctrlCb=onControl_;emitCtrl=true;
        }
      } else if(matchesProfile) {
      auto it = byKey_.find(key);
      if (it==byKey_.end() && msgType==0x80u)
        it=byKey_.find(makeMidiKey(static_cast<uint8_t>(0x90u | (status & 0x0Fu)),data1));
      if (it==byKey_.end() && msgType==0xE0u) {
        // Accept older profiles which captured a pitch-bend low byte as a key.
        char oldKey[32];
        std::snprintf(oldKey,sizeof(oldKey),"%x:%d:%u",static_cast<unsigned>(status),
            static_cast<int>(status & 0x0Fu)+1,static_cast<unsigned>(data1));
        it=byKey_.find(oldKey);
      }
      if (it != byKey_.end()) {
        const auto& m = it->second;
        ctrlEvent.target = m.target;
        ctrlEvent.type = m.type;
        ctrlEvent.deviceName = deviceName;

        float norm = msgType==0xE0u ? static_cast<float>((data2 << 7) | data1)/16383.f
                                   : static_cast<float>(data2)/127.f;
        if (m.invert) norm = 1.0f - norm;

        if (m.type == MidiControlType::JogWheel) {
          // Standard DJ controller relative jog encoding: 64-centered offset binary (65=+1, 63=-1)
          const int centered = static_cast<int>(data2) - 64;
          ctrlEvent.relativeDelta = static_cast<float>(centered) * m.sensitivity * (m.invert ? -1.0f : 1.0f);
          ctrlEvent.normalizedValue = norm;
          ctrlEvent.pressed = (centered != 0);
        } else if (m.type == MidiControlType::Button || m.type == MidiControlType::Pad) {
          ctrlEvent.pressed = !isNoteOff && (data2 > 0);
          ctrlEvent.normalizedValue = ctrlEvent.pressed ? norm : 0.0f;
        } else {
          ctrlEvent.normalizedValue = norm;
          ctrlEvent.pressed = (data2 > 0);
        }
        ctrlCb = onControl_;
        emitCtrl = true;
      }
      }
    }
  }

  if (monCb) monCb(msg);
  if (didLearn && learnCb) learnCb(learnedEntry);
  if (emitCtrl && ctrlCb) ctrlCb(ctrlEvent);
}

bool MidiControllerManager::sendLedFeedback(const std::string& targetAction, bool active) {
  uint8_t status = 0, data1 = 0, velocity = 0;
  {
    std::lock_guard<std::mutex> lock(mu_);
    // VCI-300 uses separate LED note numbers; the basic profile is input-only.
    if (profileName_=="Vestax VCI-300 - Basic" && profileVendor_=="Vestax" && profileModel_=="VCI-300") return false;
    bool found = false;
    for (const auto& kv : byKey_) {
      if (kv.second.target == targetAction) {
        if (parseMidiKey(kv.second.midiKey, status, data1)) {
          velocity = active ? kv.second.ledOnVelocity : kv.second.ledOffVelocity;
          found = true;
          break;
        }
      }
    }
    if (!found) return false;
  }
  return sendRawShortMessage(status, data1, velocity);
}

bool MidiControllerManager::sendRawShortMessage(uint8_t status, uint8_t data1, uint8_t data2) {
  bool sentToHardware = false;
  MonitorCallback monCb;
  MidiMessage msg{status, data1, data2, nowMs(), "midi-out", true};

#ifndef _WIN32
  // The Android Java port may close/error during a send. Never cross the
  // JNI/application boundary while holding the mapping mutex.
  PlatformSendCallback send;
  {
    std::lock_guard<std::mutex> lock(mu_);
    send=platformSend_;
  }
  if (send) {
    sentToHardware=send(status,data1,data2);
    msg.deviceName="platform-midi-out";
  }
#endif
  {
    std::lock_guard<std::mutex> lock(mu_);
#ifdef _WIN32
    if (handles_->outHandle) {
      const DWORD packed = static_cast<DWORD>(status)
                         | (static_cast<DWORD>(data1) << 8)
                         | (static_cast<DWORD>(data2) << 16);
      sentToHardware = (midiOutShortMsg(handles_->outHandle, packed) == MMSYSERR_NOERROR);
      msg.deviceName = handles_->outName.empty() ? "winmm-out" : handles_->outName;
    }
#endif
    appendMonitorLocked(msg);
    monCb = onMonitor_;
  }

  if (monCb) monCb(msg);
  return sentToHardware;
}

std::vector<MidiMessage> MidiControllerManager::recentMessages(std::size_t maxCount) const {
  std::lock_guard<std::mutex> lock(mu_);
  if (monitorLog_.size() <= maxCount) return monitorLog_;
  return std::vector<MidiMessage>(monitorLog_.end() - static_cast<std::ptrdiff_t>(maxCount), monitorLog_.end());
}

void MidiControllerManager::clearMonitorLog() {
  std::lock_guard<std::mutex> lock(mu_);
  monitorLog_.clear();
}

void MidiControllerManager::appendMonitorLocked(const MidiMessage& msg) {
  if (monitorLog_.size() >= kMaxMonitorLog) {
    monitorLog_.erase(monitorLog_.begin());
  }
  monitorLog_.push_back(msg);
}

} // namespace djfila
