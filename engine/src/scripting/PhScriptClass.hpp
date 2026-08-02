#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <string>
#include <utility>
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
  // Editor hints, the same ones a native property declares through .meta():
  // "min" / "max" / "step" / "decimals" / "widget" and anything else a panel
  // learns to read. Passed through rather than validated -- the engine has no
  // list of legal keys for native types either, and a language that grows a new
  // hint should not need a change here.
  std::vector<std::pair<std::string, PhVariant>> metadata;
};

struct PH_API PhScriptMethod {
  std::string name;
  size_t parameterCount = 0;
};

// An enum a script declares, so a member typed as one gets a dropdown instead
// of a number to guess at.
//
// The values are integers because that is what the engine stores and what the
// archive writes. What the script sees is its own member: converting between
// the two is the language backend's job, the same way it converts everything
// else it hands over.
struct PH_API PhScriptEnum {
  std::string name;
  // Module that declares it, so a reload knows which enums to replace.
  std::string moduleId;
  std::vector<std::pair<std::string, int64_t>> values;

  bool isValid() const { return !name.empty() && !values.empty(); }
};

// A class defined in a script, described in engine terms. The language produces
// these; the engine turns them into dynamic reflected types and never looks at
// the language's own representation.
struct PH_API PhScriptClass {
  std::string name;
  // Module that defines it, so a reload knows which classes to replace.
  std::string moduleId;
  // Native type it derives from ("Component3d", "GraphNode", ...). Must be
  // a registered type, and one of the roots the engine allows scripts to
  // extend.
  std::string baseTypeName;
  std::vector<PhScriptProperty> properties;
  std::vector<PhScriptMethod> methods;

  bool isValid() const { return !name.empty() && !baseTypeName.empty(); }
  const PhScriptProperty *findProperty(const std::string &name) const;
  bool hasMethod(const std::string &name) const;
};
