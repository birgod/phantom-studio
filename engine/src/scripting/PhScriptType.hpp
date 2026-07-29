#pragma once

#include "PhApi.hpp"
#include "PhScriptClass.hpp"
#include <string>
#include <vector>

class PhTypeInfo;

// Turns script classes into reflected types.
//
// This is where the scripting system meets the rest of the engine: once a class
// is a PhTypeInfo, serialization, the property panel, the component menus, the
// AI tools and the bindings all reach it with no code of their own. Nothing
// downstream needs to know a type came from a script.
class PH_API PhScriptType {
public:
  // Native types a script class may extend -- exactly these, not their
  // subclasses. Each one is paired with the host that runs it, and the match
  // must be exact because the object physically *is* that host: a script
  // claiming to extend PhMeshComponent3d would not be one.
  static const std::vector<std::string> &allowedBaseTypes();
  static bool isAllowedBase(const std::string &typeName);
  // The host type that carries a script extending `declaredBase`, and the type
  // a script class actually derives from in the registry. Empty when the base
  // is not scriptable.
  static std::string hostTypeFor(const std::string &declaredBase);

  // Register `cls` as a dynamic type, or update the existing one in place when
  // the class is being reloaded. In-place is deliberate: a live scene holds
  // PhTypeInfo pointers, and swapping the object would strand them.
  //
  // Null when the base is not allowed / not registered, or when the name is
  // taken by a C++ type or by a class from a different module.
  static PhTypeInfo *define(const PhScriptClass &cls);

  // Drop a script type. Only removes types this class registered.
  static bool undefine(const std::string &className);

  // Every script type currently registered, and the module each came from.
  static std::vector<PhTypeInfo *> definedTypes();
  static std::string moduleOf(const std::string &className);
  static std::vector<std::string> classesOfModule(const std::string &moduleId);

  // The class description a type was built from, or null for a native type.
  static const PhScriptClass *classOf(const PhTypeInfo *type);
};
