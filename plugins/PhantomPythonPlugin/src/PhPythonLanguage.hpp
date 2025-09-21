#pragma once

#include <PhScriptingLanguage.hpp>
#include <string>

class PhPythonLanguage : public PhScriptingLanguage {
  PH_CLASS(PhPythonLanguage, PhScriptingLanguage)

public:
  PhPythonLanguage();
  ~PhPythonLanguage() override;

  // PhScriptingLanguage interface
  PH_METHOD_OVERRIDE(const std::string &, getName)
  PH_METHOD_OVERRIDE(const std::string &, getExtension)
  PH_METHOD_OVERRIDE(void, executeString, const std::string &code)
  PH_METHOD_OVERRIDE(void, executeFile, const std::string &path)

private:
  std::string _languageName = "python";
  std::string _extension = ".py";
};
