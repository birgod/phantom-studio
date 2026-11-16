#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Where C# scripting meets the editor.
//
// The plugin owns it rather than the editor: the setting is only meaningful
// while this plugin is loaded, and it appears and disappears with it instead
// of leaving a dead field behind for a language the build cannot run.
//
// Editor domain, because a headless build never opens a language server.
// User scope, because which tools someone has installed is personal -- a
// teammate on another machine has a different path, or none at all.
class PhCSharpEditorSettings : public PhSettings {
public:
  // Command that starts a C# language server for the built-in editor.
  //
  // Empty by default: unlike Python's, there is no one command that is right
  // everywhere, and a wrong one is worse than none -- the editor falls back to
  // its own completion, which is quiet rather than wrong.
  std::string languageServer;
};
