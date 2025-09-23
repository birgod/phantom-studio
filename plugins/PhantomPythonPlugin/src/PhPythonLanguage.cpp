#include "PhPythonLanguage.hpp"
#include "PhPythonBindings.hpp"
#include "PhReflection.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <pybind11/embed.h>

PH_REGISTRATION {
  PhType<PhPythonLanguage>("PhPythonLanguage")
      .constructor()
      .base_class<PhScriptingLanguage>()
      .method("getName", &PhPythonLanguage::getName)
      .method("getExtension", &PhPythonLanguage::getExtension)
      .method("executeString", &PhPythonLanguage::executeString)
      .method("executeFile", &PhPythonLanguage::executeFile);
}

namespace fs = std::filesystem;
namespace py = pybind11;

PhPythonLanguage::PhPythonLanguage() {
  std::cout << "[PhPythonLanguage] Created" << std::endl;
}

PhPythonLanguage::~PhPythonLanguage() {
  std::cout << "[PhPythonLanguage] Destroyed" << std::endl;
}

const std::string &PhPythonLanguage::getName() { return _languageName; }

const std::string &PhPythonLanguage::getExtension() { return _extension; }

void PhPythonLanguage::executeString(const std::string &code) {
  try {
    PhPythonBindings::executeString(code);
  } catch (const py::error_already_set &e) {
    std::cerr << "[PhPythonLanguage] Python execution error:\n"
              << e.what() << std::endl;
    throw std::runtime_error("Python execution failed");
  } catch (const std::exception &e) {
    std::cerr << "[PhPythonLanguage] Execution error: " << e.what()
              << std::endl;
    throw;
  }
}

void PhPythonLanguage::executeFile(const std::string &path) {
  std::ifstream file(path);
  if (!file.is_open()) {
    throw std::runtime_error("Failed to open file: " + path);
  }

  std::string code((std::istreambuf_iterator<char>(file)),
                   std::istreambuf_iterator<char>());
  executeString(code);
}
