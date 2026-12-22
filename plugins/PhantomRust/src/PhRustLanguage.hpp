#pragma once

#include <scripting/PhScriptingLanguage.hpp>

#include <memory>
#include <string>

// Rust as a scripting language for the engine.
//
// A compiled language, so it declares no `evaluate`: there is no expression to
// run without a build, and pretending otherwise would leave the console
// offering something that cannot work. Completion is not declared either --
// rust-analyzer is what answers that, through the editor's LSP client, and a
// backend claiming it would put a second, worse answer in front of the same
// question.
class PhRustLanguage : public PhScriptingLanguage {
public:
  PhRustLanguage(std::string cargo, std::string crateDir);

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

private:
  std::string _cargo;
  std::string _crateDir;
};
