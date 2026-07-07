#include "PhPythonLanguage.hpp"
#include "PhPythonBindings.hpp"
#include "PhReflection.hpp"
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

void PhPythonLanguage::executeString(const std::string &code) {
  PhScriptResult result = runString(code);
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
}

void PhPythonLanguage::executeFile(const std::string &path) {
  PhScriptResult result = runFile(path);
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
}

PH_REGISTRATION {
  PhType<PhPythonLanguage>("PhPythonLanguage")
      .constructor<>()
      .base_class<PhScriptingLanguage>()
      .base_class<PhObject>()
      .method("getName", &PhPythonLanguage::getName)
      .method("getExtension", &PhPythonLanguage::getExtension)
      .method("runString", &PhPythonLanguage::runString)
      .parameter_names({"code"})
      .method("runStringWithContext", &PhPythonLanguage::runStringWithContext)
      .parameter_names({"code", "context"})
      .method("runFile", &PhPythonLanguage::runFile)
      .parameter_names({"path"})
      .method("complete", &PhPythonLanguage::complete)
      .parameter_names({"code", "cursor"})
      .defaults({-1})
      .method("completeWithContext", &PhPythonLanguage::completeWithContext)
      .parameter_names({"code", "cursor", "context"})
      .method("executeString", &PhPythonLanguage::executeString)
      .parameter_names({"code"})
      .method("executeFile", &PhPythonLanguage::executeFile)
      .parameter_names({"path"});
}
