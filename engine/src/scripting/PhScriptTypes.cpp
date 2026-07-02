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

PH_REGISTRATION {
  PhType<PhScriptResult>("PhScriptResult")
      .constructor<>()
      .property("success", &PhScriptResult::success)
      .property("output", &PhScriptResult::output)
      .property("error", &PhScriptResult::error)
      .property("diagnostic", &PhScriptResult::diagnostic);
}
