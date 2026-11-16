#include "settings/PhEditorSettings.hpp"

#include "PhEditor.hpp"
#include "theme/PhTheme.hpp"
#include <reflection/PhReflection.hpp>

#include <QString>

std::string PhEditorSettings::themeOptions() const {
  auto *theme = PhEditor::getInstance().theme();
  if (!theme)
    return {};
  return theme->available().join('\n').toStdString();
}

void PhEditorSettings::applied() {
  // Re-themes everything live (palette, dock chrome, QML bindings). An explicit
  // $PH_THEME is a deliberate override for one run, so leave it alone.
  if (theme.empty() || qEnvironmentVariableIsSet("PH_THEME"))
    return;
  PhEditor::getInstance().setTheme(QString::fromStdString(theme));
}

PH_REGISTRATION {
  PhType<PhEditorSettings>("EditorSettings")
      .module("Editor")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Editor")
      .type_meta(PhMeta::Category, "Appearance")
      .property("theme", &PhEditorSettings::theme)
      .meta("options_method", "themeOptions")
      .meta(PhMeta::Description, "Editor colour theme.")
      .method("themeOptions", &PhEditorSettings::themeOptions);
}
