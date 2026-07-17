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

    if (auto *mcp = tbl["mcp"].as_table()) {
      if (auto v = (*mcp)["enabled"].value<bool>())
        cfg.mcp.enabled = *v;
      if (auto v = (*mcp)["port"].value<int64_t>())
        cfg.mcp.port = static_cast<uint16_t>(*v);
      if (auto v = (*mcp)["token"].value<std::string>())
        cfg.mcp.token = *v;
      if (auto *arr = (*mcp)["tools"].as_array()) {
        cfg.mcp.tools.clear();
        for (auto &el : *arr)
          if (auto v = el.value<std::string>())
            cfg.mcp.tools.push_back(*v);
      }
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

    if (auto *arr = tbl["outputs"].as_array()) {
      cfg.outputs.clear();
      for (auto &el : *arr)
        if (auto *t = el.as_table()) {
          PhCanvasOutputState o;
          if (auto v = (*t)["scene"].value<std::string>())
            o.scene = *v;
          if (auto v = (*t)["canvas"].value<std::string>())
            o.canvasId = *v;
          if (auto v = (*t)["sink"].value<std::string>())
            o.sink = *v;
          if (auto v = (*t)["display"].value<int64_t>())
            o.display = static_cast<uint32_t>(*v);
          if (auto v = (*t)["fullscreen"].value<bool>())
            o.fullscreen = *v;
          if (auto v = (*t)["width"].value<int64_t>())
            o.width = static_cast<int>(*v);
          if (auto v = (*t)["height"].value<int64_t>())
            o.height = static_cast<int>(*v);
          if (auto v = (*t)["cropX"].value<double>())
            o.cropX = static_cast<float>(*v);
          if (auto v = (*t)["cropY"].value<double>())
            o.cropY = static_cast<float>(*v);
          if (auto v = (*t)["cropW"].value<double>())
            o.cropW = static_cast<float>(*v);
          if (auto v = (*t)["cropH"].value<double>())
            o.cropH = static_cast<float>(*v);
          if (auto v = (*t)["dstX"].value<double>())
            o.dstX = static_cast<float>(*v);
          if (auto v = (*t)["dstY"].value<double>())
            o.dstY = static_cast<float>(*v);
          if (auto v = (*t)["dstW"].value<double>())
            o.dstW = static_cast<float>(*v);
          if (auto v = (*t)["dstH"].value<double>())
            o.dstH = static_cast<float>(*v);
          if (auto v = (*t)["blendL"].value<double>())
            o.blendL = static_cast<float>(*v);
          if (auto v = (*t)["blendR"].value<double>())
            o.blendR = static_cast<float>(*v);
          if (auto v = (*t)["blendT"].value<double>())
            o.blendT = static_cast<float>(*v);
          if (auto v = (*t)["blendB"].value<double>())
            o.blendB = static_cast<float>(*v);
          if (auto v = (*t)["blendGammaL"].value<double>())
            o.blendGammaL = static_cast<float>(*v);
          if (auto v = (*t)["blendGammaR"].value<double>())
            o.blendGammaR = static_cast<float>(*v);
          if (auto v = (*t)["blendGammaT"].value<double>())
            o.blendGammaT = static_cast<float>(*v);
          if (auto v = (*t)["blendGammaB"].value<double>())
            o.blendGammaB = static_cast<float>(*v);
          if (!o.scene.empty() && !o.canvasId.empty())
            cfg.outputs.push_back(std::move(o));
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

  toml::array mcpTools;
  for (const auto &t : cfg.mcp.tools)
    mcpTools.push_back(t);
  tbl.insert_or_assign("mcp",
                       toml::table{{"enabled", cfg.mcp.enabled},
                                   {"port", static_cast<int64_t>(cfg.mcp.port)},
                                   {"token", cfg.mcp.token},
                                   {"tools", std::move(mcpTools)}});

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

  toml::array outputs;
  for (const auto &o : cfg.outputs) {
    toml::table t{{"scene", o.scene},
                  {"canvas", o.canvasId},
                  {"sink", o.sink},
                  {"display", static_cast<int64_t>(o.display)},
                  {"fullscreen", o.fullscreen},
                  {"width", o.width},
                  {"height", o.height}};
    // Persist a crop only when it isn't the whole canvas.
    if (o.cropX != 0.0f || o.cropY != 0.0f || o.cropW != 1.0f ||
        o.cropH != 1.0f) {
      t.insert_or_assign("cropX", o.cropX);
      t.insert_or_assign("cropY", o.cropY);
      t.insert_or_assign("cropW", o.cropW);
      t.insert_or_assign("cropH", o.cropH);
    }
    // Persist a placement only when it isn't the whole window.
    if (o.dstX != 0.0f || o.dstY != 0.0f || o.dstW != 1.0f || o.dstH != 1.0f) {
      t.insert_or_assign("dstX", o.dstX);
      t.insert_or_assign("dstY", o.dstY);
      t.insert_or_assign("dstW", o.dstW);
      t.insert_or_assign("dstH", o.dstH);
    }
    // Persist edge blend only when at least one edge is enabled.
    if (o.blendL != 0.0f || o.blendR != 0.0f || o.blendT != 0.0f ||
        o.blendB != 0.0f) {
      t.insert_or_assign("blendL", o.blendL);
      t.insert_or_assign("blendR", o.blendR);
      t.insert_or_assign("blendT", o.blendT);
      t.insert_or_assign("blendB", o.blendB);
      t.insert_or_assign("blendGammaL", o.blendGammaL);
      t.insert_or_assign("blendGammaR", o.blendGammaR);
      t.insert_or_assign("blendGammaT", o.blendGammaT);
      t.insert_or_assign("blendGammaB", o.blendGammaB);
    }
    outputs.push_back(std::move(t));
  }
  tbl.insert_or_assign("outputs", std::move(outputs));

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
