#include "PhCSharpLanguage.hpp"

#include "PhCSharpDomain.hpp"

#include <PhEngine.hpp>

#include <cctype>

namespace {

const std::string kName = "csharp";
const std::string kExtension = ".cs";

} // namespace

const std::string &PhCSharpLanguage::getName() { return kName; }

const std::string &PhCSharpLanguage::getExtension() { return kExtension; }

std::string PhCSharpLanguage::getDisplayName() { return "C#"; }

std::string PhCSharpLanguage::getSourceTemplate(const std::string &className) {
  // An empty .cs file declares nothing, so a new C# script has to arrive with a
  // class or it cannot be attached to anything. The name comes from the asset,
  // which arrives as a person would write it ("New Script") and has to be made
  // into something C# will accept.
  std::string identifier;
  bool capitalize = true;
  for (const char ch : className) {
    if (std::isalnum(static_cast<unsigned char>(ch))) {
      identifier +=
          capitalize ? char(std::toupper(static_cast<unsigned char>(ch))) : ch;
      capitalize = false;
    } else {
      capitalize = true; // a space or a dash starts the next word
    }
  }
  if (identifier.empty() ||
      std::isdigit(static_cast<unsigned char>(identifier.front())))
    identifier.insert(identifier.begin(), '_');

  // The root for [Export], then the module the base class comes from. Both are
  // written out: nothing is in scope that the file does not say.
  return "using PhantomEngine;\n"
         "using PhantomEngine.Scene3d;\n"
         "\n"
         "public class " +
         identifier +
         " : PhComponent3d\n"
         "{\n"
         "    [Export] public double Speed = 1.0;\n"
         "\n"
         "    public void OnStart()\n"
         "    {\n"
         "    }\n"
         "\n"
         "    public void OnUpdate(double delta)\n"
         "    {\n"
         "    }\n"
         "}\n";
}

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
