#include "PhPythonLanguage.hpp"

#include "PhPythonBindings.hpp"
#include "PhPythonDomain.hpp"
#include "PhReflection.hpp"
#include "PhScriptType.hpp"
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

struct PhPythonLanguage::Impl {
  std::string languageName = "python";
  std::string extension = ".py";

  std::string readFile(const std::string &path) {
    std::ifstream file(path);
    if (!file.is_open()) {
      throw std::runtime_error("Failed to open file: " + path);
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
  }
};

PhPythonLanguage::PhPythonLanguage()
    : PhObject(), _impl(std::make_unique<Impl>()) {}

PhPythonLanguage::~PhPythonLanguage() = default;

const std::string &PhPythonLanguage::getName() { return _impl->languageName; }

const std::string &PhPythonLanguage::getExtension() { return _impl->extension; }

PhScriptResult PhPythonLanguage::runString(const std::string &code) {
  return PhPythonBindings::runString(code);
}

PhScriptResult
PhPythonLanguage::runStringWithContext(const std::string &code,
                                       const PhScriptContext &context) {
  return PhPythonBindings::runStringWithContext(code, context);
}

PhScriptResult PhPythonLanguage::runFile(const std::string &path) {
  try {
    std::string code = _impl->readFile(path);
    return runString(code);
  } catch (const std::exception &e) {
    return PhScriptResult::fail(e.what());
  }
}

PhScriptCompletionResult PhPythonLanguage::complete(const std::string &code,
                                                    int64_t cursor) {
  return PhPythonBindings::complete(code, cursor);
}

PhScriptCompletionResult
PhPythonLanguage::completeWithContext(const std::string &code, int64_t cursor,
                                      const PhScriptContext &context) {
  return PhPythonBindings::completeWithContext(code, cursor, context);
}

std::vector<std::string> PhPythonLanguage::getExtensions() {
  return {".py", ".pyw"};
}

std::string PhPythonLanguage::getDisplayName() { return "Python"; }

namespace {

// deltaTime -> delta_time. Hook parameters are declared in the engine's own
// spelling; a Python file that used it would read as a transcription.
std::string snakeCase(const std::string &name) {
  std::string out;
  for (const char ch : name) {
    if (std::isupper(static_cast<unsigned char>(ch))) {
      if (!out.empty())
        out.push_back('_');
      out.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
    } else {
      out.push_back(ch);
    }
  }
  return out;
}

} // namespace

std::string PhPythonLanguage::getSourceTemplate(const std::string &className,
                                                const std::string &baseType) {
  // An empty .py is a valid module that declares nothing, so a new script made
  // from it could never be attached to anything -- the class has to be there
  // from the start. The name comes from the asset and arrives as a person would
  // write it ("New Script"), so it is made into an identifier first.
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

  PhTypeInfo *base = PhTypeRegistry::getTypeByName(baseType);
  if (!base)
    return {};
  const std::string baseName = "Ph" + baseType;
  const std::string module =
      base->getModule() ? base->getModule()->getName() : std::string();

  std::string out = "from PhantomEngine." + module + " import " + baseName +
                    "\n"
                    "\n"
                    "\n"
                    "class " +
                    identifier + "(" + baseName +
                    "):\n"
                    "    speed: float = 1.0\n";

  // The hooks the host for this base declares -- not a list kept here, so a
  // base the engine grows later starts its scripts off with the right skeleton
  // without this file changing.
  for (const PhScriptHookInfo &hook : PhScriptType::hooksFor(baseType)) {
    out += "\n    def " + hook.signature.getName() + "(self";
    size_t index = 0;
    for (const PhParameterInfo &parameter : hook.signature.getParameters()) {
      out +=
          ", " + (parameter.getName().empty() ? "arg" + std::to_string(index)
                                              : snakeCase(parameter.getName()));
      ++index;
    }
    out += "):\n        pass\n";
  }
  return out;
}

PhScriptLanguageCaps PhPythonLanguage::caps() const {
  PhScriptLanguageCaps caps;
  caps.evaluate = true;
  caps.classes = true;
  caps.imports = true;
  caps.hotReload = true;
  caps.completion = true;
  return caps;
}

std::shared_ptr<PhScriptDomain> PhPythonLanguage::createDomain() {
  return std::make_shared<PhPythonDomain>();
}

PH_REGISTRATION {
  PhType<PhPythonLanguage>("PythonLanguage")
      .module("Python")
      .constructor<>()
      .base_class<PhScriptingLanguage>()
      .base_class<PhObject>()
      .method("getName", &PhPythonLanguage::getName)
      .method("getExtension", &PhPythonLanguage::getExtension)
      .method("runString", &PhPythonLanguage::runString)
      .params({"code"})
      .method("runStringWithContext", &PhPythonLanguage::runStringWithContext)
      .params({"code", "context"})
      .method("runFile", &PhPythonLanguage::runFile)
      .params({"path"})
      .method("complete", &PhPythonLanguage::complete)
      .params({"code", "cursor"})
      .defaults({-1})
      .method("completeWithContext", &PhPythonLanguage::completeWithContext)
      .params({"code", "cursor", "context"});
}
