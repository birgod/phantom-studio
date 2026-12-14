#pragma once

#include <scripting/PhScriptPackage.hpp>
#include <settings/PhSettings.hpp>

#include <string>
#include <vector>

// Which Python the scripts run in.
//
// Runtime domain, because the runtime runs scripts too; User scope, because
// where a Python is installed is this machine's business, not the project's.
class PhPythonSettings : public PhSettings {
public:
  // A Python installation, or a virtual environment, of the version the
  // plugin was built for, whose installed packages scripts can import. The
  // interpreter stays the plugin's own; of one version they share an ABI.
  // Read when the plugin starts, so a change waits for the next start.
  std::string installation;
};

// The packages the project's scripts import, installed with the Python the
// plugin carries (PhPythonPackages). Project scope: everyone who opens the
// project, and the program exported from it, gets the same ones.
class PhPythonPackageSettings : public PhSettings {
public:
  std::vector<PhScriptPackage> packages;
  std::vector<PhScriptPackageIndex> indexes;

  void applied() override;
};
