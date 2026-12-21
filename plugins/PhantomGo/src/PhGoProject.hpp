#pragma once

#include <scripting/PhScriptLibraryProject.hpp>

#include <filesystem>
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
  bool writeManifest() const;
  // Runs `program` in the project. Its exit code, and all it said.
  int run(const std::string &program, const std::vector<std::string> &args,
          std::string &output) const;
  // `file:line:column: message` lines, of the compiler and of the generator.
  std::vector<PhScriptDiagnostic>
  diagnosticsOf(const std::string &output) const;

  std::string _go;
  std::string _runtimeDir;
};
