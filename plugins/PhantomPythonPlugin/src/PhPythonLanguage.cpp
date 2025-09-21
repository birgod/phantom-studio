#include "PhPythonLanguage.hpp"
#include <Python.h>
#include <fstream>
#include <iostream>
#include <sstream>

PH_REGISTER_CLASS(PhPythonLanguage)

PhPythonLanguage::PhPythonLanguage() {
  if (!Py_IsInitialized()) {
    Py_Initialize();
    std::cout << "Python interpreter initialized." << std::endl;
  }
}

PhPythonLanguage::~PhPythonLanguage() {
  if (Py_IsInitialized()) {
    Py_Finalize();
    std::cout << "Python interpreter finalized." << std::endl;
  }
}

const std::string &PhPythonLanguage::getName() { return _languageName; }

void PhPythonLanguage::executeString(const std::string &code) {
  std::cout << "Executing Python string: " << code << std::endl;
  PyRun_SimpleString(code.c_str());
}

void PhPythonLanguage::executeFile(const std::string &path) {
  std::cout << "Executing Python file: " << path << std::endl;
  std::ifstream file(path);
  if (!file.is_open()) {
    std::cerr << "Error: Could not open Python script file: " << path
              << std::endl;
    return;
  }
  std::stringstream buffer;
  buffer << file.rdbuf();
  PyRun_SimpleString(buffer.str().c_str());
}
