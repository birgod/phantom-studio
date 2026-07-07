#pragma once

#include "PhScriptTypes.hpp"
#include <string>

class PH_API PhScriptingLanguage {
public:
  virtual ~PhScriptingLanguage() = default;
  virtual const std::string &getName() = 0;
  virtual const std::string &getExtension() = 0;
  virtual void executeString(const std::string &code) = 0;
  virtual void executeFile(const std::string &path) = 0;
  virtual PhScriptResult runString(const std::string &code);
  virtual PhScriptResult runStringWithContext(const std::string &code,
                                              const PhScriptContext &context);
  virtual PhScriptResult runFile(const std::string &path);
  virtual PhScriptCompletionResult complete(const std::string &code,
                                            int64_t cursor);
  virtual PhScriptCompletionResult
  completeWithContext(const std::string &code, int64_t cursor,
                      const PhScriptContext &context);
};
