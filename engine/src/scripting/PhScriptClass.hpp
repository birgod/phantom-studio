#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class PhTypeInfo;

// One exported member of a script class: what the property panel shows, what
// serialization writes, what the AI tools can set.
struct PH_API PhScriptProperty {
  std::string name;
  // What the value is held as. Null when nothing of the declared name is
  // registered: the member appears once something is.
  PhTypeInfo *type = nullptr;
  // The declared type where that is not `type`: the enum a number stands for a
  // value of, or a script's class, which may be registered only after this one
  // (later in the file, or in a file not read yet).
  std::string typeName;
  PhVariant defaultValue;
  bool readOnly = false;
  // Editor hints, the same ones a native property declares through .meta():
  // "min" / "max" / "step" / "decimals" / "widget" and anything else a panel
  // learns to read. Passed through rather than validated -- the engine has no
  // list of legal keys for native types either, and a language that grows a new
  // hint should not need a change here.
  std::vector<std::pair<std::string, PhVariant>> metadata;
};

struct PH_API PhScriptParameter {
  std::string name;
  // Null when the script did not say, or said something the engine has no type
  // for: the parameter takes anything.
  PhTypeInfo *type = nullptr;
  std::string typeName; // as on PhScriptProperty
  // What a list or a dict holds, by the engine's name for it.
  std::string elementType;
  // Only the trailing ones count, as in every language scripts are written in.
  std::optional<PhVariant> defaultValue;
};

struct PH_API PhScriptMethod {
  std::string name;
  std::string description;
  std::vector<PhScriptParameter> parameters;
  // Null when the script did not say, as for a parameter.
  PhTypeInfo *returnType = nullptr;
  std::string returnTypeName;
  // Said to return nothing, which is not the same as not having said.
  bool returnsNothing = false;
};

// Something a script class tells: what others connect to, and the one value
// each telling carries.
struct PH_API PhScriptSignal {
  std::string name;
  std::string description;
  // Null when it carries something the engine has no type for, and when it
  // carries nothing.
  PhTypeInfo *type = nullptr;
  std::string typeName; // as on PhScriptProperty
  bool carriesNothing = false;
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
  std::string description;
  std::vector<PhScriptProperty> properties;
  std::vector<PhScriptMethod> methods;
  // Not `signals`, which is a macro wherever Qt is included.
  std::vector<PhScriptSignal> declaredSignals;
  std::vector<PhScriptPort> ports;

  bool isValid() const { return !name.empty() && !baseTypeName.empty(); }
  const PhScriptProperty *findProperty(const std::string &name) const;
  const PhScriptSignal *findSignal(std::string_view name) const;
  const PhScriptPort *findPort(const std::string &name) const;
  bool hasMethod(const std::string &name) const;
};
