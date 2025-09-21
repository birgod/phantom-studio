#pragma once
#include "PhClass.hpp" // PhClassを継承
#include <string>

// A pure interface for a scripting language backend.
// It now inherits from PhClass to be integrated into the object model.
class PhScriptingLanguage : public PhClass {
  PH_CLASS(PhScriptingLanguage, PhClass)

public:
  // Gets the name of the language (e.g., "python")
  PH_PURE_VIRTUAL_METHOD(const std::string &, getName);

  // Executes a string of code
  PH_PURE_VIRTUAL_METHOD(void, executeString, const std::string &code);

  // Executes a script file
  PH_PURE_VIRTUAL_METHOD(void, executeFile, const std::string &path);
};

PH_REGISTER_ABSTRACT_CLASS(PhScriptingLanguage)
