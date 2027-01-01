#pragma once
#include <QString>
#include <QVariantMap>
#include <atomic>
#include <cstddef>

namespace djfila {
struct Overview {
  QString detail, small, cover;
  bool cancelled{}; // interruption by performance guard, not decode failure
  size_t coveredFrames{}; // actual decoded coverage on the requested 48k timeline
  QVariantMap profile;
  static Overview compute(const QString& path, size_t frames, const std::atomic_bool& cancel);
};
}

