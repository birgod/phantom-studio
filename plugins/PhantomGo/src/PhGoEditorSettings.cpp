#include "PhGoEditorSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <scripting/PhScriptMeta.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhGoEditorSettings>("GoEditorSettings")
      .module("Go")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      .typeMeta(PhMeta::Category, "Scripting")
      .property("languageServer", &PhGoEditorSettings::languageServer)
      .meta(PhMeta::ScriptLanguageServer, "go")
      .meta(PhMeta::Description,
            "Command that starts a Go language server for the built-in "
            "editor. The default is installed with \"go install "
            "golang.org/x/tools/gopls@latest\". Empty for no completion");
}
