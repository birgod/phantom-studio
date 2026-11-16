#pragma once

#include <scripting/PhScriptDomain.hpp>

#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json_fwd.hpp>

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
  PhRustProject(std::string cargo, std::string projectRoot,
                std::string buildRoot, std::string crateDir);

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

  // True when the library on disk was built from exactly these files, none of
  // which has changed since. Without it, every launch of the editor pays for a
  // build to arrive at the file that is already there.
  bool isUpToDate() const;

  BuildResult build();

  const std::string &libraryPath() const { return _libraryPath; }

private:
  bool writeManifest();
  bool writeModuleTree();
  std::vector<std::string> buildInputs() const;
  std::string inputManifestPath() const;
  std::string recordedInputs() const;
  // A compiler message as a diagnostic: its primary span, resolved to an
  // absolute path. A file that is a staged copy names no file of the project's.
  PhScriptDiagnostic diagnosticOf(const nlohmann::json &message) const;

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
