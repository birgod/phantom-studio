#include "settings/PhStartupSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhEnum<PhStartupMode>("StartupMode")
      .module("Editor")
      .value("Editor", PhStartupMode::Editor)
      .value("Tray", PhStartupMode::Tray);

  PhType<PhStartupSettings>("StartupSettings")
      .module("Editor")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      .typeMeta(PhMeta::Category, "Startup")
      .property("mode", &PhStartupSettings::mode)
      .meta(PhMeta::Description,
            "How the editor comes up when it opens this project at launch. "
            "Tray hides it to the system tray with the outputs running -- for "
            "a show machine that starts the project on its own. --editor on "
            "the command line overrides it for one run.")
      .property("workbench", &PhStartupSettings::workbench)
      .meta(PhMeta::Description,
            "The workbench the editor shows when it opens this project, by "
            "id (a plugin's is '<plugin>.<id>'). Empty, or one that is not "
            "there, is the workbench of docked panels last worked in.");
}
