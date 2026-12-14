#include "PhPythonSettings.hpp"

#include <PhEngine.hpp>
#include <reflection/PhReflection.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include "PhPythonPackages.hpp"

void PhPythonPackageSettings::applied() {
  auto *packages = PhPythonPackages::current();
  if (!packages)
    return;
  packages->settle();
  if (auto *server =
          PhEngine::getInstance().findSubsystem<PhScriptPackageServer>())
    server->sync(packages->language());
}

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
            std::string("Packages from PyPI for the project's scripts. pip "
                        "locks them into pylock.<platform>.toml at the "
                        "project root -- commit it -- and installs binary "
                        "wheels into .phantom/python/<platform>, which an "
                        "export ships"))
      .property("indexes", &PhPythonPackageSettings::indexes)
      .meta("label", std::string("Python Package Indexes"))
      .meta(PhMeta::Description,
            std::string("The project's own indexes (a company's simple "
                        "index), searched for every package: pip cannot "
                        "take one package from one index. To keep PyPI out, "
                        "one replaces the default"));
}
