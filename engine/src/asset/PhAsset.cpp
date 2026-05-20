#include "PhAsset.hpp"
#include "PhFile.hpp"
#include <iomanip>
#include <random>
#include <sstream>
#include <toml++/toml.hpp>

PhAsset PhAsset::load(const std::string &assetPath) {
  PhAsset asset;
  try {
    PhFile file(assetPath);
    if (!file.open(PhFile::ReadOnly | PhFile::Text)) return asset;

    auto tbl          = toml::parse(file.readAll());
    asset.uuid         = tbl["uuid"].value_or<std::string>("");
    asset.typeName     = tbl["type"].value_or<std::string>("");
    asset.mode         = tbl["mode"].value_or<std::string>("");
    asset.source       = tbl["source"].value_or<std::string>("");
    asset.originalName = tbl["original_name"].value_or<std::string>("");
  } catch (...) {
  }
  return asset;
}

bool PhAsset::save(const std::string &assetPath) const {
  toml::table tbl;
  tbl.insert("uuid",          uuid);
  tbl.insert("type",          typeName);
  tbl.insert("mode",          mode);
  tbl.insert("source",        source);
  tbl.insert("original_name", originalName);

  std::ostringstream ss;
  ss << tbl;

  PhFile file(assetPath);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(ss.str());
}

std::string PhAsset::generateUuid() {
  std::random_device rd;
  std::mt19937 gen(rd());
  std::uniform_int_distribution<uint32_t> dist;

  auto hex = [&](int len) {
    std::ostringstream ss;
    ss << std::hex << std::setfill('0') << std::setw(len) << dist(gen);
    return ss.str().substr(0, len);
  };

  return hex(8) + "-" + hex(4) + "-" + hex(4) + "-" + hex(4) + "-" + hex(8) + hex(4);
}
