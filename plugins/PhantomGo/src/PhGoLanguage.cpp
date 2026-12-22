#include "PhGoLanguage.hpp"

#include <PhEngine.hpp>
#include <core/PhString.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhParameterInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <scripting/PhScriptLibraryDomain.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptStubGenerator.hpp>
#include <scripting/PhScriptType.hpp>
#include "PhGoProject.hpp"
#include <PhProject.hpp>

#include <filesystem>
#include <format>
#include <regex>
#include <set>
#include <typeinfo>

namespace fs = std::filesystem;

namespace {

const std::string kName = "go";
const std::string kExtension = "go";

// The package a file in `folder` is of: the one the others there are, or the
// folder's name as Go writes one.
std::string packageOf(const fs::path &folder) {
  static const std::regex kClause(R"((?:^|\n)package[ \t]+(\w+))");
  std::error_code ec;
  for (const auto &entry : fs::directory_iterator(folder, ec)) {
    if (entry.path().extension() != ".go" ||
        entry.path().stem().string().ends_with("_test"))
      continue;
    PhFile file(entry.path().string());
    if (!file.open(PhFile::ReadOnly | PhFile::Text))
      continue;
    const std::string code = file.readAll();
    if (std::smatch match; std::regex_search(code, match, kClause))
      return match[1];
  }
  std::string name;
  for (const char c : PhFilePath::toUtf8(folder.filename()))
    if (PhString::isAsciiAlnum(c) &&
        (!name.empty() || !PhString::isAsciiDigit(c)))
      name += PhString::toAsciiLower(c);
  // Words Go keeps, and the package of a program.
  static const std::set<std::string> kTaken = {
      "break", "case",   "chan",   "const",  "continue",  "default",
      "defer", "else",   "for",    "func",   "go",        "goto",
      "if",    "import", "main",   "map",    "interface", "package",
      "range", "return", "select", "struct", "switch",    "fallthrough",
      "type",  "var",    "engine", "phantom"};
  return name.empty() || kTaken.contains(name) ? "scripts" : name;
}

} // namespace

PhGoLanguage::PhGoLanguage(std::string go, std::string runtimeDir)
    : _go(std::move(go)), _runtimeDir(std::move(runtimeDir)) {}

const std::string &PhGoLanguage::name() { return kName; }

const std::string &PhGoLanguage::extension() { return kExtension; }

std::string PhGoLanguage::displayName() { return "Go"; }

PhScriptSyntax PhGoLanguage::syntax() {
  return {
      .keywords = {"break",     "case",   "chan",    "const",       "continue",
                   "default",   "defer",  "else",    "fallthrough", "for",
                   "func",      "go",     "goto",    "if",          "import",
                   "interface", "map",    "package", "range",       "return",
                   "select",    "struct", "switch",  "type",        "var",
                   "true",      "false",  "nil",     "iota"},
      .lineComment = "//",
      .blockCommentStart = "/*",
      .blockCommentEnd = "*/",
      .quotes = {"\"", "'"},
      .rawQuotes = {"`"}};
}

PhScriptLanguageCaps PhGoLanguage::caps() const {
  PhScriptLanguageCaps caps;
  caps.evaluate = false;
  caps.classes = true;
  caps.imports = true;
  caps.hotReload = true;
  caps.completion = false;
  caps.compile = true;
  // It has a collector.
  caps.realtimeSafe = false;
  return caps;
}

std::string PhGoLanguage::getSourceTemplate(const std::string &className,
                                            const std::string &baseType,
                                            const std::string &folder) {
  const std::string name = PhScriptNaming::classIdentifier(className);
  std::string hooks;
  for (const PhScriptHookInfo &hook : PhScriptType::hooksFor(baseType)) {
    std::string parameters;
    for (const PhParameterInfo &parameter : hook.signature.parameters()) {
      if (!parameters.empty())
        parameters += ", ";
      parameters += (parameter.name().empty() ? "_" : parameter.name()) + " " +
                    PhScriptStubGenerator::goAnnotation(parameter.type());
    }
    const std::type_info *answers = hook.signature.returnTypeId();
    const bool nothing = !answers || *answers == typeid(void);
    PhTypeInfo *returned = hook.signature.returnType();
    hooks += std::format(
        "\nfunc (s *{}) {}({}) {}{{{}}}\n", name,
        PhScriptNaming::pascalCase(hook.signature.name()), parameters,
        nothing ? "" : PhScriptStubGenerator::goAnnotation(returned) + " ",
        nothing
            ? ""
            : "\n\treturn " + PhScriptStubGenerator::goZero(returned) + "\n");
  }
  return std::format(R"(package {3}

import "phantom/engine"

type {0} struct {{
	engine.{1}
	Speed float64 `ph:"export,min=0,max=1,widget=slider"`
}}

func New{0}() *{0} {{
	return &{0}{{Speed: 1}}
}}
{2})",
                     name, baseType, hooks,
                     packageOf(PhFilePath::fromUtf8(folder)));
}

std::string PhGoLanguage::renameClass(const std::string &code,
                                      const std::string &from,
                                      const std::string &to) {
  // What starts one goes by its name.
  return PhScriptingLanguage::renameClass(
      PhScriptingLanguage::renameClass(code, from, to), "New" + from,
      "New" + to);
}

std::shared_ptr<PhScriptDomain> PhGoLanguage::createDomain() {
  const PhProject *project = PhEngine::instance().project();
  if (!project)
    return nullptr; // nothing to compile until a project is open
  return std::make_shared<PhScriptLibraryDomain>(
      std::make_unique<PhGoProject>(_go, project->root(), _runtimeDir));
}

PhScriptResult PhGoLanguage::runString(const std::string &) {
  return PhScriptResult::fail(
      "Go is compiled; there is no expression to evaluate without a build");
}
