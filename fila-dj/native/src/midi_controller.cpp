#include "djfila/midi_controller.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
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
  std::atomic<HMIDIIN> acceptedInput{nullptr};

  static void CALLBACK midiInProc(HMIDIIN handle, UINT msg, DWORD_PTR instance,
                                 DWORD_PTR bytes, DWORD_PTR timestamp) {
    // WinMM forbids calling multimedia APIs from its callback. Do not acquire
    // the mapping mutex, allocate strings, save profiles, or call QObject code
    // here: midiInStop/Close can wait for this callback to return.
    if (msg!=MIM_DATA || !instance) return;
    auto* self=reinterpret_cast<PlatformHandles*>(instance);
    if (self->acceptedInput.load(std::memory_order_acquire)!=handle) return;
    const auto w=self->write.load(std::memory_order_relaxed);
    const auto next=(w+1)%kQueueSize;
    if (next==self->read.load(std::memory_order_acquire)) return;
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
  if (handles_->inHandle && std::none_of(inputs_.begin(),inputs_.end(),[](const auto& d){return d.connected;}))
    handles_->closeInput();
  if (handles_->outHandle && std::none_of(outputs_.begin(),outputs_.end(),[](const auto& d){return d.connected;})) {
    midiOutClose(handles_->outHandle);
    handles_->outHandle=nullptr;
    handles_->outName.clear();
  }
#endif
}

void MidiControllerManager::pollHardwareInput() {
#ifdef _WIN32
  // Called regularly by the owning application. Copy the packet/name under
  // the mutex, but invoke registered callbacks after releasing it.
  for (unsigned i=0;i<PlatformHandles::kQueueSize;++i) {
    PlatformHandles::Packet packet;
    std::string name;
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (!handles_->inHandle || !handles_->pop(packet)) break;
      name=handles_->inName;
    }
    processIncomingMessage(static_cast<uint8_t>(packet.bytes & 0xFFu),
        static_cast<uint8_t>((packet.bytes >> 8) & 0x7Fu),
        static_cast<uint8_t>((packet.bytes >> 16) & 0x7Fu),
        name.empty() ? "winmm" : name,static_cast<uint64_t>(packet.timestamp));
  }
#endif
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
  if (deviceId < 0 || static_cast<UINT>(deviceId) >= midiInGetNumDevs()) return false;
  handles_->closeInput();
  for (auto& d : inputs_) d.connected=false;
  HMIDIIN h = nullptr;
  const MMRESULT res = midiInOpen(&h, static_cast<UINT>(deviceId),
                                  reinterpret_cast<DWORD_PTR>(&PlatformHandles::midiInProc),
                                  reinterpret_cast<DWORD_PTR>(handles_),
                                  CALLBACK_FUNCTION);
  if (res != MMSYSERR_NOERROR || !h) return false;
  handles_->inHandle = h;
  MIDIINCAPSA caps{};
  if (midiInGetDevCapsA(static_cast<UINT>(deviceId), &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
    handles_->inName = caps.szPname;
  }
  handles_->acceptedInput.store(h,std::memory_order_release);
  if (midiInStart(h)!=MMSYSERR_NOERROR) {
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
  byKey_[entry.midiKey] = entry;
}

bool MidiControllerManager::removeMapping(const std::string& midiKey) {
  std::lock_guard<std::mutex> lock(mu_);
  return byKey_.erase(midiKey) > 0;
}

void MidiControllerManager::clearMappings() {
  std::lock_guard<std::mutex> lock(mu_);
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

    if (learning_ && channelMessage && !isNoteOff) {
      learnedEntry.midiKey = key;
      learnedEntry.target = learnTarget_;
      learnedEntry.type = learnType_;
      byKey_[key] = learnedEntry;
      learning_ = false;
      learnTarget_.clear();
      learnCb = onLearn_;
      didLearn = true;
    } else if (!learning_ && channelMessage) {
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

  if (monCb) monCb(msg);
  if (didLearn && learnCb) learnCb(learnedEntry);
  if (emitCtrl && ctrlCb) ctrlCb(ctrlEvent);
}

bool MidiControllerManager::sendLedFeedback(const std::string& targetAction, bool active) {
  uint8_t status = 0, data1 = 0, velocity = 0;
  {
    std::lock_guard<std::mutex> lock(mu_);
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
