#include "PhRustLanguage.hpp"

#include "PhRustDomain.hpp"

#include <PhEngine.hpp>
#include <PhModuleInfo.hpp>
#include <PhScriptNaming.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>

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

  // No import for `println!`: the generated crate root puts it in textual
  // scope for every script, so a plain one already reaches the engine's log.
  return std::format(R"(use phantom::prelude::*;
{2}
#[ph::script(base = {1})]
pub struct {0} {{
    #[export]
    pub speed: f64,
}}

impl Default for {0} {{
    fn default() -> Self {{
        Self {{ speed: 1.0 }}
    }}
}}

#[ph::hooks]
impl {1} for {0} {{
    fn on_start(&mut self) {{}}

    fn on_update(&mut self, delta_time: f64) {{
        let _ = delta_time;
    }}
}}
)",
                     identifier, baseType, import);
}

std::shared_ptr<PhScriptDomain> PhRustLanguage::createDomain() {
  const std::string projectRoot = PhEngine::getInstance().getProjectRoot();
  if (projectRoot.empty())
    return nullptr; // nothing to compile until a project is open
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
