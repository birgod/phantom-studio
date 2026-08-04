#pragma once

#include "PhApi.hpp"
#include "PhFileWatcher.hpp"
#include "PhObject.hpp"
#include "PhScriptDomain.hpp"
#include "PhScriptSource.hpp"
#include "PhScriptTypes.hpp"
#include "PhScriptingLanguage.hpp"
#include "PhSubsystem.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhScriptDomain;
class PhScriptHost;
class PhScriptInstance;
class PhScriptingLanguage;
class PhTypeInfo;

// What attaching a script to a host produced.
struct PH_API PhScriptAttachResult {
  std::unique_ptr<PhScriptInstance> instance;
  std::string className;
  PhTypeInfo *type = nullptr;
  std::string diagnostic;
};

class PH_API PhScriptingServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScriptingServer();
  ~PhScriptingServer() override;

  // Delete copy/move to avoid DLL boundary issues
  PhScriptingServer(const PhScriptingServer &) = delete;
  PhScriptingServer &operator=(const PhScriptingServer &) = delete;
  PhScriptingServer(PhScriptingServer &&) = delete;
  PhScriptingServer &operator=(PhScriptingServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerLanguage(const std::shared_ptr<PhScriptingLanguage> &backend);
  void unregisterLanguage(const std::string &languageName);
  PhScriptResult runString(const std::string &code,
                           const std::string &languageName);
  PhScriptResult runStringWithContext(const std::string &code,
                                      const std::string &languageName,
                                      const PhScriptContext &context);
  PhScriptResult runFile(const std::string &path);
  PhScriptCompletionResult complete(const std::string &code,
                                    const std::string &languageName,
                                    int64_t cursor = -1);
  PhScriptCompletionResult completeWithContext(const std::string &code,
                                               const std::string &languageName,
                                               int64_t cursor,
                                               const PhScriptContext &context);
  // --- Script classes -----------------------------------------------------
  // The domain a language runs its modules in, created on first use. Null when
  // the language is not registered or does not support classes.
  std::shared_ptr<PhScriptDomain> domain(const std::string &languageName);

  // Compile a module and register the classes it defines as reflected types.
  // Reloading is the same call: on failure the previously loaded module and its
  // types stay in place, so a syntax error never takes a live scene down.
  PhScriptModuleResult loadModule(const std::string &languageName,
                                  const PhScriptModuleSource &source);
  bool unloadModule(const std::string &languageName,
                    const std::string &moduleId);

  // The script asset with this id is gone: drop the module it backed and the
  // classes it defined, so nothing keeps offering a script that no longer
  // exists. Objects bound to those classes are left in place and say so (see
  // PhScriptHost::scriptMissing).
  //
  // Called by the asset layer on delete. A no-op for an id no script was loaded
  // from, which is every other kind of asset.
  bool forgetScriptAsset(const std::string &assetId);

  // Make the source's class known and return its reflected type, without
  // running anything. This is what a scene that is loaded but not playing gets:
  // enough to show and serialize the object, nothing that executes.
  PhScriptAttachResult resolveClass(const PhScriptSource &source,
                                    const std::string &ownerId);

  // Resolve the class, then build an instance of it bound to `host`. The
  // script first runs here.
  PhScriptAttachResult attach(const PhScriptSource &source, PhObject *host);

  // Find the script asset an import name refers to. Installed on every domain
  // as its module resolver; public so it can be tested on its own.
  std::optional<PhScriptModuleSource>
  resolveScriptModule(const std::string &languageName,
                      const std::string &importName);

  // The classes a script asset defines, loading its module if needed. Empty
  // when the script does not compile or defines nothing the engine can host --
  // which is what the editor shows instead of offering a broken drop.
  std::vector<PhScriptClass>
  classesOfScript(const std::shared_ptr<PhScriptResource> &script);

  // Why that list was empty, if it was. Empty when the script is fine.
  std::string scriptDiagnostic(const std::shared_ptr<PhScriptResource> &script);

  // What a registered language can do. Default-constructed when it is not
  // registered, which reads as "nothing", and that is the safe answer.
  PhScriptLanguageCaps languageCaps(const std::string &languageName) const;

  // Describe every script asset the project holds, so its classes exist as
  // types before anything asks for one. Without this a script is only known
  // once someone happens to expand its asset, which would leave Add Component
  // and the drop targets showing nothing at all on a freshly opened project.
  //
  // Describing runs no script; a compiled language builds once here.
  size_t discoverProjectScripts();

  // --- Hot reload ---------------------------------------------------------
  // Watch a script's file so an external edit is noticed. Called for every
  // module loaded from a file; harmless to repeat.
  void watchScriptFile(const std::string &path);
  // Queue a module for recompilation. Thread-safe, because file events arrive
  // off the main thread; the work happens in processReloads().
  void queueReload(const std::string &moduleId);

  // Recompile queued modules and return the class names whose definition
  // changed (including ones that disappeared with it). Live instances are NOT
  // rebuilt here: an object may only be touched on its owning runtime thread,
  // so that half is rebuildHosts(), called from inside each runtime.
  //
  // Failures are kept out of the way: a module that no longer compiles keeps
  // its previous definition, and its objects keep running.
  //
  // A language with a build step compiles off this thread. `wait` false -- what
  // the editor passes -- returns nothing while that build is running and leaves
  // the modules queued for the next call, so polling never stalls a frame.
  std::vector<std::string> reloadQueuedModules(bool wait = false);

  // Rebuild the instances of `classNames` among the hosts `accept` says are
  // this caller's to touch. Exported values carry across.
  size_t rebuildHosts(const std::vector<std::string> &classNames,
                      const std::function<bool(PhScriptHost *)> &accept);

  // Both halves at once, for a single-threaded caller (headless, tests).
  // Returns how many modules were reloaded.
  size_t processReloads();

  // Drain the file watcher and queue whatever changed. Separate from
  // processReloads() so a caller can poll often and reload rarely.
  void pollWatchedFiles();

  // The starting contents for a new script of this language, named for the
  // asset and extending `baseTypeName`. Empty when the language has nothing to
  // offer or is not registered.
  std::string getSourceTemplate(const std::string &languageName,
                                const std::string &className,
                                const std::string &baseTypeName) const;

  bool hasLanguage(const std::string &languageName) const;
  std::string getLanguageForExtension(const std::string &extension) const;
  std::string getLanguageForPath(const std::string &path) const;
  std::vector<std::string> getRegisteredLanguages() const;
  std::vector<PhScriptLanguageInfo> getRegisteredLanguageInfos() const;
};
