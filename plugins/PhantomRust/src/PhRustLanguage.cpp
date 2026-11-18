#include "PhRustLanguage.hpp"

#include <PhEngine.hpp>
#include <reflection/PhModuleInfo.hpp>
#include <reflection/PhParameterInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptStubGenerator.hpp>
#include <scripting/PhScriptType.hpp>
#include "PhRustDomain.hpp"
#include <PhProject.hpp>

#include <format>

namespace {
const std::string kName = "rust";
const std::string kExtension = "rs";
} // namespace

PhRustLanguage::PhRustLanguage(std::string cargo, std::string crateDir)
    : _cargo(std::move(cargo)), _crateDir(std::move(crateDir)) {}

const std::string &PhRustLanguage::getName() { return kName; }

const std::string &PhRustLanguage::getExtension() { return kExtension; }

std::string PhRustLanguage::getDisplayName() { return "Rust"; }

PhScriptLanguageCaps PhRustLanguage::caps() const {
  PhScriptLanguageCaps caps;
  caps.evaluate = false;
  caps.classes = true;
  caps.imports = true;
  caps.hotReload = true;
  caps.completion = false;
  caps.compile = true;
  // The only backend that can be: no collector to stop the world, no lock to
  // wait on. What that buys is classes the signal graph will accept.
  caps.realtimeSafe = true;
  return caps;
}

std::string PhRustLanguage::getSourceTemplate(const std::string &className,
                                              const std::string &baseType) {
  // A struct, its defaults, and the trait for the base it extends.
  //
  // The trait is generated from reflection, so which hooks it declares is not
  // decided here: a new scriptable base needs no change in this file, and an
  // unimplemented hook keeps the default the generator gave it.
  const std::string identifier = PhScriptNaming::classIdentifier(className);

  // Where the trait lives. The generated crate puts each engine module in a
  // module of its own, and the base names which -- so the import is derived
  // rather than guessed, and a base a plugin registered imports correctly.
  std::string traitModule;
  if (PhTypeInfo *base = PhTypeRegistry::getTypeByName(baseType))
    if (PhModuleInfo *module = base->getModule())
      traitModule = PhScriptNaming::snakeCase(module->getName());

  const std::string import =
      traitModule.empty()
          ? std::format("use phantom_engine::{};\n", baseType)
          : std::format("use phantom_engine::{}::{};\n", traitModule, baseType);

  // A member of each kind the base can have, because each is one line and it is
  // the line the author edits first.
  //
  // A graph node gets pins as well as an export -- the two are different things
  // and the template is where that shows: a pin is where a value passes
  // through, an export is the node's own state and is saved with the scene.
  PhTypeInfo *base = PhTypeRegistry::getTypeByName(baseType);
  PhTypeInfo *graphNodeType = PhTypeRegistry::getTypeByName("GraphNode");
  const bool graphNode = base && graphNodeType &&
                         (base == graphNodeType ||
                          PhTypeRegistry::isDerivedFrom(base, graphNodeType));

  std::string members;
  std::string defaults;
  if (graphNode) {
    members += "    #[input]\n    pub value: f64,\n";
    members += "    #[output]\n    pub result: f64,\n";
    defaults += "            value: 0.0,\n            result: 0.0,\n";
  }
  // The export carries its hints rather than being a bare `#[export]`: both
  // export the member, and this way the first script an author opens shows
  // where the panel's bounds and widget come from. The same line the C# and
  // Python templates write.
  members += "    #[export(min = 0.0, max = 1.0, widget = \"slider\")]\n"
             "    pub speed: f64,\n";
  defaults += "            speed: 1.0,\n";

  // The hooks the base declares, not a list kept here -- so a base the engine
  // grows later starts its scripts off with the right skeleton, and a base with
  // different hooks (a graph node has no on_update) does not produce a script
  // that implements a trait method the trait does not have.
  std::string hooks;
  for (const PhScriptHookInfo &hook : PhScriptType::hooksFor(baseType)) {
    std::string parameters;
    size_t index = 0;
    for (const PhParameterInfo &parameter : hook.signature.getParameters()) {
      parameters += ", " +
                    (parameter.getName().empty()
                         ? "arg" + std::to_string(index)
                         : PhScriptNaming::snakeCase(parameter.getName())) +
                    ": " +
                    PhScriptStubGenerator::rustAnnotation(parameter.getType());
      ++index;
    }
    const std::string returns =
        PhScriptStubGenerator::rustReturnAnnotation(hook.signature);
    const std::string answer = PhScriptStubGenerator::rustDefaultFor(returns);
    hooks += (hooks.empty() ? "" : "\n") + std::string("    fn ") +
             PhScriptNaming::snakeCase(hook.signature.getName()) +
             "(&mut self" + parameters + ")" +
             (returns == "()" ? "" : " -> " + returns) + " {" +
             (answer.empty() ? "" : "\n        " + answer + "\n    ") + "}\n";
  }

  // No import for `println!`: the generated crate root puts it in textual
  // scope for every script, so a plain one already reaches the engine's log.
  //
  // One crate named, not two: `phantom_engine` re-exports the runtime, so the
  // split between what ships and what is generated stays ours.
  return std::format(R"(use phantom_engine::prelude::*;
{2}
#[ph::script(base = {1})]
pub struct {0} {{
{3}}}

impl Default for {0} {{
    fn default() -> Self {{
        Self {{
{4}        }}
    }}
}}

#[ph::hooks]
impl {1} for {0} {{
{5}}}
)",
                     identifier, baseType, import, members, defaults, hooks);
}

std::shared_ptr<PhScriptDomain> PhRustLanguage::createDomain() {
  const PhProject *project = PhEngine::getInstance().getProject();
  if (!project)
    return nullptr; // nothing to compile until a project is open
  const std::string &projectRoot = project->getRoot();
  return std::make_shared<PhRustDomain>(_cargo, projectRoot, _crateDir);
}

PhScriptResult PhRustLanguage::runString(const std::string &code) {
  (void)code;
  // Declared through caps(), so nothing should reach here. Answering with a
  // diagnostic rather than a silent failure keeps a caller that ignored the
  // capability from looking like it worked.
  return PhScriptResult::fail(
      "Rust is compiled; there is no expression to evaluate without a build");
}
