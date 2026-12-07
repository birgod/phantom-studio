#pragma once

#include "audio/dsp/PhAudioNativeProcessor.hpp"
#include "reflection/PhApi.hpp"
#include "scripting/PhScriptClass.hpp"
#include "scripting/PhScriptTypes.hpp"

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

// One thing a compiler or interpreter said, and where it said it.
struct PH_API PhScriptDiagnostic {
  std::string file; // absolute; empty when it names no file of the project's
  int line = 0;     // 1-based
  bool warning = false;
  std::string message;
};

struct PH_API PhScriptModuleResult {
  bool success = false;
  std::string moduleId;
  std::vector<PhScriptClass> classes;
  // Enums the module declares. Registered before its classes, since a member
  // names one by name.
  //
  // Whose they are is the language's to say: an interpreted module owns the
  // ones in its own file, while a compiled language has one assembly and no
  // file to attribute them to, so it files them under its own name and reports
  // them whole with every module. Either way the list is complete for whatever
  // it says it owns, which is what lets a deleted enum be retracted.
  std::vector<PhScriptEnum> enums;
  std::string diagnostic;
  // The same diagnostic itemised, when the language can say where each part
  // points. Empty when it cannot, and `diagnostic` is reported whole.
  std::vector<PhScriptDiagnostic> diagnostics;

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

  // A signal-rate processor for a class, or null when this language cannot
  // make one. Deliberately not the value-based call path: that allocates and
  // takes a lock somewhere in every language, which is exactly what must not
  // happen inside the device callback. What crosses instead is the flat C ABI
  // in PhAudioNativeProcessor, filled in by whatever compiled the class.
  //
  // Only asked of a language whose caps say realtimeSafe.
  virtual PhAudioNativeProcessorApi
  audioProcessorApi(const std::string &className) {
    (void)className;
    return {};
  }

  void setModuleResolver(ModuleResolver resolver) {
    _moduleResolver = std::move(resolver);
  }
  // Null-safe: returns nothing when no resolver is installed or nothing
  // matches, which simply means the import fails as it normally would.
  std::optional<PhScriptModuleSource> resolveModule(const std::string &name) {
    return _moduleResolver ? _moduleResolver(name) : std::nullopt;
  }

  // Drops the modules that belong to nothing any more -- an embedded script
  // whose object is gone -- through the server, which knows which objects are
  // alive and owns the classes those modules defined.
  //
  // A compiled language calls it just before a build starts, and only then.
  // Unloading when the object is destroyed would cost a build on every stop,
  // revert and scene switch, where the same objects come straight back; at the
  // moment a build is happening anyway, leaving the dead ones out costs
  // nothing, and leaving them in is what lets a deleted object's class collide
  // with a new one of the same name.
  void setOrphanSweeper(std::function<void()> sweeper) {
    _orphanSweeper = std::move(sweeper);
  }
  void sweepOrphanedModules() {
    if (_orphanSweeper)
      _orphanSweeper();
  }

  // Compile (or recompile) a module. Reloading is the same call with the same
  // id: a failure must leave the previously loaded module in place, so a typo
  // never takes the scene down with it.
  virtual PhScriptModuleResult loadModule(const PhScriptModuleSource &) = 0;

  // --- Compiled languages -------------------------------------------------
  //
  // A language that declares `compile` takes seconds, not microseconds, and a
  // caller polling for external edits cannot stall a frame on it. These two let
  // the build happen off the caller's thread; an interpreter has nothing to do
  // in either and inherits the defaults.

  // Record a module's source for the next build, without compiling it. Called
  // before prepareBuild() so the compiler sees the new text.
  virtual void stageModule(const PhScriptModuleSource &) {}

  // Make the build artifacts current, so a following loadModule() is cheap.
  //
  // False means "still building, ask again" -- the caller should leave the
  // module queued and come back. `wait` blocks until the build finishes, for a
  // caller with nothing else to do (headless, tests); the editor passes false
  // and asks again next frame. A build that fails still returns true: it is
  // finished, and loadModule() is what reports why.
  virtual bool prepareBuild(bool wait) {
    (void)wait;
    return true;
  }

  // Whether the last build threw away the objects this domain had handed out.
  //
  // A compiled language replaces its assembly wholesale, and everything built
  // from the old one dies with it -- so anything still running has to be built
  // again. Reported once and then cleared, because acting on it twice would
  // rebuild objects that are already new. An interpreter reloads a module at a
  // time and never invalidates anything it did not touch.
  virtual bool takeInstancesInvalidated() { return false; }

  // Forget a module. A compiled language leaves it out of the next build
  // rather than building now: the orphan sweep unloads from inside
  // prepareBuild(), and a build of its own there would start another sweep.
  virtual bool unloadModule(const std::string &moduleId) = 0;
  virtual std::vector<std::string> moduleIds() const = 0;
  virtual std::vector<PhScriptClass>
  classesOf(const std::string &moduleId) const = 0;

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
  std::function<void()> _orphanSweeper;
};
