#pragma once

#include <PhSettings.hpp>
#include <string>

// Which editor opens a script, and whether the engine's type stubs are kept up
// to date for it.
//
// User scope: which editor someone likes is personal, and a team should not
// have to agree on it. Editor domain: a build never opens an editor.
class PhScriptEditorSettings : public PhSettings {
public:
  // Empty = the internal editor. Otherwise a command line, where {file} is
  // replaced by the script's path and {line} by the line to jump to.
  std::string externalEditorCommand;

  // Write <project>/.phantom/stubs/PhEngine.pyi on project load and whenever
  // plugins change what the engine exposes. Off only if something else is
  // managing the file.
  bool generateTypeStubs = true;
};
