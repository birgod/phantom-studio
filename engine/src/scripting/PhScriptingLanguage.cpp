#include "PhReflection.hpp"
#include <PhScriptingLanguage.hpp>
#include <exception>

PhScriptResult PhScriptingLanguage::runString(const std::string &code) {
  try {
    executeString(code);
    return PhScriptResult::ok();
  } catch (const std::exception &e) {
    return PhScriptResult::fail(e.what());
  } catch (...) {
    return PhScriptResult::fail("Script execution failed");
  }
}

PhScriptResult
PhScriptingLanguage::runStringWithContext(const std::string &code,
                                          const PhScriptContext &context) {
  (void)context;
  return runString(code);
}

PhScriptResult PhScriptingLanguage::runFile(const std::string &path) {
  try {
    executeFile(path);
    return PhScriptResult::ok();
  } catch (const std::exception &e) {
    return PhScriptResult::fail(e.what());
  } catch (...) {
    return PhScriptResult::fail("Script execution failed");
  }
}

PhScriptCompletionResult PhScriptingLanguage::complete(const std::string &code,
                                                       int64_t cursor) {
  (void)code;
  (void)cursor;
  return PhScriptCompletionResult::ok({});
}

PhScriptCompletionResult PhScriptingLanguage::completeWithContext(
    const std::string &code, int64_t cursor, const PhScriptContext &context) {
  (void)context;
  return complete(code, cursor);
}

PH_REGISTRATION {
  PhType<PhScriptingLanguage>("PhScriptingLanguage")
      .module("Phantom.Scripting")
      .method("getName", &PhScriptingLanguage::getName)
      .method("getExtension", &PhScriptingLanguage::getExtension)
      .method("executeString", &PhScriptingLanguage::executeString)
      .parameter_names({"code"})
      .method("executeFile", &PhScriptingLanguage::executeFile)
      .parameter_names({"path"})
      .method("runString", &PhScriptingLanguage::runString)
      .parameter_names({"code"})
      .method("runStringWithContext",
              &PhScriptingLanguage::runStringWithContext)
      .parameter_names({"code", "context"})
      .method("runFile", &PhScriptingLanguage::runFile)
      .parameter_names({"path"})
      .method("complete", &PhScriptingLanguage::complete)
      .parameter_names({"code", "cursor"})
      .defaults({-1})
      .method("completeWithContext", &PhScriptingLanguage::completeWithContext)
      .parameter_names({"code", "cursor", "context"});
}
