#include "PhPythonLanguage.hpp"

#include "PhPythonBindings.hpp"
#include "PhPythonDomain.hpp"
#include "PhReflection.hpp"
#include "PhScriptNaming.hpp"
#include "PhScriptStubGenerator.hpp"
#include "PhScriptType.hpp"
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

struct PhPythonLanguage::Impl {
  std::string languageName = "python";
  std::string extension = ".py";

  std::string readFile(const std::string &path) {
    std::ifstream file(path);
    if (!file.is_open()) {
      throw std::runtime_error("Failed to open file: " + path);
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
  }
};

PhPythonLanguage::PhPythonLanguage()
    : PhObject(), _impl(std::make_unique<Impl>()) {}

PhPythonLanguage::~PhPythonLanguage() = default;

const std::string &PhPythonLanguage::getName() { return _impl->languageName; }

const std::string &PhPythonLanguage::getExtension() { return _impl->extension; }

PhScriptResult PhPythonLanguage::runString(const std::string &code) {
  return PhPythonBindings::runString(code);
}

PhScriptResult
PhPythonLanguage::runStringWithContext(const std::string &code,
                                       const PhScriptContext &context) {
  return PhPythonBindings::runStringWithContext(code, context);
}

PhScriptResult PhPythonLanguage::runFile(const std::string &path) {
  try {
    std::string code = _impl->readFile(path);
    return runString(code);
  } catch (const std::exception &e) {
    return PhScriptResult::fail(e.what());
  }
}

PhScriptCompletionResult PhPythonLanguage::complete(const std::string &code,
                                                    int64_t cursor) {
  return PhPythonBindings::complete(code, cursor);
}

PhScriptCompletionResult
PhPythonLanguage::completeWithContext(const std::string &code, int64_t cursor,
                                      const PhScriptContext &context) {
  return PhPythonBindings::completeWithContext(code, cursor, context);
}

std::vector<std::string> PhPythonLanguage::getExtensions() {
  return {".py", ".pyw"};
}

std::string PhPythonLanguage::getDisplayName() { return "Python"; }

namespace {

// deltaTime -> delta_time. The engine's own spelling is what a hook is declared
// in; a Python file using it would read as a transcription.
//
// PhScriptNaming, not a rule of its own: the binding, the stubs and this
// template have to agree on what a member is called, and a second spelling of
// the same idea is a second thing to keep in step. The one here got toRGBA8
// wrong (to_r_g_b_a8), which is exactly how that goes.
std::string snakeCase(const std::string &name) {
  return PhScriptNaming::snakeCase(name);
}

} // namespace

std::string PhPythonLanguage::getSourceTemplate(const std::string &className,
                                                const std::string &baseType) {
  // An empty .py is a valid module that declares nothing, so a new script made
  // from it could never be attached to anything -- the class has to be there
  // from the start. The name comes from the asset and arrives as a person would
  // write it ("New Script"), so it is made into an identifier first.
  std::string identifier;
  bool capitalize = true;
  for (const char ch : className) {
    if (std::isalnum(static_cast<unsigned char>(ch))) {
      identifier +=
          capitalize ? char(std::toupper(static_cast<unsigned char>(ch))) : ch;
      capitalize = false;
    } else {
      capitalize = true; // a space or a dash starts the next word
    }
  }
  if (identifier.empty() ||
      std::isdigit(static_cast<unsigned char>(identifier.front())))
    identifier.insert(identifier.begin(), '_');

  PhTypeInfo *base = PhTypeRegistry::getTypeByName(baseType);
  if (!base)
    return {};
  const std::string baseName = "Ph" + baseType;
  const std::string module =
      base->getModule() ? base->getModule()->getName() : std::string();

  // The hooks this base declares -- not a list kept here, so a base the engine
  // grows later starts its scripts off with the right skeleton without this
  // file changing.
  //
  // Spelled the way Python spells everything else the engine exposes: a
  // template writing `onUpdate` would hand the author a method that never runs,
  // since the name the binding looks up is on_update.
  //
  // @override because the stubs declare these on the base, so a type checker
  // reports an undecorated one (basedpyright's reportImplicitOverride). It also
  // earns its keep: rename a hook and the checker points at the script instead
  // of leaving a method that silently stops running.
  //
  // Annotated for the same reason, and through the stub generator's own
  // mapping: the annotations are checked against the stubs it writes, so the
  // two agree by construction rather than by a second table kept in step.
  std::string hooks;
  for (const PhScriptHookInfo &hook : PhScriptType::hooksFor(baseType)) {
    hooks += "\n    @override\n    def " + snakeCase(hook.signature.getName()) +
             "(self";
    size_t index = 0;
    for (const PhParameterInfo &parameter : hook.signature.getParameters()) {
      hooks += ", " +
               (parameter.getName().empty() ? "arg" + std::to_string(index)
                                            : snakeCase(parameter.getName())) +
               ": " +
               PhScriptStubGenerator::pythonAnnotation(parameter.getType());
      ++index;
    }
    const std::string returns =
        PhScriptStubGenerator::pythonReturnAnnotation(hook.signature);
    // A hook that answers with a value has no blank answer to write -- C# says
    // `return default`, Python says outright that the method is not written
    // yet, and either way the author has to fill it in.
    hooks += ") -> " + returns + ":\n        " +
             (returns == "None" ? "pass" : "raise NotImplementedError") + "\n";
  }

  // A member of each kind the base can have, because each is one line and it is
  // the line the author edits first.
  //
  // A graph node gets pins as well as an export -- the two are different things
  // and the template is where that shows: a pin is where a value passes
  // through, an export is the node's own state and is saved with the scene. A
  // node with no pins would also do nothing and connect to nothing.
  //
  // The export is written through export() rather than as a bare value: both
  // say the same thing to the engine, and this way the first script an author
  // opens shows where the panel's bounds and widget come from. A bare `speed:
  // float = 1.0` teaches only that annotating a value exports it.
  const bool graphNode = baseType == "GraphNode";
  const std::string declarations =
      graphNode ? "from PhantomEngine import export, input_port, output_port\n"
                : "from PhantomEngine import export\n";
  std::string members;
  if (graphNode)
    members += "    value: float = input_port(0.0)\n"
               "    result: float = output_port(0.0)\n";
  members +=
      "    speed: float = export(1.0, min=0.0, max=1.0, widget=\"slider\")\n";

  std::string out;
  if (!hooks.empty())
    out += "from typing import override\n\n";
  out += declarations + "from PhantomEngine." + module + " import " + baseName +
         "\n"
         "\n"
         "\n"
         "class " +
         identifier + "(" + baseName + "):\n" + members + hooks;
  return out;
}

PhScriptLanguageCaps PhPythonLanguage::caps() const {
  PhScriptLanguageCaps caps;
  caps.evaluate = true;
  caps.classes = true;
  caps.imports = true;
  caps.hotReload = true;
  caps.completion = true;
  return caps;
}

std::shared_ptr<PhScriptDomain> PhPythonLanguage::createDomain() {
  return std::make_shared<PhPythonDomain>();
}

PH_REGISTRATION {
  PhType<PhPythonLanguage>("PythonLanguage")
      .module("Python")
      .constructor<>()
      .base_class<PhScriptingLanguage>()
      .base_class<PhObject>()
      .method("getName", &PhPythonLanguage::getName)
      .method("getExtension", &PhPythonLanguage::getExtension)
      .method("runString", &PhPythonLanguage::runString)
      .params({"code"})
      .method("runStringWithContext", &PhPythonLanguage::runStringWithContext)
      .params({"code", "context"})
      .method("runFile", &PhPythonLanguage::runFile)
      .params({"path"})
      .method("complete", &PhPythonLanguage::complete)
      .params({"code", "cursor"})
      .defaults({-1})
      .method("completeWithContext", &PhPythonLanguage::completeWithContext)
      .params({"code", "cursor", "context"});
}
