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

    if (auto *scenes = tbl["scenes"].as_table()) {
      if (auto *arr = (*scenes)["open"].as_array()) {
        cfg.scenes.open.clear();
        for (auto &el : *arr)
          if (auto v = el.value<std::string>())
            cfg.scenes.open.push_back(*v);
      }
      if (auto v = (*scenes)["active"].value<std::string>())
        cfg.scenes.active = *v;
      if (auto *arr = (*scenes)["expanded"].as_array()) {
        cfg.scenes.expanded.clear();
        for (auto &el : *arr)
          if (auto v = el.value<std::string>())
            cfg.scenes.expanded.push_back(*v);
      }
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

  toml::array openScenes;
  for (const auto &s : cfg.scenes.open)
    openScenes.push_back(s);
  toml::array expandedKeys;
  for (const auto &s : cfg.scenes.expanded)
    expandedKeys.push_back(s);
  tbl.insert_or_assign("scenes",
                       toml::table{{"open", std::move(openScenes)},
                                   {"active", cfg.scenes.active},
                                   {"expanded", std::move(expandedKeys)}});

  std::ostringstream ss;
  ss << tbl;

  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(ss.str());
}
