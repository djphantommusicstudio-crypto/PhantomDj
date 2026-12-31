#pragma once

#include <QString>
#include <QVariantMap>
#include <QTemporaryDir>
#include <functional>

namespace djfila {
bool isMusicSourceUri(const QString& path);
int musicPermissionState(); // 0 not granted, 1 granted, 2 request pending
bool requestMusicPermission();
QString canonicalMusicUri(const QString& input);
QString beginAndroidMusicScan();
QVariantMap nextAndroidMusicBatch();
void endAndroidMusicScan();
void cancelAndroidMusicScan();
QVariantMap androidMusicTrackInfo(const QString& uri);

// A discovered track needs local random access for native decoder. Copy only
// when loading a deck, into a per-load temporary directory; metadata indexing
// never accesses file payload. Caller retains the directory for decoder life.
QString copyDiscoveredMusic(const QString& uri, const QString& name, QTemporaryDir& temporary,
                           const std::function<bool()>& cancelled, QString& error);
} // namespace djfila
