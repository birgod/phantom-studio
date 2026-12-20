#include "PhCSharpEditorSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <scripting/PhScriptMeta.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhCSharpEditorSettings>("CSharpEditorSettings")
      .module("DotNet")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Editor")
      // Alongside the engine's own scripting settings, not in a section of its
      // own: to the person configuring it, this is one more script language.
      .type_meta(PhMeta::Category, "Scripting")
      .property("languageServer", &PhCSharpEditorSettings::languageServer)
      .meta(PhMeta::ScriptLanguageServer, "csharp")
      .meta(PhMeta::Description,
            "Command that starts a C# language server for the built-in "
            "editor, e.g. \"OmniSharp -lsp\". Empty falls back to the "
            "engine's own completion.");
}
