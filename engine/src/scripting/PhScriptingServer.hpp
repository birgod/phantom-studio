#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhScriptDomain.hpp"
#include "PhScriptSource.hpp"
#include "PhScriptTypes.hpp"
#include "PhSubsystem.hpp"
#include <memory>
#include <string>
#include <vector>

class PhScriptDomain;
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

  // Load the source's module if needed, then build an instance of the class it
  // names, bound to `host`.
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

  bool hasLanguage(const std::string &languageName) const;
  std::string getLanguageForExtension(const std::string &extension) const;
  std::string getLanguageForPath(const std::string &path) const;
  std::vector<std::string> getRegisteredLanguages() const;
  std::vector<PhScriptLanguageInfo> getRegisteredLanguageInfos() const;
};
