#include "studio_backend.hpp"
#include <QFileInfo>
#include <QJsonDocument>
#include <QUrl>
#include <array>

namespace djfila {
namespace {
bool update(sqlite3* db,const char* sql,const std::initializer_list<QByteArray>& args) {
  sqlite3_stmt* statement{};
  if (sqlite3_prepare_v2(db,sql,-1,&statement,nullptr)!=SQLITE_OK) return false;
  int index=1;
  bool ok=true;
  for (const auto& arg:args) {
    if (sqlite3_bind_text(statement,index++,arg.constData(),arg.size(),SQLITE_TRANSIENT)!=SQLITE_OK) ok=false;
  }
  ok=ok && sqlite3_step(statement)==SQLITE_DONE;
  sqlite3_finalize(statement);
  return ok;
}
}

bool StudioBackend::relinkTrack(const QString& oldPath,const QUrl& replacement) {
  const QFileInfo candidate(replacement.toLocalFile());
  const auto newPath=candidate.canonicalFilePath();
  if (!replacement.isLocalFile() || !candidate.isFile() || !candidate.isReadable() || QFileInfo::exists(oldPath)) {
    emit problem("Select a readable local file for a missing library entry.");
    return false;
  }
  int oldIndex=-1;
  for (int i=0;i<library_.size();++i) {
    const auto path=library_.at(i).toMap().value("path").toString();
    if (path==newPath) {
      emit problem("That file already has a library entry.");
      return false;
    }
    if (path==oldPath) oldIndex=i;
  }
  if (oldIndex<0 || !catalog_) return false;
  auto entry=library_[oldIndex].toMap();
  entry["path"]=newPath;
  entry["exists"]=true;
  const auto oldKey=oldPath.toUtf8(),newKey=newPath.toUtf8();
  if (sqlite3_exec(catalog_,"BEGIN IMMEDIATE",nullptr,nullptr,nullptr)!=SQLITE_OK) {
    emit problem("Library busy. Try relinking again.");
    return false;
  }
  const bool ok=update(catalog_,"UPDATE library_v1 SET path=?,data=? WHERE path=?",
    {newKey,QJsonDocument::fromVariant(entry).toJson(QJsonDocument::Compact),oldKey}) &&
    sqlite3_changes(catalog_)==1 &&
    update(catalog_,"UPDATE performance_v1 SET path=? WHERE path=?",{newKey,oldKey}) &&
    update(catalog_,"UPDATE smart_analysis SET track_id=? WHERE track_id=?",{newKey,oldKey}) &&
    sqlite3_exec(catalog_,"COMMIT",nullptr,nullptr,nullptr)==SQLITE_OK;
  if (!ok) {
    sqlite3_exec(catalog_,"ROLLBACK",nullptr,nullptr,nullptr);
    emit problem("Relink failed. Existing library entries were preserved.");
    return false;
  }
  library_[oldIndex]=entry;
  emit catalogChanged();
  return true;
}
}
