#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace djfila {

struct AudioOutputCandidate {
  std::string id;
  std::string description;
};

enum class MobileOutputKind { Earpiece, Speaker, External, Other };

inline MobileOutputKind mobileOutputKind(std::string description) {
  std::transform(description.begin(),description.end(),description.begin(),
                 [](unsigned char c){return static_cast<char>(std::tolower(c));});
  auto contains=[&](std::string_view word){return description.find(word)!=std::string::npos;};
  if (contains("earpiece") || contains("ear piece")) return MobileOutputKind::Earpiece;
  if (contains("built in speaker") || contains("built-in speaker")) return MobileOutputKind::Speaker;
  if (contains("headset") || contains("headphone") || contains("bluetooth") ||
      contains("usb") || contains("hdmi") || contains("line analog") ||
      contains("line digital") || contains("dock") || contains("aux"))
    return MobileOutputKind::External;
  return MobileOutputKind::Other;
}

// Desktop follows the Qt default as before. Android 13+ supplies the actual
// USAGE_MEDIA device ID when known. Never automatically select an earpiece,
// since Qt 6.8's Android backend treats that as a telephone MODE_IN_CALL route.
// If Android identifies a route Qt cannot enumerate, don't leak audio to the
// built-in speaker; a single known external alternative is safe to try.
inline int defaultMediaOutputIndex(const std::vector<AudioOutputCandidate>& devices,
                                   std::string_view qtDefaultId,
                                   std::string_view mediaOutputId,bool android) {
  auto byId=[&](std::string_view id) {
    if (id.empty()) return -1;
    for (int i=0;i<static_cast<int>(devices.size());++i)
      if (devices[i].id==id) return i;
    return -1;
  };
  const int qt=byId(qtDefaultId);
  if (!android) return qt>=0 ? qt : devices.empty() ? -1 : 0;
  auto kind=[&](int i){return mobileOutputKind(devices[static_cast<std::size_t>(i)].description);};
  const int media=byId(mediaOutputId);
  if (media>=0 && kind(media)!=MobileOutputKind::Earpiece) return media;
  if (media<0 && !mediaOutputId.empty()) {
    if (qt>=0 && kind(qt)==MobileOutputKind::External) return qt;
    int external=-1;
    for (int i=0;i<static_cast<int>(devices.size());++i) {
      if (kind(i)!=MobileOutputKind::External) continue;
      if (external>=0) return -1;
      external=i;
    }
    return external;
  }
  if (qt>=0 && kind(qt)!=MobileOutputKind::Earpiece) return qt;
  for (int i=0;i<static_cast<int>(devices.size());++i)
    if (kind(i)==MobileOutputKind::External) return i;
  for (int i=0;i<static_cast<int>(devices.size());++i)
    if (kind(i)==MobileOutputKind::Speaker) return i;
  return -1;
}

} // namespace djfila
