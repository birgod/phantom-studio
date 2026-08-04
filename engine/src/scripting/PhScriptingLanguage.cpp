#include "PhReflection.hpp"
#include <PhScriptingLanguage.hpp>
#include <fstream>
#include <sstream>

std::vector<std::string> PhScriptingLanguage::getExtensions() {
  return {getExtension()};
}

std::string PhScriptingLanguage::getDisplayName() { return getName(); }

std::string PhScriptingLanguage::getSourceTemplate(const std::string &,
                                                   const std::string &) {
  return {};
}

PhScriptLanguageCaps PhScriptingLanguage::caps() const {
  PhScriptLanguageCaps caps;
  caps.evaluate = true;
  return caps;
}

std::shared_ptr<PhScriptDomain> PhScriptingLanguage::createDomain() {
  return nullptr;
}

PhScriptResult
PhScriptingLanguage::runStringWithContext(const std::string &code,
                                          const PhScriptContext &context) {
  (void)context;
  return runString(code);
}

// Read-then-run is the only file semantics the engine needs; a backend whose
// language gives the file its own identity (__file__, an assembly path)
// overrides this.
PhScriptResult PhScriptingLanguage::runFile(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open())
    return PhScriptResult::fail("Failed to open script file: " + path);

  std::ostringstream buffer;
  buffer << file.rdbuf();
  return runString(buffer.str());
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
  PhType<PhScriptingLanguage>("ScriptingLanguage")
      .module("Scripting")
      .method("getName", &PhScriptingLanguage::getName)
      .method("getExtension", &PhScriptingLanguage::getExtension)
      .method("runString", &PhScriptingLanguage::runString)
      .params({"code"})
      .method("runStringWithContext",
              &PhScriptingLanguage::runStringWithContext)
      .params({"code", "context"})
      .method("runFile", &PhScriptingLanguage::runFile)
      .params({"path"})
      .method("complete", &PhScriptingLanguage::complete)
      .params({"code", "cursor"})
      .defaults({-1})
      .method("completeWithContext", &PhScriptingLanguage::completeWithContext)
      .params({"code", "cursor", "context"});
}
