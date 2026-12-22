#include "scripting/PhScriptTypes.hpp"

#include "reflection/PhReflection.hpp"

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

bool PhScriptContext::removeValue(const std::string &name) {
  const auto it = std::ranges::find_if(
      values, [&](const auto &entry) { return entry.name == name; });
  if (it == values.end())
    return false;
  values.erase(it);
  return true;
}

void PhScriptContext::clear() { values.clear(); }

bool PhScriptContext::empty() const { return values.empty(); }

size_t PhScriptContext::size() const { return values.size(); }

std::vector<std::string> PhScriptContext::names() const {
  std::vector<std::string> result;
  result.reserve(values.size());
  for (const auto &entry : values)
    result.push_back(entry.name);
  return result;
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
  PhType<PhScriptContextValue>("ScriptContextValue")
      .module("Scripting")
      .constructor<>()
      .property("name", &PhScriptContextValue::name)
      .property("value", &PhScriptContextValue::value);

  PhType<PhScriptContext>("ScriptContext")
      .module("Scripting")
      .constructor<>()
      .property("values", &PhScriptContext::values)
      .method("setValue", &PhScriptContext::setValue)
      .params({"name", "value"})
      .method("hasValue", &PhScriptContext::hasValue)
      .params({"name"})
      .method("value", &PhScriptContext::value)
      .params({"name"})
      .method("removeValue", &PhScriptContext::removeValue)
      .params({"name"})
      .method("clear", &PhScriptContext::clear)
      .readOnlyProperty("empty", &PhScriptContext::empty)
      .readOnlyProperty("size", &PhScriptContext::size)
      .method("names", &PhScriptContext::names);

  PhType<PhScriptResult>("ScriptResult")
      .module("Scripting")
      .constructor<>()
      .property("success", &PhScriptResult::success)
      .property("value", &PhScriptResult::value)
      .property("output", &PhScriptResult::output)
      .property("error", &PhScriptResult::error)
      .property("diagnostic", &PhScriptResult::diagnostic);

  PhType<PhScriptCompletion>("ScriptCompletion")
      .module("Scripting")
      .constructor<>()
      .property("text", &PhScriptCompletion::text)
      .property("display", &PhScriptCompletion::display)
      .property("detail", &PhScriptCompletion::detail)
      .property("kind", &PhScriptCompletion::kind)
      .property("replacementStart", &PhScriptCompletion::replacementStart)
      .property("replacementEnd", &PhScriptCompletion::replacementEnd);

  PhType<PhScriptCompletionResult>("ScriptCompletionResult")
      .module("Scripting")
      .constructor<>()
      .property("success", &PhScriptCompletionResult::success)
      .property("items", &PhScriptCompletionResult::items)
      .property("diagnostic", &PhScriptCompletionResult::diagnostic);

  PhType<PhScriptSyntax>("ScriptSyntax")
      .module("Scripting")
      .constructor<>()
      .property("keywords", &PhScriptSyntax::keywords)
      .property("lineComment", &PhScriptSyntax::lineComment)
      .property("blockCommentStart", &PhScriptSyntax::blockCommentStart)
      .property("blockCommentEnd", &PhScriptSyntax::blockCommentEnd)
      .property("quotes", &PhScriptSyntax::quotes)
      .property("rawQuotes", &PhScriptSyntax::rawQuotes);

  PhType<PhScriptLanguageInfo>("ScriptLanguageInfo")
      .module("Scripting")
      .constructor<>()
      .property("name", &PhScriptLanguageInfo::name)
      .property("extension", &PhScriptLanguageInfo::extension)
      .property("displayName", &PhScriptLanguageInfo::displayName)
      .property("syntax", &PhScriptLanguageInfo::syntax);
}
