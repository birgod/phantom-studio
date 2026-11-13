#include "PhStartupSettings.hpp"
#include <PhReflection.hpp>

PH_REGISTRATION {
  PhEnum<PhStartupMode>("StartupMode")
      .module("Editor")
      .value("Editor", PhStartupMode::Editor)
      .value("Tray", PhStartupMode::Tray);

  PhType<PhStartupSettings>("StartupSettings")
      .module("Editor")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Editor")
      .type_meta(PhMeta::Category, "Startup")
      .property("mode", &PhStartupSettings::mode)
      .meta(PhMeta::Description,
            "How the editor comes up when it opens this project at launch. "
            "Tray hides it to the system tray with the outputs running -- for "
            "a show machine that starts the project on its own. --editor on "
            "the command line overrides it for one run.")
      .property("scenes", &PhStartupSettings::scenes)
      .meta(PhMeta::Description,
            "Scenes opened when the editor starts with this project "
            "(assets://Show.asset), as well as the ones it was left with. Set "
            "them from Window > Scenes > Open These at Launch. Kept in the "
            "project, so a show machine opens them even if its session is "
            "lost.");
}
