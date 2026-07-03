#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <string>
#include <vector>

struct PH_API PhScriptResult {
  bool success = false;
  std::string output;
  std::string error;
  std::string diagnostic;

  static PhScriptResult ok();
  static PhScriptResult fail(std::string diagnostic);
};

struct PH_API PhScriptCompletion {
  std::string text;
  std::string display;
  std::string detail;
  std::string kind;
  int64_t replacementStart = 0;
  int64_t replacementEnd = 0;
};

struct PH_API PhScriptCompletionResult {
  bool success = false;
  std::vector<PhScriptCompletion> items;
  std::string diagnostic;

  static PhScriptCompletionResult ok(std::vector<PhScriptCompletion> items);
  static PhScriptCompletionResult fail(std::string diagnostic);
};
