#pragma once

#include "PhCSharpProject.hpp"

#include <PhScriptDomain.hpp>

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
  bool unloadModule(const std::string &moduleId) override;
  std::vector<std::string> moduleIds() const override;
  std::vector<PhScriptClass>
  classesOf(const std::string &moduleId) const override;

  std::unique_ptr<PhScriptInstance> instantiate(const std::string &className,
                                                PhObject *host) override;

  // What the last build said when it failed, for the editor to show.
  const std::string &lastDiagnostic() const { return _lastDiagnostic; }

private:
  // Rebuild the assembly and re-describe everything in it. The diagnostic is
  // the compiler's own output, unedited.
  bool rebuild(std::string &diagnostic);

  // Which module a class belongs to, from the file that declared it.
  std::string moduleIdForSource(const std::string &sourceFile) const;

  std::string _projectRoot;
  PhCSharpProject _project;

  // Module id -> the classes it declares. Modules with no class of their own
  // are still tracked: they may exist only to be referenced by another.
  std::map<std::string, std::vector<PhScriptClass>> _modules;
  std::string _lastDiagnostic;
};
