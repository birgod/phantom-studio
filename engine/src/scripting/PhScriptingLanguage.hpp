#pragma once

#include <PhApi.hpp>
#include <string>

class PH_API PhScriptingLanguage {
public:
  virtual ~PhScriptingLanguage() = default;
  virtual const std::string &getName() = 0;
  virtual const std::string &getExtension() = 0;
  virtual void executeString(const std::string &code) = 0;
  virtual void executeFile(const std::string &path) = 0;
};
