#include "PhPythonSettings.hpp"

#include <reflection/PhReflection.hpp>
#include "PhPythonPackages.hpp"

void PhPythonPackageSettings::applied() { PhPythonPackages::sync(); }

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

  PhType<PhPythonPackageSettings>("PythonPackageSettings")
      .module("Python")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Scripting")
      .type_meta(PhMeta::Description,
                 "The Python packages the project's scripts import.")
      .property("packages", &PhPythonPackageSettings::packages)
      .meta("label", std::string("Python Packages"))
      .meta(PhMeta::Description,
            std::string("Packages pip installs from PyPI for the project's "
                        "scripts, by name and version: numpy, "
                        "opencv-python-headless>=4.10. Binary wheels only. "
                        "Installed in the background into "
                        ".phantom/python/<platform> in the project, which an "
                        "export ships, so the exported program does not "
                        "install them."));
}
