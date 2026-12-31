#include "studio_backend.hpp"
#include "android_saf.hpp"
#include "local_music_discovery.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QStandardPaths>
#include <QThread>
#include <QDateTime>
#include <utility>
#include <memory>

namespace djfila {
namespace {
bool supportedFile(const QFileInfo& file) {
  static const QSet<QString> extensions{"wav","mp3","flac","aac","m4a","ogg","opus","aif","aiff"};
  return file.isFile() && file.isReadable() && !file.isSymLink() &&
      extensions.contains(file.suffix().toLower());
}
bool withinRoot(const QString& path,const QString& root) {
  if (path.startsWith("content://")) return false;
  const auto relative=QDir(root).relativeFilePath(path);
  return relative!=".." && !relative.startsWith("../") && !QDir::isAbsolutePath(relative);
}
QString sourceKey(const QVariantMap& row) {
  const QString identity=row.value("sourceIdentity").toString();
  return identity.isEmpty() ? row.value("sourceUri").toString() : identity;
}
} // namespace

QUrl StudioBackend::musicFolder() const {
  const QString path=QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
  return path.isEmpty()?QUrl():QUrl::fromLocalFile(path);
}
bool StudioBackend::libraryHasRoots() const {
  return !settings_.value("library/discoveryRoots").toStringList().isEmpty();
}
void StudioBackend::scanFolder(const QUrl& url) {
  if (PlatformAudioSession::isAndroidPlatform() || !url.isLocalFile()) {
    emit problem(QStringLiteral("Choose Find music or import a file on Android."));
    return;
  }
  const QFileInfo dir(url.toLocalFile());
  const QString root=dir.canonicalFilePath();
  if (root.isEmpty() || !dir.isDir() || !dir.isReadable()) {
    emit problem(QStringLiteral("Selected music folder is unavailable."));
    return;
  }
  QStringList roots=settings_.value("library/discoveryRoots").toStringList();
  if (!roots.contains(root)) {
    roots.append(root);
    settings_.setValue("library/discoveryRoots",roots);
  }
  startLibraryScan({root},false);
}
void StudioBackend::rescanMusic() {
  if (PlatformAudioSession::isAndroidPlatform()) { discoverMusic(); return; }
  const auto roots=settings_.value("library/discoveryRoots").toStringList();
  if (roots.isEmpty()) { emit problem(QStringLiteral("Choose a music folder first.")); return; }
  startLibraryScan(roots,false);
}
void StudioBackend::discoverMusic() {
  if (!PlatformAudioSession::isAndroidPlatform()) { rescanMusic(); return; }
  if (libraryScanning_) return;
  if (pauseIndex_) { emit problem(QStringLiteral("Scan unavailable during recording or audio pressure.")); return; }
  if (musicPermissionState()==1) { startLibraryScan({},true); return; }
  libraryScanning_=true;
  libraryScanStatus_=QStringLiteral("Waiting for Android music access…");
  emit libraryScanChanged();
  setPlatformPickerActive(true);
  if (!requestMusicPermission()) {
    libraryScanning_=false;
    libraryScanStatus_=QStringLiteral("Unable to ask for music access. Manual import still works.");
    setPlatformPickerActive(false);
    emit libraryScanChanged();
    return;
  }
  if (!libraryPermissionTimer_) {
    libraryPermissionTimer_=new QTimer(this);
    libraryPermissionTimer_->setInterval(180);
    connect(libraryPermissionTimer_,&QTimer::timeout,this,[this] {
      const int status=musicPermissionState();
      if (status==2) return;
      libraryPermissionTimer_->stop();
      setPlatformPickerActive(false);
      libraryScanning_=false;
      if (status==1) startLibraryScan({},true);
      else {
        libraryScanStatus_=QStringLiteral("Music access not granted. Use Import or allow Music access in Android Settings.");
        emit libraryScanChanged();
      }
    });
  }
  libraryPermissionTimer_->start();
}
void StudioBackend::cancelLibraryScan() {
  if (!libraryScanning_) return;
  ++libraryScanGeneration_;
  cancelAndroidMusicScan();
  if (libraryPermissionTimer_ && libraryPermissionTimer_->isActive()) {
    libraryPermissionTimer_->stop();
    setPlatformPickerActive(false);
  }
  libraryScanning_=false;
  libraryScanStatus_=QStringLiteral("Scan cancelled. Indexed tracks retained.");
  emit libraryScanChanged();
}
void StudioBackend::startLibraryScan(const QStringList& roots,bool android) {
  if (libraryScanning_) return;
  if (pauseIndex_) { emit problem(QStringLiteral("Scan unavailable during recording or audio pressure.")); return; }
  if (!catalog_) { emit problem(QStringLiteral("Music library database is unavailable.")); return; }
  const unsigned token=++libraryScanGeneration_;
  libraryScanning_=true;
  libraryScanStatus_=QStringLiteral("Finding music…");
  emit libraryScanChanged();
  const auto existing=library_;
  indexer_.start([this,roots,android,token,existing] {
    if (token!=libraryScanGeneration_.load()) return;
    const auto cancelled=[this,token] { return token!=libraryScanGeneration_.load() || pauseIndex_.load(); };
    QSet<QString> seen;
    QVariantList batch;
    QString error;
    // Bound queued work and SQLite transaction size. The index worker may
    // wait for the GUI; never the reverse. Closing/cancelling invalidates the
    // generation, allowing destruction to join the worker without deadlock.
    constexpr int kBatchRows=24;
    auto inFlight=std::make_shared<std::atomic_int>(0);
    auto flush=[&] {
      while (!batch.isEmpty() && !cancelled()) {
        while (inFlight->load()>=2 && !cancelled()) QThread::msleep(8);
        if (cancelled()) break;
        const auto payload=batch.mid(0,kBatchRows);
        batch.erase(batch.begin(),batch.begin()+payload.size());
        ++*inFlight;
        if (!QMetaObject::invokeMethod(this,[this,token,payload,inFlight] {
          applyLibraryScanBatch(token,payload);
          --*inFlight;
        },Qt::QueuedConnection)) --*inFlight;
      }
    };
    if (android && !cancelled()) {
      // Connect pre-existing explicit imports to their MediaStore identity
      // without changing their durable copy, history key or manual cue data.
      QHash<QString,QString> importedAliases,durableCopies;
      QHash<QString,QVariantMap> oldSourceRows;
      for (const auto& item:existing) {
        if (cancelled()) break;
        const auto row=item.toMap();
        const QString local=row.value("path").toString(), source=row.value("sourceUri").toString();
        if (!source.startsWith("content://")) continue;
        const QString storedIdentity=row.value("sourceIdentity").toString();
        const QString identity=isMusicSourceUri(storedIdentity)?storedIdentity:canonicalMusicUri(source);
        if (!isMusicSourceUri(identity)) continue;
        oldSourceRows.insert(identity,row);
        if (!local.startsWith("content://")) {
          importedAliases.insert(identity,local);
          if (QFileInfo(local).isFile()) durableCopies.insert(identity,local);
        }
        const QString copy=row.value("localCopy").toString();
        if (!copy.isEmpty() && QFileInfo(copy).isFile()) durableCopies.insert(identity,copy);
      }
      if (!cancelled()) error=beginAndroidMusicScan();
      if (error.isEmpty() && !cancelled()) {
        bool done=false;
        while (!done && !cancelled()) {
          const auto response=nextAndroidMusicBatch();
          error=response.value("error").toString();
          if (!error.isEmpty()) break;
          done=response.value("done").toBool();
          for (const auto& item:response.value("rows").toList()) {
            auto row=item.toMap();
            const QString uri=row.value("path").toString();
            if (!isMusicSourceUri(uri) || seen.contains(uri)) continue;
            seen.insert(uri);
            const auto old=oldSourceRows.value(uri);
            const QString priorSig=old.value("indexSignature").toString();
            const QString durable=durableCopies.value(uri);
            // Unchanged, currently available rows need neither a GUI merge nor
            // a disk transaction. A missing row still receives recovery evidence.
            if (!old.isEmpty() && old.value("exists",true).toBool() &&
                old.value("sourceIdentity").toString()==uri &&
                ((!priorSig.isEmpty() && priorSig==row.value("indexSignature").toString()) ||
                 !durable.isEmpty())) continue;
            if (importedAliases.contains(uri)) row["legacyPath"]=importedAliases.value(uri);
            if (!durable.isEmpty()) row["durablePathHint"]=durable;
            batch.append(row);
          }
          flush();
        }
      }
      endAndroidMusicScan();
    } else if (!android) {
      QHash<QString,QVariantMap> oldRows;
      for (const auto& item:existing) {
        const auto row=item.toMap();
        oldRows.insert(row.value("path").toString(),row);
      }
      for (const QString& root:roots) {
        if (cancelled()) break;
        const QFileInfo rootInfo(root);
        if (!rootInfo.isDir() || !rootInfo.isReadable()) {
          error=QStringLiteral("One or more saved music folders are unavailable. Existing tracks retained.");
          continue;
        }
        QDirIterator files(root,QDir::Files|QDir::Readable|QDir::NoSymLinks,
                           QDirIterator::Subdirectories);
        while (!cancelled() && files.hasNext()) {
          const QFileInfo info(files.next());
          if (!supportedFile(info)) continue;
          const QString path=info.canonicalFilePath();
          if (path.isEmpty() || !withinRoot(path,root) || seen.contains(path)) continue;
          seen.insert(path);
          const QString signature=QString::number(info.size())+"-"+QString::number(info.lastModified().toMSecsSinceEpoch());
          QVariantMap row{{"path",path},{"exists",true},{"indexSignature",signature}};
          const auto prior=oldRows.value(path);
          if (prior.value("indexSignature").toString()==signature) {
            if (prior.value("exists",true).toBool()) continue;
            row["metadataUnchanged"]=true;
          } else {
            const auto probe=Media::probe(path);
            row.insert(probe.value("tags").toMap());
            const QString title=row.value("title").toString().trimmed();
            row["name"]=title.isEmpty()?info.fileName():title;
            if (probe.contains("duration")) row["duration"]=probe.value("duration");
            row["status"]=probe.isEmpty()?QStringLiteral("Unreadable media"):QStringLiteral("Unanalyzed");
          }
          batch.append(row);
          if (batch.size()>=kBatchRows) flush();
        }
        if (!QFileInfo(root).isDir() || !QFileInfo(root).isReadable())
          error=QStringLiteral("Music storage was disconnected. Existing tracks retained.");
      }
      flush();
    }
    // Check unavailable files on the worker, only from the starting catalog
    // snapshot. A concurrently imported/edited track must not be marked missing
    // from stale evidence, and a permission/storage failure never implies deletion.
    if (error.isEmpty() && !cancelled() && (!android || musicPermissionState()==1)) {
      for (const auto& item:existing) {
        if (cancelled()) break;
        const auto row=item.toMap();
        const QString path=row.value("path").toString(), identity=sourceKey(row);
        bool unavailable=false;
        if (android) {
          unavailable=row.value("sourceKind").toString()==QLatin1String("mediastore") &&
              !QFileInfo(row.value("localCopy").toString()).isFile() &&
              (path.startsWith("content://") || !QFileInfo(path).isFile()) &&
              !seen.contains(identity);
        } else {
          for (const auto& root:roots) {
            if (withinRoot(path,root) && !seen.contains(path) && !QFileInfo(path).exists() &&
                QFileInfo(QFileInfo(path).absolutePath()).isReadable()) unavailable=true;
          }
        }
        if (unavailable && row.value("exists",true).toBool()) {
          batch.append(QVariantMap{{"path",path},{"exists",false},{"availabilityOnly",true},
             {"expectedIdentity",identity},{"expectedSignature",row.value("indexSignature")},
             {"expectedCopy",row.value("localCopy")}});
        }
      }
      if (!cancelled()) flush();
    }
    if (cancelled() && token==libraryScanGeneration_.load())
      error=QStringLiteral("Scan paused to protect audio. Indexed tracks retained; rescan when stable.");
    QMetaObject::invokeMethod(this,[this,token,roots,android,seen,error] {
      finishLibraryScan(token,roots,android,seen,error);
    },Qt::QueuedConnection);
  });
}

void StudioBackend::applyLibraryScanBatch(unsigned token,const QVariantList& batch) {
  if (token!=libraryScanGeneration_.load() || !libraryScanning_ || batch.isEmpty()) return;
  // UI thread merges metadata into the current rows rather than committing a
  // stale worker snapshot that could overwrite cues/playlists changed mid-scan.
  QHash<QString,int> byPath,bySource;
  for (int i=0;i<library_.size();++i) {
    const auto row=library_[i].toMap();
    byPath.insert(row.value("path").toString(),i);
    if (!sourceKey(row).isEmpty()) bySource.insert(sourceKey(row),i);
  }
  QList<QPair<int,QVariantMap>> updates;
  for (const auto& item:batch) {
    auto fresh=item.toMap();
    QString path=fresh.value("path").toString();
    if (path.isEmpty()) continue;
    const QString identity=sourceKey(fresh);
    const QString legacy=fresh.take("legacyPath").toString();
    const QString durable=fresh.take("durablePathHint").toString();
    const bool availabilityOnly=fresh.take("availabilityOnly").toBool();
    const bool unchanged=fresh.take("metadataUnchanged").toBool();
    const QString expectedIdentity=fresh.take("expectedIdentity").toString();
    const auto expectedSignature=fresh.take("expectedSignature");
    const auto expectedCopy=fresh.take("expectedCopy");
    int position=byPath.value(path,-1);
    if (position<0 && !identity.isEmpty()) position=bySource.value(identity,-1);
    if (position<0 && !legacy.isEmpty()) position=byPath.value(legacy,-1);
    QVariantMap row;
    if (position>=0) {
      row=library_[position].toMap();
      const QString priorPath=row.value("path").toString();
      if (availabilityOnly &&
          (sourceKey(row)!=expectedIdentity || row.value("indexSignature")!=expectedSignature ||
           row.value("localCopy")!=expectedCopy ||
           (row.value("sourceKind").toString()==QLatin1String("mediastore") && musicPermissionState()!=1)))
        continue;
      // Keep a previously explicit imported copy as its own durable catalog
      // key. Discovering its source must not replace that copy or manual data.
      if (!identity.isEmpty() && !durable.isEmpty() &&
          (durable==priorPath || durable==row.value("localCopy").toString())) {
        row["sourceIdentity"]=identity;
        row["exists"]=true;
      } else if (availabilityOnly || unchanged ||
                 (!fresh.value("indexSignature").toString().isEmpty() &&
                  row.value("indexSignature")==fresh.value("indexSignature"))) {
        row["exists"]=fresh.value("exists",true);
      } else {
        const bool manual=row.value("status").toString()==QLatin1String("Manual grid");
        for (const char* field:{"title","artist","album","genre","duration","cover"}) row.remove(QLatin1String(field));
        if (!manual) {
          for (const char* field:{"bpm","energy","key","camelot","bpmConfidence"}) row.remove(QLatin1String(field));
        } else fresh.remove("status");
        fresh["path"]=priorPath; // never migrate history/playlist keys implicitly
        row.insert(fresh);
      }
    } else {
      if (availabilityOnly) continue;
      row=fresh;
      row["favorite"]=false;
    }
    if (position>=0 && row==library_[position].toMap()) continue;
    updates.append(qMakePair(position,row));
  }
  if (updates.isEmpty()) return;
  if (!catalog_ || sqlite3_exec(catalog_,"BEGIN IMMEDIATE",nullptr,nullptr,nullptr)!=SQLITE_OK) {
    cancelLibraryScan();
    libraryScanStatus_=QStringLiteral("Library storage is busy. Rescan when available.");
    emit libraryScanChanged();return;
  }
  bool ok=true;
  for (const auto& update:updates) if (!saveEntry(update.second)) { ok=false;break; }
  if (ok) ok=sqlite3_exec(catalog_,"COMMIT",nullptr,nullptr,nullptr)==SQLITE_OK;
  if (!ok) {
    sqlite3_exec(catalog_,"ROLLBACK",nullptr,nullptr,nullptr);
    cancelLibraryScan();
    libraryScanStatus_=QStringLiteral("Library scan write failed; prior tracks retained.");
    emit libraryScanChanged();return;
  }
  for (const auto& update:updates) {
    if (update.first>=0) library_[update.first]=update.second;
    else library_.append(update.second);
  }
  libraryScanStatus_=QStringLiteral("%1 tracks in library · scanning…").arg(library_.size());
  emit catalogChanged();
  emit libraryScanChanged();
}
void StudioBackend::finishLibraryScan(unsigned token,const QStringList& roots,bool android,
                                      const QSet<QString>& seen,const QString& error) {
  if (token!=libraryScanGeneration_.load() || !libraryScanning_) return;
  const bool permissionLost=android && musicPermissionState()!=1;
  Q_UNUSED(roots);
  Q_UNUSED(seen);
  // Availability evidence was checked on the worker and applied by bounded
  // batches; do not probe the filesystem or loop through commits on the GUI.
  if (token!=libraryScanGeneration_.load()) return;
  libraryScanning_=false;
  libraryScanStatus_=permissionLost ? QStringLiteral("Music access revoked. Existing metadata retained.") :
      (error.isEmpty()?QStringLiteral("%1 tracks in library").arg(library_.size()):error);
  emit libraryScanChanged();
}
} // namespace djfila
