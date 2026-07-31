#include "PhScriptStubGenerator.hpp"

#include "PhBaseClassInfo.hpp"
#include "PhConstantInfo.hpp"
#include "PhEnumInfo.hpp"
#include "PhFile.hpp"
#include "PhFilePath.hpp"
#include "PhModuleInfo.hpp"
#include "PhParameterInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <sstream>

namespace {

// Reflected type -> Python annotation. Unknown types annotate as the class
// name, which is right for everything reflected and harmless otherwise: a
// stub naming a class it does not declare is only a missing hint.
std::string pythonType(const PhTypeInfo *type) {
  if (!type)
    return "Any";

  const std::string &name = type->getName();
  static const std::map<std::string, std::string> primitives = {
      {"bool", "bool"},     {"char", "str"},          {"int8_t", "int"},
      {"int16_t", "int"},   {"int32_t", "int"},       {"int64_t", "int"},
      {"uint8_t", "int"},   {"uint16_t", "int"},      {"uint32_t", "int"},
      {"uint64_t", "int"},  {"int", "int"},           {"unsigned int", "int"},
      {"long", "int"},      {"unsigned long", "int"}, {"float", "float"},
      {"double", "float"},  {"std::string", "str"},   {"string", "str"},
      {"Variant", "Any"}, {"void", "None"},
  };
  if (auto it = primitives.find(name); it != primitives.end())
    return it->second;

  if (type->isContainer())
    return "list[Any]";

  // Some reflected entries carry the raw C++ spelling rather than a registered
  // name (std::__cxx11::basic_string<...>). Those are not Python and would
  // break the file, so they are mapped where obvious and dropped to Any
  // otherwise.
  if (name.find("basic_string") != std::string::npos)
    return "str";
  if (name.find("vector") != std::string::npos ||
      name.find("span") != std::string::npos)
    return "list[Any]";
  if (name.find("map") != std::string::npos)
    return "dict[str, Any]";

  const bool identifier = !name.empty() && !std::isdigit(name.front()) &&
                          std::ranges::all_of(name, [](unsigned char c) {
                            return std::isalnum(c) || c == '_';
                          });
  return identifier ? name : "Any";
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

bool isEmittableName(const std::string &name) {
  if (name.empty() || isPythonKeyword(name))
    return false;
  // Reflected names are identifiers already; operator overloads and template
  // spellings are not, and would break the file.
  return std::ranges::all_of(
      name, [](unsigned char c) { return std::isalnum(c) || c == '_'; });
}

// A constant's annotation, from the value it holds.
std::string pythonValueType(const PhVariant &value) {
  switch (value.getValueType()) {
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
  if (!enumInfo || !isEmittableName(enumInfo->getName()))
    return;
  out << "class " << enumInfo->getName() << "(IntEnum):\n";
  bool any = false;
  for (const auto &value : enumInfo->getValues()) {
    if (!isEmittableName(value.getName()))
      continue;
    out << "    " << value.getName() << ": int\n";
    any = true;
  }
  if (!any)
    out << "    pass\n";
  out << "\n";
}

void emitClass(std::ostringstream &out, PhTypeInfo *type,
               const std::set<const PhTypeInfo *> &declared) {
  if (!type || !isEmittableName(type->getName()))
    return;

  std::string bases;
  for (const PhBaseClassInfo &base : type->getBaseClasses()) {
    // A base that was filtered out is not in the file; naming it would be an
    // undefined name, which costs more than the missing link.
    if (!base.getType() || !declared.contains(base.getType()))
      continue;
    if (!bases.empty())
      bases += ", ";
    bases += base.getType()->getName();
  }

  out << "class " << type->getName();
  if (!bases.empty())
    out << "(" << bases << ")";
  out << ":\n";

  size_t members = 0;
  for (const PhPropertyInfo &property : type->getProperties()) {
    if (!isEmittableName(property.getName()))
      continue;
    out << "    " << property.getName() << ": "
        << pythonType(property.getType()) << "\n";
    ++members;
  }

  std::set<std::string> emitted;
  for (const PhMethodInfo &method : type->getMethods()) {
    if (!isEmittableName(method.getName()))
      continue;
    // Overloads collapse: a stub can only declare a name once without
    // @overload, and the first signature is the useful hint.
    if (!emitted.insert(method.getName()).second)
      continue;

    out << "    def " << method.getName() << "(self";
    size_t index = 0;
    for (const PhParameterInfo &parameter : method.getParameters()) {
      const std::string name = isEmittableName(parameter.getName())
                                   ? parameter.getName()
                                   : "arg" + std::to_string(index);
      out << ", " << name << ": " << pythonType(parameter.getType());
      ++index;
    }
    out << ") -> " << pythonType(method.getReturnType()) << ": ...\n";
    ++members;
  }

  if (members == 0)
    out << "    pass\n";
  out << "\n";
}

} // namespace

std::string PhScriptStubGenerator::generatePython() {
  std::ostringstream out;
  out << "# Generated by Phantom Studio from the engine's reflection data.\n"
      << "# Do not edit: rewritten whenever the engine or its plugins change.\n"
      << "from enum import IntEnum\n"
      << "from typing import Any\n\n";

  // Hand-written because it is not a reflected function: `export` is part of
  // how a script declares itself, and a stub that omitted it would have every
  // editor flag a correct script.
  out << "def export(value: Any, **hints: Any) -> Any:\n"
      << "    \"\"\"Declare an exported member, with editor hints such as\n"
      << "    min / max / step / decimals / widget.\"\"\"\n"
      << "    ...\n\n";

  // Enums first: a class annotating one has to see it declared.
  for (PhEnumInfo *enumInfo : PhTypeRegistry::getAllEnums())
    emitEnum(out, enumInfo);

  // Base classes before their subclasses: Python evaluates the bases in a
  // class statement immediately, and a forward reference there is not a
  // stylistic problem but an undefined name, which costs the subclass every
  // inherited member in completion.
  //
  // This is a topological order, not a sort. "a before b when b derives from
  // a" is not transitive across unrelated types, so handing it to std::sort
  // yields an arbitrary order that happens to be right for some pairs.
  std::vector<PhTypeInfo *> candidates;
  for (PhTypeInfo *type : PhTypeRegistry::getAllTypes()) {
    if (!type || type->isEnum() || type->getKind() == PhTypeKind::Primitive)
      continue;
    candidates.push_back(type);
  }
  std::ranges::sort(candidates, {}, [](PhTypeInfo *t) { return t->getName(); });

  std::vector<PhTypeInfo *> ordered;
  std::set<PhTypeInfo *> visited;
  const std::function<void(PhTypeInfo *)> visit = [&](PhTypeInfo *type) {
    if (!type || !visited.insert(type).second)
      return;
    for (const PhBaseClassInfo &base : type->getBaseClasses())
      visit(base.getType());
    ordered.push_back(type);
  };
  for (PhTypeInfo *type : candidates)
    visit(type);

  // Only what is actually declared may appear as a base.
  std::set<const PhTypeInfo *> declared;
  for (PhTypeInfo *type : ordered) {
    emitClass(out, type, declared);
    if (type && isEmittableName(type->getName()))
      declared.insert(type);
  }

  // Modules are real submodules at runtime (PhEngine.Math.PI), so they are
  // re-exported rather than flattened. Flattening would have completion offer
  // PhEngine.PI, which does not exist.
  for (PhModuleInfo *module : PhTypeRegistry::getAllModules()) {
    if (!module || module->getName().empty())
      continue;
    const std::string &path = module->getName();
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
      << "from typing import Any\n\n";

  PhModuleInfo *module = PhTypeRegistry::getModule(moduleName);
  if (!module)
    return out.str();

  // Nested modules appear as attributes of their parent.
  for (PhModuleInfo *candidate : PhTypeRegistry::getAllModules()) {
    if (!candidate)
      continue;
    const std::string &path = candidate->getName();
    if (path.size() <= moduleName.size() + 1 ||
        !path.starts_with(moduleName + "."))
      continue;
    const std::string child = path.substr(moduleName.size() + 1);
    if (child.find('.') != std::string::npos || !isEmittableName(child))
      continue;
    out << "from . import " << child << " as " << child << "\n";
  }

  // The module's types, re-exported from the package root where they are
  // declared. A stub that omitted them would make the qualified import the
  // binding accepts look like a mistake to every editor.
  //
  // A type whose name is also a module's is not at the root -- the module owns
  // that name there -- so it is declared here instead, matching where the
  // binding actually put it.
  for (PhTypeInfo *type : module->getTypes()) {
    if (!type || !isEmittableName(type->getName()))
      continue;
    if (PhTypeRegistry::getModule(type->getName())) {
      out << "class " << type->getName() << ":\n"
          << "    def __getattr__(self, name: str) -> Any: ...\n";
      continue;
    }
    // Absolute, because a module may sit at any depth and the package is
    // always rooted at PhEngine.
    out << "from PhEngine import " << type->getName() << " as "
        << type->getName() << "\n";
  }

  for (const PhConstantInfo &constant : module->getConstants()) {
    if (!isEmittableName(constant.getName()))
      continue;
    out << constant.getName() << ": " << pythonValueType(constant.getValue())
        << "\n";
  }

  for (const PhMethodInfo &function : module->getFunctions()) {
    if (!isEmittableName(function.getName()))
      continue;
    out << "def " << function.getName() << "(";
    size_t index = 0;
    for (const PhParameterInfo &parameter : function.getParameters()) {
      if (index > 0)
        out << ", ";
      const std::string name = isEmittableName(parameter.getName())
                                   ? parameter.getName()
                                   : "arg" + std::to_string(index);
      out << name << ": " << pythonType(parameter.getType());
      ++index;
    }
    out << ") -> " << pythonType(function.getReturnType()) << ": ...\n";
  }

  return out.str();
}

std::string
PhScriptStubGenerator::pythonStubPath(const std::string &projectRoot) {
  namespace fs = std::filesystem;
  return (fs::path(projectRoot) / ".phantom" / "stubs" / "PhEngine").string();
}

namespace {

bool writeStubFile(const std::filesystem::path &path,
                   const std::string &contents) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec)
    return false;
  PhFile file(PhFilePath::toUtf8(path));
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(contents);
}

} // namespace

bool PhScriptStubGenerator::writePython(const std::string &projectRoot) {
  namespace fs = std::filesystem;
  const fs::path package = fs::path(pythonStubPath(projectRoot));

  // Start clean. A type or module that no longer exists must not keep
  // answering completions, and an older layout left in place (the single
  // PhEngine.pyi this used to write) would shadow the package.
  std::error_code ec;
  fs::remove_all(package, ec);
  fs::remove(package.parent_path() / "PhEngine.pyi", ec);

  if (!writeStubFile(package / "__init__.pyi", generatePython()))
    return false;

  for (PhModuleInfo *module : PhTypeRegistry::getAllModules()) {
    if (!module || module->getName().empty())
      continue;
    // "Scene.Graph" becomes Scene/Graph.pyi, and its parent needs an
    // __init__.pyi to be a package at all.
    fs::path path = package;
    std::string remaining = module->getName();
    while (true) {
      const size_t dot = remaining.find('.');
      if (dot == std::string::npos)
        break;
      path /= remaining.substr(0, dot);
      remaining = remaining.substr(dot + 1);
      if (!fs::exists(path / "__init__.pyi"))
        writeStubFile(path / "__init__.pyi", "from typing import Any\n");
    }
    if (!writeStubFile(path / (remaining + ".pyi"),
                       generatePythonModule(module->getName())))
      return false;
  }
  return true;
}
