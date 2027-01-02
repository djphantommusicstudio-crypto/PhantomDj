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

std::string normalizeDeviceKey(const std::string& name) {
  std::string key;
  key.reserve(name.size());
  for (unsigned char c : name) {
    if (std::isalnum(c)) key.push_back(static_cast<char>(std::tolower(c)));
  }
  return key;
}

int decodeRelativeJogDelta(uint8_t data2, MidiJogEncoding encoding) noexcept {
  switch (encoding) {
    case MidiJogEncoding::OffsetBinary64:
      return static_cast<int>(data2) - 64;
    case MidiJogEncoding::TwosComplement:
      return (data2 < 64) ? static_cast<int>(data2) : static_cast<int>(data2) - 128;
    case MidiJogEncoding::Auto:
    default:
      // Pioneer / Denon / Numark use 64-centered offset binary (65=+1, 63=-1).
      if (data2 >= 48 && data2 <= 80) return static_cast<int>(data2) - 64;
      // Traktor / Behringer / Akai / Reloop encoders often use 7-bit two's complement (1=+1, 127=-1).
      if (data2 >= 1 && data2 <= 32) return static_cast<int>(data2);
      if (data2 >= 96 && data2 <= 127) return static_cast<int>(data2) - 128;
      return static_cast<int>(data2) - 64;
  }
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
  const std::string key = normalizeDeviceKey(name);
  return key=="vci300djcontroller" || key=="vci300" || key=="vestaxvci300" ||
         key=="vci300mkii" || key=="vci300mkiidjcontroller" || key=="vestaxvci300mkii";
}

std::vector<MidiPresetInfo> MidiControllerManager::builtInPresets() {
  return {
    {
      "pioneer-ddj-sx3",
      "Pioneer DJ DDJ-SX3 / SX2 / 4-Deck",
      "Pioneer DJ",
      "DDJ-SX3",
      "4-deck Pioneer Serato/DDJ layout (DDJ-SX3, SX2, SX, 1000, FLX6, FLX10): 14-bit pitch/faders/EQ/filters, touch platters, loops, 8 pads/deck, LED feedback.",
      4
    },
    {
      "pioneer-ddj-2deck",
      "Pioneer DJ DDJ-400 / FLX4 / SB3 / SR2 (2-Deck)",
      "Pioneer DJ",
      "DDJ-2Deck",
      "2-deck Pioneer DDJ layout (DDJ-400, FLX4, SB2/SB3, SR/SR2, RB, REV1): 14-bit pitch/faders/EQ/filters, touch platters, loops, 8 pads/deck, LED feedback.",
      2
    },
    {
      "vestax-vci-300",
      "Vestax VCI-300 - Basic",
      "Vestax",
      "VCI-300",
      "Vestax VCI-300 / MKII with high-resolution platter touch/scratch/nudge, 9-bit pitch faders, mixer, play, sync, and hot cues.",
      2
    },
    {
      "generic-default",
      "Default Controller (Universal MIDI Learn)",
      "",
      "",
      "Clean profile for any USB-MIDI DJ controller (Numark, Denon, Hercules, Traktor, Reloop, Akai, Roland). Supports auto 14-bit Learn and Auto jog wheels.",
      4
    }
  };
}

std::string MidiControllerManager::detectPresetIdForDeviceName(const std::string& name) {
  if (isVestaxVci300DeviceName(name)) return "vestax-vci-300";
  const std::string key = normalizeDeviceKey(name);
  if (key.empty()) return {};
  // 4-deck Pioneer DJ / AlphaTheta controllers
  if (key.find("ddjsx3") != std::string::npos ||
      key.find("ddjsx2") != std::string::npos ||
      key.find("ddjsx") != std::string::npos ||
      key.find("ddj1000") != std::string::npos ||
      key.find("ddjflx10") != std::string::npos ||
      key.find("ddjflx6") != std::string::npos ||
      key.find("ddjrx") != std::string::npos ||
      key.find("ddjrz") != std::string::npos) {
    return "pioneer-ddj-sx3";
  }
  // 2-deck Pioneer DJ / AlphaTheta controllers
  if (key.find("ddjflx4") != std::string::npos ||
      key.find("ddj400") != std::string::npos ||
      key.find("ddjsb3") != std::string::npos ||
      key.find("ddjsb2") != std::string::npos ||
      key.find("ddjsb") != std::string::npos ||
      key.find("ddjsr2") != std::string::npos ||
      key.find("ddjsr") != std::string::npos ||
      key.find("ddjrb") != std::string::npos ||
      key.find("ddjrev1") != std::string::npos ||
      key.find("ddj200") != std::string::npos ||
      key.find("ddjrr") != std::string::npos) {
    return "pioneer-ddj-2deck";
  }
  return {};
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

int MidiControllerManager::preferredKnownControllerInput(const std::vector<MidiDeviceInfo>& devices) {
  int found = -1;
  for (const auto& d : devices) {
    if (!d.isInput) continue;
    if (d.connected) return -1; // never replace an open input
    if (!detectPresetIdForDeviceName(d.name).empty()) {
      if (found >= 0) return -1; // ambiguous multiple controllers attached
      found = d.id;
    }
  }
  return found;
}

bool MidiControllerManager::installBuiltInPresetLocked(const std::string& presetId, bool replaceExisting) {
  if (!replaceExisting && !byKey_.empty()) return false;
  using T = MidiControlType;
  using E = MidiJogEncoding;

  if (presetId == "generic-default") {
    resetVestaxJogLocked();
    byKey_.clear();
    profileName_ = "Default Controller";
    profileVendor_.clear();
    profileModel_.clear();
    learning_ = false;
    learnTarget_.clear();
    return true;
  }

  if (presetId == "vestax-vci-300") {
    resetVestaxJogLocked();
    byKey_.clear();
    profileName_ = "Vestax VCI-300 - Basic";
    profileVendor_ = "Vestax";
    profileModel_ = "VCI-300";
    learning_ = false;
    learnTarget_.clear();
    // Factory MIDI data, independently mapped to PHANTOM's existing actions.
    // Reference: https://github.com/mixxxdj/mixxx/wiki/Vestax-Vci-300
    auto add = [&](uint8_t status, uint8_t number, std::string target, T type) {
      const auto key = makeMidiKey(status, number);
      byKey_[key] = {key, std::move(target), type, false, 1.f, 0, 0, false, E::Auto};
    };
    add(0xb0, 0x18, "mixer.crossfader", T::Fader);
    for (int i = 0; i < 2; ++i) {
      const std::string deck = i == 0 ? "deckA." : "deckB.";
      const uint8_t volume = i == 0 ? 0x0c : 0x12, eq = i == 0 ? 0x0f : 0x15;
      const uint8_t play = i == 0 ? 0x25 : 0x38, sync = i == 0 ? 0x29 : 0x3c, pad = i == 0 ? 0x2a : 0x3d;
      add(0xb0, volume, deck + "volume", T::Fader);
      add(0xb0, eq, deck + "eqHigh", T::Knob);
      add(0xb0, eq + 1, deck + "eqMid", T::Knob);
      add(0xb0, eq + 2, deck + "eqLow", T::Knob);
      add(0x90, play, deck + "play", T::Button);
      add(0x90, sync, deck + "sync", T::Button);
      for (int j = 0; j < 3; ++j) add(0x90, pad + j, deck + "pad" + std::to_string(j + 1), T::Pad);
    }
    return true;
  }

  if (presetId == "pioneer-ddj-sx3" || presetId == "pioneer-ddj-2deck") {
    const bool fourDeck = (presetId == "pioneer-ddj-sx3");
    const int numDecks = fourDeck ? 4 : 2;
    resetVestaxJogLocked();
    byKey_.clear();
    profileName_ = fourDeck ? "Pioneer DJ DDJ-SX3 / SX2 / 4-Deck"
                            : "Pioneer DJ DDJ-400 / FLX4 / SB3 / SR2 (2-Deck)";
    profileVendor_ = "Pioneer DJ";
    profileModel_ = fourDeck ? "DDJ-SX3" : "DDJ-2Deck";
    learning_ = false;
    learnTarget_.clear();

    auto add = [&](uint8_t status, uint8_t number, std::string target, T type,
                   bool highRes = false, E jogEnc = E::Auto, uint8_t ledOn = 127) {
      const auto key = makeMidiKey(status, number);
      byKey_[key] = {key, std::move(target), type, false, 1.f, ledOn, 0, highRes, jogEnc};
    };

    // Pioneer DDJ Mixer channel (MIDI Ch 7 -> status 0xB6)
    add(0xB6, 0x1F, "mixer.crossfader", T::Fader, true);
    add(0xB6, 0x08, "mixer.master", T::Knob, true);

    static constexpr const char* kDeckPrefix[4] = {"deckA.", "deckB.", "deckC.", "deckD."};
    // Pioneer pads use alternating channels: Deck1=Ch8(0x97), Deck2=Ch10(0x99), Deck3=Ch12(0x9B), Deck4=Ch14(0x9D)
    static constexpr uint8_t kPadStatus[4] = {0x97, 0x99, 0x9B, 0x9D};
    static constexpr uint8_t kFilterCc[4] = {0x17, 0x18, 0x19, 0x1A};

    for (int d = 0; d < numDecks; ++d) {
      const std::string deck = kDeckPrefix[d];
      const uint8_t noteSt = static_cast<uint8_t>(0x90 + d);
      const uint8_t ccSt = static_cast<uint8_t>(0xB0 + d);

      // Transport & beat controls
      add(noteSt, 0x0B, deck + "play", T::Button);
      add(noteSt, 0x0C, deck + "cue", T::Button);
      add(noteSt, 0x58, deck + "sync", T::Button);
      add(noteSt, 0x1A, deck + "keyLock", T::Button);
      if (fourDeck) {
        add(noteSt, 0x14, deck + "loopToggle", T::Button);
        add(noteSt, 0x12, deck + "loopHalve", T::Button);
        add(noteSt, 0x13, deck + "loopDouble", T::Button);
      } else {
        add(noteSt, 0x4D, deck + "loopToggle", T::Button);
        add(noteSt, 0x51, deck + "loopHalve", T::Button);
        add(noteSt, 0x53, deck + "loopDouble", T::Button);
      }

      // Capacitive platter touch + 64-centered relative scratch / rim bend
      add(noteSt, 0x36, deck + "jogTouch", T::Button, false, E::Auto, 0);
      add(ccSt, 0x22, deck + "jogScratch", T::JogWheel, false, E::OffsetBinary64, 0);
      add(ccSt, 0x21, deck + "jogBend", T::JogWheel, false, E::OffsetBinary64, 0);
      add(ccSt, 0x23, deck + "jogBend", T::JogWheel, false, E::OffsetBinary64, 0);

      // 14-bit high-resolution pitch, channel fader, 3-band EQ, and channel filter
      add(ccSt, 0x00, deck + "tempo", T::Fader, true);
      add(ccSt, 0x13, deck + "volume", T::Fader, true);
      add(ccSt, 0x07, deck + "eqHigh", T::Knob, true);
      add(ccSt, 0x0B, deck + "eqMid", T::Knob, true);
      add(ccSt, 0x0F, deck + "eqLow", T::Knob, true);
      add(0xB6, kFilterCc[d], deck + "filter", T::Knob, true);

      // 8 Hot Cue Performance Pads per deck
      for (int p = 0; p < 8; ++p) {
        add(kPadStatus[d], static_cast<uint8_t>(p), deck + "pad" + std::to_string(p + 1), T::Pad);
      }
    }
    return true;
  }

  return false;
}

bool MidiControllerManager::installBuiltInPreset(const std::string& presetId, bool replaceExisting) {
  std::lock_guard<std::mutex> lock(mu_);
  return installBuiltInPresetLocked(presetId, replaceExisting);
}

bool MidiControllerManager::installRecognizedPresetIfEmpty(const std::string& deviceName) {
  const std::string presetId = detectPresetIdForDeviceName(deviceName);
  if (presetId.empty()) return false;
  std::lock_guard<std::mutex> lock(mu_);
  return installBuiltInPresetLocked(presetId, false);
}

bool MidiControllerManager::installVestaxVci300BasicIfEmpty(const std::string& deviceName) {
  if (!isVestaxVci300DeviceName(deviceName)) return false;
  std::lock_guard<std::mutex> lock(mu_);
  return installBuiltInPresetLocked("vestax-vci-300", false);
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

const char* MidiControllerManager::jogEncodingName(MidiJogEncoding e) noexcept {
  switch (e) {
    case MidiJogEncoding::Auto:           return "auto";
    case MidiJogEncoding::OffsetBinary64: return "offset64";
    case MidiJogEncoding::TwosComplement: return "twos";
  }
  return "auto";
}

MidiJogEncoding MidiControllerManager::parseJogEncoding(const std::string& s) noexcept {
  if (s == "offset64") return MidiJogEncoding::OffsetBinary64;
  if (s == "twos")     return MidiJogEncoding::TwosComplement;
  return MidiJogEncoding::Auto;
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

bool MidiControllerManager::setMappingInvert(const std::string& midiKey, bool invert) {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = byKey_.find(midiKey);
  if (it == byKey_.end()) return false;
  it->second.invert = invert;
  return true;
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
        << ",\"highRes14Bit\":" << (m.highRes14Bit ? "true" : "false")
        << ",\"jogEncoding\":\"" << jogEncodingName(m.jogEncoding)
        << "\"}" << (i + 1 < p.mappings.size() ? "," : "") << "\n";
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
      std::string jogEncStr;
      if (extractJsonString(obj, "midiKey", e.midiKey) && extractJsonString(obj, "target", e.target)) {
        if (extractJsonString(obj, "type", typeStr)) e.type = parseControlType(typeStr);
        extractJsonBool(obj, "invert", e.invert);
        extractJsonFloat(obj, "sensitivity", e.sensitivity);
        extractJsonBool(obj, "highRes14Bit", e.highRes14Bit);
        if (extractJsonString(obj, "jogEncoding", jogEncStr)) e.jogEncoding = parseJogEncoding(jogEncStr);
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
      const int highValue=fader.pitchHigh;fader.pitchHigh=-1;
      if(highValue<0 || data2>127 || (data2&31) || time<fader.pitchHighTime ||
         time-fader.pitchHighTime>100)return true;
      const int value=(highValue<<2)|(data2>>5);
      // The factory slider's midpoint is an exact neutral, with unequal
      // endpoint step counts (256 below, 255 above).
      const float signedSpeed=float(256-value)/float(value<=256?256:255);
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
    const auto dt=std::clamp<uint64_t>(time-previousTime,1,20);
    event.platterVelocity=std::clamp(float(delta)/(float(dt)*(8.f/9.f)),-4.f,4.f);
    return true;
  }
  return false;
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

    const uint64_t wallNow = msg.timestampMs;
    if (msgType == 0xB0u && data1 < 32u) {
      const uint16_t msbTag = static_cast<uint16_t>((static_cast<uint16_t>(status & 0x0Fu) << 8) | data1);
      recentMsbTime_[msbTag] = wallNow;
    }

    const bool namedVciProfile=profileName_=="Vestax VCI-300 - Basic" && profileVendor_=="Vestax" && profileModel_=="VCI-300";
    const bool matchesProfile=!namedVciProfile || isVestaxVci300DeviceName(deviceName);
    if (matchesProfile && learning_ && channelMessage && !isNoteOff) {
      std::string learnKey = key;
      bool autoHighRes = false;
      // If a 14-bit controller sends MSB (CC 0..31) followed immediately by LSB (CC 32..63),
      // prefer learning the MSB CC with highRes14Bit enabled instead of latching onto the noisy LSB.
      if (msgType == 0xB0u && data1 >= 32u && data1 < 64u &&
          (learnType_ == MidiControlType::Fader || learnType_ == MidiControlType::Knob)) {
        const uint8_t msbCc = static_cast<uint8_t>(data1 - 32u);
        const uint16_t msbTag = static_cast<uint16_t>((static_cast<uint16_t>(status & 0x0Fu) << 8) | msbCc);
        const auto msbIt = recentMsbTime_.find(msbTag);
        if (msbIt != recentMsbTime_.end() && wallNow >= msbIt->second && (wallNow - msbIt->second) <= 40u) {
          learnKey = makeMidiKey(status, msbCc);
          autoHighRes = true;
        }
      }
      learnedEntry.midiKey = learnKey;
      learnedEntry.target = learnTarget_;
      learnedEntry.type = learnType_;
      learnedEntry.highRes14Bit = autoHighRes;
      learnedEntry.jogEncoding = MidiJogEncoding::Auto;
      byKey_[learnKey] = learnedEntry;
      if (msgType == 0xB0u && data1 < 32u &&
          (learnType_ == MidiControlType::Fader || learnType_ == MidiControlType::Knob)) {
        lastLearned14Bit_ = {learnKey, status, data1, wallNow};
      } else {
        lastLearned14Bit_ = {};
      }
      learning_ = false;
      learnTarget_.clear();
      learnCb = onLearn_;
      didLearn = true;
    } else if (matchesProfile && !learning_ && channelMessage) {
      // Auto-upgrade a just-learned CC 0..31 mapping to 14-bit when its paired LSB (CC + 32) arrives immediately after.
      if (msgType == 0xB0u && data1 >= 32u && data1 < 64u &&
          !lastLearned14Bit_.midiKey.empty() &&
          status == lastLearned14Bit_.status &&
          data1 == static_cast<uint8_t>(lastLearned14Bit_.msbCc + 32u) &&
          wallNow >= lastLearned14Bit_.timestampMs &&
          (wallNow - lastLearned14Bit_.timestampMs) <= 40u) {
        auto upgraded = byKey_.find(lastLearned14Bit_.midiKey);
        if (upgraded != byKey_.end()) {
          upgraded->second.highRes14Bit = true;
          learnedEntry = upgraded->second;
          learnCb = onLearn_;
          didLearn = true;
        }
        lastLearned14Bit_ = {};
      }

      // Raw WinMM timestamps (including zero) are relative to the current
      // device open. Do not mix those with a wall-clock substitute.
#ifdef _WIN32
      const auto controlTime=timestampMs;
#else
      const auto controlTime=timestampMs?timestampMs:msg.timestampMs;
#endif
      if(namedVciProfile && decodeVestaxControlsLocked(status,data1,data2,controlTime,ctrlEvent)) {
        if(!ctrlEvent.target.empty()) {
          ctrlEvent.deviceName=deviceName;ctrlCb=onControl_;emitCtrl=true;
        }
      } else {
        // 14-bit CC LSB path (CC 32..63 paired with an existing highRes14Bit mapping on CC 0..31)
        bool handled14Bit = false;
        if (msgType == 0xB0u && data1 >= 32u && data1 < 64u) {
          const uint8_t msbCc = static_cast<uint8_t>(data1 - 32u);
          const auto msbIt = byKey_.find(makeMidiKey(status, msbCc));
          if (msbIt != byKey_.end() && msbIt->second.highRes14Bit &&
              (msbIt->second.type == MidiControlType::Fader || msbIt->second.type == MidiControlType::Knob)) {
            const uint16_t tag = static_cast<uint16_t>((static_cast<uint16_t>(status & 0x0Fu) << 8) | msbCc);
            auto& st14 = cc14State_[tag];
            if (st14.msb >= 0) {
              st14.lsb = data2;
              st14.seenLsb = true;
              st14.lastLsbTime = wallNow;
              const auto& m = msbIt->second;
              float norm = static_cast<float>((st14.msb << 7) | st14.lsb) / 16383.0f;
              if (m.invert) norm = 1.0f - norm;
              ctrlEvent.target = m.target;
              ctrlEvent.type = m.type;
              ctrlEvent.deviceName = deviceName;
              ctrlEvent.normalizedValue = norm;
              ctrlEvent.pressed = (st14.msb > 0 || st14.lsb > 0);
              ctrlCb = onControl_;
              emitCtrl = true;
            }
            handled14Bit = true;
          }
        }

        if (!handled14Bit) {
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
            // 14-bit CC MSB path: buffer MSB for incoming LSB; still emit immediately if 7-bit-only hardware.
            if (msgType == 0xB0u && data1 < 32u && m.highRes14Bit &&
                (m.type == MidiControlType::Fader || m.type == MidiControlType::Knob)) {
              const uint16_t tag = static_cast<uint16_t>((static_cast<uint16_t>(status & 0x0Fu) << 8) | data1);
              auto& st14 = cc14State_[tag];
              st14.msb = data2;
              st14.msbTime = wallNow;
              const bool expectLsb = st14.seenLsb && wallNow >= st14.lastLsbTime && (wallNow - st14.lastLsbTime) <= 200u;
              if (!expectLsb) {
                float norm = static_cast<float>(data2) / 127.0f;
                if (m.invert) norm = 1.0f - norm;
                ctrlEvent.target = m.target;
                ctrlEvent.type = m.type;
                ctrlEvent.deviceName = deviceName;
                ctrlEvent.normalizedValue = norm;
                ctrlEvent.pressed = (data2 > 0);
                ctrlCb = onControl_;
                emitCtrl = true;
              }
            } else {
              ctrlEvent.target = m.target;
              ctrlEvent.type = m.type;
              ctrlEvent.deviceName = deviceName;

              float norm = msgType==0xE0u ? static_cast<float>((data2 << 7) | data1)/16383.f
                                         : static_cast<float>(data2)/127.f;
              if (m.invert) norm = 1.0f - norm;

              if (m.type == MidiControlType::JogWheel) {
                const int delta = decodeRelativeJogDelta(data2, m.jogEncoding);
                ctrlEvent.relativeDelta = static_cast<float>(delta) * m.sensitivity * (m.invert ? -1.0f : 1.0f);
                ctrlEvent.normalizedValue = norm;
                ctrlEvent.pressed = (delta != 0);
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
        if (kv.second.ledOnVelocity == 0 && kv.second.ledOffVelocity == 0) continue;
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
