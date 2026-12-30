#include "studio_backend.hpp"

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace djfila {

namespace {

int parseDeckPrefix(const QString& target, QString& restOut) {
  if (target.startsWith(QLatin1String("deckA."))) { restOut = target.mid(6); return 0; }
  if (target.startsWith(QLatin1String("deckB."))) { restOut = target.mid(6); return 1; }
  if (target.startsWith(QLatin1String("deckC."))) { restOut = target.mid(6); return 2; }
  if (target.startsWith(QLatin1String("deckD."))) { restOut = target.mid(6); return 3; }
  return -1;
}

} // namespace

QString StudioBackend::midiProfilePath() const {
  QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
  dir.mkpath(QStringLiteral("."));
  return dir.filePath(QStringLiteral("phantom_midi_profile.json"));
}

void StudioBackend::initMidi() {
  const QString path = midiProfilePath();
  if (QFileInfo::exists(path)) {
    midi_.loadProfileFromFile(path.toStdString());
  }

  midi_.setControlCallback([this](const MidiControlEvent& ev) {
    // Dispatch onto Qt object thread so winmm/OS MIDI callbacks never touch QObject state unsafely
    QMetaObject::invokeMethod(this, [this, ev]() {
      handleMidiControl(ev);
    }, Qt::AutoConnection);
  });

  midi_.setLearnCallback([this](const MidiMappingEntry&) {
    midi_.saveProfileToFile(midiProfilePath().toStdString());
    QMetaObject::invokeMethod(this, [this]() {
      emit midiUpdated();
    }, Qt::AutoConnection);
  });

  midi_.setMonitorCallback([this](const MidiMessage&) {
    QMetaObject::invokeMethod(this, [this]() {
      emit midiUpdated();
    }, Qt::AutoConnection);
  });
}

void StudioBackend::handleMidiControl(const MidiControlEvent& ev) {
  const QString target = QString::fromStdString(ev.target);
  const double v = std::clamp(static_cast<double>(ev.normalizedValue), 0.0, 1.0);

  if (target == QLatin1String("mixer.crossfader")) {
    perform({{QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 0}, {QStringLiteral("value"), v}});
    return;
  }
  if (target == QLatin1String("mixer.master")) {
    perform({{QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 1}, {QStringLiteral("value"), v}});
    return;
  }
  if (target == QLatin1String("talkover.toggle")) {
    if (ev.pressed) {
      const bool next = !(engine_.currentTalkoverGain() < 0.99f);
      setTalkover(next, -32.0, -10.0, 12.0, 220.0, true, false);
      midi_.sendLedFeedback("talkover.toggle", next);
      emit concertUpdated();
    }
    return;
  }
  if (target == QLatin1String("mic.emergencyMute")) {
    if (ev.pressed) {
      setEmergencyMicMute(!emergencyMicMute());
      midi_.sendLedFeedback("mic.emergencyMute", emergencyMicMute());
    }
    return;
  }
  if (target == QLatin1String("safeMode.toggle")) {
    if (ev.pressed) {
      setSafeMode(!safeMode());
      midi_.sendLedFeedback("safeMode.toggle", safeMode());
    }
    return;
  }

  QString action;
  const int deck = parseDeckPrefix(target, action);
  if (deck < 0 || deck >= 4) return;

  if (action == QLatin1String("play")) {
    if (ev.pressed) {
      const bool nowPlaying = !state(deck).value(QStringLiteral("playing")).toBool();
      perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("play")}, {QStringLiteral("value"), nowPlaying ? 1 : 0}});
      midi_.sendLedFeedback(ev.target, nowPlaying);
    }
    return;
  }
  if (action == QLatin1String("cue")) {
    perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("cue")}, {QStringLiteral("value"), ev.pressed ? 1 : 0}});
    midi_.sendLedFeedback(ev.target, ev.pressed);
    return;
  }
  if (action == QLatin1String("sync")) {
    if (ev.pressed) {
      perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("sync")}, {QStringLiteral("value"), 1}});
      midi_.sendLedFeedback(ev.target, true);
    }
    return;
  }
  if (action == QLatin1String("jog")) {
    const double vel = std::clamp(static_cast<double>(ev.relativeDelta) * 0.25, -4.0, 4.0);
    if (std::abs(vel) > 1e-4) {
      perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("wheel")},
               {QStringLiteral("drag"), true}, {QStringLiteral("bend"), vel}});
      perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("wheel")},
               {QStringLiteral("drag"), false}, {QStringLiteral("bend"), 0.0}});
    }
    return;
  }
  if (action == QLatin1String("volume")) {
    perform({{QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 2 + deck * 4}, {QStringLiteral("value"), v}});
    return;
  }
  if (action == QLatin1String("eqLow")) {
    perform({{QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 2 + deck * 4 + 1}, {QStringLiteral("value"), v * 2.0}});
    return;
  }
  if (action == QLatin1String("eqMid")) {
    perform({{QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 2 + deck * 4 + 2}, {QStringLiteral("value"), v * 2.0}});
    return;
  }
  if (action == QLatin1String("eqHigh")) {
    perform({{QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 2 + deck * 4 + 3}, {QStringLiteral("value"), v * 2.0}});
    return;
  }
  if (action == QLatin1String("filter")) {
    perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("filter")}, {QStringLiteral("value"), (v * 2.0) - 1.0}});
    return;
  }
  if (action == QLatin1String("tempo")) {
    // Map 0..1 fader to -8%..+8% pitch/tempo range (0.92..1.08)
    perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("rate")}, {QStringLiteral("value"), 0.92 + v * 0.16}});
    return;
  }
  if (action.startsWith(QLatin1String("pad")) && ev.pressed) {
    bool ok = false;
    const int padNum = action.mid(3).toInt(&ok);
    if (ok && padNum >= 1 && padNum <= 8) {
      perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("pad")}, {QStringLiteral("k"), padNum - 1}});
      midi_.sendLedFeedback(ev.target, true);
    }
  }
}

QVariantMap StudioBackend::midiStatus() const {
  QVariantList ins, outs;
  for (const auto& d : midi_.inputDevices()) {
    ins.append(QVariantMap{
      {QStringLiteral("id"), d.id},
      {QStringLiteral("name"), QString::fromStdString(d.name)},
      {QStringLiteral("connected"), d.connected}
    });
  }
  for (const auto& d : midi_.outputDevices()) {
    outs.append(QVariantMap{
      {QStringLiteral("id"), d.id},
      {QStringLiteral("name"), QString::fromStdString(d.name)},
      {QStringLiteral("connected"), d.connected}
    });
  }
  const auto prof = midi_.activeProfile();
  return QVariantMap{
    {QStringLiteral("backend"), QString::fromStdString(midi_.backendName())},
    {QStringLiteral("inputs"), ins},
    {QStringLiteral("outputs"), outs},
    {QStringLiteral("inputConnected"), midi_.hasOpenInput()},
    {QStringLiteral("outputConnected"), midi_.hasOpenOutput()},
    {QStringLiteral("learning"), midi_.isLearning()},
    {QStringLiteral("learnTarget"), QString::fromStdString(midi_.learnTarget())},
    {QStringLiteral("mappingCount"), static_cast<int>(prof.mappings.size())},
    {QStringLiteral("profileName"), QString::fromStdString(prof.name)}
  };
}

void StudioBackend::refreshMidiDevices() {
  midi_.refreshDevices();
  emit midiUpdated();
}

bool StudioBackend::connectMidiInput(int deviceId) {
  const bool ok = midi_.openInputDevice(deviceId);
  emit midiUpdated();
  return ok;
}

bool StudioBackend::connectMidiOutput(int deviceId) {
  const bool ok = midi_.openOutputDevice(deviceId);
  emit midiUpdated();
  return ok;
}

void StudioBackend::disconnectMidi() {
  midi_.closeAllDevices();
  emit midiUpdated();
}

void StudioBackend::startMidiLearn(const QString& target, const QString& type) {
  midi_.startLearn(target.toStdString(), MidiControllerManager::parseControlType(type.toStdString()));
  emit midiUpdated();
}

void StudioBackend::cancelMidiLearn() {
  midi_.cancelLearn();
  emit midiUpdated();
}

QVariantList StudioBackend::midiMappings() const {
  QVariantList out;
  for (const auto& m : midi_.mappings()) {
    out.append(QVariantMap{
      {QStringLiteral("midiKey"), QString::fromStdString(m.midiKey)},
      {QStringLiteral("target"), QString::fromStdString(m.target)},
      {QStringLiteral("type"), QString::fromLatin1(MidiControllerManager::controlTypeName(m.type))},
      {QStringLiteral("invert"), m.invert},
      {QStringLiteral("sensitivity"), static_cast<double>(m.sensitivity)}
    });
  }
  return out;
}

bool StudioBackend::removeMidiMapping(const QString& midiKey) {
  const bool removed = midi_.removeMapping(midiKey.toStdString());
  if (removed) {
    midi_.saveProfileToFile(midiProfilePath().toStdString());
    emit midiUpdated();
  }
  return removed;
}

void StudioBackend::clearMidiMappings() {
  midi_.clearMappings();
  midi_.saveProfileToFile(midiProfilePath().toStdString());
  emit midiUpdated();
}

QString StudioBackend::exportMidiProfile() const {
  return QString::fromStdString(midi_.exportProfileJson());
}

int StudioBackend::importMidiProfile(const QString& json) {
  const int count = midi_.importProfileJson(json.toStdString());
  if (count > 0) {
    midi_.saveProfileToFile(midiProfilePath().toStdString());
    emit midiUpdated();
  }
  return count;
}

bool StudioBackend::saveMidiProfileFile(const QUrl& url) const {
  const QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
  return !path.isEmpty() && midi_.saveProfileToFile(path.toStdString());
}

int StudioBackend::loadMidiProfileFile(const QUrl& url) {
  const QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
  if (path.isEmpty()) return 0;
  const int count = midi_.loadProfileFromFile(path.toStdString());
  if (count > 0) {
    midi_.saveProfileToFile(midiProfilePath().toStdString());
    emit midiUpdated();
  }
  return count;
}

bool StudioBackend::sendMidiLed(const QString& target, bool active) {
  return midi_.sendLedFeedback(target.toStdString(), active);
}

QVariantList StudioBackend::midiMonitorLog() const {
  QVariantList out;
  for (const auto& m : midi_.recentMessages(40)) {
    out.append(QVariantMap{
      {QStringLiteral("status"), static_cast<int>(m.status)},
      {QStringLiteral("data1"), static_cast<int>(m.data1)},
      {QStringLiteral("data2"), static_cast<int>(m.data2)},
      {QStringLiteral("key"), QString::fromStdString(MidiControllerManager::makeMidiKey(m.status, m.data1))},
      {QStringLiteral("device"), QString::fromStdString(m.deviceName)},
      {QStringLiteral("outgoing"), m.outgoing}
    });
  }
  return out;
}

void StudioBackend::clearMidiMonitor() {
  midi_.clearMonitorLog();
  emit midiUpdated();
}

void StudioBackend::injectMidiMessage(int status, int data1, int data2, const QString& deviceName) {
  midi_.processIncomingMessage(
      static_cast<uint8_t>(status & 0xFF),
      static_cast<uint8_t>(data1 & 0x7F),
      static_cast<uint8_t>(data2 & 0x7F),
      deviceName.toStdString());
}

} // namespace djfila
