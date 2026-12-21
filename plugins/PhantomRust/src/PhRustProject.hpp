#pragma once

#include <os/PhProcess.hpp>
#include <scripting/PhScriptLibraryProject.hpp>
#include <serialization/PhArchive.hpp>

#include <filesystem>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

// The cargo project a Phantom project's scripts compile as.
//
// A crate has to declare its modules, so the module tree is generated: an
// author writes files, not `mod` lines.
class PhRustProject : public PhScriptLibraryProject {
public:
  // What a cargo run said.
  struct ToolResult {
    int code = -1;
    std::string output; // its last lines
    bool stopped = false;
  };

  // `crateDir` holds the crates that ship with the plugin (`phantom` and
  // `phantom-macro`). The generated engine API is a third one, under the build
  // root.
  PhRustProject(std::string cargo, std::string projectRoot,
                std::string crateDir);

  // Fetch `packages` -- Cargo.toml is written with them -- into cargo's
  // cache, keeping the versions Cargo.lock at the project root already
  // pins; `update` works them out again within the listed ranges.
  // `environment` adds to cargo's: a registry's token.
  ToolResult fetch(
      const std::vector<PhScriptPackage> &packages, bool update,
      std::stop_token stop,
      const std::vector<std::pair<std::string, std::string>> &environment = {});

  // The project's indexes as cargo registries, in a file every cargo run is
  // given (--config): the build is offline, but a crates.io replaced by a
  // mirror is still looked for in the mirror's cache. No secret in it.
  // Removed when there are none.
  bool writeRegistries(const PhScriptPackageIndexes &indexes);
  std::string registriesPath() const;
  // The source a package naming one of the project's indexes takes, as the
  // fetched record and Cargo.toml hold it: "registry:<name>".
  static std::vector<PhScriptPackage>
  withRegistries(std::vector<PhScriptPackage> packages,
                 const PhScriptPackageIndexes &indexes);

  std::string lockPath() const;

  bool canBuild() const override;
  BuildResult build() override;
  bool writeApi() override;

protected:
  std::vector<std::filesystem::path> buildInputs() const override;

private:
  // With the fetched packages.
  bool writeManifest();
  bool writeManifestFor(const std::vector<PhScriptPackage> &packages);
  std::vector<PhProcess::EnvVar> environment() const;
  // --config with the registries, when there are any.
  std::vector<std::string> configArguments() const;
  bool writeModuleTree();
  // A compiler message as a diagnostic: its primary span, resolved to an
  // absolute path. A file that is a staged copy names no file of the project's.
  PhScriptDiagnostic diagnosticOf(const PhArchive &message) const;

  std::string _cargo;
  std::string _crateDir;
  std::string _manifestPath; // Cargo.toml
};
