#pragma once

#include "PhApi.hpp"
#include "PhScriptClass.hpp"
#include "PhScriptTypes.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhObject;
class PhScriptInstance;

// Where a module's source came from. `id` is the module's name inside the
// domain (a project-relative path like "scripts/Spinner"), and is what imports
// between script assets resolve against.
struct PH_API PhScriptModuleSource {
  std::string id;
  std::string code;
  // Empty for a module authored inside the project (an embedded script).
  std::string path;
};

struct PH_API PhScriptModuleResult {
  bool success = false;
  std::string moduleId;
  std::vector<PhScriptClass> classes;
  std::string diagnostic;

  static PhScriptModuleResult ok(std::string moduleId,
                                 std::vector<PhScriptClass> classes);
  static PhScriptModuleResult fail(std::string diagnostic);
};

// One language's execution world for one project: the module table, the
// namespace they share, and the classes they define.
//
// A domain is the unit of isolation. Two modules in the same domain can import
// each other; nothing crosses between domains.
class PH_API PhScriptDomain {
public:
  // Resolves an import name to the script that provides it. The domain calls
  // it when a module asks for something it has not loaded; the server supplies
  // it, because knowing which assets exist is the asset layer's business and
  // not a language's.
  using ModuleResolver =
      std::function<std::optional<PhScriptModuleSource>(const std::string &)>;

  virtual ~PhScriptDomain() = default;

  virtual const std::string &languageName() const = 0;

  void setModuleResolver(ModuleResolver resolver) {
    _moduleResolver = std::move(resolver);
  }
  // Null-safe: returns nothing when no resolver is installed or nothing
  // matches, which simply means the import fails as it normally would.
  std::optional<PhScriptModuleSource> resolveModule(const std::string &name) {
    return _moduleResolver ? _moduleResolver(name) : std::nullopt;
  }

  // Compile (or recompile) a module. Reloading is the same call with the same
  // id: a failure must leave the previously loaded module in place, so a typo
  // never takes the scene down with it.
  virtual PhScriptModuleResult loadModule(const PhScriptModuleSource &) = 0;
  virtual bool unloadModule(const std::string &moduleId) = 0;
  virtual std::vector<std::string> moduleIds() const = 0;
  virtual std::vector<PhScriptClass> classesOf(const std::string &moduleId) const = 0;

  // Build an instance of `className` bound to `host`. Null when the class is
  // unknown or construction threw; the diagnostic goes to the log.
  virtual std::unique_ptr<PhScriptInstance>
  instantiate(const std::string &className, PhObject *host) = 0;

  // Free-form evaluation, for the console and the graph's expression node.
  // Only meaningful when the language declares `evaluate`.
  virtual PhScriptResult evaluate(const std::string &code,
                                  const PhScriptContext &context);

private:
  ModuleResolver _moduleResolver;
};
