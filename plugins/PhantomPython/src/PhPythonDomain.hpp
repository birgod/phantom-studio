#pragma once

#include <PhScriptDomain.hpp>
#include <memory>
#include <string>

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
