#include "PhPythonSettings.hpp"

#include <reflection/PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhPythonSettings>("PythonSettings")
      .module("Python")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Scripting")
      .type_meta(PhMeta::Description, "The Python scripts run in.")
      .property("installation", &PhPythonSettings::installation)
      .meta("label", std::string("Python Installation"))
      .meta(PhMeta::Description,
            std::string("A Python " PH_PYTHON_VERSION
                        " installation (the folder python.exe is in) or "
                        "virtual environment whose installed packages "
                        "scripts can import. Empty: only what the plugin "
                        "carries. Read when the plugin starts."));
}
