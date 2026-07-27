#include "PhConfigBackend.hpp"
#include "PhFile.hpp"
#include <sstream>
#include <toml++/toml.hpp>

bool PhConfigBackend::loadProject(PhProjectConfig &cfg,
                                  const std::string &path) {
  try {
    PhFile file(path);
    if (!file.open(PhFile::ReadOnly | PhFile::Text))
      return false;

    auto tbl = toml::parse(file.readAll());

    if (auto *phantom = tbl["phantom"].as_table()) {
      if (auto v = (*phantom)["name"].value<std::string>())
        cfg.name = *v;
    }

    if (auto *paths = tbl["paths"].as_table()) {
      if (auto v = (*paths)["assets"].value<std::string>())
        cfg.paths.assets = *v;
    }

    return true;
  } catch (...) {
    return false;
  }
}

bool PhConfigBackend::saveProject(const PhProjectConfig &cfg,
                                  const std::string &path) {
  toml::table tbl;
  tbl.insert_or_assign("phantom", toml::table{{"name", cfg.name}});
  tbl.insert_or_assign("paths", toml::table{{"assets", cfg.paths.assets}});

  std::ostringstream ss;
  ss << tbl;

  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(ss.str());
}
