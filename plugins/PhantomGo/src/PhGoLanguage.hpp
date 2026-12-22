#pragma once

#include <scripting/PhScriptingLanguage.hpp>

#include <memory>
#include <string>

// Go as a scripting language for the engine. Compiled, so there is no
// expression to evaluate without a build.
class PhGoLanguage : public PhScriptingLanguage {
public:
  PhGoLanguage(std::string go, std::string runtimeDir);

  const std::string &name() override;
  const std::string &extension() override;
  std::string displayName() override;
  PhScriptSyntax syntax() override;
  std::string getSourceTemplate(const std::string &className,
                                const std::string &baseType,
                                const std::string &folder) override;
  std::string renameClass(const std::string &code, const std::string &from,
                          const std::string &to) override;
  PhScriptLanguageCaps caps() const override;

  std::shared_ptr<PhScriptDomain> createDomain() override;
  PhScriptResult runString(const std::string &code) override;

private:
  std::string _go;
  std::string _runtimeDir;
};
