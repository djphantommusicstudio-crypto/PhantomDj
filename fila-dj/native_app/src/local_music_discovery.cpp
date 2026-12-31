#include "local_music_discovery.hpp"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUrl>
#include <QStringList>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

namespace djfila {
namespace {
#ifdef Q_OS_ANDROID
constexpr auto bridge="org/filadj/studio/MusicDiscovery";
QString callString(const char* name) {
  return QJniObject::callStaticObjectMethod(bridge,name,"()Ljava/lang/String;").toString();
}
QString callWithString(const char* name,const QString& value) {
  const QJniObject argument=QJniObject::fromString(value);
  return QJniObject::callStaticObjectMethod(bridge,name,"(Ljava/lang/String;)Ljava/lang/String;",
                                             argument.object<jstring>()).toString();
}
#endif
}
bool isMusicSourceUri(const QString& path) {
  const QUrl uri(path);
  return uri.scheme()==QLatin1String("content") && uri.host()==QLatin1String("media") &&
      uri.path().split('/').contains(QStringLiteral("audio"));
}
int musicPermissionState() {
#ifdef Q_OS_ANDROID
  return QJniObject::callStaticMethod<jint>(bridge,"permissionState","()I");
#else
  return 0;
#endif
}
bool requestMusicPermission() {
#ifdef Q_OS_ANDROID
  return QJniObject::callStaticMethod<jboolean>(bridge,"requestPermission","()Z");
#else
  return false;
#endif
}
QString canonicalMusicUri(const QString& input) {
#ifdef Q_OS_ANDROID
  const QString result=callWithString("canonicalUri",input);
  return result.isEmpty()?input:result;
#else
  return input;
#endif
}
QString beginAndroidMusicScan() {
#ifdef Q_OS_ANDROID
  return callString("beginScan");
#else
  return QStringLiteral("Music discovery is available on Android only.");
#endif
}
QVariantMap nextAndroidMusicBatch() {
#ifdef Q_OS_ANDROID
  const auto response=QJniObject::callStaticObjectMethod(bridge,"nextBatch",
      "(I)Ljava/lang/String;",jint(128)).toString();
  auto result=QJsonDocument::fromJson(response.toUtf8()).toVariant().toMap();
  if (result.isEmpty()) result["error"]=QStringLiteral("Invalid Android music metadata response.");
  return result;
#else
  return {{"error",QStringLiteral("Android music discovery unavailable.")}};
#endif
}
void endAndroidMusicScan() {
#ifdef Q_OS_ANDROID
  QJniObject::callStaticMethod<void>(bridge,"endScan","()V");
#endif
}
void cancelAndroidMusicScan() {
#ifdef Q_OS_ANDROID
  QJniObject::callStaticMethod<void>(bridge,"cancelScan","()V");
#endif
}
QVariantMap androidMusicTrackInfo(const QString& uri) {
#ifdef Q_OS_ANDROID
  return QJsonDocument::fromJson(callWithString("trackInfo",uri).toUtf8()).toVariant().toMap();
#else
  Q_UNUSED(uri);
  return {};
#endif
}

QString copyDiscoveredMusic(const QString& uri, const QString& name, QTemporaryDir& temporary,
                           const std::function<bool()>& cancelled, QString& error) {
  error.clear();
  if (!temporary.isValid() || !isMusicSourceUri(uri)) {
    error=QStringLiteral("Unable to prepare a local playback snapshot.");
    return {};
  }
  if (musicPermissionState()!=1) {
    error=QStringLiteral("Music permission is required. Choose Find music or Import.");
    return {};
  }
  QString extension=QFileInfo(name).suffix().toLower();
  if (!QStringList{"wav","mp3","flac","aac","m4a","ogg","opus","aif","aiff"}.contains(extension))
    extension=QStringLiteral("audio");
  const QString target=temporary.filePath(QStringLiteral("track.")+extension);
  QFile source(uri);
  if (!source.open(QIODevice::ReadOnly)) {
    error=QStringLiteral("Music file unavailable. Refresh the library or import it manually.");
    return {};
  }
  QSaveFile output(target);
  output.setDirectWriteFallback(false);
  if (!output.open(QIODevice::WriteOnly)) {
    error=QStringLiteral("Unable to create playback snapshot. Check available storage.");
    return {};
  }
  constexpr qint64 limit=512LL*1024*1024;
  qint64 total=0;
  char block[65536];
  for (;;) {
    if (cancelled()) { output.cancelWriting(); return {}; }
    const qint64 n=source.read(block,sizeof(block));
    if (n<0) { error=QStringLiteral("Unable to read music file."); return {}; }
    if (n==0) break;
    total+=n;
    if (total>limit || output.write(block,n)!=n) {
      error=QStringLiteral("Music file exceeds the 512 MiB playback snapshot limit or storage is full.");
      return {};
    }
  }
  if (!total || !output.commit()) {
    error=QStringLiteral("Unable to finalize playback snapshot.");
    return {};
  }
  return target;
}
} // namespace djfila
