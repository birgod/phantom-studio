#include "PhScriptTypes.hpp"
#include "PhReflection.hpp"
#include <utility>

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
