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

void PhPythonLanguage::executeString(const std::string &code) {
  try {
    PhPythonBindings::executeString(code);
  } catch (const std::exception &) {
    throw std::runtime_error("Python execution failed");
  }
}

void PhPythonLanguage::executeFile(const std::string &path) {
  std::string code = _impl->readFile(path);
  executeString(code);
}

PH_REGISTRATION {
  PhType<PhPythonLanguage>("PhPythonLanguage")
      .constructor<>()
      .base_class<PhScriptingLanguage>()
      .base_class<PhObject>()
      .method("getName", &PhPythonLanguage::getName)
      .method("getExtension", &PhPythonLanguage::getExtension)
      .method("executeString", &PhPythonLanguage::executeString)
      .method("executeFile", &PhPythonLanguage::executeFile);
}
