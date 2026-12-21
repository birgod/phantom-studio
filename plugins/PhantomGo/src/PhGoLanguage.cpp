#include "PhGoLanguage.hpp"

#include <PhEngine.hpp>
#include <reflection/PhParameterInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <scripting/PhScriptLibraryDomain.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptStubGenerator.hpp>
#include <scripting/PhScriptType.hpp>
#include "PhGoProject.hpp"
#include <PhProject.hpp>

#include <format>
#include <typeinfo>

namespace {

const std::string kName = "go";
const std::string kExtension = "go";

std::string zeroOf(const std::string &type) {
  if (type == "float64" || type == "int")
    return "0";
  if (type == "bool")
    return "false";
  if (type == "string")
    return "\"\"";
  return type == "any" ? "nil" : type + "{}";
}

} // namespace

PhGoLanguage::PhGoLanguage(std::string go, std::string runtimeDir)
    : _go(std::move(go)), _runtimeDir(std::move(runtimeDir)) {}

const std::string &PhGoLanguage::name() { return kName; }

const std::string &PhGoLanguage::extension() { return kExtension; }

std::string PhGoLanguage::displayName() { return "Go"; }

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
                                            const std::string &baseType) {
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
    const std::string returns =
        nothing
            ? ""
            : PhScriptStubGenerator::goAnnotation(hook.signature.returnType());
    hooks += std::format("\nfunc (s *{}) {}({}) {}{{{}}}\n", name,
                         PhScriptNaming::pascalCase(hook.signature.name()),
                         parameters, nothing ? "" : returns + " ",
                         nothing ? "" : "\n\treturn " + zeroOf(returns) + "\n");
  }
  return std::format(R"(package scripts

import "phantom/engine"

type {0} struct {{
	engine.{1}
	Speed float64 `ph:"export,min=0,max=1,widget=slider"`
}}

func New{0}() *{0} {{
	return &{0}{{Speed: 1}}
}}
{2})",
                     name, baseType, hooks);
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
