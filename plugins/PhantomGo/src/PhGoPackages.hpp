#pragma once

#include <scripting/PhScriptPackage.hpp>
#include <settings/PhSettings.hpp>

#include <string>
#include <vector>

// The modules the project's Go scripts use. Project scope: everyone who opens
// the project, and the program exported from it, gets the same ones.
class PhGoPackageSettings : public PhSettings {
public:
  std::vector<PhScriptPackage> packages;
  std::vector<PhScriptPackageIndex> indexes;

  void applied() override;
};

// Go's packages: `go get` settles the project's list into go.mod and go.sum at
// the project root and downloads what they name into go's cache. A build is
// offline, so nothing is fetched that was not agreed to. The modules are
// compiled into the scripts' library, so a change is in effect after the next
// build; nothing has to start again.
class PhGoPackages : public PhScriptPackageBackend {
public:
  PhGoPackages(std::string go, std::string runtimeDir);
  ~PhGoPackages() override;

  // The one the plugin registered, for its settings section; null when none.
  static PhGoPackages *current();

  std::string language() const override { return "go"; }
  std::vector<PhScriptPackage> packages() const override;
  bool setPackages(const std::vector<PhScriptPackage> &packages) override;
  std::vector<PhScriptPackageIndex> indexes() const override;
  bool upToDate(const PhScriptPackageJob &job) override;
  PhScriptPackageStatus sync(const PhScriptPackageJob &job,
                             std::stop_token stop,
                             const Progress &progress) override;
  std::vector<std::string> versions(const std::string &name,
                                    const PhScriptPackageIndexes &indexes,
                                    std::string &error) override;

private:
  std::string _go;
  std::string _runtimeDir;
};
