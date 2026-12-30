#include "djfila/midi_controller.hpp"

#include <algorithm>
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
#else
  bool virtualInputOpen{false};
  bool virtualOutputOpen{false};
#endif
};

#ifdef _WIN32
static void CALLBACK winmmMidiInProc(HMIDIIN /*hMidiIn*/, UINT wMsg, DWORD_PTR dwInstance,
                                     DWORD_PTR dwParam1, DWORD_PTR dwParam2) {
  if (wMsg != MIM_DATA || dwInstance == 0) return;
  auto* mgr = reinterpret_cast<MidiControllerManager*>(dwInstance);
  const uint8_t status = static_cast<uint8_t>(dwParam1 & 0xFFu);
  const uint8_t data1  = static_cast<uint8_t>((dwParam1 >> 8) & 0x7Fu);
  const uint8_t data2  = static_cast<uint8_t>((dwParam1 >> 16) & 0x7Fu);
  mgr->processIncomingMessage(status, data1, data2, "winmm", static_cast<uint64_t>(dwParam2));
}
#endif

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
  const UINT numIn = midiInGetNumDevs();
  for (UINT i = 0; i < numIn; ++i) {
    MIDIINCAPSA caps{};
    if (midiInGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
      MidiDeviceInfo info;
      info.id = static_cast<int>(i);
      info.name = caps.szPname;
      info.isInput = true;
      info.connected = (handles_->inHandle != nullptr && handles_->inName == info.name);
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
      info.connected = (handles_->outHandle != nullptr && handles_->outName == info.name);
      outputs_.push_back(std::move(info));
    }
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
  if (handles_->inHandle) {
    midiInStop(handles_->inHandle);
    midiInClose(handles_->inHandle);
    handles_->inHandle = nullptr;
    handles_->inName.clear();
  }
  if (deviceId < 0 || static_cast<UINT>(deviceId) >= midiInGetNumDevs()) return false;
  HMIDIIN h = nullptr;
  const MMRESULT res = midiInOpen(&h, static_cast<UINT>(deviceId),
                                  reinterpret_cast<DWORD_PTR>(&winmmMidiInProc),
                                  reinterpret_cast<DWORD_PTR>(this),
                                  CALLBACK_FUNCTION);
  if (res != MMSYSERR_NOERROR || !h) return false;
  midiInStart(h);
  handles_->inHandle = h;
  MIDIINCAPSA caps{};
  if (midiInGetDevCapsA(static_cast<UINT>(deviceId), &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
    handles_->inName = caps.szPname;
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
  if (handles_->outHandle) {
    midiOutClose(handles_->outHandle);
    handles_->outHandle = nullptr;
    handles_->outName.clear();
  }
  if (deviceId < 0 || static_cast<UINT>(deviceId) >= midiOutGetNumDevs()) return false;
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
  if (handles_->inHandle) {
    midiInStop(handles_->inHandle);
    midiInClose(handles_->inHandle);
    handles_->inHandle = nullptr;
    handles_->inName.clear();
  }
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

    if (learning_) {
      learnedEntry.midiKey = key;
      learnedEntry.target = learnTarget_;
      learnedEntry.type = learnType_;
      byKey_[key] = learnedEntry;
      learning_ = false;
      learnTarget_.clear();
      learnCb = onLearn_;
      didLearn = true;
    } else {
      auto it = byKey_.find(key);
      if (it != byKey_.end()) {
        const auto& m = it->second;
        ctrlEvent.target = m.target;
        ctrlEvent.type = m.type;
        ctrlEvent.deviceName = deviceName;

        const uint8_t msgType = status & 0xF0u;
        const bool isNoteOff = (msgType == 0x80u) || (msgType == 0x90u && data2 == 0);
        float norm = static_cast<float>(data2) / 127.0f;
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
