#include "PhScriptTypes.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <ranges>
#include <utility>

void PhScriptContext::setValue(std::string name, PhVariant value) {
  for (auto &entry : values) {
    if (entry.name == name) {
      entry.value = std::move(value);
      return;
    }
  }
  values.push_back({std::move(name), std::move(value)});
}

bool PhScriptContext::hasValue(const std::string &name) const {
  return std::ranges::any_of(
      values, [&](const auto &entry) { return entry.name == name; });
}

PhVariant PhScriptContext::value(const std::string &name) const {
  for (const auto &entry : values) {
    if (entry.name == name)
      return entry.value;
  }
  return {};
}

PhScriptResult PhScriptResult::ok() {
  PhScriptResult result;
  result.success = true;
  return result;
}

PhScriptResult PhScriptResult::fail(std::string diagnostic) {
  PhScriptResult result;
  result.success = false;
  result.diagnostic = std::move(diagnostic);
  return result;
}

PhScriptCompletionResult
PhScriptCompletionResult::ok(std::vector<PhScriptCompletion> items) {
  PhScriptCompletionResult result;
  result.success = true;
  result.items = std::move(items);
  return result;
}

PhScriptCompletionResult
PhScriptCompletionResult::fail(std::string diagnostic) {
  PhScriptCompletionResult result;
  result.success = false;
  result.diagnostic = std::move(diagnostic);
  return result;
}

PH_REGISTRATION {
  PhType<PhScriptContextValue>("PhScriptContextValue")
      .constructor<>()
      .property("name", &PhScriptContextValue::name)
      .property("value", &PhScriptContextValue::value);

  PhType<PhScriptContext>("PhScriptContext")
      .constructor<>()
      .property("values", &PhScriptContext::values)
      .method("setValue", &PhScriptContext::setValue)
      .parameter_names({"name", "value"})
      .method("hasValue", &PhScriptContext::hasValue)
      .parameter_names({"name"})
      .method("value", &PhScriptContext::value)
      .parameter_names({"name"});

  PhType<PhScriptResult>("PhScriptResult")
      .constructor<>()
      .property("success", &PhScriptResult::success)
      .property("output", &PhScriptResult::output)
      .property("error", &PhScriptResult::error)
      .property("diagnostic", &PhScriptResult::diagnostic);

  PhType<PhScriptCompletion>("PhScriptCompletion")
      .constructor<>()
      .property("text", &PhScriptCompletion::text)
      .property("display", &PhScriptCompletion::display)
      .property("detail", &PhScriptCompletion::detail)
      .property("kind", &PhScriptCompletion::kind)
      .property("replacementStart", &PhScriptCompletion::replacementStart)
      .property("replacementEnd", &PhScriptCompletion::replacementEnd);

  PhType<PhScriptCompletionResult>("PhScriptCompletionResult")
      .constructor<>()
      .property("success", &PhScriptCompletionResult::success)
      .property("items", &PhScriptCompletionResult::items)
      .property("diagnostic", &PhScriptCompletionResult::diagnostic);
}
