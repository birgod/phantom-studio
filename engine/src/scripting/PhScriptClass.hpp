#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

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
  // The enum the number stands for a value of, the engine's or a script's. By
  // name: a module declares its enums together with the classes that use them.
  std::string enumName;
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

// What an exec pin is annotated with, in whichever language: a name and
// nothing else. An exec pin says *when* to run, not what to run on, so there is
// no value for it to carry and nothing for this to hold.
//
// Not reflected: it is a word in the declaration, not a type anything stores.
// Each backend puts its own spelling of it in front of the author (Python's
// PhExec, C#'s Exec) and the engine goes by the name.
struct PhScriptExec {};

// A connection point a script class declares, for a class extending a node
// kind that has them. The engine's own nodes add theirs in the constructor;
// a script says it where it says its members, and the node rebuilds its ports
// whenever the class is bound or reloaded.
//
// Separate from PhScriptProperty because the two answer different questions: a
// property is the object's own state and is saved with the scene, a port is
// where a value passes through on its way somewhere else and is not.
struct PH_API PhScriptPort {
  std::string name;
  // Resolved reflected type of the value, as for a property. Null for an exec
  // port, which carries none.
  PhTypeInfo *type = nullptr;
  bool output = false;
  bool exec = false;
  // What an unconnected input starts as, and what the member reads before the
  // first evaluation.
  PhVariant defaultValue;
  // The graph's own word for the type ("number", "image", ...). Empty means
  // "derive it from `type`", which is the normal case: a language backend
  // knows the declared type, not the graph's vocabulary.
  std::string dataType;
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
  std::vector<PhScriptPort> ports;

  bool isValid() const { return !name.empty() && !baseTypeName.empty(); }
  const PhScriptProperty *findProperty(const std::string &name) const;
  const PhScriptPort *findPort(const std::string &name) const;
  bool hasMethod(const std::string &name) const;
};
