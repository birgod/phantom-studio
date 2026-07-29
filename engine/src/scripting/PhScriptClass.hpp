#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <string>
#include <vector>

class PhTypeInfo;

// One exported member of a script class: what the property panel shows, what
// serialization writes, what the AI tools can set.
struct PH_API PhScriptProperty {
  std::string name;
  // Resolved reflected type of the value. Null means the language could not
  // resolve the declared type, and the member is skipped rather than guessed.
  PhTypeInfo *type = nullptr;
  PhVariant defaultValue;
  bool readOnly = false;
};

struct PH_API PhScriptMethod {
  std::string name;
  size_t parameterCount = 0;
};

// A class defined in a script, described in engine terms. The language produces
// these; the engine turns them into dynamic reflected types and never looks at
// the language's own representation.
struct PH_API PhScriptClass {
  std::string name;
  // Module that defines it, so a reload knows which classes to replace.
  std::string moduleId;
  // Native type it derives from ("PhComponent3d", "PhGraphNode", ...). Must be
  // a registered type, and one of the roots the engine allows scripts to
  // extend.
  std::string baseTypeName;
  std::vector<PhScriptProperty> properties;
  std::vector<PhScriptMethod> methods;

  bool isValid() const { return !name.empty() && !baseTypeName.empty(); }
  const PhScriptProperty *findProperty(const std::string &name) const;
  bool hasMethod(const std::string &name) const;
};
