#include "PhScriptStubGenerator.hpp"

#include "PhBaseClassInfo.hpp"
#include "PhConstantInfo.hpp"
#include "PhEnumInfo.hpp"
#include "PhFile.hpp"
#include "PhModuleInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

#include <algorithm>
#include <filesystem>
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
      {"bool", "bool"},          {"char", "str"},
      {"int8_t", "int"},         {"int16_t", "int"},
      {"int32_t", "int"},        {"int64_t", "int"},
      {"uint8_t", "int"},        {"uint16_t", "int"},
      {"uint32_t", "int"},       {"uint64_t", "int"},
      {"int", "int"},            {"unsigned int", "int"},
      {"long", "int"},           {"unsigned long", "int"},
      {"float", "float"},        {"double", "float"},
      {"std::string", "str"},    {"string", "str"},
      {"PhVariant", "Any"},      {"void", "None"},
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
      "False", "None",   "True",  "and",    "as",       "assert", "async",
      "await", "break",  "class", "continue", "def",    "del",    "elif",
      "else",  "except", "for",   "from",   "global",   "if",     "import",
      "in",    "is",     "lambda", "not",   "or",       "pass",   "raise",
      "return", "try",   "while", "with",   "yield"};
  return keywords.contains(name);
}

bool isEmittableName(const std::string &name) {
  if (name.empty() || isPythonKeyword(name))
    return false;
  // Reflected names are identifiers already; operator overloads and template
  // spellings are not, and would break the file.
  return std::ranges::all_of(name, [](unsigned char c) {
    return std::isalnum(c) || c == '_';
  });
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

void emitClass(std::ostringstream &out, PhTypeInfo *type) {
  if (!type || !isEmittableName(type->getName()))
    return;

  std::string bases;
  for (const PhBaseClassInfo &base : type->getBaseClasses()) {
    if (!base.getType() || !isEmittableName(base.getType()->getName()))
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

  // Enums first: a class annotating one has to see it declared.
  for (PhEnumInfo *enumInfo : PhTypeRegistry::getAllEnums())
    emitEnum(out, enumInfo);

  // Base classes before their subclasses, so the bases in a class statement
  // are already defined.
  std::vector<PhTypeInfo *> types;
  for (PhTypeInfo *type : PhTypeRegistry::getAllTypes()) {
    if (!type || type->isEnum() || type->getKind() == PhTypeKind::Primitive)
      continue;
    types.push_back(type);
  }
  std::ranges::sort(types, [](PhTypeInfo *a, PhTypeInfo *b) {
    if (a->isDerivedFrom(b))
      return false;
    if (b->isDerivedFrom(a))
      return true;
    return a->getName() < b->getName();
  });

  for (PhTypeInfo *type : types)
    emitClass(out, type);

  // Module constants and free functions, flattened: the Python binding exposes
  // them on PhEngine itself.
  for (PhModuleInfo *module : PhTypeRegistry::getAllModules()) {
    if (!module)
      continue;
    for (const PhConstantInfo &constant : module->getConstants()) {
      if (!isEmittableName(constant.getName()))
        continue;
      out << constant.getName() << ": Any\n";
    }
  }

  return out.str();
}

std::string
PhScriptStubGenerator::pythonStubPath(const std::string &projectRoot) {
  namespace fs = std::filesystem;
  return (fs::path(projectRoot) / ".phantom" / "stubs" / "PhEngine.pyi")
      .string();
}

bool PhScriptStubGenerator::writePython(const std::string &projectRoot) {
  namespace fs = std::filesystem;
  const std::string path = pythonStubPath(projectRoot);

  std::error_code ec;
  fs::create_directories(fs::path(path).parent_path(), ec);
  if (ec)
    return false;

  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(generatePython());
}
