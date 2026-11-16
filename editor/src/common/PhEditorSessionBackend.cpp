#include "common/PhEditorSessionBackend.hpp"

#include <core/PhLog.hpp>
#include <os/PhAtomicFile.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>

#include <algorithm>
#include <cctype>
#include <sstream>

#include <toml++/toml.hpp>

std::string PhEditorSessionBackend::savedScenePath(const std::string &path) {
  return PhFilePath::shorten(path);
}

std::string
PhEditorSessionBackend::scenePathFromSaved(const std::string &saved) {
  if (!PhFilePath::hasVirtualPrefix(saved))
    return saved; // a session from before, or a scene outside the project
  std::string resolved =
      PhFilePath::toUtf8(PhFilePath::resolve(saved).lexically_normal());
  std::replace(resolved.begin(), resolved.end(), '\\', '/');
  return resolved;
}

bool PhEditorSessionBackend::load(PhEditorSession &cfg,
                                  const std::string &path) {
  std::string text;
  {
    PhFile file(path);
    if (!file.open(PhFile::ReadOnly | PhFile::Text))
      return false; // none yet: a project never opened on this machine
    text = file.readAll();
  }

  // Unreadable is said, and the file is put aside rather than left to be
  // overwritten by the empty session that follows: it is the evidence of what
  // happened, and may hold the scenes by hand. A session is never written
  // empty, so an empty file (or one of zero bytes, what a power cut leaves of
  // a file written moments before) is unreadable too.
  auto putAside = [&path](const std::string &why) {
    const std::string aside = path + ".unreadable";
    PhFile::remove(aside);
    PhFile::rename(path, aside);
    PH_LOG_WARN("The editor session '{}' could not be read ({}); it was moved "
                "to '{}' and the editor starts without it",
                path, why, aside);
  };
  if (std::all_of(text.begin(), text.end(), [](char c) {
        return c == '\0' || std::isspace(static_cast<unsigned char>(c));
      })) {
    putAside(text.empty() ? "it is empty" : "it holds no text");
    return false;
  }

  try {
    auto tbl = toml::parse(text);

    if (auto *scenes = tbl["scenes"].as_table()) {
      if (auto *arr = (*scenes)["open"].as_array()) {
        cfg.scenes.open.clear();
        for (auto &el : *arr)
          if (auto v = el.value<std::string>())
            cfg.scenes.open.push_back(scenePathFromSaved(*v));
      }
      if (auto v = (*scenes)["active"].value<std::string>())
        cfg.scenes.active = scenePathFromSaved(*v);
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
              view.scene = scenePathFromSaved(*v);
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
  } catch (const toml::parse_error &error) {
    putAside(std::string(error.description()));
    return false;
  } catch (...) {
    putAside("it is not a session");
    return false;
  }
}

bool PhEditorSessionBackend::save(const PhEditorSession &cfg,
                                  const std::string &path) {
  toml::table tbl;

  toml::array openScenes;
  for (const auto &s : cfg.scenes.open)
    openScenes.push_back(savedScenePath(s));
  toml::array expandedKeys;
  for (const auto &s : cfg.scenes.expanded)
    expandedKeys.push_back(s);
  toml::array sceneViews;
  for (const auto &view : cfg.scenes.views) {
    toml::table t{{"scene", savedScenePath(view.scene)}, {"kind", view.kind}};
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
  tbl.insert_or_assign(
      "scenes", toml::table{{"open", std::move(openScenes)},
                            {"active", savedScenePath(cfg.scenes.active)},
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

  // Whole or not at all: it is written on every launch and every tab switch,
  // so a power cut is bound to land on a write sooner or later.
  return phWriteFileAtomically(path, ss.str(), /*text=*/true);
}
