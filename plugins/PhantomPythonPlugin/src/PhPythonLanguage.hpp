#pragma once

#include <PhObject.hpp>
#include <PhScriptingLanguage.hpp>
#include <string>

class PhPythonLanguage : public PhScriptingLanguage, public PhObject {
public:
  PhPythonLanguage();
  virtual ~PhPythonLanguage() override;

  // PhScriptingLanguage interface
  const std::string &getName() override;
  const std::string &getExtension() override;
  void executeString(const std::string &code) override;
  void executeFile(const std::string &path) override;

private:
  std::string _languageName = "python";
  std::string _extension = ".py";
};
