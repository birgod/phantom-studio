#include "PhDotNetInterop.hpp"

#include <PhLog.hpp>
#include <PhObject.hpp>
#include <PhPropertyInfo.hpp>
#include <PhScriptOutput.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>

#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

char *duplicate(const std::string &text) {
  char *copy = new char[text.size() + 1];
  std::memcpy(copy, text.c_str(), text.size() + 1);
  return copy;
}

// What the variant is holding, by reflected name. Empty when the type was
// never registered, in which case the managed side gets a bare handle -- which
// is all it could have done with it anyway.
std::string reflectedNameOf(const PhVariant &value) {
  PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
  return type ? type->getName() : std::string();
}

// Whether the pointee is one of the engine's own objects rather than a value.
//
// This decides who owns it. A PhObject belongs to the scene (or the resource
// server) and is only ever borrowed; anything else -- a Vector3f, a container
// -- exists solely because a getter returned it by value, and dies with the
// variant unless it is handed over.
bool isEngineObject(const PhVariant &value) {
  PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
  PhTypeInfo *root = PhTypeRegistry::getTypeByName("Object");
  return type && root &&
         (type == root || PhTypeRegistry::isDerivedFrom(type, root));
}

PhDotNetValue toInterop(const PhVariant &value) {
  PhDotNetValue out{};
  out.type = PhDotNetValue_Null;
  if (!value.isValid() || value.isNull())
    return out;

  switch (value.getValueType()) {
  case PhVariant::ValueType::BOOL:
    out.type = PhDotNetValue_Bool;
    out.integer = value.toBool() ? 1 : 0;
    return out;
  case PhVariant::ValueType::FLOAT:
  case PhVariant::ValueType::DOUBLE:
    out.type = PhDotNetValue_Double;
    out.number = value.toDouble();
    return out;
  case PhVariant::ValueType::STRING:
    out.type = PhDotNetValue_String;
    out.text = duplicate(value.toString());
    return out;
  default:
    break;
  }

  // Objects come across as a pointer plus the name of what it points at, so the
  // managed side can build the class for that type instead of a bare handle.
  if (auto shared = value.getObjectRef()) {
    out.type = PhDotNetValue_Object;
    out.object = shared.get();
    out.typeName = duplicate(reflectedNameOf(value));
    // A value the variant owns would be freed the moment this call returns,
    // leaving the managed side holding a dangling pointer. Handing over a
    // reference of its own is what makes reading `node.Position` safe.
    if (!isEngineObject(value))
      out.owner = new std::shared_ptr<void>(std::move(shared));
    return out;
  }
  if (void *raw = value.getRawPtr()) {
    out.type = PhDotNetValue_Object;
    out.object = raw;
    out.typeName = duplicate(reflectedNameOf(value));
    return out;
  }

  out.type = PhDotNetValue_Int;
  out.integer = value.toInteger();
  return out;
}

PhVariant fromInterop(const PhDotNetValue &value) {
  switch (value.type) {
  case PhDotNetValue_Bool:
    return PhVariant(value.integer != 0);
  case PhDotNetValue_Int:
    return PhVariant(value.integer);
  case PhDotNetValue_Double:
    return PhVariant(value.number);
  case PhDotNetValue_String:
    return PhVariant(std::string(value.text ? value.text : ""));
  case PhDotNetValue_Object: {
    if (!value.object)
      return PhVariant();
    // With the name, the variant carries the type the engine's own casts key
    // off -- which is what lets a script write back a Vector3f as well as a
    // node. Without it everything would have to be a PhObject, and a value
    // type handed to setProperty would be read as one.
    PhTypeInfo *type = value.typeName
                           ? PhTypeRegistry::getTypeByName(value.typeName)
                           : nullptr;
    if (type)
      return PhVariant::fromRawPtr(value.object, &type->getTypeInfo(), false);
    return PhVariant(static_cast<PhObject *>(value.object));
  }
  default:
    return PhVariant();
  }
}

// The type to reach a value through, or null when the pointer is a PhObject and
// can be asked what it is.
//
// Only a non-PhObject needs this. A PhObject answers with its *dynamic* type,
// which is what a script wants: a Node3d handed over as a PhObject still finds
// Node3d's properties.
PhTypeInfo *valueTypeOf(const char *objectType) {
  PhTypeInfo *type =
      objectType ? PhTypeRegistry::getTypeByName(objectType) : nullptr;
  PhTypeInfo *root = PhTypeRegistry::getTypeByName("Object");
  if (!type || !root || type == root ||
      PhTypeRegistry::isDerivedFrom(type, root))
    return nullptr;
  return type;
}

PhDotNetValue apiGetProperty(void *object, const char *objectType,
                             const char *name) {
  if (!object || !name)
    return PhDotNetValue{};
  try {
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return toInterop(type->getPropertyValue(object, name));
    return toInterop(static_cast<PhObject *>(object)->getProperty(name));
  } catch (const std::exception &e) {
    PH_LOG_ERROR("DotNet get '{}' failed: {}", name, e.what());
    return PhDotNetValue{};
  }
}

int32_t apiSetProperty(void *object, const char *objectType, const char *name,
                       PhDotNetValue value) {
  if (!object || !name)
    return 0;
  try {
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return type->trySetPropertyValue(object, name, fromInterop(value)).success
                 ? 1
                 : 0;
    return static_cast<PhObject *>(object)->setProperty(name,
                                                        fromInterop(value))
               ? 1
               : 0;
  } catch (const std::exception &e) {
    PH_LOG_ERROR("DotNet set '{}' failed: {}", name, e.what());
    return 0;
  }
}

PhDotNetValue apiCallMethod(void *object, const char *objectType,
                            const char *name, const PhDotNetValue *args,
                            int32_t argCount) {
  if (!object || !name)
    return PhDotNetValue{};
  try {
    std::vector<PhVariant> converted;
    converted.reserve(argCount > 0 ? size_t(argCount) : 0);
    for (int32_t i = 0; i < argCount; ++i)
      converted.push_back(fromInterop(args[i]));
    if (PhTypeInfo *type = valueTypeOf(objectType))
      return toInterop(type->invoke(name, object, converted));
    return toInterop(static_cast<PhObject *>(object)->invoke(name, converted));
  } catch (const std::exception &e) {
    PH_LOG_ERROR("DotNet call '{}' failed: {}", name, e.what());
    return PhDotNetValue{};
  }
}

const char *apiTypeName(void *object) {
  auto *target = static_cast<PhObject *>(object);
  return target ? duplicate(target->getTypeName()) : nullptr;
}

void apiFreeString(const char *text) { delete[] text; }

void apiReleaseObject(void *owner) {
  delete static_cast<std::shared_ptr<void> *>(owner);
}

PhDotNetValue apiCreateObject(const char *typeName, const PhDotNetValue *args,
                              int32_t argCount) {
  PhDotNetValue out{};
  out.type = PhDotNetValue_Null;
  PhTypeInfo *type =
      typeName ? PhTypeRegistry::getTypeByName(typeName) : nullptr;
  if (!type || type->getConstructorCount() == 0) {
    PH_LOG_ERROR("DotNet: cannot construct '{}'", typeName ? typeName : "");
    return out;
  }

  std::vector<PhVariant> converted;
  converted.reserve(argCount > 0 ? size_t(argCount) : 0);
  for (int32_t i = 0; i < argCount; ++i)
    converted.push_back(fromInterop(args[i]));

  const PhVariant created = type->create(converted);
  auto shared = created.getObjectRef();
  if (!shared)
    return out;

  // Always with ownership, unlike a value merely being read: the caller asked
  // for this object to exist, so nothing else is holding it and letting go is
  // its job. (A shared_ptr makes that safe even if the object is handed to the
  // engine afterwards -- releasing then only decrements.)
  out.type = PhDotNetValue_Object;
  out.object = shared.get();
  out.typeName = duplicate(type->getName());
  out.owner = new std::shared_ptr<void>(std::move(shared));
  return out;
}

// Everything a C# script prints, assembled into lines.
PhScriptOutput &scriptOutput() {
  static PhScriptOutput output("csharp");
  return output;
}

void apiOutput(int32_t stream, const char *text) {
  if (!text)
    return;
  scriptOutput().write(stream == 1 ? PhScriptOutput::Stream::Error
                                   : PhScriptOutput::Stream::Out,
                       text);
}

void apiLog(int32_t level, const char *message) {
  if (!message)
    return;
  switch (level) {
  case 0:
    PH_LOG_DEBUG("DotNet: {}", message);
    break;
  case 2:
    PH_LOG_WARN("DotNet: {}", message);
    break;
  case 3:
    PH_LOG_ERROR("DotNet: {}", message);
    break;
  default:
    PH_LOG_INFO("DotNet: {}", message);
    break;
  }
}

} // namespace

PhDotNetValue phToDotNetValue(const PhVariant &value) {
  return toInterop(value);
}

PhVariant phFromDotNetValue(const PhDotNetValue &value) {
  return fromInterop(value);
}

void phFreeDotNetString(const char *text) { delete[] text; }

PhVariant phCopyEngineValue(const PhVariant &value) {
  if (!value.isValid() || isEngineObject(value))
    return value;
  PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
  const void *source =
      value.isRawRef() ? value.getRawPtr() : value.getObjectRef().get();
  if (!type || !source || type->getConstructorCount() == 0)
    return value;

  PhVariant copy = type->create();
  void *target = copy.getObjectRef().get();
  if (!target)
    return value;
  for (const PhPropertyInfo &property : type->getProperties()) {
    if (property.isReadOnly())
      continue;
    type->trySetPropertyValue(
        target, property.getName(),
        type->getPropertyValue(const_cast<void *>(source), property.getName()));
  }
  return copy;
}

void phFlushDotNetOutput() { scriptOutput().flush(); }

extern "C" const PhDotNetHostApi *phDotNetHostApi() {
  static const PhDotNetHostApi api{
      apiGetProperty,  apiSetProperty, apiCallMethod,
      apiTypeName,     apiFreeString,  apiReleaseObject,
      apiCreateObject, apiLog,         apiOutput};
  return &api;
}
