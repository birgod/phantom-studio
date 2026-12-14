#pragma once

#include <scripting/PhScriptDomain.hpp>
#include "PhCSharpProject.hpp"

#include <future>
#include <map>
#include <memory>
#include <string>
#include <vector>

// The C# execution world for one project.
//
// The shape differs from an interpreter's in one way that shows through the
// whole class: C# has no per-file compilation, so loading any module rebuilds
// the whole assembly and re-describes every class in it. loadModule() therefore
// returns the classes of the module it was asked about, while quietly
// refreshing the rest.
class PhCSharpDomain : public PhScriptDomain {
public:
  explicit PhCSharpDomain(std::string projectRoot);

  const std::string &languageName() const override;

  PhScriptModuleResult loadModule(const PhScriptModuleSource &source) override;
  void stageModule(const PhScriptModuleSource &source) override;
  bool prepareBuild(bool wait) override;
  bool takeInstancesInvalidated() override;
  bool unloadModule(const std::string &moduleId) override;
  std::vector<std::string> moduleIds() const override;
  std::vector<PhScriptClass>
  classesOf(const std::string &moduleId) const override;

  std::unique_ptr<PhScriptInstance> instantiate(const std::string &className,
                                                PhObject *host) override;

  // What the last build said when it failed, for the editor to show.
  const std::string &lastDiagnostic() const { return _lastDiagnostic; }

private:
  // Read the built assembly and re-describe every class in it. Runs on the
  // caller's thread, because it calls into the runtime and the managed side is
  // entered from one thread at a time.
  bool describe(const std::string &assemblyPath, std::string &diagnostic);

  // Which module a class belongs to, from the file that declared it.
  std::string moduleIdForSource(const std::string &sourceFile) const;

  std::string _projectRoot;
  PhCSharpProject _project;

  // Module id -> the classes it declares. Modules with no class of their own
  // are still tracked: they may exist only to be referenced by another.
  std::map<std::string, std::vector<PhScriptClass>> _modules;
  // Every enum the assembly declares, which belong to no one file: an enum
  // carries no location in the debug information, and the compilation unit here
  // is the assembly anyway. They are filed under the language's own name and
  // reported whole with every module, so one that was deleted is retracted.
  std::vector<PhScriptEnum> _enums;
  // Last text seen per module, so an unchanged source costs no compile.
  std::map<std::string, size_t> _sourceHashes;
  // Which module a file belongs to, from the ids callers actually use.
  std::map<std::string, std::string> _moduleForFile;
  // Where a class was filed last time, for the one that has no file: a class
  // with no executable code carries no location in the debug information, and
  // being filed nowhere made it silently invisible.
  std::map<std::string, std::string> _moduleForClass;
  // The module most recently staged -- the one whoever is asking is asking
  // about, which is what a class with no location belongs to on its first load.
  std::string _stagingModuleId;
  std::string _lastDiagnostic;
  std::vector<PhScriptDiagnostic> _lastDiagnostics;

  // The compile, running elsewhere. Only the subprocess is off-thread; reading
  // the result back is not, so nothing here is shared with the worker.
  std::future<PhCSharpProject::BuildResult> _building;
  // Sources have changed since the last build was started.
  bool _dirty = true;
  // The restore the last build was started against.
  std::string _restoredSeen;
  // The generated engine API has been written for this session. Once is enough:
  // it is settled by the loaded plugins, and those do not come and go while a
  // project is open.
  bool _apiWritten = false;
  // A build replaced the assembly, so every object from the old one is gone.
  bool _instancesInvalidated = false;
};
