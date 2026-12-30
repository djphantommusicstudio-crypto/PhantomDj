#pragma once
#include <QString>
#include <QVariantMap>
#include <atomic>

namespace djfila {
struct Overview {
  QString detail, small, cover;
  QVariantMap profile;
  static Overview compute(const QString& path, size_t frames, const std::atomic_bool& cancel);
};
}
