#include "core/PhString.hpp"
#include "reflection/PhReflection.hpp"
#include <scripting/PhScriptingLanguage.hpp>

#include <fstream>
#include <sstream>

std::vector<std::string> PhScriptingLanguage::extensions() {
  return {extension()};
}

std::string PhScriptingLanguage::displayName() { return name(); }

PhScriptSyntax PhScriptingLanguage::syntax() { return {}; }

std::string PhScriptingLanguage::getSourceTemplate(const std::string &,
                                                   const std::string &,
                                                   const std::string &) {
  return {};
}

std::string PhScriptingLanguage::renameClass(const std::string &code,
                                             const std::string &from,
                                             const std::string &to) {
  if (from.empty() || from == to)
    return code;

  // Whole words only: `Spinner` in `SpinnerBase` is another name, and a
  // substring replace would quietly break it.
  const auto part = [](char ch) {
    return PhString::isAsciiAlnum(ch) || ch == '_';
  };

  std::string out;
  out.reserve(code.size());
  for (size_t at = 0; at < code.size();) {
    const size_t found = code.find(from, at);
    if (found == std::string::npos) {
      out.append(code, at, std::string::npos);
      break;
    }
    const size_t end = found + from.size();
    const bool bounded = (found == 0 || !part(code[found - 1])) &&
                         (end == code.size() || !part(code[end]));
    out.append(code, at, found - at);
    out.append(bounded ? to : from);
    at = end;
  }
  return out;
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
      .method("name", &PhScriptingLanguage::name)
      .method("extension", &PhScriptingLanguage::extension)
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
