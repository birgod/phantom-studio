#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Where Go scripting meets the editor: which language server this user has.
class PhGoEditorSettings : public PhSettings {
public:
  // gopls reads the project through the go.mod at its folder, which names the
  // generated engine API: a plugin's types are there once it is loaded.
  std::string languageServer = "gopls";
};
