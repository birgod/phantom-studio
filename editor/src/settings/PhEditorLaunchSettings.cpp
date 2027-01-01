#include "settings/PhEditorLaunchSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhEnum<PhEditorLaunch>("EditorLaunch")
      .module("Editor")
      .value("Home", PhEditorLaunch::Home)
      .value("LastProject", PhEditorLaunch::LastProject);

  PhType<PhEditorLaunchSettings>("EditorLaunchSettings")
      .module("Editor")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      .typeMeta(PhMeta::Category, "General")
      .typeMeta(PhMeta::SettingsTitle, "Launch")
      .property("open", &PhEditorLaunchSettings::open)
      .meta(PhMeta::Description,
            "What the editor shows when it starts: Home, to make, open or "
            "pick a project, or the project open last. --tray always opens "
            "the last project.");
}
