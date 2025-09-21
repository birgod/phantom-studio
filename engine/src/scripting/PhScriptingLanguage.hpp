#pragma once
#include "PhClass.hpp"
#include <string>

class PhScriptingLanguage : public PhClass {
  PH_CLASS(PhScriptingLanguage, PhClass)

public:
  // Core interface
  PH_PURE_VIRTUAL_METHOD(const std::string &, getName);
  PH_PURE_VIRTUAL_METHOD(const std::string &, getExtension);
  PH_PURE_VIRTUAL_METHOD(void, executeString, const std::string &code);
  PH_PURE_VIRTUAL_METHOD(void, executeFile, const std::string &path);
};

PH_REGISTER_ABSTRACT_CLASS(PhScriptingLanguage)
