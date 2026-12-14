#pragma once

#include <os/PhProcess.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptPackage.hpp>
#include <serialization/PhArchive.hpp>

#include <set>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>

// The cargo project a Phantom project's scripts compile as.
//
// One crate for every script in the asset tree, the way the C# side is one
// assembly: it is what lets one script name a type from another without an
// author-maintained manifest. What Rust adds is that a crate has to *declare*
// its modules, so the module tree is generated too -- an author writes files,
// not `mod` lines.
class PhRustProject {
public:
  struct BuildResult {
    bool success = false;
    std::string libraryPath;
    std::string diagnostic;
    // What the compiler said, one item per message with the line it points at.
    std::vector<PhScriptDiagnostic> diagnostics;
  };

  // `crateDir` holds the crates that ship with the plugin (`phantom` and
  // `phantom-macro`). The generated engine API is a third crate, written under
  // `buildRoot` when reflection has been asked for it.
  // What a cargo run said.
  struct ToolResult {
    int code = -1;
    std::string output; // its last lines
    bool stopped = false;
  };

  PhRustProject(std::string cargo, std::string projectRoot,
                std::string buildRoot, std::string crateDir);

  // Where a project's build goes.
  static std::string buildRootOf(const std::string &projectRoot);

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

  // What the last successful fetch was of: its packages, then the lock it
  // left. Empty when none was. Builds depend on exactly these, offline.
  std::string fetchedText() const;
  std::vector<PhScriptPackage> fetchedPackages() const;
  bool setFetched(const std::vector<PhScriptPackage> &packages,
                  const std::string &lockText);
  void clearFetched();
  static std::string fetchedTextOf(const std::vector<PhScriptPackage> &packages,
                                   const std::string &lockText);

  std::string lockPath() const;

  // Where a script kept inside its asset is written so the compiler can see it.
  std::string stagedPathFor(const std::string &moduleId) const;
  bool stageSource(const std::string &moduleId, const std::string &code);
  void unstageSource(const std::string &moduleId);

  // Remembers where a module's file is, whether staged or authored in place.
  // The module tree is generated from this, so a script the engine never asked
  // about still compiles -- it is in the asset tree, and the crate is the whole
  // tree.
  void setModuleFile(const std::string &moduleId, const std::string &path);
  void forgetModule(const std::string &moduleId);

  // True when the library on disk was built from exactly these files as they
  // are now. Without it, every launch of the editor pays for a build to arrive
  // at the file that is already there.
  bool isUpToDate() const;

  BuildResult build();

  const std::string &libraryPath() const { return _libraryPath; }

  // Whether this machine has a cargo that runs, for build() to use.
  bool canBuild() const;
  // The library a build leaves beside its record, and whether it was built
  // from the scripts as they are now, wherever the project was then. Where
  // nothing can build, that is the one to load: how an export runs without
  // cargo.
  std::string prebuiltLibraryPath() const;
  bool prebuiltMatches() const;
  // What packages it was built with, and their lock (fetchedTextOf's shape).
  std::string prebuiltPackagesText() const;
  static std::vector<PhScriptPackage>
  packagesOfRecord(const std::string &record);

private:
  // With the fetched packages.
  bool writeManifest();
  bool writeManifestFor(const std::vector<PhScriptPackage> &packages);
  std::vector<PhProcess::EnvVar> environment() const;
  // --config with the registries, when there are any.
  std::vector<std::string> configArguments() const;
  std::string fetchedPath() const;
  // The scripts the library compiles, as phScriptSourceRecord has them.
  std::string sourceRecord() const;
  bool writeModuleTree();
  std::vector<std::string> buildInputs() const;
  std::string inputManifestPath() const;
  std::string recordedInputs() const;
  // A compiler message as a diagnostic: its primary span, resolved to an
  // absolute path. A file that is a staged copy names no file of the project's.
  PhScriptDiagnostic diagnosticOf(const PhArchive &message) const;

  std::string _cargo;
  std::string _projectRoot;
  std::string _buildRoot;
  std::string _crateDir;
  std::string _manifestPath; // Cargo.toml
  std::string _libraryPath;  // the cdylib cargo produces
  std::set<std::string> _staged;
  // moduleId -> the file that holds it.
  std::unordered_map<std::string, std::string> _moduleFiles;
};
