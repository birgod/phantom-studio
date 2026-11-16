#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Where Python scripting meets the editor.
//
// The plugin owns it rather than the editor, for the same reason the C# one
// does: the setting only means anything while this plugin is loaded, and it
// should appear and disappear with it instead of leaving a field behind for a
// language the build cannot run.
//
// Editor domain, because a headless build never opens a language server. User
// scope, because which tools someone has installed is personal.
class PhPythonEditorSettings : public PhSettings {
public:
  // Command that starts a Python language server for the built-in editor.
  //
  // Defaulted, unlike C#'s: there is one answer that is right almost
  // everywhere, and someone who has it installed should not have to find out
  // its name to get completion.
  std::string languageServer = "basedpyright-langserver --stdio";
};
