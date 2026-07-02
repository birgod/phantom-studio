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

PH_REGISTRATION {
  PhType<PhScriptingLanguage>("PhScriptingLanguage")
      .method("getName", &PhScriptingLanguage::getName)
      .method("getExtension", &PhScriptingLanguage::getExtension)
      .method("executeString", &PhScriptingLanguage::executeString)
      .parameter_names({"code"})
      .method("executeFile", &PhScriptingLanguage::executeFile)
      .parameter_names({"path"})
      .method("runString", &PhScriptingLanguage::runString)
      .parameter_names({"code"})
      .method("runFile", &PhScriptingLanguage::runFile)
      .parameter_names({"path"});
}
