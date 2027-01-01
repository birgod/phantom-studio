#include "PhPythonSettings.hpp"

#include <PhEngine.hpp>
#include <reflection/PhReflection.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <settings/PhSettingsMeta.hpp>
#include "PhPythonPackages.hpp"

void PhPythonPackageSettings::applied() {
  auto *packages = PhPythonPackages::current();
  if (!packages)
    return;
  packages->settle();
  if (auto *server =
          PhEngine::instance().findSubsystem<PhScriptPackageServer>())
    server->sync(packages->language());
}

PH_REGISTRATION {
  PhType<PhPythonSettings>("PythonSettings")
      .module("Python")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Scripting")
      .typeMeta(PhMeta::Description, "The Python scripts run in.")
      .property("installation", &PhPythonSettings::installation)
      .meta(PhMeta::Label, "Python Installation")
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .meta(PhMeta::Description,
            std::string("A Python " PH_PYTHON_VERSION
                        " installation (the folder python.exe is in) or "
                        "virtual environment whose installed packages "
                        "scripts can import. Empty: only what the plugin "
                        "carries. Read when the plugin starts."));

  PhType<PhPythonPackageSettings>("PythonPackageSettings")
      .module("Python")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Scripting")
      .typeMeta(PhMeta::Description,
                "The Python packages the project's scripts import.")
      .property("packages", &PhPythonPackageSettings::packages)
      .meta(PhMeta::Label, "Python Packages")
      .meta(PhMeta::Description,
            "Packages from PyPI for the project's scripts. pip "
            "locks them into pylock.<platform>.toml at the "
            "project root -- commit it -- and installs binary "
            "wheels into .phantom/python/<platform>, which an "
            "export ships")
      .property("indexes", &PhPythonPackageSettings::indexes)
      .meta(PhMeta::Label, "Python Package Indexes")
      .meta(PhMeta::Description,
            "The project's own indexes (a company's simple "
            "index), searched for every package: pip cannot "
            "take one package from one index. To keep PyPI out, "
            "one replaces the default");
}
