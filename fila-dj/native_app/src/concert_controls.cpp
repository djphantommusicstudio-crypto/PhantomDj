#include "studio_backend.hpp"
#include <cmath>
#include <limits>

namespace djfila {
namespace {
struct Parameter { const char* key; const char* label; float low,high,step; };
constexpr Parameter parameters[]={
  {"hpf","High pass (Hz)",40,240,1},{"low","Low (dB)",-18,6,0.5},
  {"mid","Mid (dB)",-18,6,0.5},{"high","High (dB)",-18,6,0.5},
  {"thresholdDb","Threshold (dB)",-70,0,0.5},{"ratio","Ratio",1.1f,20,0.1f},
  {"rangeDb","Range (dB)",-75,0,1},{"makeupDb","Makeup (dB)",-12,6,0.5},
  {"amount","Amount",0,1,0.01f},{"wet","Wet",0,1,0.01f},
  {"decay","Decay",0.1f,0.9f,0.01f},{"feedback","Feedback",0,0.7f,0.01f},
  {"timeMs","Delay (ms)",1,800,1},{"division","Beat division",0.125f,2,0.125f},
  {"rateHz","Rate (Hz)",0.05f,8,0.05f},{"semitones","Shift (semitones)",-12,12,1},
  {"semitones2","Second harmony",-12,12,1},{"strength","Correction",0,1,0.01f},
  {"speed","Tuning speed",0.02f,1,0.01f},{"drive","Drive",0,1,0.01f},
  {"sensitivity","Sensitivity",0,1,0.01f}
};
bool supported(IAudioPlugin* plugin,const Parameter& param) {
  if (!plugin || !std::isfinite(plugin->getParam(param.key,std::numeric_limits<float>::quiet_NaN()))) return false;
  auto id=plugin->info().id;
  std::string_view key=param.key;
  if (key=="division") return id=="tempo_delay";
  if (key=="timeMs") return id=="echo" || id=="doubler";
  if (key=="rateHz") return id=="chorus" || id=="flanger";
  if (key=="drive") return id=="megaphone" || id=="vocal_enhancer";
  return true;
}
}

QVariantList StudioBackend::pluginControls(int ch,int slot) {
  QVariantList rows;
  if (ch<0 || ch>=int(AudioEngine::kMaxMics) || slot<0) return rows;
  auto* plugin=engine_.mic(ch).rack.pluginAt(slot);
  for (auto& p:parameters) if (supported(plugin,p))
    rows.append(QVariantMap{{"key",p.key},{"label",p.label},{"lo",p.low},{"hi",p.high},
      {"step",p.step},{"current",plugin->getParam(p.key)}});
  return rows;
}

bool StudioBackend::editPlugin(int ch,int slot,const QString& key,double value) {
  if (ch<0 || ch>=int(AudioEngine::kMaxMics) || slot<0 || !std::isfinite(value)) return false;
  auto* plugin=engine_.mic(ch).rack.pluginAt(slot);
  for (auto& p:parameters) if (key==p.key && supported(plugin,p)) {
    // Lock-free atomic parameter store; filter-recomputing plugins apply on audio thread.
    plugin->setParam(p.key,std::clamp(float(value),p.low,p.high));
    return true;
  }
  return false;
}

QVariantMap StudioBackend::micMeters() {
  // Lock-free atomic telemetry snapshot: polling never stalls or mutes audio callback.
  const auto t=audioIo_.micTelemetry();
  return {{"input",t.input},{"output",t.output},{"clipped",t.clipped},{"muted",t.muted},
    {"feedbackHz",t.feedbackHz},{"voice",vocal_.voiced},{"pitch",vocal_.pitchHz},
    {"sibilance",vocal_.sibilance},{"noise",vocal_.noiseDb},
    {"gate",std::clamp(vocal_.noiseDb+8,-70.f,-24.f)}};
}
}
