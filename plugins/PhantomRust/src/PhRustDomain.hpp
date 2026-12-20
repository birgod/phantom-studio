#pragma once

#include <scripting/PhScriptDomain.hpp>
#include "PhRustLibrary.hpp"
#include "PhRustProject.hpp"

#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// Rust's execution world for one project.
//
// One crate, one cdylib, one generation at a time -- the same bargain the C#
// domain makes with its assembly, and for the same reason: the compiler
// compiles the project, not a file. So a reload replaces everything, and every
// instance handed out has to be rebuilt.
class PhRustDomain : public PhScriptDomain {
public:
  PhRustDomain(std::string cargo, std::string projectRoot,
               std::string crateDir);

  const std::string &languageName() const override;

  void stageModule(const PhScriptModuleSource &source) override;
  bool prepareBuild(bool wait) override;
  bool takeInstancesInvalidated() override;

  PhScriptModuleResult loadModule(const PhScriptModuleSource &source) override;
  bool unloadModule(const std::string &moduleId) override;
  std::vector<std::string> moduleIds() const override;
  std::vector<PhScriptClass>
  classesOf(const std::string &moduleId) const override;

  std::unique_ptr<PhScriptInstance> instantiate(const std::string &className,
                                                PhObject *host) override;

  PhAudioNativeProcessorApi
  audioProcessorApi(const std::string &className) override;

private:
  // Loads the built library and re-reads every class from it. One build
  // describes the whole project, so this replaces the module table wholesale --
  // which is what makes a deleted class disappear.
  bool describe(const std::string &libraryPath, std::string &diagnostic);

  // A path nothing has loaded before. Two generations sharing a file name would
  // have the loader answer with the mapping it already has, silently keeping
  // the previous build alive.
  std::string stagedLibraryPath();

  std::string moduleIdForSource(const std::string &sourceFile) const;

  std::string _projectRoot;
  std::string _crateDir;
  PhRustProject _project;

  // The generation currently answering. Older ones are released here and stay
  // mapped; see PhRustLibrary for why they are never unloaded.
  std::shared_ptr<PhRustLibrary> _library;
  int _generation = 0;

  std::map<std::string, std::vector<PhScriptClass>> _modules;
  std::vector<PhScriptEnum> _enums;
  std::unordered_map<std::string, size_t> _sourceHashes;
  std::unordered_map<std::string, std::string> _moduleForFile;
  std::unordered_map<std::string, std::string> _moduleForClass;
  std::string _stagingModuleId;

  std::future<PhRustProject::BuildResult> _building;
  bool _dirty = false;
  // The fetch the last build was started against.
  std::string _fetchedSeen;
  bool _instancesInvalidated = false;
  // How many plugins were loaded when the generated engine API was written:
  // they are what settles it, and they only ever come.
  std::optional<size_t> _apiPlugins;
  std::string _lastDiagnostic;
  std::vector<PhScriptDiagnostic> _lastDiagnostics;
};
