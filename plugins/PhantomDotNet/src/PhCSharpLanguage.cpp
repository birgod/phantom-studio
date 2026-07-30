#include "PhCSharpLanguage.hpp"

#include "PhCSharpDomain.hpp"

#include <PhEngine.hpp>

namespace {

const std::string kName = "csharp";
const std::string kExtension = ".cs";

} // namespace

const std::string &PhCSharpLanguage::getName() { return kName; }

const std::string &PhCSharpLanguage::getExtension() { return kExtension; }

PhScriptLanguageCaps PhCSharpLanguage::caps() const {
  PhScriptLanguageCaps caps;
  caps.classes = true;
  caps.imports = true;
  caps.hotReload = true;
  caps.compile = true;
  // Completion comes from an external language server, not from this backend.
  return caps;
}

std::shared_ptr<PhScriptDomain> PhCSharpLanguage::createDomain() {
  const std::string projectRoot = PhEngine::getInstance().getProjectRoot();
  if (projectRoot.empty())
    return nullptr; // nothing to compile until a project is open
  return std::make_shared<PhCSharpDomain>(projectRoot);
}

PhScriptResult PhCSharpLanguage::runString(const std::string &) {
  return PhScriptResult::fail(
      "C# has no expression evaluation; put the code in "
      "a script class instead");
}
