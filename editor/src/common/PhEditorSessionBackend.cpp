#include "common/PhEditorSessionBackend.hpp"

#include "core/PhString.hpp"
#include <core/PhLog.hpp>
#include <os/PhAtomicFile.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <serialization/PhArchive.hpp>

#include <algorithm>
#include <string>
#include <vector>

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
        return c == '\0' || PhString::isAsciiSpace(c);
      })) {
    putAside(text.empty() ? "it is empty" : "it holds no text");
    return false;
  }

  bool ok = false;
  std::string error;
  const PhArchive tbl =
      PhArchive::parse(text, PhArchive::Format::TOML, &ok, &error);
  if (!ok) {
    putAside(error);
    return false;
  }
  if (!tbl.isObject()) {
    putAside("it is not a session");
    return false;
  }

  // The strings of an array, anything else in it skipped.
  const auto strings = [](const PhArchive &array) {
    std::vector<std::string> out;
    for (const PhArchive &each : array.elements())
      if (each.isString())
        out.push_back(each.asString());
    return out;
  };
  // The numbers of an array into 	o, as many as fit; what is not a number
  // is left as it was.
  const auto numbers = [](const PhArchive &array, auto &to) {
    const auto &elements = array.elements();
    for (size_t i = 0; i < to.size() && i < elements.size(); ++i)
      if (elements[i].isNumber())
        to[i] = static_cast<float>(elements[i].asDouble());
  };

  if (const PhArchive &scenes = tbl["scenes"]; scenes.isObject()) {
    if (scenes["open"].isArray()) {
      cfg.scenes.open.clear();
      for (const std::string &saved : strings(scenes["open"]))
        cfg.scenes.open.push_back(scenePathFromSaved(saved));
    }
    if (scenes["active"].isString())
      cfg.scenes.active = scenePathFromSaved(scenes["active"].asString());
    if (scenes["expanded"].isArray())
      cfg.scenes.expanded = strings(scenes["expanded"]);
    if (scenes["views"].isArray()) {
      cfg.scenes.views.clear();
      for (const PhArchive &t : scenes["views"].elements()) {
        if (!t.isObject())
          continue;
        PhSceneViewState view;
        if (t["scene"].isString())
          view.scene = scenePathFromSaved(t["scene"].asString());
        if (t["kind"].isString())
          view.kind = t["kind"].asString();
        numbers(t["position"], view.position);
        numbers(t["target"], view.target);
        numbers(t["offset"], view.offset);
        if (t["zoom"].isNumber())
          view.zoom = static_cast<float>(t["zoom"].asDouble());
        if (t["fitted"].isBool())
          view.fitted = t["fitted"].asBool();
        if (t["orthographic"].isBool())
          view.orthographic = t["orthographic"].asBool();
        if (t["quality"].isString())
          view.quality = t["quality"].asString();
        if (!view.scene.empty())
          cfg.scenes.views.push_back(std::move(view));
      }
    }
  }

  if (const PhArchive &assets = tbl["assets"]; assets.isObject()) {
    cfg.assets.treeStateSaved = true;
    if (assets["expanded"].isArray())
      cfg.assets.expanded = strings(assets["expanded"]);
  }

  if (const PhArchive &layout = tbl["layout"]; layout.isObject()) {
    if (layout["workbench"].isString())
      cfg.layout.workbench = layout["workbench"].asString();
    if (layout["arrangements"].isArray()) {
      cfg.layout.arrangements.clear();
      for (const PhArchive &t : layout["arrangements"].elements()) {
        if (!t.isObject())
          continue;
        PhDockArrangementConfig arrangement;
        arrangement.workbench = t.value("workbench", "");
        arrangement.state = t.value("state", "");
        if (!arrangement.workbench.empty() && !arrangement.state.empty())
          cfg.layout.arrangements.push_back(std::move(arrangement));
      }
    } else if (layout["current"].isString()) {
      // From before there were others: how Edit was left.
      if (std::string state = layout["current"].asString(); !state.empty())
        cfg.layout.arrangements = {{"edit", std::move(state)}};
    }
    if (layout["templates"].isArray()) {
      cfg.layout.templates.clear();
      for (const PhArchive &t : layout["templates"].elements()) {
        if (!t.isObject())
          continue;
        PhLayoutTemplateConfig tpl;
        tpl.name = t.value("name", "");
        tpl.state = t.value("state", "");
        if (!tpl.name.empty())
          cfg.layout.templates.push_back(std::move(tpl));
      }
    }
  }

  return true;
}

bool PhEditorSessionBackend::save(const PhEditorSession &cfg,
                                  const std::string &path) {
  PhArchive sceneViews = PhArchive::array();
  for (const auto &view : cfg.scenes.views) {
    PhArchive t = PhArchive::object(
        {{"scene", savedScenePath(view.scene)}, {"kind", view.kind}});
    if (view.kind == "3d") {
      t["position"] = PhArchive::arrayOf(view.position);
      t["target"] = PhArchive::arrayOf(view.target);
      t["orthographic"] = view.orthographic;
      if (!view.quality.empty())
        t["quality"] = view.quality;
    } else {
      t["offset"] = PhArchive::arrayOf(view.offset);
      t["zoom"] = view.zoom;
      if (view.fitted)
        t["fitted"] = true;
    }
    sceneViews.push(std::move(t));
  }
  std::vector<std::string> openScenes;
  for (const auto &s : cfg.scenes.open)
    openScenes.push_back(savedScenePath(s));

  PhArchive arrangements = PhArchive::array();
  for (const auto &each : cfg.layout.arrangements)
    arrangements.push(PhArchive::object(
        {{"workbench", each.workbench}, {"state", each.state}}));

  const PhArchive tbl = PhArchive::object(
      {{"scenes", PhArchive::object(
                      {{"open", PhArchive::arrayOf(openScenes)},
                       {"active", savedScenePath(cfg.scenes.active)},
                       {"expanded", PhArchive::arrayOf(cfg.scenes.expanded)},
                       {"views", std::move(sceneViews)}})},
       {"assets", PhArchive::object(
                      {{"expanded", PhArchive::arrayOf(cfg.assets.expanded)}})},
       {"layout",
        PhArchive::object({{"workbench", cfg.layout.workbench},
                           {"arrangements", std::move(arrangements)}})}});

  // Whole or not at all: it is written on every launch and every tab switch,
  // so a power cut is bound to land on a write sooner or later.
  return phWriteFileAtomically(path, tbl.dump(PhArchive::Format::TOML),
                               /*text=*/true);
}
