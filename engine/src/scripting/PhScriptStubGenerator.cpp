#include "scripting/PhScriptStubGenerator.hpp"

#include "core/PhString.hpp"
#include "core/PhVersion.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhConstantInfo.hpp"
#include "reflection/PhConstructorInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhParameterInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scripting/PhScriptNaming.hpp"
#include "scripting/PhScriptType.hpp"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string_view>
#include <vector>

namespace {

// The Python spelling of a reflected type or enum: the vendor prefix, put back.
// The binding places every class and enum under this name, and a stub that said
// otherwise would flag working code as an error.
std::string pythonName(const std::string &reflectedName) {
  return "Ph" + reflectedName;
}

} // namespace

// Reflected type -> Python annotation: a reflected type is its class name,
// which the module stub imports when it lives in another module.
std::string PhScriptStubGenerator::pythonAnnotation(const PhTypeInfo *type) {
  if (!type)
    return "Any";

  const std::string &name = type->name();
  // Integers by the names reflection gives them (PhTypeTraits::integerName).
  static const std::map<std::string, std::string> primitives = {
      {"bool", "bool"},       {"char", "str"},
      {"signed char", "int"}, {"unsigned char", "int"},
      {"short", "int"},       {"unsigned short", "int"},
      {"int", "int"},         {"unsigned int", "int"},
      {"long", "int"},        {"unsigned long", "int"},
      {"float", "float"},     {"double", "float"},
      {"string", "str"},      {"Variant", "Any"},
      {"void", "None"},
  };
  if (auto it = primitives.find(name); it != primitives.end())
    return it->second;

  // A keyed container is a dict, not a list. Saying list would have a script
  // hand a sequence to something that only takes a mapping -- which the engine
  // then rejects at the call, with the annotation having said it was fine.
  if (type->isContainer()) {
    const PhContainerInfo *container = type->containerInfo();
    return container && container->type() == PhContainerType::Associative
               ? "dict[str, Any]"
               : "list[Any]";
  }

  // A type nobody registered keeps its C++ spelling, which is not Python and
  // would break the file: mapped where obvious, dropped to Any otherwise.
  if (name.find("vector") != std::string::npos ||
      name.find("span") != std::string::npos)
    return "list[Any]";
  if (name.find("map") != std::string::npos)
    return "dict[str, Any]";

  const bool identifier = !name.empty() &&
                          !PhString::isAsciiDigit(name.front()) &&
                          std::ranges::all_of(name, [](char c) {
                            return PhString::isAsciiAlnum(c) || c == '_';
                          });
  return identifier ? pythonName(name) : "Any";
}

std::string
PhScriptStubGenerator::pythonReturnAnnotation(const PhMethodInfo &method) {
  const std::type_info *id = method.returnTypeId();
  if (!id || *id == typeid(void))
    return "None";
  return pythonAnnotation(method.returnType());
}

namespace {

// The annotations, as the rest of this file says them.
std::string pythonType(const PhTypeInfo *type) {
  return PhScriptStubGenerator::pythonAnnotation(type);
}

std::string pythonReturn(const PhMethodInfo &method) {
  return PhScriptStubGenerator::pythonReturnAnnotation(method);
}

// Python keywords a reflected name could collide with. A stub that does not
// parse is worse than one missing an entry.
bool isPythonKeyword(const std::string &name) {
  static const std::set<std::string> keywords = {
      "False",  "None",   "True",   "and",      "as",     "assert", "async",
      "await",  "break",  "class",  "continue", "def",    "del",    "elif",
      "else",   "except", "for",    "from",     "global", "if",     "import",
      "in",     "is",     "lambda", "not",      "or",     "pass",   "raise",
      "return", "try",    "while",  "with",     "yield"};
  return keywords.contains(name);
}

// A member as Python spells it. Types, enum values and module constants keep
// the engine's spelling -- PI would become `pi`, and an enum value would stop
// looking like the constant it is.
std::string pythonMember(const std::string &name) {
  return PhScriptNaming::snakeCase(name);
}

bool isEmittableName(const std::string &name) {
  if (name.empty() || isPythonKeyword(name))
    return false;
  // Reflected names are identifiers already; operator overloads and template
  // spellings are not, and would break the file.
  return std::ranges::all_of(
      name, [](char c) { return PhString::isAsciiAlnum(c) || c == '_'; });
}

// A constant's annotation, from the value it holds.
std::string pythonValueType(const PhVariant &value) {
  switch (value.valueType()) {
  case PhVariant::ValueType::BOOL:
    return "bool";
  case PhVariant::ValueType::STRING:
    return "str";
  case PhVariant::ValueType::FLOAT:
  case PhVariant::ValueType::DOUBLE:
    return "float";
  case PhVariant::ValueType::INT8:
  case PhVariant::ValueType::INT16:
  case PhVariant::ValueType::INT32:
  case PhVariant::ValueType::INT64:
  case PhVariant::ValueType::UINT8:
  case PhVariant::ValueType::UINT16:
  case PhVariant::ValueType::UINT32:
  case PhVariant::ValueType::UINT64:
    return "int";
  default:
    return "Any";
  }
}

void emitEnum(std::ostringstream &out, const PhEnumInfo *enumInfo) {
  if (!enumInfo || !isEmittableName(enumInfo->name()))
    return;
  out << "class " << pythonName(enumInfo->name()) << "(IntEnum):\n";
  bool any = false;
  for (const auto &value : enumInfo->values()) {
    if (!isEmittableName(value.name()))
      continue;
    out << "    " << value.name() << " = " << value.value() << "\n";
    any = true;
  }
  if (!any)
    out << "    pass\n";
  out << "\n";
}

// The types a method can hand back when its return is chosen by name --
// getSubsystem("ResourceServer") gives a ResourceServer. Empty for an ordinary
// method, which is nearly all of them.
//
// Sorted by name: this is a generated file, and the registry's order is
// whatever the plugins loaded in.
std::vector<PhTypeInfo *> namedReturnCandidates(const PhMethodInfo &method) {
  PhTypeInfo *baseType =
      PhTypeRegistry::findType(method.meta(PhMeta::ReturnsTypeNamedBy));
  // The name is the first parameter, so there has to be one to write.
  if (!baseType || method.parameters().empty() ||
      !isEmittableName(method.parameters().front().name()))
    return {};

  std::vector<PhTypeInfo *> candidates;
  for (PhTypeInfo *candidate : PhTypeRegistry::getAllDerivedTypes(baseType))
    if (candidate && isEmittableName(candidate->name()))
      candidates.push_back(candidate);
  std::ranges::sort(candidates, {}, [](PhTypeInfo *t) { return t->name(); });
  return candidates;
}

void emitClass(std::ostringstream &out, PhTypeInfo *type,
               const std::set<const PhTypeInfo *> &declared) {
  if (!type || !isEmittableName(type->name()))
    return;

  std::string bases;
  for (const PhBaseClassInfo &base : type->baseClasses()) {
    // A base that was filtered out is not in the file; naming it would be an
    // undefined name, which costs more than the missing link.
    if (!base.type() || !declared.contains(base.type()))
      continue;
    if (!bases.empty())
      bases += ", ";
    bases += pythonName(base.type()->name());
  }

  out << "class " << pythonName(type->name());
  if (!bases.empty())
    out << "(" << bases << ")";
  out << ":\n";

  size_t members = 0;

  // The constructors, so a script can build a value and have it check out:
  //
  //     vec = PhVector2f(1.0, 2.0)
  //
  // Without these the class reads as taking no arguments, and the one form a
  // type checker can accept for an engine value is the one it rejects. Written
  // as overloads whenever there is more than one, which is how a .pyi says a
  // callable has several shapes.
  std::set<std::string> signatures;
  for (const PhConstructorInfo &constructor : type->constructors()) {
    std::string parameters;
    size_t index = 0;
    for (const PhParameterInfo &parameter : constructor.parameters()) {
      const std::string name = isEmittableName(parameter.name())
                                   ? parameter.name()
                                   : "arg" + std::to_string(index);
      parameters += ", " + name + ": " + pythonType(parameter.type());
      ++index;
    }
    // A set, because two constructors can land on the same annotation -- float
    // and double are both float here -- and a stub cannot declare the same
    // overload twice.
    signatures.insert(parameters);
  }
  if (!signatures.empty()) {
    // ⚠️ An int overload after a float one of the same shape is never
    // reached: Python takes an int where a float is asked for, and a checker
    // calls the later one an error.
    std::vector<std::string> ordered(signatures.begin(), signatures.end());
    std::ranges::stable_sort(ordered, {}, [](std::string parameters) {
      for (size_t at = parameters.find(": int"); at != std::string::npos;
           at = parameters.find(": int", at + 1))
        parameters[at + 2] = '\x01';
      return parameters;
    });
    const bool overloaded = ordered.size() > 1;
    for (const std::string &parameters : ordered) {
      if (overloaded)
        out << "    @overload\n";
      out << "    def __init__(self" << parameters << ") -> None: ...\n";
      ++members;
    }
  }
  for (const PhPropertyInfo &property : type->properties()) {
    if (!isEmittableName(property.name()))
      continue;
    out << "    " << pythonMember(property.name()) << ": "
        << pythonType(property.type()) << "\n";
    ++members;
  }

  std::set<std::string> emitted;
  for (const PhMethodInfo &method : type->methods()) {
    if (!isEmittableName(method.name()))
      continue;
    // Overloads collapse: a stub can only declare a name once without
    // @overload, and the first signature is the useful hint.
    if (!emitted.insert(method.name()).second)
      continue;

    // A method whose return type is picked by name is written as one overload
    // per name it accepts. That is what a checker needs to answer both halves:
    // which names are valid, and what comes back for the one that was written.
    // The trailing str overload keeps a name computed at runtime working.
    if (const std::vector<PhTypeInfo *> candidates =
            namedReturnCandidates(method);
        !candidates.empty()) {
      const auto &parameters = method.parameters();
      const std::string parameter = pythonMember(parameters.front().name());
      // Whatever else the method takes. Only the first parameter names a type;
      // the rest are ordinary and have to be written or every overload would
      // have the wrong shape.
      std::string rest;
      for (size_t i = 1; i < parameters.size(); ++i) {
        const std::string name = isEmittableName(parameters[i].name())
                                     ? pythonMember(parameters[i].name())
                                     : "arg" + std::to_string(i);
        rest += ", " + name + ": " + pythonType(parameters[i].type());
      }
      // The class itself, which is the form that reads best and needs no
      // overload per name: what comes back is what was asked for.
      out << "    @overload\n"
          << "    def " << pythonMember(method.name()) << "(self, " << parameter
          << ": type[_T]" << rest << ") -> _T: ...\n";
      ++members;
      for (PhTypeInfo *candidate : candidates) {
        out << "    @overload\n"
            << "    def " << pythonMember(method.name()) << "(self, "
            << parameter << ": Literal[\"" << candidate->name() << "\"]" << rest
            << ") -> " << pythonName(candidate->name()) << ": ...\n";
        ++members;
      }
      out << "    @overload\n"
          << "    def " << pythonMember(method.name()) << "(self, " << parameter
          << ": str" << rest << ") -> Any: ...\n";
      ++members;
      continue;
    }

    out << "    def " << pythonMember(method.name()) << "(self";
    size_t index = 0;
    for (const PhParameterInfo &parameter : method.parameters()) {
      const std::string name = isEmittableName(parameter.name())
                                   ? pythonMember(parameter.name())
                                   : "arg" + std::to_string(index);
      out << ", " << name << ": " << pythonType(parameter.type());
      ++index;
    }
    out << ") -> " << pythonReturn(method) << ": ...\n";
    ++members;
  }

  for (const PhSignalInfo &signal : type->signalInfos()) {
    if (!isEmittableName(signal.name()) ||
        !emitted.insert(signal.name()).second)
      continue;
    out << "    @property\n    def " << pythonMember(signal.name())
        << "(self) -> PhSignal[" << pythonType(signal.eventType())
        << "]: ...\n";
    ++members;
  }

  if (members == 0)
    out << "    pass\n";
  out << "\n";
}

// The module a type is bound into. Empty is the package root, which holds only
// what declares no module.
std::string moduleNameOf(const PhTypeInfo *type) {
  PhModuleInfo *module = type ? type->module() : nullptr;
  return module ? module->name() : std::string();
}

// An enum's module is the one its own type entry declares, or -- for an inner
// enum, which has no entry of its own -- the one its owner is in. This is the
// rule the binding places them by.
std::string moduleNameOf(const PhEnumInfo *enumInfo) {
  if (!enumInfo)
    return {};
  if (PhTypeInfo *parent = enumInfo->parentType())
    return moduleNameOf(parent);
  return moduleNameOf(PhTypeRegistry::findType(enumInfo->name()));
}

// The generated API is the engine's and its plugins'. What scripts declare
// would make it depend on which of them were loaded when it was written -- and
// a C# script's own class would come back as a wrapper of itself in the next
// build.
bool isGenerated(const PhTypeInfo *type) {
  return type && !PhTypeRegistry::isDynamicType(type);
}

bool belongsTo(PhTypeInfo *type, const std::string &moduleName) {
  return isGenerated(type) && !type->isEnum() &&
         type->kind() != PhTypeKind::Primitive &&
         isEmittableName(type->name()) && moduleNameOf(type) == moduleName;
}

// This module's classes, ordered so that a base always precedes what derives
// from it. Python evaluates the bases in a class statement immediately, so a
// forward reference is not a style problem but an undefined name, and a
// subclass whose base is undefined loses every inherited member in completion.
//
// This is a topological order, not a sort: "a before b when b derives from a"
// is not transitive across unrelated types, so std::sort yields an arbitrary
// order that happens to be right for some pairs.
std::vector<PhTypeInfo *> orderedClassesOf(const std::string &moduleName) {
  std::vector<PhTypeInfo *> candidates;
  for (PhTypeInfo *type : PhTypeRegistry::allTypes())
    if (belongsTo(type, moduleName))
      candidates.push_back(type);
  std::ranges::sort(candidates, {}, [](PhTypeInfo *t) { return t->name(); });

  std::vector<PhTypeInfo *> ordered;
  std::set<PhTypeInfo *> visited;
  const std::function<void(PhTypeInfo *)> visit = [&](PhTypeInfo *type) {
    // A base in another module is imported, not declared here, so the order
    // only has to hold among the ones this file writes.
    if (!belongsTo(type, moduleName) || !visited.insert(type).second)
      return;
    for (const PhBaseClassInfo &base : type->baseClasses())
      visit(base.type());
    ordered.push_back(type);
  };
  for (PhTypeInfo *type : candidates)
    visit(type);
  return ordered;
}

std::vector<PhEnumInfo *> enumsOf(const std::string &moduleName) {
  std::vector<PhEnumInfo *> result;
  std::set<std::string> seen;
  for (PhEnumInfo *enumInfo : PhTypeRegistry::allEnums()) {
    if (!enumInfo || !isEmittableName(enumInfo->name()) ||
        (!enumInfo->isInnerEnum() &&
         !isGenerated(PhTypeRegistry::findType(enumInfo->name()))) ||
        moduleNameOf(enumInfo) != moduleName)
      continue;
    // Two inner enums in one module can share a short name, and a file cannot
    // declare the same class twice.
    if (seen.insert(enumInfo->name()).second)
      result.push_back(enumInfo);
  }
  std::ranges::sort(result, {}, [](PhEnumInfo *e) { return e->name(); });
  return result;
}

std::string modulePath(const std::string &moduleName) {
  return moduleName.empty() ? "PhantomEngine" : "PhantomEngine." + moduleName;
}

// Whether this module declares a method whose return type is chosen by name.
// Those are written with a TypeVar, which has to be declared in the file.
bool needsTypeVar(const std::vector<PhTypeInfo *> &classes) {
  for (PhTypeInfo *type : classes)
    for (const PhMethodInfo &method : type->methods())
      if (!namedReturnCandidates(method).empty())
        return true;
  return false;
}

// Everything one module's stub declares: its enums, its classes, and imports
// for the bases that live elsewhere.
//
// The imports are written without `as`, which in a stub means private: the
// name is usable as a base here without becoming a second place to import it
// from. That is the whole point -- a type has one home, and completion offers
// exactly the import that works at runtime.
void emitModuleBody(std::ostringstream &out, const std::string &moduleName) {
  const std::vector<PhTypeInfo *> classes = orderedClassesOf(moduleName);

  std::set<const PhTypeInfo *> declared;
  std::map<std::string, std::set<std::string>> imports;
  // A type this file names but does not declare: a base class, or one of the
  // types a method can hand back when its return is chosen by name.
  const auto needs = [&](PhTypeInfo *named) {
    if (!named || named->isEnum() || !isEmittableName(named->name()))
      return;
    const std::string home = moduleNameOf(named);
    if (home == moduleName)
      return;
    imports[modulePath(home)].insert(pythonName(named->name()));
    declared.insert(named);
  };
  // ⚠️ A type an annotation names but this file neither declares nor imports is
  // an undefined name: an error in the stub, which a checker reports on every
  // script that imports it.
  const auto annotates = [&](const PhTypeInfo *named) {
    if (!named)
      return;
    const std::string annotation = pythonType(named);
    // A builtin, Any, a list: nothing to import.
    if (annotation != pythonName(named->name()))
      return;
    const std::string home = named->enumInfo() ? moduleNameOf(named->enumInfo())
                                               : moduleNameOf(named);
    if (home != moduleName)
      imports[modulePath(home)].insert(annotation);
  };
  const auto annotatesCall = [&](const PhMethodInfo &method) {
    for (const PhParameterInfo &parameter : method.parameters())
      annotates(parameter.type());
    annotates(method.returnType());
  };
  for (PhTypeInfo *type : classes) {
    if (moduleName != "Core" && !type->signalInfos().empty())
      imports[modulePath("Core")].insert("PhSignal");
    for (const PhBaseClassInfo &base : type->baseClasses())
      needs(base.type());
    for (const PhMethodInfo &method : type->methods()) {
      for (PhTypeInfo *candidate : namedReturnCandidates(method))
        needs(candidate);
      annotatesCall(method);
    }
    for (const PhConstructorInfo &constructor : type->constructors())
      for (const PhParameterInfo &parameter : constructor.parameters())
        annotates(parameter.type());
    for (const PhPropertyInfo &property : type->properties())
      annotates(property.type());
    for (const PhSignalInfo &signal : type->signalInfos())
      annotates(signal.eventType());
  }
  if (PhModuleInfo *module = PhTypeRegistry::findModule(moduleName))
    for (const PhMethodInfo &function : module->functions())
      annotatesCall(function);
  for (const auto &[path, names] : imports) {
    out << "from " << path << " import";
    bool first = true;
    for (const std::string &name : names) {
      out << (first ? " " : ", ") << name;
      first = false;
    }
    out << "\n";
  }
  if (!imports.empty())
    out << "\n";

  if (needsTypeVar(classes))
    out << "_T = TypeVar(\"_T\")\n\n";

  for (PhEnumInfo *enumInfo : enumsOf(moduleName))
    emitEnum(out, enumInfo);

  for (PhTypeInfo *type : classes) {
    emitClass(out, type, declared);
    declared.insert(type);
  }
}

// mypy checks a stub it is given a path to as if the script's author had
// written it, and tells them of what only this generator could change: that it
// does not hold every overload against every other where there are fifty.
// Skipped, a script is also checked in half the time.
constexpr std::string_view kStubsAreNotTheAuthors = "# mypy: ignore-errors\n";

} // namespace

std::string PhScriptStubGenerator::generatePython() {
  std::ostringstream out;
  out << "# Generated by Phantom Studio from the engine's reflection data.\n"
      << "# Do not edit: rewritten whenever the engine or its plugins change.\n"
      << kStubsAreNotTheAuthors << "from enum import IntEnum\n"
      << "from typing import Any, Literal, TypeVar, overload\n\n";

  // Hand-written because it is not a reflected function: `export` is part of
  // how a script declares itself, and a stub that omitted it would have every
  // editor flag a correct script.
  // Generic, and in PEP 695 form rather than a TypeVar: `speed: float =
  // export(1.0, ...)` is what the new-script template writes, and a checker
  // told the call returns Any reports the assignment on every script there is.
  // A file-level TypeVar cannot be used here -- one is already declared further
  // down when a module needs it, and declaring it twice is its own error.
  out << "def export[T](value: T, **hints: Any) -> T:\n"
      << "    \"\"\"Declare an exported member, with editor hints such as\n"
      << "    min / max / step / decimals / widget.\"\"\"\n"
      << "    ...\n\n";

  // `landed: PhSignal[float] = signal()`: the annotation says what it carries,
  // so the call is taken for whatever it is assigned to.
  out << "def signal(description: str = ...) -> Any:\n"
      << "    \"\"\"Declare a signal this script tells, annotated "
         "PhSignal[what\n"
      << "    it carries].\"\"\"\n"
      << "    ...\n\n";

  // The pins of a node the graph evaluates, declared where its members are.
  // Overloaded on whether a default was given: `sum: float = output_port()`
  // has to type-check as a float, and an argument it does not take cannot say
  // so.
  //
  // The verbs are here because they are how a script declares itself, like
  // export. PhExec is not a verb but a type, so it is declared in Graph
  // with the rest of the graph's own.
  out << "@overload\n"
      << "def input_port[T](value: T, *, type: str = ...) -> T:\n"
      << "    \"\"\"Declare an input pin, with the value an unconnected one\n"
      << "    reads as.\"\"\"\n"
      << "    ...\n"
      << "@overload\n"
      << "def input_port(*, type: str = ...) -> Any: ...\n\n"
      << "@overload\n"
      << "def output_port[T](value: T, *, type: str = ...) -> T:\n"
      << "    \"\"\"Declare an output pin.\"\"\"\n"
      << "    ...\n"
      << "@overload\n"
      << "def output_port(*, type: str = ...) -> Any: ...\n\n";

  // Only what declares no module: everything else is written into its own
  // module's stub, because that is the only place the binding puts it.
  emitModuleBody(out, "");

  // Modules are real submodules at runtime (PhantomEngine.Math.PI), so they
  // are re-exported rather than flattened. Flattening would have completion
  // offer PhantomEngine.PI, which does not exist.
  //
  // By name, because the registry's order is whatever the plugins loaded in and
  // this file is rewritten on every build.
  std::vector<PhModuleInfo *> modules = PhTypeRegistry::allModules();
  std::ranges::sort(modules, {}, [](PhModuleInfo *m) {
    return m ? m->name() : std::string();
  });
  for (PhModuleInfo *module : modules) {
    if (!module || module->name().empty() ||
        module->name() == PhScriptType::kModule)
      continue;
    const std::string &path = module->name();
    // Only top-level modules are re-exported here; a nested one is reached
    // through its parent's own stub.
    if (path.find('.') != std::string::npos)
      continue;
    if (!isEmittableName(path))
      continue;
    out << "from . import " << path << " as " << path << "\n";
  }

  return out.str();
}

std::string
PhScriptStubGenerator::generatePythonModule(const std::string &moduleName) {
  std::ostringstream out;
  out << "# Generated by Phantom Studio. Do not edit.\n"
      << kStubsAreNotTheAuthors << "from enum import IntEnum\n"
      << "from typing import Any, Callable, Literal, TypeVar, overload\n\n";

  PhModuleInfo *module = PhTypeRegistry::findModule(moduleName);
  if (!module)
    return out.str();

  // Nested modules appear as attributes of their parent.
  for (PhModuleInfo *candidate : PhTypeRegistry::allModules()) {
    if (!candidate)
      continue;
    const std::string &path = candidate->name();
    if (path.size() <= moduleName.size() + 1 ||
        !path.starts_with(moduleName + "."))
      continue;
    const std::string child = path.substr(moduleName.size() + 1);
    if (child.find('.') != std::string::npos || !isEmittableName(child))
      continue;
    out << "from . import " << child << " as " << child << "\n";
  }

  // Nor is this reflected: what every signal is heard through, in whichever
  // module the object that tells it is. Written first -- Core's own classes
  // name it.
  if (moduleName == "Core")
    out << "class PhSignal[*E]:\n"
        << "    \"\"\"Something an object tells. The callback gets a copy of\n"
        << "    the event, on the thread that tells.\"\"\"\n"
        << "    def connect(self, callback: Callable[[*E], Any]) -> int: ...\n"
        << "    def disconnect(self, id: int) -> None: ...\n"
        << "    def emit(self, *event: *E) -> None:\n"
        << "        \"\"\"Tell it. Only a signal the object's own script "
           "declares.\"\"\"\n"
        << "        ...\n\n";

  // The module's own types, declared here rather than re-exported from the
  // root: this file is where the binding puts them, so it is where the stub
  // has to declare them.
  emitModuleBody(out, moduleName);

  // Not reflected -- it is a word in a declaration, not a type anything stores
  // -- so it is written here rather than derived. It belongs to the graph: a
  // pin is the only thing that has one.
  if (moduleName == "Graph")
    out << "class PhExec:\n"
        << "    \"\"\"Annotation for an exec pin: it says when to run, not "
           "what\n"
        << "    to run on, and carries no value.\"\"\"\n\n";

  for (const PhConstantInfo &constant : module->constants()) {
    if (!isEmittableName(constant.name()))
      continue;
    out << constant.name() << ": " << pythonValueType(constant.value()) << "\n";
  }

  for (const PhMethodInfo &function : module->functions()) {
    if (!isEmittableName(function.name()))
      continue;
    out << "def " << pythonMember(function.name()) << "(";
    size_t index = 0;
    for (const PhParameterInfo &parameter : function.parameters()) {
      if (index > 0)
        out << ", ";
      const std::string name = isEmittableName(parameter.name())
                                   ? parameter.name()
                                   : "arg" + std::to_string(index);
      out << name << ": " << pythonType(parameter.type());
      ++index;
    }
    out << ") -> " << pythonReturn(function) << ": ...\n";
  }

  return out.str();
}

std::string
PhScriptStubGenerator::pythonStubPath(const std::string &projectRoot) {
  namespace fs = std::filesystem;
  return (fs::path(projectRoot) / ".phantom" / "stubs" / "PhantomEngine")
      .string();
}

namespace {

bool writeStubFile(const std::filesystem::path &path,
                   const std::string &contents) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec)
    return false;
  // Only when it changed. These are regenerated on every start, and a file
  // rewritten with the same bytes still reads as changed to everything
  // downstream -- the C# compiler rebuilds the whole assembly, pyright
  // rescans, the file watcher fires.
  return PhFile::writeTextIfChanged(PhFilePath::toUtf8(path), contents);
}

// A generated tree, written over the one already there. Not from an empty
// directory: a file deleted and written again is new to everything that goes
// by time -- the C# and Rust projects call themselves up to date by comparing
// their inputs' times with the build's, so clearing the tree first was a full
// compile at every launch. What a pass did not write, it removes afterwards
// (a module whose plugin is gone must not keep compiling), which leaves the
// tree exactly as an empty start would have.
class GeneratedTree {
public:
  explicit GeneratedTree(std::filesystem::path root) : _root(std::move(root)) {}

  bool write(const std::filesystem::path &path, const std::string &contents) {
    _written.insert(path.lexically_normal());
    return writeStubFile(path, contents);
  }

  bool written(const std::filesystem::path &path) const {
    return _written.contains(path.lexically_normal());
  }

  void removeTheRest() const {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<fs::path> files;
    std::vector<fs::path> directories;
    for (const auto &entry : fs::recursive_directory_iterator(_root, ec)) {
      std::error_code entryEc;
      if (entry.is_directory(entryEc))
        directories.push_back(entry.path());
      else if (!written(entry.path()))
        files.push_back(entry.path());
    }
    for (const fs::path &file : files)
      fs::remove(file, ec);
    // Deepest first, so a folder emptied above goes with its parent; one
    // still holding a written file stays, since remove() leaves those.
    std::ranges::sort(directories, std::greater<>());
    for (const fs::path &directory : directories)
      fs::remove(directory, ec);
  }

private:
  std::filesystem::path _root;
  std::set<std::filesystem::path> _written;
};

} // namespace

bool PhScriptStubGenerator::writePython(const std::string &projectRoot) {
  namespace fs = std::filesystem;
  const fs::path package = fs::path(pythonStubPath(projectRoot));

  // A type or module that no longer exists must not keep answering
  // completions: whatever this does not write is removed at the end.
  GeneratedTree tree(package);
  if (!tree.write(package / "__init__.pyi", generatePython()))
    return false;

  for (PhModuleInfo *module : PhTypeRegistry::allModules()) {
    if (!module || module->name().empty() ||
        module->name() == PhScriptType::kModule)
      continue;
    // "Scene.Graph" becomes Scene/Graph.pyi, and its parent needs an
    // __init__.pyi to be a package at all.
    fs::path path = package;
    std::string remaining = module->name();
    while (true) {
      const size_t dot = remaining.find('.');
      if (dot == std::string::npos)
        break;
      path /= remaining.substr(0, dot);
      remaining = remaining.substr(dot + 1);
      if (!tree.written(path / "__init__.pyi"))
        tree.write(path / "__init__.pyi", "from typing import Any\n");
    }
    if (!tree.write(path / (remaining + ".pyi"),
                    generatePythonModule(module->name())))
      return false;
  }
  tree.removeTheRest();
  return true;
}

// ===========================================================================
// C#
// ===========================================================================
//
// The Python half above writes hints for a binding that already exists. This
// half writes the binding: pybind11 builds real classes at import time, the
// .NET bridge builds nothing, so every reflected type has to become a C# class
// here or a script has only `node["position"]` and nothing to complete.
//
// The output compiles into the project's own script assembly, which is what
// makes a plugin's types appear the moment the plugin is loaded.

namespace {

// The C# spelling of a reflected type: the vendor prefix, put back.
//
// Reflection drops it deliberately (Vector3f, not PhVector3f) and Python keeps
// it dropped, because a Python script names what it imports. C# does not: a
// script writes `using PhantomEngine.Scene3d;` and every name in that
// suddenly in scope beside System's, beside every other module's, and beside
// the script's own classes. Object, DateTime, Version, Color, Image, Task,
// Timer -- the collisions are not a handful of special cases to list, they are
// what a flat name in a `using` file means.
//
// So the rule is one rule rather than a table: every generated type is Ph<name>
// on this side. The engine name travels in an attribute, so nothing about what
// the two sides call a value changes -- only what a script reads.
std::string csharpTypeName(const std::string &reflectedName) {
  return "Ph" + reflectedName;
}

// firstRest -> FirstRest. C# spells members this way and the engine spells them
// the other; the engine's name still travels in the call, so this is a matter
// of how a script reads rather than of what is looked up.
//
// The same function the loader uses to look the member up again at runtime, so
// the name this file declares and the name the engine finds cannot drift.
std::string pascalCase(const std::string &name) {
  return PhScriptNaming::pascalCase(name);
}

// Where a type lives, fully qualified, so nothing in the generated file
// depends on what happens to be in scope.
// The namespace a type is generated into. A type that declares no module lives
// at the root, which is also where it is emitted -- naming it anywhere else
// would compile to a type that is not there.
std::string csharpNamespace(const PhTypeInfo *type) {
  PhModuleInfo *module = type ? type->module() : nullptr;
  return module && !module->name().empty() ? "PhantomEngine." + module->name()
                                           : std::string("PhantomEngine");
}

std::string qualified(const PhTypeInfo *type) {
  if (!type)
    return "object";
  return "global::" + csharpNamespace(type) + "." +
         csharpTypeName(type->name());
}

// Whether this is one of the engine's own objects rather than a plain value.
// Decides who builds one, who owns it, and how it crosses the bridge.
bool derivesFromObject(const PhTypeInfo *type) {
  PhTypeInfo *root = PhTypeRegistry::findType("Object");
  return type && type->isDerivedFrom(root);
}

// The single base the generated class derives from. Reflection allows several;
// C# does not, so the first is the chain and anything further up is reached
// through it -- which also means only that chain's members are inherited.
const PhTypeInfo *csharpBaseOf(const PhTypeInfo *type) {
  if (!type)
    return nullptr;
  for (const PhBaseClassInfo &info : type->baseClasses())
    if (info.type() && isEmittableName(info.type()->name()) &&
        info.type()->name() != "Object")
      return info.type();
  return nullptr;
}

struct CSharpType {
  std::string name;   // how it is spelled in a signature
  std::string reader; // Value.ToX(...) that narrows an object? to it
  bool isObject = false;
};

CSharpType csharpType(PhTypeInfo *type) {
  // Integers by the names reflection gives them (PhTypeTraits::integerName).
  static const std::map<std::string, CSharpType> primitives = {
      {"bool", {"bool", "global::PhantomEngine.DotNet.Value.ToBool"}},
      {"char", {"string", "global::PhantomEngine.DotNet.Value.ToText"}},
      {"signed char", {"long", "global::PhantomEngine.DotNet.Value.ToLong"}},
      {"unsigned char", {"long", "global::PhantomEngine.DotNet.Value.ToLong"}},
      {"short", {"long", "global::PhantomEngine.DotNet.Value.ToLong"}},
      {"unsigned short", {"long", "global::PhantomEngine.DotNet.Value.ToLong"}},
      {"int", {"long", "global::PhantomEngine.DotNet.Value.ToLong"}},
      {"unsigned int", {"long", "global::PhantomEngine.DotNet.Value.ToLong"}},
      {"long", {"long", "global::PhantomEngine.DotNet.Value.ToLong"}},
      {"unsigned long", {"long", "global::PhantomEngine.DotNet.Value.ToLong"}},
      {"float", {"double", "global::PhantomEngine.DotNet.Value.ToDouble"}},
      {"double", {"double", "global::PhantomEngine.DotNet.Value.ToDouble"}},
      {"string", {"string", "global::PhantomEngine.DotNet.Value.ToText"}},
  };

  if (!type)
    return {"object?", ""};
  const std::string &name = type->name();
  if (auto it = primitives.find(name); it != primitives.end())
    return it->second;
  if (name == "void")
    return {"void", ""};
  if (type->isEnum())
    return {qualified(type), "global::PhantomEngine.DotNet.Value.ToEnum<" +
                                 qualified(type) + ">"};
  // A container crosses as a handle to the container itself, which nothing on
  // this side can iterate yet. Left as object? rather than promised.
  if (type->isContainer() || !isEmittableName(name))
    return {"object?", ""};
  return {qualified(type) + "?", "", true};
}

// How a reflected value read through the bridge becomes the declared type.
std::string readAs(const CSharpType &type, const std::string &expression) {
  if (type.isObject)
    return expression + " as " + type.name.substr(0, type.name.size() - 1);
  if (type.reader.empty())
    return expression;
  return type.reader + "(" + expression + ")";
}

// Every member name reachable on a base, so a redeclaration says `new` rather
// than warn -- and so one that is *not* reachable does not, which C# warns
// about just as loudly.
//
// Follows the single chain the generated class actually derives from, not every
// reflected base: a member on a second base is not inherited in C# and marking
// it new would be a lie the compiler catches.
std::set<std::string> inheritedMembers(const PhTypeInfo *type) {
  // What PhObject declares by hand. Every generated class ends up under it, and
  // nothing in reflection mentions these.
  std::set<std::string> names = {"Handle", "TypeName", "Name",      "Call",
                                 "Log",    "Connect",  "Disconnect"};
  for (const PhTypeInfo *base = csharpBaseOf(type); base;
       base = csharpBaseOf(base)) {
    for (const PhPropertyInfo &property : base->properties())
      names.insert(pascalCase(property.name()));
    for (const PhMethodInfo &method : base->methods())
      names.insert(pascalCase(method.name()));
    for (const PhSignalInfo &signal : base->signalInfos())
      names.insert(pascalCase(signal.name()));
  }
  return names;
}

// The hooks a script extending `baseName` may implement -- the base's own and
// its bases'. Empty when a script cannot extend it at all.
const std::vector<PhScriptHookInfo> &scriptHooks(const std::string &baseName) {
  return PhScriptType::hooksFor(baseName);
}

// The hooks to declare on this class, as opposed to the ones it inherits.
//
// Its own, and only its own: repeating a base's hook hides it (CS0114), and
// declaring one twice does not compile at all (CS0111). Both are compiler
// errors rather than quiet ones, which is why this is worth being exact about.
std::vector<PhScriptHookInfo> hooksDeclaredOn(PhTypeInfo *type) {
  return type ? type->scriptHooks() : std::vector<PhScriptHookInfo>{};
}

bool isScriptBase(const std::string &baseName) {
  return PhScriptType::isAllowedBase(baseName);
}

void emitCSharpEnum(std::ostringstream &out, const PhEnumInfo *enumInfo) {
  if (!enumInfo || !isEmittableName(enumInfo->name()))
    return;
  // The same mark a generated class carries, and for the same second reason:
  // it says this enum is the engine's, so the loader does not take it for one
  // the script declared and register it a second time.
  out << "[global::PhantomEngine.DotNet.EngineType(\"" << enumInfo->name()
      << "\")]\n";
  // long, because the bridge carries every integer that way and a narrower
  // underlying type would need a cast at each use.
  out << "public enum " << csharpTypeName(enumInfo->name()) << " : long\n{\n";
  for (const auto &value : enumInfo->values()) {
    if (!isEmittableName(value.name()))
      continue;
    out << "    " << PhScriptNaming::csharpIdentifier(value.name()) << " = "
        << value.value() << ",\n";
  }
  out << "}\n\n";
}

void emitCSharpClass(std::ostringstream &out, PhTypeInfo *type) {
  if (!type || !isEmittableName(type->name()))
    return;
  // Hand-written: it is the plumbing everything else stands on, and it cannot
  // forward its own Handle through itself.
  if (type->name() == "Object")
    return;

  const std::string name = csharpTypeName(type->name());

  const PhTypeInfo *baseType = csharpBaseOf(type);
  const std::string base =
      baseType ? qualified(baseType) : "global::PhantomEngine.Core.PhObject";

  out << "/// <summary>The engine's " << type->name()
      << ", generated from its reflection data.\n";
  // Why `new X()` does not compile, said where a script author will meet the
  // question: on hover, at the point of the error. The rule below is the right
  // one, but "inaccessible due to its protection level" does not explain it.
  if (derivesFromObject(type) && !isScriptBase(type->name()))
    out << "/// <para>Comes from the engine: a script refers to one rather "
           "than "
           "making one. Declare the member and leave it null -- an exported "
           "member of this type is a reference the editor fills in.</para>\n";
  out << "/// </summary>\n";
  // It says both what the engine calls this -- which is never the C# name, the
  // prefix being this side's alone -- and that it is the engine's rather than a
  // script's. The second matters as much: the bases a script extends are
  // generated too, so without a mark the loader would take every generated
  // component for a script class.
  out << "[global::PhantomEngine.DotNet.EngineType(\"" << type->name()
      << "\")]\n";
  // A base with a required hook has no complete behaviour of its own, so C#
  // says so too: the script that supplies the hook is the first concrete class.
  const bool hasRequiredHook =
      std::ranges::any_of(hooksDeclaredOn(type),
                          [](const PhScriptHookInfo &h) { return h.required; });
  out << "public " << (hasRequiredHook ? "abstract " : "") << "class " << name
      << " : " << base << "\n{\n";

  // What `new X()` should mean depends on what X is, and getting it wrong is
  // silent: an empty wrapper accepts every write and answers every read with a
  // zero.
  //
  //   a singleton (Engine) -- private, and reached as Instance. `new` says
  //                          "make one", which is the one thing that cannot
  //                          happen here.
  //   a value (Vector2f)  -- public, and builds one. Values are things a
  //                          script makes.
  //   a script base       -- public and empty, because the host sets the
  //                          handle straight afterwards; building an object
  //                          here would orphan it.
  //   anything else       -- protected, so the chain still works but a script
  //                          cannot call it. A Node3d comes from the engine,
  //                          and `new Node3d()` could only wrap nothing.
  const std::string engineName =
      "new global::PhantomEngine.DotNet.EngineTypeName(\"" + type->name() +
      "\")";

  if (type->isSingleton()) {
    // A fresh wrapper each time, like every other handle this API hands out --
    // what is single is the engine object behind it, not the C# object in
    // front. Caching one would only add a lifetime to reason about.
    out << "    private " << name << "() : base(" << engineName << ") { }\n";
    out << "\n    /// <summary>The one " << type->name()
        << " there is.</summary>\n";
    out << "    public static " << name << " Instance => new " << name
        << "();\n";
  } else if (!derivesFromObject(type))
    out << "    public " << name << "() : base(" << engineName << ") { }\n";
  else
    out << "    " << (isScriptBase(type->name()) ? "public" : "protected")
        << " " << name << "() { }\n";
  out << "    public " << name
      << "(global::System.IntPtr handle) : base(handle) { }\n";
  // Forwarded so a value type deriving from another can still build one: the
  // chain has to reach PhObject's constructing form through every link.
  out << "    protected " << name
      << "(global::PhantomEngine.DotNet.EngineTypeName engineType, params "
         "object?[] args) : base(engineType, args) { }\n";

  // The type's own constructors, so a value can be built the way C# expects.
  // Only for values: an engine object is not something `new` can produce, so
  // offering its constructors would only mislead.
  if (!derivesFromObject(type)) {
    std::set<std::string> signatures;
    for (const PhConstructorInfo &ctor : type->constructors()) {
      if (ctor.parameters().empty())
        continue; // already emitted just above

      std::string parameters;
      std::string arguments;
      size_t index = 0;
      for (const PhParameterInfo &parameter : ctor.parameters()) {
        const CSharpType declared = csharpType(parameter.type());
        const std::string parameterName =
            isEmittableName(parameter.name())
                ? PhScriptNaming::csharpIdentifier(parameter.name())
                : "arg" + std::to_string(index);
        if (!parameters.empty()) {
          parameters += ", ";
          arguments += ", ";
        }
        parameters += declared.name + " " + parameterName;
        arguments += parameterName;
        ++index;
      }
      // Two constructors can land on the same C# signature -- float and double
      // both become double -- and that does not compile.
      if (!signatures.insert(parameters).second)
        continue;

      out << "    public " << name << "(" << parameters << ") : base("
          << engineName << ", " << arguments << ") { }\n";
    }
  }

  const std::set<std::string> inherited = inheritedMembers(type);
  std::set<std::string> emitted;
  // An extension point is a reflected method as well, and is emitted above as
  // the virtual a script overrides. Emitting it again here would declare the
  // same member twice.
  for (const PhScriptHookInfo &hook : hooksDeclaredOn(type))
    emitted.insert(pascalCase(hook.signature.name()));

  for (const PhPropertyInfo &property : type->properties()) {
    if (!isEmittableName(property.name()))
      continue;
    // No guard against a member spelled like its own class, which C# forbids:
    // the class is Ph-prefixed and a member is not, so the two cannot meet.
    const std::string member = pascalCase(property.name());
    if (!emitted.insert(member).second)
      continue;

    const CSharpType declared = csharpType(property.type());
    const std::string hide = inherited.contains(member) ? "new " : "";
    // Through the object rather than a free call: it supplies its own engine
    // type, which the bridge needs for anything that is not a PhObject.
    const std::string read = "Get(\"" + property.name() + "\")";

    out << "\n    public " << hide << declared.name << " "
        << PhScriptNaming::csharpIdentifier(member) << "\n    {\n";
    out << "        get => " << readAs(declared, read) << ";\n";
    if (!property.isReadOnly())
      out << "        set => Set(\"" << property.name() << "\", value);\n";
    out << "    }\n";
  }

  for (const PhMethodInfo &method : type->methods()) {
    if (!isEmittableName(method.name()))
      continue;
    const std::string member = pascalCase(method.name());
    // Overloads collapse to the first: the generated parameters come from the
    // engine's own types, so two overloads can land on the same C# signature,
    // which does not compile.
    if (!emitted.insert(member).second)
      continue;

    const CSharpType returns = csharpType(method.returnType());
    const std::string hide = inherited.contains(member) ? "new " : "";

    std::string parameters;
    std::string arguments;
    size_t index = 0;
    for (const PhParameterInfo &parameter : method.parameters()) {
      const CSharpType declared = csharpType(parameter.type());
      std::string parameterName = isEmittableName(parameter.name())
                                      ? parameter.name()
                                      : "arg" + std::to_string(index);
      if (!parameters.empty()) {
        parameters += ", ";
        arguments += ", ";
      }
      parameters +=
          declared.name + " " + PhScriptNaming::csharpIdentifier(parameterName);
      arguments += PhScriptNaming::csharpIdentifier(parameterName);
      ++index;
    }

    const std::string call = "Invoke(\"" + method.name() + "\"" +
                             (arguments.empty() ? "" : ", " + arguments) + ")";

    out << "\n    public " << hide << returns.name << " "
        << PhScriptNaming::csharpIdentifier(member) << "(" << parameters
        << ") => ";
    // A void method still forwards the call; an invocation is a valid body
    // for one whether or not the thing it calls has a result.
    out << (returns.name == "void" ? call : readAs(returns, call)) << ";\n";

    // A method that picks its return type by name gets the form C# would have
    // written in the first place. The engine's own C++ has findSubsystem<T>();
    // the string is only how a *reflected* call can name a type, since nothing
    // carries a template across the boundary. The class knows the engine's
    // name for itself, so the two spellings meet here.
    if (!namedReturnCandidates(method).empty()) {
      // Everything after the name, which the generic form still takes.
      const size_t first = parameters.find(',');
      const std::string rest =
          first == std::string::npos ? std::string() : parameters.substr(first);
      const size_t firstArgument = arguments.find(',');
      const std::string restArguments = firstArgument == std::string::npos
                                            ? std::string()
                                            : arguments.substr(firstArgument);
      out << "\n    public T? " << PhScriptNaming::csharpIdentifier(member)
          << "<T>(" << (rest.empty() ? "" : rest.substr(2))
          << ") where T : global::PhantomEngine.Core.PhObject\n"
          << "        => Invoke(\"" << method.name()
          << "\", "
             "global::PhantomEngine.DotNet.Wrappers.EngineNameOf(typeof(T)) ?? "
             "\"\""
          << restArguments << ") as T;\n";
    }
  }

  // The signals, as members to connect to: scenes.Opened.Connect(e => ...).
  // A fresh struct each read, like the handles: what is connected lives in the
  // engine, not in the member.
  for (const PhSignalInfo &signal : type->signalInfos()) {
    if (!isEmittableName(signal.name()))
      continue;
    const std::string member = pascalCase(signal.name());
    if (!emitted.insert(member).second)
      continue;
    const std::string event =
        signal.eventType() ? csharpType(signal.eventType()).name : "object?";
    const std::string hide = inherited.contains(member) ? "new " : "";
    out << "\n    public " << hide << "global::PhantomEngine.Core.Signal<"
        << event << "> " << PhScriptNaming::csharpIdentifier(member)
        << " => new(this, \"" << signal.name() << "\");\n";
  }

  // The lifecycle a script may implement, from the host that forwards it.
  //
  // `protected`, mirroring the C++ virtuals they stand for: OnUpdate is
  // something the object implements, not something another script calls on it.
  // A required hook is `abstract`, so leaving it out is a compile error here
  // rather than a call that silently does nothing at runtime.
  if (const std::vector<PhScriptHookInfo> &hooks = hooksDeclaredOn(type);
      !hooks.empty()) {
    out << "\n";
    for (const PhScriptHookInfo &hook : hooks) {
      std::string parameters;
      size_t index = 0;
      for (const PhParameterInfo &parameter : hook.signature.parameters()) {
        if (!parameters.empty())
          parameters += ", ";
        parameters += csharpType(parameter.type()).name + " " +
                      (isEmittableName(parameter.name())
                           ? PhScriptNaming::csharpIdentifier(parameter.name())
                           : "arg" + std::to_string(index));
        ++index;
      }
      const std::string returns =
          hook.signature.returnType()
              ? csharpType(hook.signature.returnType()).name
              : "void";
      // A hook that answers with a value needs a body that answers: an empty
      // one is CS0161, and this file is generated -- a class that will not
      // compile takes every script in the project with it.
      const std::string body =
          hook.required ? ";" : (returns == "void" ? " { }" : " => default;");
      out << "    protected " << (hook.required ? "abstract" : "virtual") << " "
          << returns << " " << pascalCase(hook.signature.name()) << "("
          << parameters << ")" << body << "\n";
    }
  }

  out << "}\n\n";
}

} // namespace

namespace {

// Every reflected type, grouped by the module it declared -- and the ones that
// declared none, under the empty key. Grouping here rather than asking each
// module for its types is what keeps a module-less type from being referenced
// from a file and emitted in none, which does not compile.
std::map<std::string, std::vector<PhTypeInfo *>> typesByModule() {
  std::map<std::string, std::vector<PhTypeInfo *>> grouped;
  for (PhTypeInfo *type : PhTypeRegistry::allTypes()) {
    if (!isGenerated(type) || type->kind() == PhTypeKind::Primitive ||
        !isEmittableName(type->name()))
      continue;
    PhModuleInfo *module = type->module();
    grouped[module ? module->name() : std::string()].push_back(type);
  }
  for (auto &[name, types] : grouped)
    std::ranges::sort(types, {}, [](PhTypeInfo *t) { return t->name(); });
  return grouped;
}

// One module's file, from its types as typesByModule() grouped them (none:
// the header alone). Apart from the public call so that writing them all
// groups once: grouping is a pass over every reflected type, and doing it again
// per module made writing the API cost modules x types -- a third of a second
// on the calling thread with every plugin loaded.
std::string csharpModule(const std::string &moduleName,
                         const std::vector<PhTypeInfo *> *types) {
  std::ostringstream out;
  out << "// Generated by Phantom Studio from the engine's reflection data.\n"
      << "// Do not edit: rewritten whenever the engine or its plugins "
         "change.\n"
      << "#nullable enable\n\n"
      << "namespace PhantomEngine"
      << (moduleName.empty() ? "" : "." + moduleName) << ";\n\n";
  if (!types)
    return out.str();

  // Enums first, for readability only: C# does not care about declaration
  // order, unlike the Python stub above.
  for (PhTypeInfo *type : *types)
    if (type->isEnum())
      emitCSharpEnum(out, PhTypeRegistry::findEnumInfo(type->name()));

  for (PhTypeInfo *type : *types)
    if (!type->isEnum())
      emitCSharpClass(out, type);

  return out.str();
}

} // namespace

std::string
PhScriptStubGenerator::generateCSharpModule(const std::string &moduleName) {
  const auto grouped = typesByModule();
  const auto it = grouped.find(moduleName);
  return csharpModule(moduleName, it == grouped.end() ? nullptr : &it->second);
}

std::string
PhScriptStubGenerator::csharpApiPath(const std::string &projectRoot) {
  namespace fs = std::filesystem;
  return (fs::path(projectRoot) / ".phantom" / "csharp" / "api").string();
}

bool PhScriptStubGenerator::writeCSharp(const std::string &projectRoot) {
  namespace fs = std::filesystem;
  const fs::path directory = fs::path(csharpApiPath(projectRoot));

  // A module a plugin no longer provides would keep compiling into the script
  // assembly and answering completions for types the engine cannot resolve:
  // whatever this does not write is removed at the end.
  GeneratedTree tree(directory);
  for (const auto &[module, types] : typesByModule()) {
    if (!module.empty() && !isEmittableName(module))
      continue;
    // "Scene.Graph" is a namespace either way; the file is named flat. The
    // module-less types land in PhantomEngine.g.cs, at the root namespace.
    const std::string file = module.empty() ? "PhantomEngine" : module;
    if (!tree.write(directory / (file + ".g.cs"), csharpModule(module, &types)))
      return false;
  }
  tree.removeTheRest();
  return true;
}

// --- Rust -------------------------------------------------------------------

namespace {

// The Rust spelling of a reflected type: the vendor prefix, put back.
//
// The same rule as C#, for the same reason -- a script writes
// `use phantom_engine::scene3d::*;` and every name in that module lands beside
// std's, beside every other module's, and beside the script's own. Object,
// String, Image and Timer are not a handful of cases to list, they are what a
// flat glob import means. The engine name travels as PH_ENGINE_TYPE, so nothing
// about what the two sides call a value changes.
std::string rustTypeName(const std::string &reflectedName) {
  return "Ph" + reflectedName;
}

bool isRustKeyword(const std::string &name) {
  static const std::set<std::string> keywords = {
      "as",     "async",   "await",   "break",    "const",  "continue",
      "crate",  "dyn",     "else",    "enum",     "extern", "false",
      "fn",     "for",     "if",      "impl",     "in",     "let",
      "loop",   "match",   "mod",     "move",     "mut",    "pub",
      "ref",    "return",  "self",    "Self",     "static", "struct",
      "super",  "trait",   "true",    "type",     "union",  "unsafe",
      "use",    "where",   "while",   "abstract", "become", "box",
      "do",     "final",   "macro",   "override", "priv",   "try",
      "typeof", "unsized", "virtual", "yield"};
  return keywords.contains(name);
}

// A raw identifier keeps a member called `type` or `move` usable. `self`,
// `Self`, `crate` and `super` cannot be raw, so those are suffixed instead --
// the engine name still travels in the call, so this only changes how a script
// reads.
std::string rustIdentifier(const std::string &name) {
  static const std::set<std::string> neverRaw = {"self", "Self", "crate",
                                                 "super"};
  if (neverRaw.contains(name))
    return name + "_";
  return isRustKeyword(name) ? "r#" + name : name;
}

// getNode -> get_node. The same function the binding uses to look the member up
// again, so the name this file declares and the name the engine finds cannot
// drift.
std::string rustMember(const std::string &name) {
  return rustIdentifier(PhScriptNaming::snakeCase(name));
}

// Scene3d -> scene3d, SceneComposite -> scene_composite. Modules are lower case
// in Rust, and this is the same conversion members use.
std::string rustModuleName(const std::string &moduleName) {
  return moduleName.empty() ? std::string()
                            : PhScriptNaming::snakeCase(moduleName);
}

std::string rustModuleOf(const PhTypeInfo *type) {
  PhModuleInfo *module = type ? type->module() : nullptr;
  return module ? rustModuleName(module->name()) : std::string();
}

// Fully qualified from the crate root, so nothing in a generated file depends
// on what happens to be imported.
// Which crate a generated path is written against.
//
// Inside the generated crate a type is `crate::math::PhVector3f`; from a script
// the same type is `phantom_engine::math::PhVector3f`. Same table, one prefix,
// rather than a second mapping that could disagree with this one.
thread_local std::string g_rustRoot = "crate";

std::string rustQualified(const PhTypeInfo *type) {
  if (!type)
    return "::phantom::Value";
  // The root is hand-written in the runtime crate rather than generated, so it
  // is the one type whose path is not derived from its module. Everything
  // reaches it -- a method answering with a bare Object is common -- and naming
  // a type that was never emitted does not compile.
  if (type->name() == "Object")
    return "::phantom::PhObject";
  const std::string module = rustModuleOf(type);
  return module.empty()
             ? g_rustRoot + "::" + rustTypeName(type->name())
             : g_rustRoot + "::" + module + "::" + rustTypeName(type->name());
}

bool rustDerivesFromObject(const PhTypeInfo *type) {
  PhTypeInfo *root = PhTypeRegistry::findType("Object");
  return type && type->isDerivedFrom(root);
}

// The single base a generated type derefs to. Reflection allows several; Rust
// has one Deref, so the first is the chain and anything further up is reached
// through it.
const PhTypeInfo *rustBaseOf(const PhTypeInfo *type) {
  if (!type)
    return nullptr;
  for (const PhBaseClassInfo &info : type->baseClasses())
    if (info.type() && isEmittableName(info.type()->name()) &&
        info.type()->name() != "Object")
      return info.type();
  return nullptr;
}

struct RustType {
  std::string name;      // how it is spelled in a signature
  bool fallible = false; // reading it can fail, so a getter answers Option<T>
  bool isVoid = false;
};

RustType rustType(PhTypeInfo *type) {
  // Integers by the names reflection gives them (PhTypeTraits::integerName).
  static const std::map<std::string, std::string> primitives = {
      {"bool", "bool"},
      {"char", "String"},
      {"signed char", "i64"},
      {"unsigned char", "i64"},
      {"short", "i64"},
      {"unsigned short", "i64"},
      {"int", "i64"},
      {"unsigned int", "i64"},
      {"long", "i64"},
      {"unsigned long", "i64"},
      {"float", "f64"},
      {"double", "f64"},
      {"string", "String"},
  };

  if (!type)
    return {"::phantom::Value"};
  const std::string &name = type->name();
  if (auto it = primitives.find(name); it != primitives.end())
    return {it->second};
  if (name == "void")
    return {"()", false, true};
  if (type->isEnum())
    return {rustQualified(type), true};
  // A container crosses as its elements, which arrive as a Value the script can
  // walk. Promising Vec<T> would mean knowing T, which is exactly what the
  // engine does not have at a name it learns at runtime.
  if (type->isContainer() || !isEmittableName(name))
    return {"::phantom::Value"};
  return {rustQualified(type), true};
}

// What a reflected value read through the host becomes, as an expression.
//
// A primitive falls back to its zero: a script reading `node.position()` on
// something without one wants a vector, not an error to handle at every call.
// Anything that can genuinely be absent -- an object, an enum -- answers with
// Option, because there the difference matters.
std::string rustRead(const RustType &type, const std::string &expression) {
  if (type.isVoid)
    return "{ let _ = " + expression + "; }";
  if (type.name == "::phantom::Value")
    return expression;
  if (type.fallible)
    return "<" + type.name + " as ::phantom::FromValue>::from_value(&" +
           expression + ")";
  return "<" + type.name + " as ::phantom::FromValue>::from_value(&" +
         expression + ").unwrap_or_default()";
}

// The return of a method, which is the one place `void` and "returns something
// this generator has no name for" have to be told apart -- and the only thing
// that can tell them apart is the type id. Reflection reports both as a type
// this file would otherwise call Value.
RustType rustReturnOf(const PhMethodInfo &method) {
  const std::type_info *id = method.returnTypeId();
  if (!id || *id == typeid(void))
    return {"()", false, true};
  return rustType(method.returnType());
}

std::string rustReturnType(const RustType &type) {
  if (type.isVoid)
    return "()";
  return type.fallible ? "::core::option::Option<" + type.name + ">"
                       : type.name;
}

// How a parameter is taken. An object is borrowed so a caller does not have to
// give up its handle to pass it along.
std::string rustParameterType(const RustType &type) {
  if (type.name == "::phantom::Value" || type.name == "String")
    return type.name == "String" ? "&str" : "&::phantom::Value";
  return type.fallible ? "&" + type.name : type.name;
}

std::string rustParameterValue(const RustType &type, const std::string &name) {
  if (type.name == "String")
    return "::phantom::Value::String(" + name + ".to_string())";
  if (type.name == "::phantom::Value")
    return name + ".clone()";
  return "::phantom::ToValue::to_value(" +
         std::string(type.fallible ? "" : "&") + name + ")";
}

void emitRustEnum(std::ostringstream &out, const PhEnumInfo *enumInfo) {
  if (!enumInfo || !isEmittableName(enumInfo->name()))
    return;
  const std::string name = rustTypeName(enumInfo->name());

  std::vector<std::pair<std::string, int64_t>> values;
  std::set<int64_t> seen;
  for (const auto &value : enumInfo->values()) {
    if (!isEmittableName(value.name()))
      continue;
    // Two names for one number is legal in C++ and not in Rust: a duplicate
    // discriminant does not compile, and the file is generated -- one enum
    // would take every script in the project with it.
    if (!seen.insert(value.value()).second)
      continue;
    values.emplace_back(value.name(), value.value());
  }
  if (values.empty())
    return;

  out << "#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]\n";
  out << "#[repr(i64)]\n";
  out << "pub enum " << name << " {\n";
  for (const auto &[valueName, number] : values)
    out << "    " << rustIdentifier(valueName) << " = " << number << ",\n";
  out << "}\n";

  out << "impl ::phantom::PhMemberType for " << name
      << " { const PH_TYPE: &'static str = \"" << enumInfo->name() << "\"; }\n";
  out << "impl ::phantom::ToValue for " << name
      << " { fn to_value(&self) -> ::phantom::Value { "
         "::phantom::Value::Int(*self "
         "as i64) } }\n";
  out << "impl ::phantom::FromValue for " << name << " {\n";
  out << "    fn from_value(value: &::phantom::Value) -> "
         "::core::option::Option<Self> {\n";
  out << "        match value.as_i64()? {\n";
  for (const auto &[valueName, number] : values)
    out << "            " << number << " => ::core::option::Option::Some(Self::"
        << rustIdentifier(valueName) << "),\n";
  out << "            _ => ::core::option::Option::None,\n";
  out << "        }\n    }\n}\n\n";
}

// The hooks a class extending this type may implement, as a trait.
//
// Named by the engine's own name rather than Ph-prefixed: a trait is something
// a script writes `impl X for` and never stores, so it does not share the
// collision problem that makes types carry the prefix. It also means the name
// in `#[ph::script(base = X)]` is the engine's name for the base, with nothing
// stripped or guessed at either end.
void emitRustHookTrait(std::ostringstream &out, PhTypeInfo *type) {
  if (!type || !PhScriptType::isAllowedBase(type->name()))
    return;
  const std::vector<PhScriptHookInfo> &hooks =
      PhScriptType::hooksFor(type->name());

  out << "/// The extension points a script extending " << type->name()
      << " may implement.\n";
  out << "///\n/// Every one has a default, except those the engine has no "
         "implementation\n/// for -- those must be written, and the compiler "
         "says so.\n";
  out << "pub trait " << type->name() << " {\n";
  std::set<std::string> emitted;
  for (const PhScriptHookInfo &hook : hooks) {
    const std::string member = rustMember(hook.signature.name());
    if (!emitted.insert(member).second)
      continue;

    std::string parameters;
    size_t index = 0;
    for (const PhParameterInfo &parameter : hook.signature.parameters()) {
      const RustType declared = rustType(parameter.type());
      const std::string parameterName =
          isEmittableName(parameter.name())
              ? rustIdentifier(PhScriptNaming::snakeCase(parameter.name()))
              : "arg" + std::to_string(index);
      parameters +=
          ", " + parameterName + ": " +
          (declared.fallible ? rustReturnType(declared) : declared.name);
      ++index;
    }

    const RustType returns = rustReturnOf(hook.signature);
    const std::string returnClause =
        returns.isVoid ? "" : " -> " + rustReturnType(returns);

    out << "    fn " << member << "(&mut self" << parameters << ")"
        << returnClause;
    if (hook.required) {
      out << ";\n";
    } else if (returns.isVoid) {
      out << " {}\n";
    } else if (returns.fallible) {
      out << " { ::core::option::Option::None }\n";
    } else {
      out << " { ::core::default::Default::default() }\n";
    }
  }
  out << "}\n\n";
}

void emitRustClass(std::ostringstream &out, PhTypeInfo *type) {
  if (!type || !isEmittableName(type->name()))
    return;
  // PhObject is hand-written in the runtime crate: it is the plumbing
  // everything else stands on and cannot forward its own handle through itself.
  if (type->name() == "Object")
    return;

  const std::string name = rustTypeName(type->name());
  const std::string engineName = type->name();

  out << "/// The engine's " << engineName
      << ", generated from its reflection data.\n";
  if (rustDerivesFromObject(type) && !PhScriptType::isAllowedBase(engineName))
    out << "///\n/// Comes from the engine: a script refers to one rather than "
           "making one.\n/// Declare the member and leave it `None` -- an "
           "exported member of this type\n/// is a reference the editor fills "
           "in.\n";
  // transparent because the Deref below reinterprets one of these as its base,
  // which is only sound while every one of them is exactly its handle.
  out << "#[repr(transparent)]\n";
  out << "#[derive(Clone, Debug, PartialEq)]\n";
  out << "pub struct " << name << "(::phantom::PhObject);\n\n";

  out << "impl " << name << " {\n";
  out << "    /// What the engine calls this type. Carried rather than derived "
         "from\n    /// the Rust name, so nothing has to strip a prefix and "
         "guess.\n";
  out << "    pub const PH_ENGINE_TYPE: &'static str = \"" << engineName
      << "\";\n\n";
  out << "    pub fn from_object(object: ::phantom::PhObject) -> Self { "
         "Self(object) }\n";
  out << "    pub fn as_object(&self) -> &::phantom::PhObject { &self.0 }\n";

  if (type->isSingleton()) {
    out << "\n    /// The one " << engineName << " there is.\n";
    out << "    pub fn instance() -> ::core::option::Option<Self> {\n";
    out << "        <Self as ::phantom::FromValue>::from_value("
           "&::phantom::object::create(Self::PH_ENGINE_TYPE, &[]))\n    }\n";
  } else if (!rustDerivesFromObject(type)) {
    // A value is something a script makes. An engine object is not: `new` on
    // one could only wrap nothing, so no constructor is offered at all.
    // Rust has no overloading, so the constructors collapse to one per arity.
    // The fullest becomes `new`, because that is the one a script actually
    // wants -- `Vector3f::new(x, y, z)` rather than an empty vector under the
    // obvious name and the useful form under a generated one.
    std::vector<const PhConstructorInfo *> constructors;
    std::set<size_t> arities;
    for (const PhConstructorInfo &ctor : type->constructors())
      if (arities.insert(ctor.parameters().size()).second)
        constructors.push_back(&ctor);
    std::ranges::sort(
        constructors, std::greater{},
        [](const PhConstructorInfo *c) { return c->parameters().size(); });

    bool primary = true;
    for (const PhConstructorInfo *ctorPtr : constructors) {
      const PhConstructorInfo &ctor = *ctorPtr;

      std::string parameters;
      std::string arguments;
      size_t index = 0;
      for (const PhParameterInfo &parameter : ctor.parameters()) {
        const RustType declared = rustType(parameter.type());
        const std::string parameterName =
            isEmittableName(parameter.name())
                ? rustIdentifier(PhScriptNaming::snakeCase(parameter.name()))
                : "arg" + std::to_string(index);
        if (!parameters.empty()) {
          parameters += ", ";
          arguments += ", ";
        }
        parameters += parameterName + ": " + rustParameterType(declared);
        arguments += rustParameterValue(declared, parameterName);
        ++index;
      }
      const std::string function =
          primary ? "new"
                  : "new_with_" + std::to_string(ctor.parameters().size()) +
                        "_args";
      primary = false;
      out << "\n    pub fn " << function << "(" << parameters
          << ") -> ::core::option::Option<Self> {\n";
      out << "        <Self as ::phantom::FromValue>::from_value("
             "&::phantom::object::create(Self::PH_ENGINE_TYPE, &["
          << arguments << "]))\n    }\n";
    }
  }

  // Members. A property and a method can land on the same Rust name once both
  // are snake_case, and two overloads certainly do; the first wins, because a
  // duplicate does not compile and this file is generated.
  std::set<std::string> emitted = {"from_object", "as_object", "instance",
                                   "new"};

  for (const PhPropertyInfo &property : type->properties()) {
    if (!isEmittableName(property.name()))
      continue;
    const std::string member = rustMember(property.name());
    if (!emitted.insert(member).second)
      continue;

    const RustType declared = rustType(property.type());
    out << "\n    pub fn " << member << "(&self) -> "
        << rustReturnType(declared) << " {\n        "
        << rustRead(declared, "self.0.get(\"" + property.name() + "\")")
        << "\n    }\n";
    if (!property.isReadOnly()) {
      const std::string setter =
          "set_" + PhScriptNaming::snakeCase(property.name());
      if (emitted.insert(rustIdentifier(setter)).second) {
        out << "    pub fn " << rustIdentifier(setter)
            << "(&self, value: " << rustParameterType(declared)
            << ") -> bool {\n";
        out << "        self.0.set(\"" << property.name() << "\", "
            << rustParameterValue(declared, "value") << ")\n    }\n";
      }
    }
  }

  for (const PhMethodInfo &method : type->methods()) {
    if (!isEmittableName(method.name()))
      continue;
    const std::string member = rustMember(method.name());
    if (!emitted.insert(member).second)
      continue;

    const RustType returns = rustReturnOf(method);
    std::string parameters;
    std::string arguments;
    size_t index = 0;
    for (const PhParameterInfo &parameter : method.parameters()) {
      const RustType declared = rustType(parameter.type());
      const std::string parameterName =
          isEmittableName(parameter.name())
              ? rustIdentifier(PhScriptNaming::snakeCase(parameter.name()))
              : "arg" + std::to_string(index);
      parameters += ", " + parameterName + ": " + rustParameterType(declared);
      arguments += (arguments.empty() ? "" : ", ") +
                   rustParameterValue(declared, parameterName);
      ++index;
    }

    const std::string call =
        "self.0.call(\"" + method.name() + "\", &[" + arguments + "])";
    out << "\n    pub fn " << member << "(&self" << parameters << ") -> "
        << rustReturnType(returns) << " {\n        " << rustRead(returns, call)
        << "\n    }\n";
  }

  // The signals: `let heard = scenes.opened().connect(|e| ...);`.
  for (const PhSignalInfo &signal : type->signalInfos()) {
    if (!isEmittableName(signal.name()))
      continue;
    const std::string member = rustMember(signal.name());
    if (!emitted.insert(member).second)
      continue;
    const std::string event = signal.eventType()
                                  ? rustQualified(signal.eventType())
                                  : "::phantom::Value";
    out << "\n    pub fn " << member << "(&self) -> ::phantom::Signal<" << event
        << "> {\n        ::phantom::Signal::new(self.0.clone(), \""
        << signal.name() << "\")\n    }\n";
  }

  out << "}\n\n";

  out << "impl ::phantom::PhMemberType for " << name
      << " { const PH_TYPE: &'static str = \"" << engineName << "\"; }\n";
  out << "impl ::phantom::ToValue for " << name
      << " { fn to_value(&self) -> ::phantom::Value { "
         "::phantom::ToValue::to_value(&self.0) } }\n";
  out << "impl ::phantom::FromValue for " << name << " {\n";
  out << "    fn from_value(value: &::phantom::Value) -> "
         "::core::option::Option<Self> {\n";
  out << "        <::phantom::PhObject as "
         "::phantom::FromValue>::from_value(value).map(Self)\n    }\n}\n";

  // Inheritance, as far as Rust has it. Both sides are transparent newtypes
  // over the same handle, so this is a reinterpretation of a reference and not
  // a conversion -- which is what makes it free and what makes `repr` above
  // load-bearing rather than decoration.
  if (const PhTypeInfo *base = rustBaseOf(type)) {
    out << "impl ::core::ops::Deref for " << name << " {\n";
    out << "    type Target = " << rustQualified(base) << ";\n";
    out << "    fn deref(&self) -> &Self::Target {\n";
    out << "        unsafe { &*(self as *const Self as *const "
        << rustQualified(base) << ") }\n    }\n}\n";
  }
  out << "\n";

  emitRustHookTrait(out, type);
}

// As csharpModule(): grouped once by the caller, not once per module.
std::string rustModule(const std::string &moduleName,
                       const std::vector<PhTypeInfo *> *types) {
  std::ostringstream out;
  out << "// Generated by Phantom Studio from the engine's reflection data.\n"
      << "// Do not edit: rewritten whenever the engine or its plugins "
         "change.\n"
      // A generated file is not one anybody edits, and a hook's default body
      // legitimately ignores the arguments it was handed.
      << "#![allow(non_snake_case, non_camel_case_types, dead_code, "
         "unused_variables, clippy::all)]\n\n";
  if (!types)
    return out.str();

  // What an exec pin is declared as. Hand-written in the runtime crate -- it is
  // a word in a declaration, not a type the engine reflects -- but it belongs
  // here, because only a graph node has pins and a type lives in the module it
  // belongs to. The C# side puts it in the same namespace, by hand, for the
  // same reason.
  if (moduleName == "Graph")
    out << "pub use ::phantom::PhExec;\n\n";

  for (PhTypeInfo *type : *types)
    if (type->isEnum())
      emitRustEnum(out, PhTypeRegistry::findEnumInfo(type->name()));

  for (PhTypeInfo *type : *types)
    if (!type->isEnum())
      emitRustClass(out, type);

  return out.str();
}

} // namespace

std::string
PhScriptStubGenerator::generateRustModule(const std::string &moduleName) {
  const auto grouped = typesByModule();
  const auto it = grouped.find(moduleName);
  return rustModule(moduleName, it == grouped.end() ? nullptr : &it->second);
}

std::string PhScriptStubGenerator::rustApiPath(const std::string &projectRoot) {
  namespace fs = std::filesystem;
  return (fs::path(projectRoot) / ".phantom" / "rust" / "api").string();
}

bool PhScriptStubGenerator::writeRust(const std::string &projectRoot,
                                      const std::string &runtimeCratePath) {
  namespace fs = std::filesystem;
  const fs::path directory = fs::path(rustApiPath(projectRoot));

  // A module a plugin no longer provides would keep compiling into the crate
  // and resolving completions for types the engine cannot reach: whatever this
  // does not write is removed at the end.
  GeneratedTree tree(directory);
  std::vector<std::string> modules;
  std::string rootTypes;
  for (const auto &[module, types] : typesByModule()) {
    if (!module.empty() && !isEmittableName(module))
      continue;
    if (module.empty()) {
      rootTypes = rustModule(module, &types);
      continue;
    }
    const std::string file = rustModuleName(module);
    if (!tree.write(directory / "src" / (file + ".rs"),
                    rustModule(module, &types)))
      return false;
    modules.push_back(file);
  }

  std::ostringstream lib;
  lib << "// Generated by Phantom Studio from the engine's reflection data.\n"
      << "// Do not edit: rewritten whenever the engine or its plugins "
         "change.\n";
  // Unconditionally, and before any item: an inner attribute has to lead the
  // file, and the root types below arrive with their own header stripped.
  lib << "#![allow(non_snake_case, non_camel_case_types, dead_code, "
         "unused_variables, clippy::all)]\n\n";

  // The runtime, re-exported, so a script names one crate rather than two.
  //
  // Which of the two a name comes from is our arrangement, not the author's:
  // the split exists because one half ships with the plugin and the other is
  // generated per project. `phantom_engine` is the name that matches what the
  // other languages call this -- `PhantomEngine` in both C# and Python -- so it
  // is the one a script should have to know. `phantom` still resolves, for a
  // script that would rather say where the runtime comes from.
  lib << "pub use phantom::prelude;\n";
  lib << "pub use phantom::{log, object, ph};\n";
  lib << "pub use phantom::{FromValue, PhObject, ToValue, Value};\n\n";

  for (const std::string &module : modules)
    lib << "pub mod " << module << ";\n";
  // Types that declared no module live at the crate root, which is also where
  // they are emitted -- naming them anywhere else would compile to a path that
  // is not there.
  if (!rootTypes.empty()) {
    // The header the module generator wrote is already above.
    const size_t body = rootTypes.find("\n\n");
    lib << "\n"
        << (body == std::string::npos ? rootTypes : rootTypes.substr(body + 2));
  }

  if (!tree.write(directory / "src" / "lib.rs", lib.str()))
    return false;

  std::ostringstream manifest;
  manifest << "# Generated by Phantom Studio. Do not edit.\n"
           << "[package]\n"
           << "name = \"phantom_engine\"\n"
           << "version = \"" << PhVersion::version() << "\"\n"
           << "edition = \"2021\"\n\n"
           << "[lib]\n"
           << "path = \"src/lib.rs\"\n\n"
           << "[dependencies]\n"
           // Relative, because this crate sits inside the project and the
           // runtime does not: the script manifest names the runtime by its
           // absolute install path and this one reaches it the same way.
           // Absolute: the runtime crate ships with the plugin and lives
           // outside the project, so there is no relative path from here that
           // means anything. The script manifest names it the same way.
           << "phantom = { path = \"" << runtimeCratePath << "\" }\n";
  if (!tree.write(directory / "Cargo.toml", manifest.str()))
    return false;
  tree.removeTheRest();
  return true;
}

std::string PhScriptStubGenerator::rustAnnotation(const PhTypeInfo *type) {
  // Written from outside the generated crate, which is where a script is.
  g_rustRoot = "phantom_engine";
  const std::string spelling =
      rustReturnType(rustType(const_cast<PhTypeInfo *>(type)));
  g_rustRoot = "crate";
  return spelling;
}

std::string
PhScriptStubGenerator::rustReturnAnnotation(const PhMethodInfo &method) {
  g_rustRoot = "phantom_engine";
  const RustType returns = rustReturnOf(method);
  const std::string spelling = returns.isVoid ? "()" : rustReturnType(returns);
  g_rustRoot = "crate";
  return spelling;
}

std::string
PhScriptStubGenerator::rustDefaultFor(const std::string &annotation) {
  // What a hook that answers has to answer with before the author fills it in.
  if (annotation == "()")
    return {};
  if (annotation.starts_with("::core::option::Option<"))
    return "::core::option::Option::None";
  if (annotation == "bool")
    return "false";
  if (annotation == "f64" || annotation == "f32")
    return "0.0";
  if (annotation == "String")
    return "String::new()";
  if (annotation == "::phantom::Value")
    return "::phantom::Value::Null";
  return "::core::default::Default::default()";
}

namespace {

// What Go would not take as a parameter's name.
bool isGoKeyword(const std::string &name) {
  static const std::set<std::string> keywords = {
      "break",     "case",   "chan",    "const",       "continue",
      "default",   "defer",  "else",    "fallthrough", "for",
      "func",      "go",     "goto",    "if",          "import",
      "interface", "map",    "package", "range",       "return",
      "select",    "struct", "switch",  "type",        "var"};
  return keywords.contains(name);
}

bool isGoIdentifier(const std::string &name) {
  return !name.empty() && PhString::isAsciiAlpha(name[0]) &&
         std::ranges::all_of(name, [](char c) {
           return PhString::isAsciiAlnum(c) || c == '_';
         });
}

// position -> Position. The engine's own name travels beside it, so nothing has
// to be turned back.
std::string goMember(const std::string &name) {
  const std::string member = PhScriptNaming::pascalCase(name);
  // What every one of them is underneath, which the generated code goes by.
  return member == "Object" ? "Object_" : member;
}

// `o` is the receiver.
std::string goParameter(const PhParameterInfo &parameter, size_t index) {
  const std::string &name = parameter.name();
  if (!isGoIdentifier(name))
    return "arg" + std::to_string(index);
  return name == "o" || isGoKeyword(name) ? name + "_" : name;
}

// Each number once: Go has no use for a second name in String().
std::vector<std::pair<std::string, int64_t>>
goEnumValues(const PhEnumInfo *enumInfo) {
  std::vector<std::pair<std::string, int64_t>> values;
  std::set<int64_t> seen;
  if (enumInfo)
    for (const auto &value : enumInfo->values())
      if (std::ranges::all_of(
              value.name(),
              [](char c) { return PhString::isAsciiAlnum(c) || c == '_'; }) &&
          seen.insert(value.value()).second)
        values.emplace_back(value.name(), value.value());
  return values;
}

// Whether phantom/engine declares it.
bool goDeclares(const PhTypeInfo *type) {
  return isGenerated(type) && type->kind() != PhTypeKind::Primitive &&
         !type->isContainer() && isEmittableName(type->name()) &&
         type->name() != "Object" && type->name() != "Variant" &&
         (!type->isEnum() || !goEnumValues(type->enumInfo()).empty());
}

// A type as phantom/engine writes it, and how a value of it is read from what
// the engine answered and written as what it takes.
struct GoType {
  enum class Kind { Any, Bool, Int, Float, Text, Enum, Object, Collection };
  std::string name = "any";
  Kind kind = Kind::Any;

  // The statements of a function that answers with it.
  std::string answer(const std::string &value) const {
    switch (kind) {
    case Kind::Any:
      return "return " + value;
    case Kind::Bool:
      return "return phantom.Bool(" + value + ")";
    case Kind::Int:
      return "return phantom.Int(" + value + ")";
    case Kind::Float:
      return "return phantom.Float(" + value + ")";
    case Kind::Text:
      return "return phantom.Text(" + value + ")";
    case Kind::Enum:
      return "return " + name + "(phantom.Int(" + value + "))";
    case Kind::Collection:
      return "return phantom.To[" + name + "](" + value + ")";
    case Kind::Object:
      break;
    }
    return name == "phantom.Object"
               ? "return phantom.AsObject(" + value + ")"
               : "found.Object = phantom.AsObject(" + value + ")\n\treturn";
  }
  std::string result() const {
    return kind == Kind::Object && name != "phantom.Object"
               ? "(found " + name + ")"
               : name;
  }
  std::string argument(const std::string &value) const {
    if (kind == Kind::Int || kind == Kind::Enum)
      return "int64(" + value + ")";
    return kind == Kind::Object && name != "phantom.Object" ? value + ".Object"
                                                            : value;
  }
};

GoType goType(const PhTypeInfo *type, const std::string &package = {}) {
  using Kind = GoType::Kind;
  if (!type)
    return {};
  const std::string &name = type->name();
  if (name == "Object")
    return {"phantom.Object", Kind::Object};
  if (name == "bool")
    return {"bool", Kind::Bool};
  if (name == "string" || name == "char")
    return {"string", Kind::Text};
  if (name == "double" || name == "float")
    return {"float64", Kind::Float};
  if (type->isContainer()) {
    const PhContainerInfo *container = type->containerInfo();
    const auto held = [&](PhTypeInfo *object, const std::type_info *id) {
      return goType(object || !id ? object : PhTypeRegistry::findType(id),
                    package)
          .name;
    };
    if (container && container->type() == PhContainerType::Associative)
      return {"map[string]" +
                  held(container->valueObjectType(), container->valueTypeId()),
              Kind::Collection};
    return {"[]" + (container ? held(container->elementObjectType(),
                                     container->elementTypeId())
                              : "any"),
            Kind::Collection};
  }
  if (goDeclares(type))
    return {package + name, type->isEnum() ? Kind::Enum : Kind::Object};
  if (type->kind() == PhTypeKind::Primitive && name != "void")
    return {"int", Kind::Int};
  return {};
}

void emitGoComment(std::ostringstream &out, const std::string &text) {
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);)
    out << "// " << line << "\n";
}

void emitGoEnum(std::ostringstream &out, const PhTypeInfo *type,
                std::set<std::string> &taken) {
  const std::string &name = type->name();
  out << "type " << name << " int\n\nconst (\n";
  std::ostringstream cases;
  for (const auto &[value, number] : goEnumValues(type->enumInfo())) {
    std::string constant = name + value;
    while (!taken.insert(constant).second)
      constant += "_";
    out << "\t" << constant << " " << name << " = " << number << "\n";
    cases << "\tcase " << constant << ":\n\t\treturn \"" << value << "\"\n";
  }
  out << ")\n\nfunc (e " << name << ") String() string {\n\tswitch e {\n"
      << cases.str() << "\t}\n\treturn \"" << name << "(?)\"\n}\n\n";
}

// The parameters as Go declares them, and as they are handed on.
std::pair<std::string, std::string>
goParameters(const std::vector<PhParameterInfo> &parameters) {
  std::string declared, passed;
  for (size_t i = 0; i < parameters.size(); ++i) {
    const GoType type = goType(parameters[i].type());
    const std::string name = goParameter(parameters[i], i);
    declared += (i ? ", " : "") + name + " " + type.name;
    passed += ", " + type.argument(name);
  }
  return {declared, passed};
}

// Go overloads nothing: the constructor that takes the most is New<type>, one
// that takes nothing NewDefault<type>, and any other says what it takes.
void emitGoConstructors(std::ostringstream &out, const PhTypeInfo *type,
                        std::set<std::string> &taken) {
  const std::string &name = type->name();
  std::vector<const PhConstructorInfo *> constructors;
  for (const PhConstructorInfo &constructor : type->constructors())
    constructors.push_back(&constructor);
  std::ranges::stable_sort(
      constructors, std::greater{},
      [](const PhConstructorInfo *c) { return c->parameters().size(); });
  for (const PhConstructorInfo *constructor : constructors) {
    std::string function = "New" + name;
    if (constructor != constructors.front()) {
      function += "From";
      for (const PhParameterInfo &parameter : constructor->parameters())
        function +=
            isGoIdentifier(parameter.name())
                ? PhScriptNaming::pascalCase(parameter.name())
                : PhScriptNaming::pascalCase(goType(parameter.type()).name);
      if (constructor->parameters().empty())
        function = "NewDefault" + name;
    }
    if (!isGoIdentifier(function) || !taken.insert(function).second)
      continue;
    const auto [declared, passed] = goParameters(constructor->parameters());
    out << "func " << function << "(" << declared << ") (made " << name
        << ") {\n\tmade.Object = phantom.Make(\"" << name << "\"" << passed
        << ")\n\treturn\n}\n\n";
  }
}

const PhTypeInfo *goBaseOf(const PhTypeInfo *type) {
  for (const PhBaseClassInfo &base : type->baseClasses())
    if (goDeclares(base.type()))
      return base.type();
  return nullptr;
}

void emitGoClass(std::ostringstream &out, PhTypeInfo *type,
                 std::set<std::string> &taken) {
  const std::string &name = type->name();
  const PhTypeInfo *base = goBaseOf(type);
  emitGoComment(out, type->meta(PhMeta::Description));
  out << "type " << name << " struct{ "
      << (base ? base->name() : "phantom.Object") << " }\n\n";

  if (type->isSingleton()) {
    if (const std::string function = name + "Instance";
        taken.insert(function).second)
      out << "// " << function << " is the one there is.\nfunc " << function
          << "() (made " << name << ") {\n\tmade.Object = phantom.Make(\""
          << name << "\")\n\treturn\n}\n\n";
  } else if (!type->isDerivedFrom(PhTypeRegistry::findType("Object"))) {
    // A value is something a script makes; an engine object is not.
    emitGoConstructors(out, type, taken);
  }

  // The first of a name: Go has one of each, where the engine has overloads.
  // What it embeds has a field of its base's name.
  std::set<std::string> members;
  if (base)
    members.insert(base->name());
  const auto declare = [&](const std::string &member) {
    return isGoIdentifier(member) && members.insert(member).second;
  };
  const std::string receiver = "func (o " + name + ") ";

  for (const PhPropertyInfo &property : type->properties()) {
    const std::string member = goMember(property.name());
    if (!declare(member))
      continue;
    const PhTypeInfo *referred = property.refType();
    const GoType held = goType(referred ? referred : property.type());
    emitGoComment(out, property.meta(PhMeta::Description));
    out << receiver << member << "() " << held.result() << " {\n\t"
        << held.answer("o.Object.Get(\"" + property.name() + "\")") << "\n}\n";
    if (!property.isReadOnly() && declare("Set" + member))
      out << receiver << "Set" << member << "(value " << held.name
          << ") { o.Object.Set(\"" << property.name() << "\", "
          << held.argument("value") << ") }\n";
    out << "\n";
  }

  for (const PhMethodInfo &method : type->methods()) {
    const std::string member = goMember(method.name());
    if (!declare(member))
      continue;
    const auto [declared, passed] = goParameters(method.parameters());
    const std::string call =
        "o.Object.Call(\"" + method.name() + "\"" + passed + ")";
    const std::type_info *answers = method.returnTypeId();
    emitGoComment(out, method.meta(PhMeta::Description));
    if (!answers || *answers == typeid(void)) {
      out << receiver << member << "(" << declared << ") { " << call
          << " }\n\n";
      continue;
    }
    const GoType returned = goType(method.returnType());
    out << receiver << member << "(" << declared << ") " << returned.result()
        << " {\n\t" << returned.answer(call) << "\n}\n\n";
  }

  for (const PhSignalInfo &signal : type->signalInfos()) {
    const std::string member = goMember(signal.name());
    if (!declare(member))
      continue;
    const std::type_info *carried = signal.eventTypeId();
    const std::string event = carried && *carried == typeid(void)
                                  ? "struct{}"
                                  : goType(signal.eventType()).name;
    out << receiver << member << "() phantom.Signal[" << event
        << "] {\n\treturn phantom.SignalOf[" << event << "](o.Object, \""
        << signal.name() << "\")\n}\n\n";
  }
}

} // namespace

std::map<std::string, std::string> PhScriptStubGenerator::generateGo() {
  const std::string header =
      "// Code generated by Phantom Studio from the engine's reflection data. "
      "DO NOT EDIT.\n\n";
  std::map<std::string, std::string> files;

  // The types' names are theirs; what is made up around them gives way.
  const auto grouped = typesByModule();
  std::set<std::string> taken;
  for (const auto &[module, types] : grouped)
    for (const PhTypeInfo *type : types)
      if (goDeclares(type))
        taken.insert(type->name());

  std::ostringstream lineage;
  for (const auto &[module, types] : grouped) {
    std::ostringstream body;
    for (PhTypeInfo *type : types)
      if (goDeclares(type) && type->isEnum())
        emitGoEnum(body, type, taken);
    for (PhTypeInfo *type : types)
      if (goDeclares(type) && !type->isEnum()) {
        emitGoClass(body, type, taken);
        const PhTypeInfo *base = goBaseOf(type);
        lineage << "\t\t\"" << type->name() << "\": \""
                << (base ? base->name()
                    : type->isDerivedFrom(PhTypeRegistry::findType("Object"))
                        ? "Object"
                        : "")
                << "\",\n";
      }
    if (body.view().empty())
      continue;
    // No underscore: Go reads what follows one as the system a file is for.
    std::string file;
    for (const char c : module.empty() ? "types" : module)
      if (PhString::isAsciiAlnum(c))
        file += PhString::toAsciiLower(c);
    std::string text = header + "package engine\n\n";
    if (body.view().find("phantom.") != std::string_view::npos)
      text += "import \"phantom\"\n\n";
    files[file + ".go"] = text + body.str();
  }

  std::ostringstream out;
  out << header
      << "// Package engine is what the engine and its plugins have.\n"
         "//\n"
         "// A type embeds what it derives from: camera.Node3d is the camera "
         "as a Node3d.\n"
         "// The other way is asked: phantom.As[engine.Camera3d](node).\n"
         "package engine\n\nimport \"phantom\"\n\n"
         "func init() {\n\tphantom.ScriptBases(\n";
  for (const std::string &base : PhScriptType::allowedBaseTypes())
    out << "\t\t\"" << base << "\",\n";
  out << "\t)\n\tphantom.Lineage(map[string]string{\n"
      << lineage.str() << "\t})\n}\n";
  files["engine.go"] = out.str();
  return files;
}

std::string PhScriptStubGenerator::goAnnotation(const PhTypeInfo *type) {
  return goType(type, "engine.").name;
}

std::string PhScriptStubGenerator::goZero(const PhTypeInfo *type) {
  const GoType held = goType(type, "engine.");
  switch (held.kind) {
  case GoType::Kind::Bool:
    return "false";
  case GoType::Kind::Int:
  case GoType::Kind::Float:
  case GoType::Kind::Enum:
    return "0";
  case GoType::Kind::Text:
    return "\"\"";
  case GoType::Kind::Object:
    return held.name + "{}";
  case GoType::Kind::Any:
  case GoType::Kind::Collection:
    break;
  }
  return "nil";
}
