#pragma once

#include <scripting/PhScriptDomain.hpp>

#include <memory>
#include <string>

#include <pybind11/pybind11.h>

class PhScriptInstance;

// The Python object of a running script. Null for another language's, and for
// none. With the GIL held.
pybind11::object phPythonScriptObject(const PhScriptInstance *instance);

// Python's execution world for the project: one namespace per module, the
// classes they define, and the instances bound to scene objects.
//
// A module is executed in a dict of its own, so two script assets cannot
// clobber each other's globals -- which is what the old "run everything in
// __main__" behaviour did.
class PhPythonDomain : public PhScriptDomain {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPythonDomain();
  ~PhPythonDomain() override;

  PhPythonDomain(const PhPythonDomain &) = delete;
  PhPythonDomain &operator=(const PhPythonDomain &) = delete;

  const std::string &languageName() const override;

  PhScriptModuleResult loadModule(const PhScriptModuleSource &source) override;
  bool unloadModule(const std::string &moduleId) override;

private:
  // Read a script's classes and enums out of its syntax tree. Runs none of it.
  std::vector<PhScriptClass> describeSource(const PhScriptModuleSource &source,
                                            std::vector<PhScriptEnum> &enums);
  // Run a described module, for an instance or an import. Idempotent.
  bool ensureExecuted(const std::string &moduleId);
  // Forget a previous run, so the next one starts from the new code.
  void retractExecution(const std::string &moduleId);

public:
  std::vector<std::string> moduleIds() const override;
  std::vector<PhScriptClass>
  classesOf(const std::string &moduleId) const override;

  std::unique_ptr<PhScriptInstance> instantiate(const std::string &className,
                                                PhObject *host) override;

  PhScriptResult evaluate(const std::string &code,
                          const PhScriptContext &context) override;

private:
  // Puts the script-asset finder on sys.meta_path, once per domain.
  void installFinder();
};
