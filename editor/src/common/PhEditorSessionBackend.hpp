#pragma once

#include "PhEditorSession.hpp"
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
  static bool save(const PhEditorSession &session, const std::string &path);
};
