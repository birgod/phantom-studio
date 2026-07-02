#pragma once

#include "PhApi.hpp"
#include <string>

struct PH_API PhScriptResult {
  bool success = false;
  std::string output;
  std::string error;
  std::string diagnostic;

  static PhScriptResult ok();
  static PhScriptResult fail(std::string diagnostic);
};
