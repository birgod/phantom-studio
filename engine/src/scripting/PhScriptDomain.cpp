#include "scripting/PhScriptDomain.hpp"

#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "scripting/PhScriptingServer.hpp"

PhScriptModuleResult
PhScriptModuleResult::ok(std::string moduleId,
                         std::vector<PhScriptClass> classes) {
  PhScriptModuleResult result;
  result.success = true;
  result.moduleId = std::move(moduleId);
  result.classes = std::move(classes);
  return result;
}

PhScriptModuleResult PhScriptModuleResult::fail(std::string diagnostic) {
  PhScriptModuleResult result;
  result.success = false;
  result.diagnostic = std::move(diagnostic);
  return result;
}

PhScriptResult PhScriptDomain::evaluate(const std::string &code,
                                        const PhScriptContext &context) {
  (void)code;
  (void)context;
  return PhScriptResult::fail("Language does not support evaluation");
}

void PhScriptDomain::notifyBuilt(bool succeeded) const {
  if (auto *scripting = PhEngine::instance().findSubsystem<PhScriptingServer>())
    scripting->built().notify({languageName(), succeeded});
}

PH_REGISTRATION {
  PhType<PhScriptModuleSource>("ScriptModuleSource")
      .module("Scripting")
      .constructor<>()
      .property("id", &PhScriptModuleSource::id)
      .property("code", &PhScriptModuleSource::code)
      .property("path", &PhScriptModuleSource::path);

  PhType<PhScriptModuleResult>("ScriptModuleResult")
      .module("Scripting")
      .constructor<>()
      .property("success", &PhScriptModuleResult::success)
      .property("moduleId", &PhScriptModuleResult::moduleId)
      .property("diagnostic", &PhScriptModuleResult::diagnostic);
}
