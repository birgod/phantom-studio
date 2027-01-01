#include "settings/PhEditorSettings.hpp"

#include "PhEditor.hpp"
#include "theme/PhTheme.hpp"
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

#include <QString>

std::string PhEditorSettings::themeOptions() const {
  auto *theme = PhEditor::instance().theme();
  if (!theme)
    return {};
  return theme->available().join('\n').toStdString();
}

void PhEditorSettings::applied() {
  // Re-themes everything live (palette, dock chrome, QML bindings). An explicit
  // $PH_THEME is a deliberate override for one run, so leave it alone.
  if (theme.empty() || qEnvironmentVariableIsSet("PH_THEME"))
    return;
  PhEditor::instance().setTheme(QString::fromStdString(theme));
}

PH_REGISTRATION {
  PhType<PhEditorSettings>("EditorSettings")
      .module("Editor")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      .typeMeta(PhMeta::Category, "General")
      .typeMeta(PhMeta::SettingsTitle, "Appearance")
      .property("theme", &PhEditorSettings::theme)
      .meta(PhMeta::OptionsMethod, "themeOptions")
      .meta(PhMeta::Description, "Editor colour theme.")
      .method("themeOptions", &PhEditorSettings::themeOptions);
}
