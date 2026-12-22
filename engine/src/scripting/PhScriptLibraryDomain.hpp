#pragma once

#include "reflection/PhApi.hpp"
#include "scripting/PhScriptDomain.hpp"
#include "scripting/PhScriptLibrary.hpp"
#include "scripting/PhScriptLibraryProject.hpp"

#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// The execution world of a language that compiles to a library.
//
// One library, one generation at a time: the compiler compiles the project, not
// a file, so a reload replaces everything, and every instance handed out has to
// be rebuilt.
class PH_API PhScriptLibraryDomain : public PhScriptDomain {
public:
  explicit PhScriptLibraryDomain(
      std::unique_ptr<PhScriptLibraryProject> project);
  ~PhScriptLibraryDomain() override;

  const std::string &languageName() const override;

  void stageModule(const PhScriptModuleSource &source) override;
  bool prepareBuild(bool wait) override;
  std::vector<std::string> buildFiles() const override;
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

  // A path nothing has loaded before (PhScriptLibrary::load).
  std::string stagedLibraryPath();

  std::string moduleIdForSource(const std::string &sourceFile) const;

  // ⚠️ Before _building, whose end waits for a build that uses it.
  std::unique_ptr<PhScriptLibraryProject> _project;

  // The generation currently answering.
  std::shared_ptr<PhScriptLibrary> _library;
  int _generation = 0;

  std::map<std::string, std::vector<PhScriptClass>> _modules;
  std::vector<PhScriptEnum> _enums;
  std::unordered_map<std::string, size_t> _sourceHashes;
  std::unordered_map<std::string, std::string> _moduleForFile;
  std::unordered_map<std::string, std::string> _moduleForClass;
  std::string _stagingModuleId;

  std::future<PhScriptLibraryProject::BuildResult> _building;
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
