#include "statusbar/PhStatusBarSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhStatusBarSettings>("StatusBarSettings")
      .module("Editor")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      .typeMeta(PhMeta::Category, "Status Bar")
      .property("visible", &PhStatusBarSettings::visible)
      .meta(PhMeta::Description, "The bar along the foot of the window.")
      .property("showProblems", &PhStatusBarSettings::showProblems)
      .meta(PhMeta::Description,
            "How many warnings and errors the log holds, and the last of them.")
      .property("showWork", &PhStatusBarSettings::showWork)
      .meta(PhMeta::Description,
            "What goes on in the background: scenes and assets loading, "
            "shaders compiling, an export.")
      .property("showScene", &PhStatusBarSettings::showScene)
      .meta(PhMeta::Description,
            "How fast the scene worked in runs, and any other that plays and "
            "does not keep up.")
      .property("showOutputs", &PhStatusBarSettings::showOutputs)
      .meta(PhMeta::Description,
            "Frames the outputs dropped in the last minute. Only while there "
            "are outputs.")
      .property("showMemory", &PhStatusBarSettings::showMemory)
      .meta(PhMeta::Description,
            "The memory the editor takes, what the engine has on the GPU, and "
            "how busy it keeps that.");
}
