#include "PhPythonLanguage.hpp"

#include "PhPythonBindings.hpp"
#include "PhPythonDomain.hpp"
#include "PhReflection.hpp"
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

std::string PhPythonLanguage::getSourceTemplate(const std::string &className) {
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

  return "from PhantomEngine.Scene3d import PhComponent3d\n"
         "\n"
         "\n"
         "class " +
         identifier +
         "(PhComponent3d):\n"
         "    speed: float = 1.0\n"
         "\n"
         "    def on_start(self):\n"
         "        pass\n"
         "\n"
         "    def on_update(self, delta):\n"
         "        pass\n";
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
