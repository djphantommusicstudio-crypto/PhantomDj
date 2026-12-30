#include "studio_backend.hpp"
#include <QJsonDocument>
#include <cmath>

namespace djfila {

QVariantList StudioBackend::performanceHistory() const {
  QVariantList rows;
  sqlite3_stmt* statement{};
  if (!catalog_ || sqlite3_prepare_v2(catalog_,"SELECT path,title,played_ms FROM performance_v1 ORDER BY id DESC LIMIT 500",
      -1,&statement,nullptr)!=SQLITE_OK) return rows;
  while (sqlite3_step(statement)==SQLITE_ROW) {
    auto string=[&](int column) { return QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(statement,column))); };
    rows.append(QVariantMap{{"path",string(0)},{"name",string(1)},{"time",qlonglong(sqlite3_column_int64(statement,2))}});
  }
  sqlite3_finalize(statement);
  return rows;
}

QVariantList StudioBackend::smartPlaylists() const {
  QVariantList rows;
  sqlite3_stmt* statement{};
  if (!catalog_ || sqlite3_prepare_v2(catalog_,"SELECT name,filters FROM smart_playlists_v1 ORDER BY name COLLATE NOCASE",
      -1,&statement,nullptr)!=SQLITE_OK) return rows;
  while (sqlite3_step(statement)==SQLITE_ROW) {
    const auto* name=reinterpret_cast<const char*>(sqlite3_column_text(statement,0));
    const auto* json=reinterpret_cast<const char*>(sqlite3_column_text(statement,1));
    rows.append(QVariantMap{{"name",QString::fromUtf8(name)},{"filters",QJsonDocument::fromJson(json).toVariant().toMap()}});
  }
  sqlite3_finalize(statement);
  return rows;
}

bool StudioBackend::saveSmartPlaylist(const QString& name,const QVariantMap& filters) {
  const auto title=name.trimmed();
  const auto bpm=filters.value("bpm").toDouble();
  const auto energy=filters.value("energy").toDouble();
  const auto query=filters.value("query").toString().trimmed().left(256);
  if (title.isEmpty() || title.size()>100 || !std::isfinite(bpm) || bpm<0 || bpm>400 ||
      !std::isfinite(energy) || energy<0 || energy>1 || !catalog_) return false;
  QVariantMap clean{{"query",query},{"bpm",bpm},{"energy",energy},{"favorite",filters.value("favorite").toBool()},
                    {"sort",std::clamp(filters.value("sort").toInt(),0,2)}};
  sqlite3_stmt* statement{};
  if (sqlite3_prepare_v2(catalog_,"INSERT INTO smart_playlists_v1(name,filters) VALUES(?,?)",-1,&statement,nullptr)!=SQLITE_OK) return false;
  sqlite3_bind_text(statement,1,title.toUtf8(),-1,SQLITE_TRANSIENT);
  sqlite3_bind_text(statement,2,QJsonDocument::fromVariant(clean).toJson(QJsonDocument::Compact),-1,SQLITE_TRANSIENT);
  bool saved=sqlite3_step(statement)==SQLITE_DONE;
  sqlite3_finalize(statement);
  return saved;
}
}
