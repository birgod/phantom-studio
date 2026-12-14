#pragma once

#include <scripting/PhScriptPackage.hpp>
#include <settings/PhSettings.hpp>

#include <string>
#include <vector>

// The crates the project's Rust scripts use. Project scope: everyone who
// opens the project, and the program exported from it, gets the same ones.
class PhRustPackageSettings : public PhSettings {
public:
  std::vector<PhScriptPackage> packages;
  std::vector<PhScriptPackageIndex> indexes;

  void applied() override;
};

// Rust's packages: `cargo fetch` locks the project's list into Cargo.lock at
// the project root and downloads what it names into cargo's cache. Only then
// does the generated Cargo.toml depend on them, and a build runs offline, so
// nothing is fetched -- and no build script runs -- that was not agreed to.
// The crates are compiled into the scripts' library, so a change is in effect
// after the next build; nothing has to start again.
class PhRustPackages : public PhScriptPackageBackend {
public:
  PhRustPackages(std::string cargo, std::string crateDir);
  ~PhRustPackages() override;

  // The one the plugin registered, for its settings section; null when none.
  static PhRustPackages *current();

  std::string language() const override { return "rust"; }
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

  // cargo's environment for them: each secret as the registry's token,
  // CARGO_REGISTRIES_<NAME>_TOKEN.
  static std::vector<std::pair<std::string, std::string>>
  environmentOf(const PhScriptPackageIndexes &indexes);

private:
  std::string _cargo;
  std::string _crateDir;
};
