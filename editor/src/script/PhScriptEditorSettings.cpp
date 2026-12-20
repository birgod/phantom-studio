#include "script/PhScriptEditorSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhScriptEditorSettings>("ScriptEditorSettings")
      .module("Editor")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Editor")
      .type_meta(PhMeta::Category, "Scripting")
      .property("useExternalEditor", &PhScriptEditorSettings::useExternalEditor)
      .meta(PhMeta::Description,
            "Open scripts in the external editor below instead of the "
            "built-in one.")
      .property("externalEditorCommand",
                &PhScriptEditorSettings::externalEditorCommand)
      .meta(PhMeta::EditorVisibleWhen, "useExternalEditor")
      .meta(PhMeta::Description,
            "Command that opens a script, e.g. \"code -g {file}:{line}\". "
            "{file} and {line} are substituted; the project folder is passed "
            "as well so the editor picks up the generated type stubs. Write "
            "{project} yourself to place it differently. Empty uses the "
            "built-in editor.")
      .property("generateTypeStubs", &PhScriptEditorSettings::generateTypeStubs)
      .meta(PhMeta::Description,
            "Keep .phantom/stubs/PhEngine/ up to date so editors and type "
            "checkers know the engine API.");
}
