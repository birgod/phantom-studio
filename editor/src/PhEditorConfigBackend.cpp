#include "PhEditorConfigBackend.hpp"
#include <PhFile.hpp>
#include <sstream>
#include <toml++/toml.hpp>

bool PhEditorConfigBackend::load(PhEditorConfig &cfg, const std::string &path) {
  try {
    PhFile file(path);
    if (!file.open(PhFile::ReadOnly | PhFile::Text))
      return false;

    auto tbl = toml::parse(file.readAll());

    if (auto *editor = tbl["editor"].as_table()) {
      if (auto v = (*editor)["theme"].value<std::string>())
        cfg.theme = *v;
    }

    if (auto *vp = tbl["viewport"].as_table()) {
      if (auto v = (*vp)["sync_mode"].value<std::string>())
        cfg.viewport.sync_mode = *v;
      if (auto v = (*vp)["show_fps"].value<bool>())
        cfg.viewport.show_fps = *v;
    }

    if (auto *panels = tbl["panels"].as_table()) {
      if (auto v = (*panels)["scene_tree"].value<bool>())
        cfg.panels.scene_tree = *v;
      if (auto v = (*panels)["resource_browser"].value<bool>())
        cfg.panels.resource_browser = *v;
      if (auto v = (*panels)["node_graph"].value<bool>())
        cfg.panels.node_graph = *v;
    }

    return true;
  } catch (...) {
    return false;
  }
}

bool PhEditorConfigBackend::save(const PhEditorConfig &cfg,
                                 const std::string &path) {
  toml::table tbl;

  tbl.insert_or_assign("editor", toml::table{{"theme", cfg.theme}});

  tbl.insert_or_assign("viewport",
                       toml::table{{"sync_mode", cfg.viewport.sync_mode},
                                   {"show_fps", cfg.viewport.show_fps}});

  tbl.insert_or_assign(
      "panels", toml::table{{"scene_tree", cfg.panels.scene_tree},
                            {"resource_browser", cfg.panels.resource_browser},
                            {"node_graph", cfg.panels.node_graph}});

  std::ostringstream ss;
  ss << tbl;

  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(ss.str());
}
