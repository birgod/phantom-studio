#pragma once

#include "common/PhEditorSession.hpp"

#include <string>

// Reads and writes the per-project session file. Hand-written rather than
// reflection-driven on purpose: none of this is user-facing, so it gains
// nothing from the settings layer's defaults, panel and tool exposure.
class PhEditorSessionBackend {
public:
  // <project>/.phantom/session.toml -- machine-local, never committed.
  static const char *standardPath() {
    return "project://.phantom/session.toml";
  }

  static bool load(PhEditorSession &session, const std::string &path);
  // A scene is kept by where it is in the project (assets://Show.asset), not
  // by where the project happened to be: copied to another folder or drive, it
  // still opens its scenes. Read back as the editor writes paths -- absolute,
  // '/' between the parts -- so a restored scene is the same entry as the one
  // the asset browser opens. A path outside the project is kept as it is.
  static std::string savedScenePath(const std::string &path);
  static std::string scenePathFromSaved(const std::string &saved);
  static bool save(const PhEditorSession &session, const std::string &path);
};
