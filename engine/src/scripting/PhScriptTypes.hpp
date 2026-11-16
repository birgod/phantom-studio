#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct PH_API PhScriptContextValue {
  std::string name;
  PhVariant value;
};

struct PH_API PhScriptContext {
  // The value naming the globals code runs in: code run under the same scope
  // sees what earlier code there defined. Unset, it runs in the default scope.
  static constexpr const char *ScopeName = "__phantom_python_scope";

  std::vector<PhScriptContextValue> values;

  void setValue(std::string name, PhVariant value);
  bool hasValue(const std::string &name) const;
  PhVariant value(const std::string &name) const;
  bool removeValue(const std::string &name);
  void clear();
  bool empty() const;
  size_t size() const;
  std::vector<std::string> names() const;
};

struct PH_API PhScriptResult {
  bool success = false;
  PhVariant value;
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

struct PH_API PhScriptLanguageInfo {
  std::string name;
  std::string extension;
  // What a person calls it ("C#", not "csharp"). Falls back to `name`.
  std::string displayName;
};
