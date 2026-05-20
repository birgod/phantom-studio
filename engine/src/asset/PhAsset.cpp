#include "PhAsset.hpp"
#include "PhFile.hpp"
#include "PhRandom.hpp"
#include <sstream>
#include <toml++/toml.hpp>

PhAsset PhAsset::load(const std::string &assetPath) {
  PhAsset asset;
  try {
    PhFile file(assetPath);
    if (!file.open(PhFile::ReadOnly | PhFile::Text))
      return asset;

    auto tbl = toml::parse(file.readAll());
    asset.id =
        tbl["id"].value_or<std::string>(tbl["uuid"].value_or<std::string>(""));
    asset.typeName = tbl["type"].value_or<std::string>("");
    asset.mode = tbl["mode"].value_or<std::string>("");
    asset.source = tbl["source"].value_or<std::string>("");
    asset.originalName = tbl["original_name"].value_or<std::string>("");
  } catch (...) {
  }
  return asset;
}

bool PhAsset::save(const std::string &assetPath) const {
  toml::table tbl;
  tbl.insert("id", id);
  tbl.insert("type", typeName);
  tbl.insert("mode", mode);
  tbl.insert("source", source);
  tbl.insert("original_name", originalName);

  std::ostringstream ss;
  ss << tbl;

  PhFile file(assetPath);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(ss.str());
}

std::string PhAsset::generateId() { return PhRandom::randId(); }
