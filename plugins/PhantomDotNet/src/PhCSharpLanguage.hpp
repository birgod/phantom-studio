#pragma once

#include <scripting/PhScriptingLanguage.hpp>

#include <memory>
#include <string>

// C# as a scripting language for the engine.
//
// A compiled language, so it declares no `evaluate`: there is no expression to
// run without a build, and pretending otherwise would leave the console and the
// expression node offering something that cannot work. Everything else a script
// asset needs -- classes, references between scripts, hot reload -- it does
// have.
class PhCSharpLanguage : public PhScriptingLanguage {
public:
  const std::string &name() override;
  const std::string &extension() override;
  std::string displayName() override;
  PhScriptSyntax syntax() override;
  std::string getSourceTemplate(const std::string &className,
                                const std::string &baseType,
                                const std::string &folder) override;
  PhScriptLanguageCaps caps() const override;

  std::shared_ptr<PhScriptDomain> createDomain() override;
  PhScriptResult runString(const std::string &code) override;
};
