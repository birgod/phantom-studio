#include "PhRustEditorSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <scripting/PhScriptMeta.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhRustEditorSettings>("RustEditorSettings")
      .module("Rust")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Editor")
      // Alongside the engine's own scripting settings, not in a section of its
      // own: to the person configuring it, this is one more script language.
      .type_meta(PhMeta::Category, "Scripting")
      .property("languageServer", &PhRustEditorSettings::languageServer)
      .meta(PhMeta::ScriptLanguageServer, "rust")
      .meta(PhMeta::Description,
            "Command that starts a Rust language server for the built-in "
            "editor. Defaults to \"rust-analyzer\", which rustup installs "
            "under that name. Empty falls back to the engine's own "
            "completion.");
}
