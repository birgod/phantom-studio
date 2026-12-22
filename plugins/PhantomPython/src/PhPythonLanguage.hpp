#pragma once

#include <scripting/PhScriptingLanguage.hpp>

#include <memory>
#include <string>

class PhPythonLanguage : public PhScriptingLanguage {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPythonLanguage();
  ~PhPythonLanguage() override;

  // Delete copy/move to avoid issues
  PhPythonLanguage(const PhPythonLanguage &) = delete;
  PhPythonLanguage &operator=(const PhPythonLanguage &) = delete;
  PhPythonLanguage(PhPythonLanguage &&) = delete;
  PhPythonLanguage &operator=(PhPythonLanguage &&) = delete;

  // PhScriptingLanguage interface
  const std::string &name() override;
  const std::string &extension() override;
  std::vector<std::string> extensions() override;
  std::string displayName() override;
  PhScriptSyntax syntax() override;
  std::string getSourceTemplate(const std::string &className,
                                const std::string &baseType,
                                const std::string &folder) override;
  PhScriptResult runString(const std::string &code) override;
  PhScriptResult runStringWithContext(const std::string &code,
                                      const PhScriptContext &context) override;
  PhScriptResult runFile(const std::string &path) override;
  PhScriptCompletionResult complete(const std::string &code,
                                    int64_t cursor) override;
  PhScriptCompletionResult
  completeWithContext(const std::string &code, int64_t cursor,
                      const PhScriptContext &context) override;

  PhScriptLanguageCaps caps() const override;
  std::shared_ptr<PhScriptDomain> createDomain() override;
};
