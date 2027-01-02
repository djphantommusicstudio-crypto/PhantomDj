#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace djfila {

enum class MidiControlType : uint8_t {
  Button = 0,
  Fader = 1,
  Knob = 2,
  JogWheel = 3,
  Pad = 4
};

struct MidiDeviceInfo {
  int id{-1};
  std::string name;
  bool isInput{true};
  bool connected{false};
};

struct MidiMessage {
  uint8_t status{0};
  uint8_t data1{0};
  uint8_t data2{0};
  uint64_t timestampMs{0};
  std::string deviceName;
  bool outgoing{false};
};

struct MidiMappingEntry {
  std::string midiKey;     // Canonical key: "<hexStatus>:<channel1..16>:<data1>" (compatible with web/midi.js)
  std::string target;      // e.g. "deckA.play", "deckA.jog", "mixer.crossfader", "deckB.pad1", "talkover.toggle"
  MidiControlType type{MidiControlType::Knob};
  bool invert{false};
  float sensitivity{1.0f}; // Used for relative JogWheel / encoder scaling
  uint8_t ledOnVelocity{127};
  uint8_t ledOffVelocity{0};
};

struct MidiControlEvent {
  std::string target;
  MidiControlType type{MidiControlType::Knob};
  float normalizedValue{0.0f}; // 0..1 for Fader/Knob/Button/Pad
  float relativeDelta{0.0f};   // Signed delta for JogWheel
  bool pressed{false};         // True on button/pad press (data2 > 0)
  std::string deviceName;
  // Signed platter speed in units of normal 33 1/3 RPM playback.
  float platterVelocity{0.0f};
};

struct MidiProfile {
  std::string name{"Default Controller"};
  std::string vendor;
  std::string model;
  std::vector<MidiMappingEntry> mappings;
};

// Modular, cross-platform C++20 MIDI controller manager.
// Uses native Windows Multimedia MIDI API (winmm: midiInOpen / midiOutOpen) on WIN32,
// and exposes deterministic message injection for headless/Linux/automated testing.
class MidiControllerManager {
public:
  using ControlCallback = std::function<void(const MidiControlEvent&)>;
  using MonitorCallback = std::function<void(const MidiMessage&)>;
  using LearnCallback = std::function<void(const MidiMappingEntry&)>;
  using PlatformSendCallback = std::function<bool(uint8_t,uint8_t,uint8_t)>;

  MidiControllerManager();
  ~MidiControllerManager();

  MidiControllerManager(const MidiControllerManager&) = delete;
  MidiControllerManager& operator=(const MidiControllerManager&) = delete;

  static std::string makeMidiKey(uint8_t status, uint8_t data1);
  static bool parseMidiKey(const std::string& key, uint8_t& statusOut, uint8_t& data1Out);
  static const char* controlTypeName(MidiControlType t) noexcept;
  static MidiControlType parseControlType(const std::string& s) noexcept;

  // Hardware discovery & connection (Windows winmm on WIN32; safe no-op enumeration elsewhere)
  void refreshDevices();
  // Drain native callback packets on the application thread; WinMM callbacks
  // never invoke application code or take the controller mapping mutex.
  // True means packet loss forced a dropped-queue resync; release any held jogs.
  bool pollHardwareInput();
  std::vector<MidiDeviceInfo> inputDevices() const;
  std::vector<MidiDeviceInfo> outputDevices() const;
  bool openInputDevice(int deviceId);
  bool openOutputDevice(int deviceId);
  void closeAllDevices();
  bool hasOpenInput() const;
  bool hasOpenOutput() const;
  std::string backendName() const;
  std::uint64_t receivedInputPackets() const noexcept;
  std::uint64_t droppedInputPackets() const noexcept;
  std::string inputError() const;

  // Only the documented, identified hardware gets a factory profile.
  static bool isVestaxVci300DeviceName(const std::string& name);
  static bool isPioneerDdjSx3DeviceName(const std::string& name);
  static int preferredKnownInput(const std::vector<MidiDeviceInfo>& devices);
  static int preferredVestaxVci300Input(const std::vector<MidiDeviceInfo>& devices);
  bool installVestaxVci300BasicIfEmpty(const std::string& deviceName);
  void resetVestaxJogInput();

  // Callbacks
  void setControlCallback(ControlCallback cb);
  void setMonitorCallback(MonitorCallback cb);
  void setLearnCallback(LearnCallback cb);
  // For application-owned native transports (e.g. Android MidiManager/JNI).
  void setPlatformSendCallback(PlatformSendCallback cb);

  // MIDI Learn workflow
  void startLearn(const std::string& targetAction, MidiControlType type = MidiControlType::Knob);
  void cancelLearn();
  bool isLearning() const;
  std::string learnTarget() const;

  // Mapping management
  void addOrUpdateMapping(const MidiMappingEntry& entry);
  bool removeMapping(const std::string& midiKey);
  void clearMappings();
  std::vector<MidiMappingEntry> mappings() const;

  // Profile metadata & JSON import/export + local file storage
  void setProfileMetadata(const std::string& name, const std::string& vendor, const std::string& model);
  MidiProfile activeProfile() const;
  std::string exportProfileJson() const;
  int importProfileJson(const std::string& json);
  bool saveProfileToFile(const std::string& filePath) const;
  int loadProfileFromFile(const std::string& filePath);

  // Input processing (called by OS MIDI callback or directly in tests/simulations)
  void processIncomingMessage(uint8_t status, uint8_t data1, uint8_t data2,
                              const std::string& deviceName = "virtual",
                              uint64_t timestampMs = 0);

  // LED feedback output (sends short MIDI message to mapped note/CC if connected)
  bool sendLedFeedback(const std::string& targetAction, bool active);
  bool sendRawShortMessage(uint8_t status, uint8_t data1, uint8_t data2);

  // Monitoring log (bounded ring buffer, newest last)
  std::vector<MidiMessage> recentMessages(std::size_t maxCount = 64) const;
  void clearMonitorLog();

private:
  void appendMonitorLocked(const MidiMessage& msg);
  bool decodeVestaxControlsLocked(uint8_t status,uint8_t data1,uint8_t data2,
                             uint64_t timestampMs,MidiControlEvent& event);
  bool decodePioneerSx3ControlsLocked(uint8_t status,uint8_t data1,uint8_t data2,
                            uint64_t timestampMs,bool ignoreSavedVestax,MidiControlEvent& event);
  struct Sx3State {
    std::array<int,6> msb{{-1,-1,-1,-1,-1,-1}};
    bool touched{}, vinylMode{true}, vinylButtonDown{};
    uint64_t lastMotion{}, interval{8};
  };
  std::array<Sx3State,4> sx3_{};
  int sx3CrossMsb_{-1};
  struct VestaxJogState {
    int high{-1}, position{-1}, pitchHigh{-1};
    uint64_t highTime{}, positionTime{}, pitchHighTime{}, lastInterval{4};
    bool scratchMode{true}, touched{}, scratchButtonDown{};
  };
  std::array<VestaxJogState,2> vestaxJogs_{};
  void resetVestaxJogLocked() noexcept { vestaxJogs_={}; sx3_={}; sx3CrossMsb_=-1; }

  mutable std::mutex mu_;
  std::vector<MidiDeviceInfo> inputs_;
  std::vector<MidiDeviceInfo> outputs_;
  std::string profileName_{"Default Controller"};
  std::string profileVendor_;
  std::string profileModel_;
  std::string inputError_;
  std::unordered_map<std::string, MidiMappingEntry> byKey_;

  bool learning_{false};
  std::string learnTarget_;
  MidiControlType learnType_{MidiControlType::Knob};

  ControlCallback onControl_;
  MonitorCallback onMonitor_;
  LearnCallback onLearn_;
  PlatformSendCallback platformSend_;
  std::vector<MidiMessage> monitorLog_;
  static constexpr std::size_t kMaxMonitorLog = 256;

  struct PlatformHandles;
  PlatformHandles* handles_{nullptr};
};

} // namespace djfila
