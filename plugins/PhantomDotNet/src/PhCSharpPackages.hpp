#pragma once

#include <scripting/PhScriptPackage.hpp>
#include <settings/PhSettings.hpp>

#include <string>
#include <vector>

// The NuGet packages the project's scripts use. Project scope: everyone who
// opens the project, and the program exported from it, gets the same ones.
class PhCSharpPackageSettings : public PhSettings {
public:
  std::vector<PhScriptPackage> packages;

  void applied() override;
};

// C#'s packages: `dotnet restore` locks the project's list into
// packages.lock.json at the project root and fetches what it names into the
// NuGet cache. Only then does the generated .csproj reference them, so a
// build never fetches anything itself. The build copies them beside
// PhantomScripts.dll, where the scripts' load context finds them; managed
// ones are swapped with the next reload, native ones stay loaded.
class PhCSharpPackages : public PhScriptPackageBackend {
public:
  explicit PhCSharpPackages(std::string dotnet);
  ~PhCSharpPackages() override;

  // The one the plugin registered, for its settings section; null when none.
  static PhCSharpPackages *current();

  std::string language() const override { return "csharp"; }
  std::vector<PhScriptPackage> packages() const override;
  bool setPackages(const std::vector<PhScriptPackage> &packages) override;
  bool upToDate(const PhScriptPackageJob &job) override;
  PhScriptPackageStatus sync(const PhScriptPackageJob &job,
                             std::stop_token stop,
                             const Progress &progress) override;
  std::vector<std::string> versions(const std::string &name,
                                    std::string &error) override;

private:
  std::string _dotnet;
};
