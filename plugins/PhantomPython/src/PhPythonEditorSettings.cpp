#include "PhPythonEditorSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <scripting/PhScriptMeta.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhPythonEditorSettings>("PythonEditorSettings")
      .module("Python")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      // Alongside the engine's own scripting settings: to the person
      // configuring it, this is one more script language.
      .typeMeta(PhMeta::Category, "Scripting")
      .property("languageServer", &PhPythonEditorSettings::languageServer)
      .meta(PhMeta::ScriptLanguageServer, "python")
      .meta(PhMeta::Description,
            "Command that starts a Python language server for the built-in "
            "editor, e.g. \"basedpyright-langserver --stdio\". Empty falls "
            "back to the engine's own completion.");
}
