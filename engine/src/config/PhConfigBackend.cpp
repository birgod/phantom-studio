#include "PhConfigBackend.hpp"
#include "PhFile.hpp"
#include <sstream>
#include <toml++/toml.hpp>

// ── helpers ──────────────────────────────────────────────────────────────────

static bool readTable(toml::table &tbl, const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return false;
  tbl = toml::parse(file.readAll());
  return true;
}

static bool writeTable(const toml::table &tbl, const std::string &path) {
  std::ostringstream ss;
  ss << tbl;

  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(ss.str());
}

// ── PhProjectConfig ──────────────────────────────────────────────────────────

bool PhConfigBackend::loadProject(PhProjectConfig &cfg,
                                  const std::string &path) {
  try {
    toml::table tbl;
    if (!readTable(tbl, path))
      return false;

    if (auto *phantom = tbl["phantom"].as_table()) {
      if (auto v = (*phantom)["name"].value<std::string>())
        cfg.name = *v;
      if (auto v = (*phantom)["version"].value<std::string>())
        cfg.version = *v;
    }

    if (auto *config = tbl["config"].as_table()) {
      if (auto v = (*config)["engine"].value<std::string>())
        cfg.config.engine = *v;
      if (auto v = (*config)["editor"].value<std::string>())
        cfg.config.editor = *v;
      if (auto v = (*config)["plugins"].value<std::string>())
        cfg.config.plugins = *v;
    }

    if (auto *paths = tbl["paths"].as_table()) {
      if (auto v = (*paths)["assets"].value<std::string>())
        cfg.paths.assets = *v;
      if (auto v = (*paths)["data"].value<std::string>())
        cfg.paths.data = *v;
      if (auto v = (*paths)["scenes"].value<std::string>())
        cfg.paths.scenes = *v;
      if (auto v = (*paths)["graphs"].value<std::string>())
        cfg.paths.graphs = *v;
    }

    return true;
  } catch (...) {
    return false;
  }
}

bool PhConfigBackend::saveProject(const PhProjectConfig &cfg,
                                  const std::string &path) {
  toml::table tbl;

  tbl.insert_or_assign(
      "phantom", toml::table{{"name", cfg.name}, {"version", cfg.version}});

  tbl.insert_or_assign("config", toml::table{{"engine", cfg.config.engine},
                                             {"editor", cfg.config.editor},
                                             {"plugins", cfg.config.plugins}});

  tbl.insert_or_assign("paths", toml::table{{"assets", cfg.paths.assets},
                                            {"data", cfg.paths.data},
                                            {"scenes", cfg.paths.scenes},
                                            {"graphs", cfg.paths.graphs}});

  return writeTable(tbl, path);
}

// ── PhEngineConfig ───────────────────────────────────────────────────────────

bool PhConfigBackend::loadEngine(PhEngineConfig &cfg, const std::string &path) {
  try {
    toml::table tbl;
    if (!readTable(tbl, path))
      return false;

    if (auto *engine = tbl["engine"].as_table()) {
      if (auto v = (*engine)["target_fps"].value<int64_t>())
        cfg.target_fps = static_cast<int>(*v);
    }

    if (auto *ss = tbl["scene_server"].as_table()) {
      cfg.scene_server.startup_scenes.clear();
      if (auto *arr = (*ss)["startup_scenes"].as_array()) {
        arr->for_each([&](const toml::value<std::string> &s) {
          cfg.scene_server.startup_scenes.push_back(s.get());
        });
      }
    }

    if (auto *rs = tbl["resource_server"].as_table()) {
      if (auto v = (*rs)["root"].value<std::string>())
        cfg.resource_server.root = *v;
      if (auto v = (*rs)["hot_reload"].value<bool>())
        cfg.resource_server.hot_reload = *v;
    }

    if (auto *render = tbl["render"].as_table()) {
      if (auto v = (*render)["vsync"].value<bool>())
        cfg.render.vsync = *v;
    }

    return true;
  } catch (...) {
    return false;
  }
}

bool PhConfigBackend::saveEngine(const PhEngineConfig &cfg,
                                 const std::string &path) {
  toml::table tbl;

  tbl.insert_or_assign(
      "engine",
      toml::table{{"target_fps", static_cast<int64_t>(cfg.target_fps)}});

  toml::array startupArr;
  for (const auto &s : cfg.scene_server.startup_scenes)
    startupArr.push_back(s);
  tbl.insert_or_assign("scene_server",
                       toml::table{{"startup_scenes", std::move(startupArr)}});

  tbl.insert_or_assign(
      "resource_server",
      toml::table{{"root", cfg.resource_server.root},
                  {"hot_reload", cfg.resource_server.hot_reload}});

  tbl.insert_or_assign("render", toml::table{{"vsync", cfg.render.vsync}});

  return writeTable(tbl, path);
}

// ── PhPluginConfig ───────────────────────────────────────────────────────────

bool PhConfigBackend::loadPlugin(PhPluginConfig &cfg, const std::string &path) {
  try {
    toml::table tbl;
    if (!readTable(tbl, path))
      return false;

    if (auto *plugins = tbl["plugins"].as_table()) {
      cfg.enabled.clear();
      if (auto *arr = (*plugins)["enabled"].as_array()) {
        arr->for_each([&](const toml::value<std::string> &s) {
          cfg.enabled.push_back(s.get());
        });
      }
    }

    return true;
  } catch (...) {
    return false;
  }
}

bool PhConfigBackend::savePlugin(const PhPluginConfig &cfg,
                                 const std::string &path) {
  toml::array enabledArr;
  for (const auto &s : cfg.enabled)
    enabledArr.push_back(s);

  toml::table tbl;
  tbl.insert_or_assign("plugins",
                       toml::table{{"enabled", std::move(enabledArr)}});

  return writeTable(tbl, path);
}
