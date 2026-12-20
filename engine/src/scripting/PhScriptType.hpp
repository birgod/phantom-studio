#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhVariant.hpp"
#include "scripting/PhScriptClass.hpp"

#include <string>
#include <string_view>
#include <vector>

class PhTypeInfo;
class PhPropertyInfo;
class PhEnumInfo;

// An exported member typed as one of the engine's own objects is a *reference*
// to one, not a value the script owns: refType() says to what. Its value is the
// id, resolved to the live object each time an instance is given it. A pointer
// would survive neither a save nor the object being rebuilt on the next load,
// and an id outlives a target whose scene is not open.
//
// A resource has its own predicate below: it is a reference as well, whose
// value is the resource itself. A shared pointer is what a resource is held by
// everywhere else, so nothing about it needs rebuilding after a load.
PH_API bool phIsScriptReferenceType(PhTypeInfo *type);
PH_API bool phIsScriptResourceType(PhTypeInfo *type);

// Whether a registered property holds object references -- one, or a list of
// them -- and so has to be resolved before a script is given it. False for a
// list of resources, which is marked the same way and holds the resources
// themselves.
PH_API bool phIsScriptReferenceProperty(const PhPropertyInfo *property);

// The live object an authored id names, as the .NET / Python side wants it.
// Invalid when nothing answers to that id, which is the honest answer: the
// target may simply not have been built yet.
PH_API PhVariant phResolveScriptReference(const PhVariant &authored);

// A value copied, down to the elements of a container and the members of a
// value object, so that editing one does not edit the other: a class's declared
// default from what an object was given of it, a script's own from the
// engine's. One of the engine's own objects, and a plain value, is returned as
// it is.
PH_API PhVariant phCopyScriptValue(const PhVariant &value);

// Turns script classes into reflected types.
//
// This is where the scripting system meets the rest of the engine: once a class
// is a PhTypeInfo, serialization, the property panel, the component menus, the
// AI tools and the bindings all reach it with no code of their own. Nothing
// downstream needs to know a type came from a script.
class PH_API PhScriptType {
public:
  // The module every type a script declares is in, classes and enums.
  static constexpr std::string_view kModule = "Script";

  // Native types a script class may extend -- exactly these, not their
  // subclasses. The match must be exact because the object physically *is* one
  // of these: a script claiming to extend PhMeshComponent3d would not be.
  //
  // Built from the registry each call, because plugins bring types with them.
  static std::vector<std::string> allowedBaseTypes();
  static bool isAllowedBase(const std::string &typeName);
  // What a script extending `declaredBase` may implement -- the base's own
  // extension points and its bases'. Empty when the base is not scriptable.
  static const std::vector<PhScriptHookInfo> &
  hooksFor(const std::string &declaredBase);

  // Register `cls` as a dynamic type, or update the existing one in place when
  // the class is being reloaded. In-place is deliberate: a live scene holds
  // PhTypeInfo pointers, and swapping the object would strand them.
  //
  // Null when the base is not allowed / not registered, or when the name is
  // taken by a C++ type or by a class from a different module.
  static PhTypeInfo *define(const PhScriptClass &cls);

  // Why a class of this name could not be registered, in a sentence, or empty
  // when it could. `moduleId` is the module about to declare it: a module
  // redeclaring its own class is a reload, not a conflict.
  //
  // Asked *before* a file is written. define() refuses the same two things --
  // a name another module's class holds, and a name the registry holds -- by
  // reading the same two places; without this the refusal arrives after the
  // asset exists, as a line in the log.
  static std::string nameConflict(const std::string &className,
                                  const std::string &moduleId = {});

  // Drop a script type. Only removes types this class registered.
  static bool undefine(const std::string &className);

  // Register an enum a script declares, or refill the existing one on a reload.
  // Once it is in the registry a member marked with its name gets a dropdown,
  // the AI tools can list the choices and the archive can write a name -- all
  // of it the same code that serves the engine's own enums.
  //
  // Null when the name is taken by a C++ enum or by an enum from another
  // module. Silent about which: the caller knows how to name a module to a
  // person, and moduleOfEnum() says who holds it.
  static PhEnumInfo *defineEnum(const PhScriptEnum &declared);
  static bool undefineEnum(const std::string &enumName);
  // The module that declared an enum, or empty for a name no script holds --
  // an engine enum, or one nobody declared at all.
  static std::string moduleOfEnum(const std::string &enumName);

  // Every script type currently registered, and the module each came from.
  static std::vector<PhTypeInfo *> definedTypes();
  static std::string moduleOf(const std::string &className);
  static std::vector<std::string> classesOfModule(const std::string &moduleId);
  static std::vector<std::string> enumsOfModule(const std::string &moduleId);

  // The class description a type was built from, or null for a native type.
  static const PhScriptClass *classOf(const PhTypeInfo *type);
};
