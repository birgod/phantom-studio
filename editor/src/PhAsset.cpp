#include "PhAsset.hpp"
#include <QFile>
#include <QRandomGenerator>
#include <QString>
#include <toml++/toml.hpp>

PhAsset PhAsset::load(const QString &assetPath) {
  PhAsset asset;
  try {
    auto tbl = toml::parse_file(assetPath.toStdString());
    asset.uuid         = QString::fromStdString(tbl["uuid"].value_or<std::string>(""));
    asset.typeName     = QString::fromStdString(tbl["type"].value_or<std::string>(""));
    asset.mode         = QString::fromStdString(tbl["mode"].value_or<std::string>(""));
    asset.source       = QString::fromStdString(tbl["source"].value_or<std::string>(""));
    asset.originalName = QString::fromStdString(tbl["original_name"].value_or<std::string>(""));
  } catch (...) {
  }
  return asset;
}

bool PhAsset::save(const QString &assetPath) const {
  toml::table tbl;
  tbl.insert("uuid",          uuid.toStdString());
  tbl.insert("type",          typeName.toStdString());
  tbl.insert("mode",          mode.toStdString());
  tbl.insert("source",        source.toStdString());
  tbl.insert("original_name", originalName.toStdString());

  QFile file(assetPath);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    return false;

  std::ostringstream ss;
  ss << tbl;
  file.write(QByteArray::fromStdString(ss.str()));
  return true;
}

QString PhAsset::generateUuid() {
  auto r = []() -> QString {
    return QString::number(QRandomGenerator::global()->generate(), 16).rightJustified(8, '0');
  };
  return QString("%1-%2-%3-%4-%5")
      .arg(r())
      .arg(r().left(4))
      .arg(r().left(4))
      .arg(r().left(4))
      .arg(r() + r().left(4));
}
