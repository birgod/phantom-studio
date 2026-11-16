#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Which editor opens a script, and whether the engine's type stubs are kept up
// to date for it.
//
// Only what holds for every language. A language server belongs to one
// language, so it is declared by the plugin that brings the language -- which
// is also what makes it appear and disappear with it.
//
// User scope: which editor someone likes is personal, and a team should not
// have to agree on it. Editor domain: a build never opens an editor.
class PhScriptEditorSettings : public PhSettings {
public:
  // Which editor opens a script. Off keeps the command below intact, so
  // switching back and forth costs a checkbox rather than retyping it.
  bool useExternalEditor = false;

  // Command line for the external editor: {file} is the script's path, {line}
  // the line to jump to, {project} the project folder (passed anyway when the
  // command does not mention it, so the editor finds the type stubs).
  std::string externalEditorCommand = "code {project} -g {file}:{line}";

  // Write <project>/.phantom/stubs/PhEngine/ on project load and whenever
  // plugins change what the engine exposes. Off only if something else is
  // managing it.
  bool generateTypeStubs = true;
};
