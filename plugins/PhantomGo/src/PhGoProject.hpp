#pragma once

#include <scripting/PhScriptLibraryProject.hpp>
#include <scripting/PhScriptPackageTool.hpp>

#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

// The Go module a Phantom project's scripts compile as.
//
// `project`, at the project's folder: a folder of scripts is a package,
// imported as "project/assets/<folder>". What Go cannot say of a script while
// it runs is generated from its source (go/generate) and given to the compiler
// as files that are not there, so nothing is written among the scripts.
class PhGoProject : public PhScriptLibraryProject {
public:
  // `runtimeDir` holds the `phantom` module that ships with the plugin.
  PhGoProject(std::string go, std::string projectRoot, std::string runtimeDir);

  // Has go.mod name `packages` and what they need, go.sum hold their hashes,
  // and all of it be in go's cache: a build asks the network for nothing.
  //
  // The two are the lock. go.mod says at its top what it was made for, so a
  // package still asked for the same way keeps the version there; `update`
  // takes the newest it may. They are only replaced by ones that worked.
  PhScriptToolResult fetch(const std::vector<PhScriptPackage> &packages,
                           const PhScriptPackageIndexes &indexes, bool update,
                           std::stop_token stop);
  // Back to a go.mod of no packages.
  bool clearPackages();
  // go.mod, then go.sum. Empty when no packages are locked.
  std::string lockText() const;
  // The versions a lock names, dependencies included.
  static std::vector<PhScriptPackageVersion>
  lockedOf(const std::string &lockText);

  // go's environment for them: their addresses in GOPROXY, each with its
  // secret, before the ones this machine asks -- or in their place.
  static std::vector<PhProcess::EnvVar>
  proxiesOf(const PhScriptPackageIndexes &indexes,
            const std::string &machineProxies);

  // Whether there is a go that runs, and the C compiler it needs.
  bool canBuild() const override;
  BuildResult build() override;
  bool writeApi() override;

protected:
  std::vector<std::filesystem::path> buildInputs() const override;

private:
  // The `phantom` module as the project builds against it: the runtime, copied,
  // and the generated engine API. In the project, so go.mod names no path of
  // this machine's.
  std::filesystem::path modulePath() const;
  std::filesystem::path manifestPath() const; // go.mod
  std::filesystem::path sumPath() const;      // go.sum
  // go.mod as a build takes it; what is wrong when it cannot be.
  std::string writeManifest() const;
  // Runs `program` in the project. Its exit code, and all it said.
  int run(const std::string &program, const std::vector<std::string> &args,
          std::string &output) const;
  // `file:line:column: message` lines, of the compiler and of the generator.
  std::vector<PhScriptDiagnostic>
  diagnosticsOf(const std::string &output) const;

  std::string _go;
  std::string _runtimeDir;
};
