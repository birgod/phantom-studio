#include "PhEditorSessionBackend.hpp"
#include <PhFile.hpp>
#include <sstream>
#include <toml++/toml.hpp>

bool PhEditorSessionBackend::load(PhEditorSession &cfg,
                                  const std::string &path) {
  try {
    PhFile file(path);
    if (!file.open(PhFile::ReadOnly | PhFile::Text))
      return false;

    auto tbl = toml::parse(file.readAll());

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
      if (auto *arr = (*scenes)["views"].as_array()) {
        cfg.scenes.views.clear();
        for (auto &el : *arr)
          if (auto *t = el.as_table()) {
            PhSceneViewState view;
            if (auto v = (*t)["scene"].value<std::string>())
              view.scene = *v;
            if (auto v = (*t)["kind"].value<std::string>())
              view.kind = *v;
            if (auto *pos = (*t)["position"].as_array())
              for (size_t i = 0; i < 3 && i < pos->size(); ++i)
                if (auto v = (*pos)[i].value<double>())
                  view.position[i] = static_cast<float>(*v);
            if (auto *tgt = (*t)["target"].as_array())
              for (size_t i = 0; i < 3 && i < tgt->size(); ++i)
                if (auto v = (*tgt)[i].value<double>())
                  view.target[i] = static_cast<float>(*v);
            if (auto *off = (*t)["offset"].as_array())
              for (size_t i = 0; i < 2 && i < off->size(); ++i)
                if (auto v = (*off)[i].value<double>())
                  view.offset[i] = static_cast<float>(*v);
            if (auto v = (*t)["zoom"].value<double>())
              view.zoom = static_cast<float>(*v);
            if (auto v = (*t)["orthographic"].value<bool>())
              view.orthographic = *v;
            if (!view.scene.empty())
              cfg.scenes.views.push_back(std::move(view));
          }
      }
    }

    if (auto *assets = tbl["assets"].as_table()) {
      cfg.assets.treeStateSaved = true;
      if (auto *arr = (*assets)["expanded"].as_array()) {
        cfg.assets.expanded.clear();
        for (auto &el : *arr)
          if (auto v = el.value<std::string>())
            cfg.assets.expanded.push_back(*v);
      }
    }

    if (auto *layout = tbl["layout"].as_table()) {
      if (auto v = (*layout)["current"].value<std::string>())
        cfg.layout.current = *v;
      if (auto *arr = (*layout)["templates"].as_array()) {
        cfg.layout.templates.clear();
        for (auto &el : *arr)
          if (auto *t = el.as_table()) {
            PhLayoutTemplateConfig tpl;
            if (auto v = (*t)["name"].value<std::string>())
              tpl.name = *v;
            if (auto v = (*t)["state"].value<std::string>())
              tpl.state = *v;
            if (!tpl.name.empty())
              cfg.layout.templates.push_back(std::move(tpl));
          }
      }
    }

    return true;
  } catch (...) {
    return false;
  }
}

bool PhEditorSessionBackend::save(const PhEditorSession &cfg,
                                  const std::string &path) {
  toml::table tbl;

  toml::array openScenes;
  for (const auto &s : cfg.scenes.open)
    openScenes.push_back(s);
  toml::array expandedKeys;
  for (const auto &s : cfg.scenes.expanded)
    expandedKeys.push_back(s);
  toml::array sceneViews;
  for (const auto &view : cfg.scenes.views) {
    toml::table t{{"scene", view.scene}, {"kind", view.kind}};
    if (view.kind == "3d") {
      t.insert_or_assign(
          "position",
          toml::array{view.position[0], view.position[1], view.position[2]});
      t.insert_or_assign("target", toml::array{view.target[0], view.target[1],
                                               view.target[2]});
      t.insert_or_assign("orthographic", view.orthographic);
    } else {
      t.insert_or_assign("offset", toml::array{view.offset[0], view.offset[1]});
      t.insert_or_assign("zoom", view.zoom);
    }
    sceneViews.push_back(std::move(t));
  }
  tbl.insert_or_assign("scenes",
                       toml::table{{"open", std::move(openScenes)},
                                   {"active", cfg.scenes.active},
                                   {"expanded", std::move(expandedKeys)},
                                   {"views", std::move(sceneViews)}});

  toml::array expandedAssets;
  for (const auto &path : cfg.assets.expanded)
    expandedAssets.push_back(path);
  tbl.insert_or_assign("assets",
                       toml::table{{"expanded", std::move(expandedAssets)}});


  toml::array layoutTemplates;
  for (const auto &t : cfg.layout.templates)
    layoutTemplates.push_back(
        toml::table{{"name", t.name}, {"state", t.state}});
  tbl.insert_or_assign("layout",
                       toml::table{{"current", cfg.layout.current},
                                   {"templates", std::move(layoutTemplates)}});

  std::ostringstream ss;
  ss << tbl;

  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(ss.str());
}
