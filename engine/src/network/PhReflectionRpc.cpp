#include "network/PhReflectionRpc.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhBase64.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhTensor.hpp"
#include "network/PhJsonRpcPeer.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhCallableInfo.hpp"
#include "reflection/PhConstructorInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhMethodInfo.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhParameterInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhSignalInfo.hpp"
#include "reflection/PhTypeChain.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhTypeTraits.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResource.hpp"
#include "settings/PhSettings.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

using Json = PhReflectionRpc::Json;
using Error = PhJsonRpcPeer::Error;

namespace {

// A parameter the call cannot do without, as text. Missing, or not a string,
// is the caller's mistake and is answered as one.
std::string requireString(const Json &params, const char *key) {
  const Json &value = params[key];
  if (!value.isString())
    throw Error{PhJsonRpcPeer::kInvalidParams,
                std::string("'") + key + "' must be a string",
                {}};
  return value.asString();
}

// Look up a method by name on a type or any of its base classes.
PhMethodInfo *findMethod(PhTypeInfo *type, const std::string &name) {
  if (auto *method = type->getMethod(name)) {
    return method;
  }
  for (auto *base : PhTypeRegistry::getBaseTypes(type)) {
    if (auto *method = findMethod(base, name)) {
      return method;
    }
  }
  return nullptr;
}

// Overload-aware lookup: the declaring type picks among same-named methods by
// argument list, so a caller reaches the overload its arguments fit.
PhMethodInfo *findMethod(PhTypeInfo *type, const std::string &name,
                         std::span<const PhVariant> args) {
  if (auto *method = type->getMethod(name, args)) {
    return method;
  }
  for (auto *base : PhTypeRegistry::getBaseTypes(type)) {
    if (auto *method = findMethod(base, name, args)) {
      return method;
    }
  }
  return nullptr;
}

// The same, also answering the address of the base the method is declared on:
// a method of a second base is not at the address of the object it is called
// on.
PhMethodInfo *findMethod(PhTypeInfo *type, const std::string &name,
                         std::span<const PhVariant> args, void *obj,
                         void **adjusted) {
  if (auto *method = type->getMethod(name, args)) {
    *adjusted = obj;
    return method;
  }
  for (size_t i = 0; i < type->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *base = type->getBaseClassAt(i);
    if (!base || !base->getType())
      continue;
    if (auto *method = findMethod(base->getType(), name, args,
                                  obj ? base->cast(obj) : nullptr, adjusted))
      return method;
  }
  return nullptr;
}

// Whether any declaration of a method carries a flag, here or on a base it
// overrides: re-registering an override does not drop what the base declared.
bool methodMetaBool(PhTypeInfo *type, const std::string &name,
                    std::string_view key) {
  if (!type)
    return false;
  for (size_t i = 0; i < type->getMethodCount(); ++i)
    if (const PhMethodInfo *method = type->getMethodAt(i);
        method->getName() == name && method->metaBool(key))
      return true;
  for (auto *base : PhTypeRegistry::getBaseTypes(type))
    if (methodMetaBool(base, name, key))
      return true;
  return false;
}

// Whether a method is the engine's own to call (PhMeta::Internal).
bool isInternal(PhTypeInfo *type, const std::string &name) {
  return methodMetaBool(type, name, PhMeta::Internal);
}

void refuseInternal(PhTypeInfo *type, const std::string &name) {
  if (isInternal(type, name))
    throw Error{PhJsonRpcPeer::kMethodNotFound,
                name + " is called by the engine itself, not from outside",
                {}};
}

// Uncoerced positional arguments, used only to choose between overloads before
// the chosen one's declared types are known. Keyword calls cannot be matched
// this way, so they keep resolving to the first overload.
std::vector<PhVariant> rawPositionalArgs(const Json &params) {
  std::vector<PhVariant> args;
  if (params.has("kwargs"))
    return args;
  for (const auto &arg : params["args"].elements())
    args.push_back(PhReflectionRpc::fromJson(arg));
  return args;
}

const PhEnumInfo *enumInfoForParameter(const PhParameterInfo &parameter);
PhVariant coerceEnum(const PhVariant &value, const PhEnumInfo *enumInfo);
PhVariant enumValueFor(const PhVariant &value, const PhEnumInfo &enumInfo,
                       const PhTypeInfo *held);

PhVariant coerce(const PhVariant &v, const std::type_info *target);

void *heldPointer(const PhVariant &v) {
  return v.isRawRef() ? v.getRawPtr() : v.getObjectRef().get();
}

const PhEnumInfo *enumInfoForProperty(const PhPropertyInfo &property);

// What a call addresses. `instance` is the most-derived address: accessors and
// methods cast from it down the base chain, and a type that derives from two
// reflected bases (a server that is also a PhObject) is at neither's address.
struct Target {
  void *instance = nullptr;
  PhTypeInfo *type = nullptr;
  PhObject *object = nullptr;     // null for a subsystem or a settings section
  PhTypeInfo *settings = nullptr; // set when the target is a settings section
};

// What { subsystem: <name> } names: a subsystem the engine runs, or else a
// reflected singleton by its type name -- the engine itself, "Engine". One
// way to name a service, whichever it is, so a caller learns nothing new.
struct Service {
  void *instance = nullptr;
  PhTypeInfo *type = nullptr;
};

Service findService(const std::string &name) {
  const PhVariant subsystem = PhEngine::getInstance().getSubsystem(name);
  if (subsystem.isValid())
    return {subsystem.getRawPtr(),
            PhTypeRegistry::getType(&subsystem.getTypeInfo())};
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(name);
  if (!type || !type->isSingleton())
    return {};
  const PhVariant instance = type->getInstance();
  void *held = instance.isValid() ? heldPointer(instance) : nullptr;
  return held ? Service{held, type} : Service{};
}

// { object: <id> }, { subsystem: <type name> } or { settings: <section> }.
Target resolveTarget(const Json &params) {
  if (params.has("settings")) {
    // A section is not a PhObject and is in no registry: naming it here is the
    // only way in, which is what keeps a credential out of a generic sweep.
    const std::string name = requireString(params, "settings");
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(name);
    auto *server = PhEngine::getInstance().findSubsystem<PhSettingsServer>();
    void *section = server && type ? server->getSection(type) : nullptr;
    if (!section)
      throw Error{PhJsonRpcPeer::kInvalidParams,
                  "no settings section named " + name +
                      " (SettingsServer.sections() lists them)",
                  {}};
    return {section, type, nullptr, type};
  }
  if (params.has("subsystem")) {
    const std::string name = requireString(params, "subsystem");
    const Service service = findService(name);
    if (!service.instance) {
      // Say what there is: the names are the thing a caller cannot guess.
      std::string running;
      for (PhTypeInfo *type : PhTypeRegistry::getAllTypes())
        if (type && type->isSingleton())
          running += (running.empty() ? "" : ", ") + type->getName();
      for (const auto &each : PhEngine::getInstance().getSubsystemTypeNames())
        running += (running.empty() ? "" : ", ") + each;
      throw Error{PhJsonRpcPeer::kInvalidParams,
                  "no subsystem named " + name + " (running: " + running + ")",
                  {}};
    }
    return {service.instance, service.type, nullptr};
  }
  if (!params.has("object"))
    throw Error{
        PhJsonRpcPeer::kInvalidParams, "missing 'object' or 'subsystem'", {}};

  const std::string id = requireString(params, "object");
  PhObject *object = PhObjectRegistry::resolve(id);
  if (!object &&
      PhAssetServer::referenceResolver().resolve(id, nullptr).isValid()) {
    // An asset nobody has opened is still addressed by its id: open it as
    // reading a reference to it would, and load it so what it holds can be
    // read.
    object = PhObjectRegistry::resolve(id);
    if (auto *resource = dynamic_cast<PhResource *>(object))
      resource->load();
  }
  if (!object)
    throw Error{PhJsonRpcPeer::kInvalidParams, "object not found: " + id, {}};
  PhTypeInfo *type = object->getTypeInfo();
  if (!type)
    throw Error{PhJsonRpcPeer::kInternalError, "object type not reflected", {}};
  return {dynamic_cast<void *>(object), type, object};
}

PhPropertyInfo *findProperty(const Target &target, const std::string &name,
                             void *&owner) {
  owner = target.instance;
  PhPropertyInfo *property =
      target.type->findProperty(name, target.instance, &owner);
  if (!property)
    throw Error{PhJsonRpcPeer::kInvalidParams, "no property: " + name, {}};
  return property;
}

// A reflected type held by value (Vector3f, Color, ...): not a PhObject, not a
// container, and made of properties. These travel as JSON objects of their
// fields, so there is nothing to write per type.
bool isValueObjectType(PhTypeInfo *type) {
  static PhTypeInfo *objectBase = PhTypeRegistry::getTypeByName("Object");
  return type && !type->isEnum() && !type->isContainer() &&
         type->getPropertyCount() > 0 &&
         !(objectBase && PhTypeRegistry::isDerivedFrom(type, objectBase));
}

// A reference field's value as the field holds it: resolved by id the way
// loading a scene does, so an asset comes back owned. The id arrives as a
// string, or as the object { "$ref": id } already resolved to.
PhVariant referenceField(const PhVariant &value, PhPropertyInfo &property) {
  std::string id;
  if (value.isString()) {
    id = value.toString();
  } else if (void *ptr = heldPointer(value)) {
    PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
    static PhTypeInfo *objectBase = PhTypeRegistry::getTypeByName("Object");
    if (type && objectBase && PhTypeRegistry::isDerivedFrom(type, objectBase))
      id = static_cast<PhObject *>(ptr)->getId();
  }
  const PhVariant targetName = property.getMetadata(PhMeta::RefType);
  std::string error;
  PhVariant resolved = PhAssetServer::resolveReference(
      id, property.getType(),
      targetName.isString()
          ? PhTypeRegistry::getTypeByName(targetName.toString())
          : nullptr,
      &error);
  if (!resolved.isValid())
    throw Error{
        PhJsonRpcPeer::kInvalidParams, property.getName() + ": " + error, {}};
  return resolved;
}

// Writes the named fields of `fields` into `base` (a copy of the current value,
// or a default-constructed one), leaving the fields it does not name alone.
PhVariant
applyValueObjectFields(PhTypeInfo *type, PhVariant base,
                       const std::map<std::string, PhVariant> &fields) {
  if (!heldPointer(base))
    base = type->create();
  void *ptr = heldPointer(base);
  if (!ptr)
    throw Error{PhJsonRpcPeer::kInvalidParams,
                "cannot construct " + type->getName(),
                {}};
  for (const auto &[name, value] : fields) {
    void *owner = ptr;
    PhPropertyInfo *prop = type->findProperty(name, ptr, &owner);
    if (!prop || prop->isReadOnly())
      throw Error{PhJsonRpcPeer::kInvalidParams,
                  type->getName() + " has no writable field: " + name,
                  {}};
    PhVariant converted = value;
    if (PhTypeInfo *fieldType = prop->getType()) {
      if (auto nested = value.getAs<std::map<std::string, PhVariant>>();
          nested && isValueObjectType(fieldType))
        converted =
            applyValueObjectFields(fieldType, prop->getValue(owner), *nested);
      else if (prop->hasMetadata(PhMeta::RefType) &&
               !prop->hasMetadata(PhMeta::Owned))
        // A reference inside a value (a script source's asset) is given the
        // way a top-level one is: an id, or { "$ref": id }. Without this the
        // id reached the field as a string and the field stayed empty.
        converted = referenceField(value, *prop);
      else if (const PhEnumInfo *enumInfo = enumInfoForProperty(*prop))
        // A field that reads as an enum's name takes the name back.
        converted = coerce(enumValueFor(value, *enumInfo, fieldType),
                           &fieldType->getTypeInfo());
      else
        converted = coerce(value, &fieldType->getTypeInfo());
    }
    prop->setValue(owner, converted);
  }
  return base;
}

// Coerce a JSON-derived value to a method's declared parameter type, since
// PhMethodInfo::call matches argument std::type_info exactly.
PhVariant coerce(const PhVariant &v, const std::type_info *target) {
  if (target) {
    // Where an object is expected, a string is the id of one. The same value
    // works as { "$ref": id }; both say "the object that answers to this".
    if (v.isString()) {
      PhTypeInfo *type = PhTypeRegistry::getType(target);
      PhTypeInfo *objectBase = PhTypeRegistry::getTypeByName("Object");
      if (type && objectBase &&
          (type == objectBase ||
           PhTypeRegistry::isDerivedFrom(type, objectBase)))
        if (PhObject *object = PhObjectRegistry::resolve(v.toString())) {
          // Only an object of the declared type, and as that type: handing
          // a scene over where a node is declared crashed in the callee.
          PhTypeInfo *actual = object->getTypeInfo();
          void *adjusted =
              PhTypeChain::upcast(actual, type, dynamic_cast<void *>(object));
          if (PhObject *standIn =
                  adjusted ? nullptr : object->standInFor(*type))
            adjusted = PhTypeChain::upcast(standIn->getTypeInfo(), type,
                                           dynamic_cast<void *>(standIn));
          if (!adjusted)
            throw Error{PhJsonRpcPeer::kInvalidParams,
                        v.toString() + " is a " +
                            (actual ? actual->getName() : "?") + ", not a " +
                            type->getName(),
                        {}};
          return PhVariant::fromSharedPtr(
              std::shared_ptr<void>(std::shared_ptr<void>{}, adjusted), target);
        }
    }
    if (auto fields = v.getAs<std::map<std::string, PhVariant>>()) {
      PhTypeInfo *type = PhTypeRegistry::getType(target);
      if (isValueObjectType(type))
        return applyValueObjectFields(type, PhVariant(), *fields);
      // A JSON object into a map: the same refilling a list gets below, keyed.
      // Without it the map arrived empty and the call still answered true.
      PhContainerInfo *info = type ? type->getContainerInfo() : nullptr;
      if (info && info->getType() == PhContainerType::Associative) {
        PhVariant container = info->create();
        if (void *ptr = heldPointer(container)) {
          for (const auto &[key, element] : *fields)
            info->setValue(ptr, coerce(PhVariant(key), info->getKeyTypeId()),
                           coerce(element, info->getValueTypeId()));
          return container;
        }
      }
    }
    // A list arrives as loose variants; the parameter wants a container of its
    // own element type. Filling one here is what keeps a list argument from
    // quietly arriving empty.
    if (auto elements = v.getAs<std::vector<PhVariant>>()) {
      PhTypeInfo *type = PhTypeRegistry::getType(target);
      PhContainerInfo *info = type ? type->getContainerInfo() : nullptr;
      if (info && info->getType() != PhContainerType::Associative) {
        PhVariant container = info->create();
        if (void *ptr = heldPointer(container)) {
          for (const auto &element : *elements)
            info->pushBack(ptr, coerce(element, info->getElementTypeId()));
          return container;
        }
      }
    }
  }
  if (!target || v.isObjectRef() || v.isRawRef() || v.isNull() ||
      !v.isValid()) {
    return v;
  }
  if (auto *enumInfo = PhTypeRegistry::getEnumInfo(target))
    return coerceEnum(v, enumInfo);
  if (*target == typeid(bool)) {
    return PhVariant(v.toBool());
  }
  if (*target == typeid(int8_t)) {
    return PhVariant(v.toInt8());
  }
  if (*target == typeid(int16_t)) {
    return PhVariant(v.toInt16());
  }
  if (*target == typeid(int32_t)) {
    return PhVariant(v.toInt32());
  }
  if (*target == typeid(int64_t)) {
    return PhVariant(v.toInt64());
  }
  if (*target == typeid(uint8_t)) {
    return PhVariant(v.toUInt8());
  }
  if (*target == typeid(uint16_t)) {
    return PhVariant(v.toUInt16());
  }
  if (*target == typeid(uint32_t)) {
    return PhVariant(v.toUInt32());
  }
  if (*target == typeid(uint64_t)) {
    return PhVariant(v.toUInt64());
  }
  if (*target == typeid(float)) {
    return PhVariant(v.toFloat());
  }
  if (*target == typeid(double)) {
    return PhVariant(v.toDouble());
  }
  if (*target == typeid(std::string)) {
    return PhVariant(v.toString());
  }
  return v;
}

std::vector<PhVariant> argsFromJson(const Json &params,
                                    const PhCallableInfo &info) {
  const auto &types = info.getParameterTypes();
  const auto &parameters = info.getParameters();

  if (!params.has("kwargs")) {
    std::vector<PhVariant> args;
    for (const auto &arg : params["args"].elements())
      args.push_back(PhReflectionRpc::fromJson(arg));
    for (size_t i = 0; i < args.size() && i < types.size(); ++i) {
      if (i < parameters.size()) {
        if (const PhEnumInfo *enumInfo = enumInfoForParameter(parameters[i])) {
          args[i] = coerceEnum(args[i], enumInfo);
          continue;
        }
      }
      args[i] = coerce(args[i], types[i]);
    }
    return args;
  }

  if (!params["kwargs"].isObject()) {
    throw Error{
        PhJsonRpcPeer::kInvalidParams, "'kwargs' must be an object", {}};
  }

  const size_t parameterCount = types.size();
  std::vector<PhVariant> values(parameterCount);
  std::vector<bool> supplied(parameterCount, false);
  size_t lastSupplied = 0;
  bool hasSupplied = false;

  auto markSupplied = [&](size_t index, PhVariant value) {
    if (index < parameters.size()) {
      if (const PhEnumInfo *enumInfo =
              enumInfoForParameter(parameters[index])) {
        values[index] = coerceEnum(value, enumInfo);
      } else {
        values[index] =
            coerce(value, index < types.size() ? types[index] : nullptr);
      }
    } else {
      values[index] =
          coerce(value, index < types.size() ? types[index] : nullptr);
    }
    supplied[index] = true;
    lastSupplied = hasSupplied ? std::max(lastSupplied, index) : index;
    hasSupplied = true;
  };

  if (params.has("args")) {
    if (!params["args"].isArray()) {
      throw Error{PhJsonRpcPeer::kInvalidParams, "'args' must be an array", {}};
    }
    if (params["args"].size() > parameterCount) {
      throw Error{
          PhJsonRpcPeer::kInvalidParams, "too many positional args", {}};
    }
    for (size_t i = 0; i < params["args"].size(); ++i)
      markSupplied(i, PhReflectionRpc::fromJson(params["args"][i]));
  }

  for (const auto &[name, value] : params["kwargs"].members()) {
    size_t index = parameterCount;
    for (size_t i = 0; i < parameters.size(); ++i) {
      if (parameters[i].getName() == name) {
        index = i;
        break;
      }
    }
    if (index == parameterCount) {
      throw Error{PhJsonRpcPeer::kInvalidParams,
                  "unknown keyword argument: " + name,
                  {}};
    }
    if (supplied[index]) {
      throw Error{PhJsonRpcPeer::kInvalidParams,
                  "argument specified twice: " + name,
                  {}};
    }
    markSupplied(index, PhReflectionRpc::fromJson(value));
  }

  const auto &defaults = info.getDefaultArguments();
  const size_t requiredCount = parameterCount - defaults.size();
  for (size_t i = 0; i < requiredCount; ++i) {
    if (!supplied[i]) {
      const std::string name =
          i < parameters.size() && !parameters[i].getName().empty()
              ? parameters[i].getName()
              : std::to_string(i);
      throw Error{PhJsonRpcPeer::kInvalidParams,
                  "missing required argument: " + name,
                  {}};
    }
  }

  std::vector<PhVariant> args;
  if (!hasSupplied)
    return args;
  args.reserve(lastSupplied + 1);
  for (size_t i = 0; i <= lastSupplied; ++i) {
    if (supplied[i]) {
      args.push_back(std::move(values[i]));
    } else if (i >= requiredCount) {
      args.push_back(defaults[i - requiredCount]);
    } else {
      const std::string name =
          i < parameters.size() && !parameters[i].getName().empty()
              ? parameters[i].getName()
              : std::to_string(i);
      throw Error{PhJsonRpcPeer::kInvalidParams,
                  "missing required argument: " + name,
                  {}};
    }
  }
  return args;
}

// The result, or the reason there is none. PhMethodInfo::call() keeps only the
// value, so a method that threw or refused its arguments would come back as a
// successful null.
Json invokeOrThrow(const PhMethodInfo &info, void *self, const Json &params) {
  std::vector<PhVariant> args;
  try {
    args = argsFromJson(params, info);
  } catch (const Error &) {
    throw;
  } catch (const std::exception &e) {
    throw Error{PhJsonRpcPeer::kInvalidParams,
                std::string("invoke failed: ") + e.what(),
                {}};
  }
  PhInvokeResult result = info.tryCall(self, args);
  if (!result.success)
    throw Error{PhJsonRpcPeer::kInvalidParams, result.diagnostic, {}};
  // An enum comes back as its number; given by name, as a property's is.
  const std::type_info *returned = info.getReturnTypeId();
  if (const PhEnumInfo *enumInfo =
          returned ? PhTypeRegistry::getEnumInfo(returned) : nullptr;
      enumInfo && result.value.isInteger())
    return enumInfo->toString(result.value.toInteger());
  return PhReflectionRpc::toJson(result.value);
}

Json callOnTarget(const Json &params) {
  const Target target = resolveTarget(params);
  const std::string method = requireString(params, "method");
  refuseInternal(target.type, method);
  void *self = target.instance;
  PhMethodInfo *info = findMethod(
      target.type, method, rawPositionalArgs(params), target.instance, &self);
  if (!info) {
    throw Error{PhJsonRpcPeer::kMethodNotFound, "no method: " + method, {}};
  }
  return invokeOrThrow(*info, self, params);
}

Json callOnType(const Json &params) {
  const std::string typeName = requireString(params, "type");
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  if (!type) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "unknown type: " + typeName, {}};
  }
  const std::string method = requireString(params, "method");
  refuseInternal(type, method);
  PhMethodInfo *info = findMethod(type, method, rawPositionalArgs(params));
  if (!info) {
    throw Error{PhJsonRpcPeer::kMethodNotFound, "no method: " + method, {}};
  }
  return invokeOrThrow(*info, nullptr, params);
}

// Reflected name of a declared type. Enums are ordinary registry entries whose
// name is the enum name, so no separate enum lookup is needed; only a type
// nobody registered still needs demangling.
std::string reflectedTypeName(PhTypeInfo *type, const std::type_info *typeId) {
  if (type)
    return type->getName();
  if (!typeId)
    return {};
  if (std::string integer = PhTypeTraits::integerName(*typeId);
      !integer.empty())
    return integer;
  return PhTypeTraits::demangle(typeId->name());
}

Json enumJson(const PhEnumInfo &enumInfo) {
  Json values = Json::object();
  Json valueList = Json::array();
  for (const auto &enumValue : enumInfo.getValues()) {
    const std::string &name = enumValue.getName();
    values[name] = enumValue.getValue();
    valueList.push(
        Json::object({{"name", name}, {"value", enumValue.getValue()}}));
  }
  return Json::object(
      {{"name", enumInfo.getName()},
       {"flags", enumInfo.isFlags()},
       {"inner", enumInfo.isInnerEnum()},
       {"parent", enumInfo.getParentType()
                      ? Json(enumInfo.getParentType()->getName())
                      : Json(nullptr)},
       {"values", std::move(values)},
       {"valueList", std::move(valueList)}});
}

const PhEnumInfo *enumInfoFromMetadata(const PhVariant &value) {
  if (!value.isValid())
    return nullptr;
  const std::string enumName = value.toString();
  if (enumName.empty())
    return nullptr;
  return PhTypeRegistry::getEnumInfoByName(enumName);
}

const PhEnumInfo *enumInfoForProperty(const PhPropertyInfo &property) {
  if (auto *type = property.getType()) {
    if (auto *enumInfo = type->getEnumInfo())
      return enumInfo;
  }
  return enumInfoFromMetadata(property.getMetadata(PhMeta::Enum));
}

const PhEnumInfo *enumInfoForParameter(const PhParameterInfo &parameter) {
  if (auto *enumInfo = PhTypeRegistry::getEnumInfo(parameter.getTypeId()))
    return enumInfo;
  return enumInfoFromMetadata(parameter.getMetadata(PhMeta::Enum));
}

PhVariant coerceEnum(const PhVariant &value, const PhEnumInfo *enumInfo) {
  if (!enumInfo || !value.isString())
    return value;
  return enumInfo->toVariant(enumInfo->fromString(value.toString()));
}

// A property with an enum's metadata reads as the value's name (toJson) and
// takes the name back: as the enum when it holds one, and as the number when
// it holds an int that only says which enum it means (a timeline track's
// kind). A number passes as it is.
PhVariant enumValueFor(const PhVariant &value, const PhEnumInfo &enumInfo,
                       const PhTypeInfo *held) {
  if (!value.isString())
    return value;
  const int64_t number = enumInfo.fromString(value.toString());
  if (held && held->isEnum())
    return enumInfo.toVariant(number);
  return PhVariant(number);
}

Json parametersJson(const std::vector<PhParameterInfo> &parameters) {
  Json result = Json::array();
  for (const auto &parameter : parameters) {
    Json item =
        Json::object({{"name", parameter.getName()},
                      {"type", reflectedTypeName(parameter.getType(),
                                                 parameter.getTypeId())}});
    if (const PhEnumInfo *enumInfo = enumInfoForParameter(parameter)) {
      const Json enumInfoJson = enumJson(*enumInfo);
      item["enumName"] = enumInfo->getName();
      item["enumFlags"] = enumInfo->isFlags();
      item["enumValues"] = enumInfoJson["values"];
      item["enumValueList"] = enumInfoJson["valueList"];
      item["enum"] = enumInfoJson;
    }
    if (parameter.hasDefaultValue())
      item["default"] = PhReflectionRpc::toJson(parameter.getDefaultValue());
    Json metadata = Json::object();
    for (const auto &key : parameter.getMetadataKeys())
      metadata[key] = PhReflectionRpc::toJson(parameter.getMetadata(key));
    if (!metadata.empty())
      item["metadata"] = std::move(metadata);
    result.push(std::move(item));
  }
  return result;
}

Json signalJson(const PhSignalInfo &signalInfo,
                const PhTypeInfo *declaringType) {
  return Json::object(
      {{"name", signalInfo.getName()},
       {"declaringType", declaringType ? declaringType->getName() : ""},
       {"eventType", reflectedTypeName(signalInfo.getEventType(),
                                       signalInfo.getEventTypeId())}});
}

Json directSignalsJson(const PhTypeInfo &type) {
  Json result = Json::array();
  for (size_t i = 0; i < type.getSignalCount(); ++i) {
    if (const PhSignalInfo *signalInfo = type.getSignalAt(i))
      result.push(signalJson(*signalInfo, &type));
  }
  return result;
}

void appendAllSignalsJson(PhTypeInfo *type, Json &result,
                          std::set<std::string> &seen) {
  if (!type)
    return;

  for (size_t i = 0; i < type->getSignalCount(); ++i) {
    const PhSignalInfo *signalInfo = type->getSignalAt(i);
    if (signalInfo && seen.insert(signalInfo->getName()).second)
      result.push(signalJson(*signalInfo, type));
  }

  for (auto *base : PhTypeRegistry::getBaseTypes(type))
    appendAllSignalsJson(base, result, seen);
}

Json allSignalsJson(PhTypeInfo *type) {
  Json result = Json::array();
  std::set<std::string> seen;
  appendAllSignalsJson(type, result, seen);
  return result;
}

Json propertyMetadataJson(const PhPropertyInfo &property) {
  Json metadata = Json::object();
  for (const auto &key : property.getMetadataKeys())
    metadata[key] = PhReflectionRpc::toJson(property.getMetadata(key));
  return metadata;
}

Json methodMetadataJson(const PhMethodInfo &method) {
  Json metadata = Json::object();
  for (const auto &key : method.getMetadataKeys())
    metadata[key] = PhReflectionRpc::toJson(method.getMetadata(key));
  return metadata;
}

Json typeMetadataJson(const PhTypeInfo &type) {
  Json metadata = Json::object();
  for (const auto &[key, value] : type.getAllMetadata())
    metadata[key] = PhReflectionRpc::toJson(value);
  return metadata;
}

Json baseTypesJson(const PhTypeInfo &type) {
  Json bases = Json::array();
  for (size_t i = 0; i < type.getBaseClassCount(); ++i) {
    if (const auto *base = type.getBaseClassAt(i); base && base->getType())
      bases.push(base->getType()->getName());
  }
  return bases;
}

Json describeProperty(const Target &target, const std::string &name) {
  void *adjusted = target.instance;
  PhPropertyInfo *property =
      target.type->findProperty(name, target.instance, &adjusted);
  if (!property)
    return Json::object({{"name", name}});

  Json result = Json::object(
      {{"name", name},
       {"type",
        property->getType() ? property->getType()->getName() : std::string()},
       {"readOnly", property->isReadOnly()},
       {"value", PhReflectionRpc::toJson(*property, adjusted)}});
  if (const PhEnumInfo *enumInfo = enumInfoForProperty(*property)) {
    const Json enumInfoJson = enumJson(*enumInfo);
    result["enumName"] = enumInfo->getName();
    result["enumFlags"] = enumInfo->isFlags();
    result["enumValues"] = enumInfoJson["values"];
    result["enumValueList"] = enumInfoJson["valueList"];
    result["enum"] = enumInfoJson;
  }
  Json metadata = propertyMetadataJson(*property);
  if (!metadata.empty())
    result["metadata"] = std::move(metadata);
  return result;
}

Json methodJson(const PhMethodInfo &method) {
  Json result =
      Json::object({{"name", method.getName()},
                    {"params", method.getParameterCount()},
                    {"parameters", parametersJson(method.getParameters())},
                    {"returnType", reflectedTypeName(method.getReturnType(),
                                                     method.getReturnTypeId())},
                    {"static", method.isStatic()},
                    {"const", method.isConst()}});
  Json metadata = methodMetadataJson(method);
  if (!metadata.empty())
    result["metadata"] = std::move(metadata);
  return result;
}

Json describeMethod(PhTypeInfo *type, const std::string &name) {
  PhMethodInfo *method = findMethod(type, name);
  if (!method)
    return Json::object({{"name", name}});
  return methodJson(*method);
}

PhModuleInfo *requireModule(const Json &params) {
  const std::string name =
      params.has("module") ? requireString(params, "module") : std::string();
  PhModuleInfo *module = PhTypeRegistry::getModule(name);
  if (!module) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "unknown module: " + name, {}};
  }
  return module;
}

Json constantJson(const PhConstantInfo &constant) {
  return Json::object(
      {{"name", constant.getName()},
       {"value", PhReflectionRpc::toJson(constant.getValue())},
       {"type",
        constant.getType() ? constant.getType()->getName() : std::string()}});
}

thread_local PhReflectionRpc::ScopedImageSink::Sink imageSink;

Json imageJson(const PhImage &image) {
  if (imageSink)
    return imageSink(image);
  return Json::object({{"$image", PhReflectionRpc::encodeImage(image)}});
}

// A tensor is too large to spell out and means little as a list of numbers:
// its shape and a few statistics say what is flowing.
Json tensorJson(const PhTensor &tensor) {
  Json result = Json::object({{"shape", Json::arrayOf(tensor.shape())},
                              {"dtype", phDTypeName(tensor.dtype())}});
  if (const float *data = tensor.floatData();
      data && tensor.elementCount() > 0) {
    const int64_t count = tensor.elementCount();
    double sum = 0.0;
    float lo = data[0], hi = data[0];
    for (int64_t i = 0; i < count; ++i) {
      lo = std::min(lo, data[i]);
      hi = std::max(hi, data[i]);
      sum += data[i];
    }
    result["min"] = lo;
    result["max"] = hi;
    result["mean"] = sum / static_cast<double>(count);
    result["first"] = Json::arrayOf(std::span<const float>(
        data, static_cast<size_t>(std::min<int64_t>(count, 16))));
  }
  return Json::object({{"$tensor", std::move(result)}});
}

} // namespace

PhReflectionRpc::ScopedImageSink::ScopedImageSink(Sink sink)
    : _previous(std::exchange(imageSink, std::move(sink))) {}

PhReflectionRpc::ScopedImageSink::~ScopedImageSink() {
  imageSink = std::move(_previous);
}

Json PhReflectionRpc::encodeImage(const PhImage &source, int longestSide) {
  std::shared_ptr<PhImage> converted;
  const PhImage *image = &source;
  if (!image->isValid())
    throw Error{PhJsonRpcPeer::kInternalError, "the image is empty", {}};
  if (image->format() != PhPixelFormat::RGBA8 &&
      image->format() != PhPixelFormat::RGB8) {
    converted = PhImageOps::convert(*image, PhPixelFormat::RGBA8);
    if (!converted)
      throw Error{PhJsonRpcPeer::kInternalError,
                  "the image's pixel format cannot be shown",
                  {}};
    image = converted.get();
  }
  const int longest = std::max(image->width(), image->height());
  if (longestSide > 0 && longest > longestSide) {
    const float scale = static_cast<float>(longestSide) / longest;
    converted = PhImageOps::resize(
        *image, std::max(1, static_cast<int>(image->width() * scale)),
        std::max(1, static_cast<int>(image->height() * scale)));
    image = converted.get();
  }
  PhByteArray png;
  if (!image->encode("png", png))
    throw Error{
        PhJsonRpcPeer::kInternalError, "could not encode the image", {}};
  return Json::object({{"mimeType", "image/png"},
                       {"width", image->width()},
                       {"height", image->height()},
                       {"data", phBase64Encode(png.data(), png.size())}});
}

Json PhReflectionRpc::toJson(const PhVariant &value) {
  if (!value.isValid() || value.isNull()) {
    return nullptr;
  }
  if (value.isBool()) {
    return value.toBool();
  }
  if (value.isInteger()) {
    return static_cast<int64_t>(value.toInteger());
  }
  if (value.isReal()) {
    return value.toReal();
  }
  if (value.isString()) {
    return value.toString();
  }
  if (value.isObjectRef() || value.isRawRef()) {
    if (auto image = value.getAs<PhImage>())
      return image->isValid() ? imageJson(*image) : Json(nullptr);
    if (auto tensor = value.getAs<PhTensor>())
      return tensorJson(*tensor);
    if (auto values = value.getAs<std::vector<PhVariant>>()) {
      Json result = Json::array();
      for (const auto &item : *values)
        result.push(toJson(item));
      return result;
    }
    if (auto values = value.getAs<std::vector<int>>())
      return Json::arrayOf(*values);
    if (auto values = value.getAs<std::vector<double>>())
      return Json::arrayOf(*values);
    if (auto values = value.getAs<std::vector<std::string>>())
      return Json::arrayOf(*values);
    if (auto values = value.getAs<std::map<std::string, PhVariant>>()) {
      Json result = Json::object();
      for (const auto &[key, item] : *values)
        result[key] = toJson(item);
      return result;
    }
    if (auto values = value.getAs<std::map<std::string, int>>()) {
      Json result = Json::object();
      for (const auto &[key, item] : *values)
        result[key] = item;
      return result;
    }

    PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
    const std::string typeName = type ? type->getName() : std::string();
    void *ptr = value.getRawPtr();
    if (!ptr) {
      ptr = value.getObjectRef().get();
    }
    // An empty reference, which a list can hold a row of.
    if (!ptr)
      return nullptr;
    PhTypeInfo *objectBase = PhTypeRegistry::getTypeByName("Object");
    if (type && objectBase && PhTypeRegistry::isDerivedFrom(type, objectBase)) {
      return Json::object(
          {{"$ref", reinterpret_cast<PhObject *>(ptr)->getId()}});
    }
    // Deep enough for any real value; a guard against a type that contains
    // itself, not a limit anyone should meet. (A timeline's keys are twelve
    // levels down: tracks, a track, clips, a clip, its animation, its tracks,
    // a track, channels, a channel, keys, a key.)
    static thread_local int depth = 0;
    if (ptr && type && depth < 16) {
      ++depth;
      struct Leave {
        ~Leave() { --depth; }
      } leave;
      if (type->isContainer()) {
        PhContainerInfo *container = type->getContainerInfo();
        if (container->getType() == PhContainerType::Associative) {
          Json result = Json::object();
          for (const auto &key : container->getKeys(ptr))
            result[key.toString()] = toJson(container->getValue(ptr, key));
          return result;
        }
        constexpr size_t kMaxElements = 1000;
        const size_t size = container->getSize(ptr);
        Json result = Json::array();
        for (size_t i = 0; i < std::min(size, kMaxElements); ++i)
          result.push(toJson(container->getAt(ptr, i)));
        if (size > kMaxElements)
          result.push(Json::object({{"$truncated", size - kMaxElements}}));
        return result;
      }
      if (isValueObjectType(type)) {
        Json result = Json::object();
        for (size_t i = 0; i < type->getPropertyCount(); ++i) {
          PhPropertyInfo *prop = type->getPropertyAt(i);
          if (prop && !prop->getName().empty())
            result[prop->getName()] = toJson(*prop, ptr);
        }
        return result;
      }
    }
    return Json::object({{"$object", typeName}});
  }
  return nullptr;
}

PhVariant PhReflectionRpc::fromJson(const Json &value) {
  switch (value.type()) {
  case Json::Type::Null:
    return PhVariant(nullptr);
  case Json::Type::Bool:
    return PhVariant(value.asBool());
  case Json::Type::Int:
    return PhVariant(value.asInt());
  case Json::Type::Double:
    return PhVariant(value.asDouble());
  case Json::Type::String:
    return PhVariant(value.asString());
  case Json::Type::Array: {
    auto values = std::make_shared<std::vector<PhVariant>>();
    values->reserve(value.size());
    for (const auto &item : value.elements())
      values->push_back(fromJson(item));
    return PhVariant(std::move(values));
  }
  case Json::Type::Object: {
    if (value.has("$ref")) {
      PhObject *object = PhObjectRegistry::resolve(value["$ref"].asString());
      return object ? PhVariant(object) : PhVariant(nullptr);
    }
    auto values = std::make_shared<std::map<std::string, PhVariant>>();
    for (const auto &[key, item] : value.members())
      (*values)[key] = fromJson(item);
    return PhVariant(std::move(values));
  }
  }
  return PhVariant();
}

PhVariant PhReflectionRpc::createInstance(PhTypeInfo &type,
                                          const Json &params) {
  if (type.getConstructorCount() == 0)
    throw Error{PhJsonRpcPeer::kInvalidParams,
                type.getName() + " has no constructor to call",
                {}};

  // Each constructor in turn: the arguments are coerced to the one being
  // tried, so an id becomes the object that constructor declares.
  std::string diagnostic;
  for (size_t i = 0; i < type.getConstructorCount(); ++i) {
    const PhConstructorInfo *constructor = type.getConstructorAt(i);
    if (!constructor)
      continue;
    std::vector<PhVariant> args;
    try {
      args = argsFromJson(params, *constructor);
    } catch (const Error &error) {
      if (diagnostic.empty())
        diagnostic = error.message;
      continue;
    }
    PhCreateResult result = type.tryCreate(args);
    if (result.success)
      return std::move(result.value);
    if (diagnostic.empty())
      diagnostic = result.diagnostic;
  }
  throw Error{PhJsonRpcPeer::kInvalidParams,
              diagnostic.empty() ? "could not create " + type.getName()
                                 : diagnostic,
              {}};
}

namespace {

// The type of the method a call names, found without resolving the target:
// asking must not open an asset, and it runs on whatever thread the agent's
// loop is on.
PhTypeInfo *calledType(const Json &params) {
  if (params["subsystem"].isString())
    return findService(params["subsystem"].asString()).type;
  if (params["object"].isString()) {
    const std::string id = params["object"].asString();
    if (PhObject *object = PhObjectRegistry::resolve(id))
      return object->getTypeInfo();
    if (auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>())
      if (const PhAsset *asset = assets->getById(id))
        return PhTypeRegistry::getTypeByName(asset->typeName);
    return nullptr;
  }
  if (params["type"].isString())
    return PhTypeRegistry::getTypeByName(params["type"].asString());
  return nullptr;
}

bool callMetaBool(const Json &params, std::string_view key) {
  if (!params["method"].isString())
    return false;
  return methodMetaBool(calledType(params), params["method"].asString(), key);
}

} // namespace

bool PhReflectionRpc::isReadOnlyCall(const Json &params) {
  return callMetaBool(params, PhMeta::ReadOnly);
}

bool PhReflectionRpc::isProjectCall(const Json &params) {
  return callMetaBool(params, PhMeta::ChangesProject);
}

Json PhReflectionRpc::callMethod(const Json &params) {
  if (params.has("object") || params.has("subsystem")) {
    return callOnTarget(params);
  }
  if (params.has("type")) {
    return callOnType(params);
  }
  throw Error{PhJsonRpcPeer::kInvalidParams,
              "missing 'object', 'subsystem' or 'type'",
              {}};
}

Json PhReflectionRpc::getProperty(const Json &params) {
  const Target target = resolveTarget(params);
  void *owner = nullptr;
  PhPropertyInfo *property =
      findProperty(target, requireString(params, "property"), owner);
  return toJson(*property, owner);
}

Json PhReflectionRpc::toJson(const PhPropertyInfo &property, void *owner) {
  // A credential never leaves the process. Whether one is configured is still
  // useful ("is the API key set?") and gives nothing away.
  if (property.metaBool(PhMeta::Secret)) {
    const PhVariant value = property.getValue(owner);
    return value.isString() && !value.toString().empty() ? "<set>" : "<unset>";
  }
  const PhVariant value = property.getValue(owner);
  if (const PhEnumInfo *enumInfo = enumInfoForProperty(property);
      enumInfo && value.isInteger())
    for (const auto &each : enumInfo->getValues())
      if (each.getValue() == value.toInteger())
        return each.getName();
  return toJson(value);
}

namespace {

// A reference is given by id -- "<id>" or { "$ref": "<id>" } -- and becomes the
// live object, typed as the property holds it. Anything that does not resolve,
// or is not the type the property takes, is an error: assigning an unresolved
// id stores an empty reference and the call still reports success.
PhVariant referenceFromJson(const Json &value, PhTypeInfo *holder,
                            PhTypeInfo *target) {
  if (value.isNull())
    return PhAssetServer::resolveReference({}, holder, target);
  const std::string id = value.isString()           ? value.asString()
                         : value["$ref"].isString() ? value["$ref"].asString()
                                                    : std::string();
  if (id.empty() && !value.isString())
    throw Error{PhJsonRpcPeer::kInvalidParams,
                "a reference is an id or { \"$ref\": id }",
                {}};

  std::string error;
  PhVariant resolved =
      PhAssetServer::resolveReference(id, holder, target, &error);
  if (!resolved.isValid())
    throw Error{PhJsonRpcPeer::kInvalidParams, error, {}};
  return resolved;
}

PhTypeInfo *typeNamedBy(const PhPropertyInfo &property, std::string_view meta) {
  const PhVariant name = property.getMetadata(meta);
  return name.isString() ? PhTypeRegistry::getTypeByName(name.toString())
                         : nullptr;
}

} // namespace

PhVariant PhReflectionRpc::fromJson(const Json &value, PhPropertyInfo &property,
                                    void *owner) {
  if (property.hasMetadata(PhMeta::RefType) &&
      !property.hasMetadata(PhMeta::Owned))
    return referenceFromJson(value, property.getType(),
                             typeNamedBy(property, PhMeta::RefType));

  // A list of references: every id resolved, in order, into the container the
  // property already holds.
  if (property.hasMetadata(PhMeta::RefElement) && value.isArray() && owner) {
    PhVariant current = property.getValue(owner);
    void *container = heldPointer(current);
    PhTypeInfo *containerType =
        container ? PhTypeRegistry::getType(&current.getTypeInfo()) : nullptr;
    PhContainerInfo *info =
        containerType ? containerType->getContainerInfo() : nullptr;
    if (!info || info->getType() == PhContainerType::Associative)
      throw Error{PhJsonRpcPeer::kInvalidParams,
                  "cannot assign a list to " + property.getName(),
                  {}};
    // Wrapped as the type the element names, as loading a scene does: the
    // container takes an element only by that type, and wrapped as anything
    // else (the resource's own, most derived type) it takes a null in its
    // place -- the list kept its length and every material came back empty.
    PhTypeInfo *element = typeNamedBy(property, PhMeta::RefElement);
    info->clear(container);
    for (const auto &item : value.elements())
      info->pushBack(container, referenceFromJson(item, element, element));
    return current;
  }

  PhVariant converted = fromJson(value);
  PhTypeInfo *type = property.getType();
  if (const PhEnumInfo *enumInfo = enumInfoForProperty(property)) {
    converted = enumValueFor(converted, *enumInfo, type);
    return type ? coerce(converted, &type->getTypeInfo()) : converted;
  }
  if (!type)
    return converted;
  if (auto fields = converted.getAs<std::map<std::string, PhVariant>>();
      fields && isValueObjectType(type))
    return applyValueObjectFields(
        type, owner ? property.getValue(owner) : PhVariant(), *fields);
  return coerce(converted, &type->getTypeInfo());
}

Json PhReflectionRpc::setProperty(const Json &params) {
  const Target target = resolveTarget(params);
  const std::string name = requireString(params, "property");
  void *owner = nullptr;
  PhPropertyInfo *property = findProperty(target, name, owner);
  // Refused as well as hidden: whoever can set a token can point the engine
  // at a host of their choosing.
  if (property->metaBool(PhMeta::Secret))
    throw Error{PhJsonRpcPeer::kInvalidParams,
                name + " is a secret and cannot be set from outside",
                {}};
  if (property->metaBool(PhMeta::LocalOnly))
    throw Error{PhJsonRpcPeer::kInvalidParams,
                name + " can only be changed at this machine",
                {}};
  // Missing is not null: a null clears a reference, and nobody asked for that.
  if (!params.has("value"))
    throw Error{PhJsonRpcPeer::kInvalidParams, "missing 'value'", {}};
  const PhVariant value = fromJson(params["value"], *property, owner);
  if (target.settings) {
    // A section is written through its server: that is what notifies whoever
    // follows the value and writes the scope's file.
    if (property->isReadOnly())
      throw Error{PhJsonRpcPeer::kInvalidParams, name + " is read-only", {}};
    auto *server = PhEngine::getInstance().findSubsystem<PhSettingsServer>();
    if (!server || !server->setValue(target.settings, name, value))
      throw Error{PhJsonRpcPeer::kInvalidParams, "could not set " + name, {}};
    server->saveScope(PhSettingsServer::scopeOf(target.settings));
    return true;
  }
  return property->setValue(owner, value);
}

Json PhReflectionRpc::getProperties(const Json &params) {
  if (params.has("properties") && !params["properties"].isArray()) {
    throw Error{
        PhJsonRpcPeer::kInvalidParams, "'properties' must be an array", {}};
  }

  const Target target = resolveTarget(params);
  Json result = Json::object();
  auto propertyNames = target.type->getAllPropertyNames();
  if (params.has("properties")) {
    propertyNames.clear();
    for (const auto &property : params["properties"].elements()) {
      if (!property.isString())
        throw Error{PhJsonRpcPeer::kInvalidParams,
                    "'properties' lists property names",
                    {}};
      propertyNames.push_back(property.asString());
    }
  }

  for (const auto &name : propertyNames) {
    void *owner = nullptr;
    PhPropertyInfo *property = findProperty(target, name, owner);
    result[name] = toJson(*property, owner);
  }
  return result;
}

Json PhReflectionRpc::setProperties(const Json &params) {
  if (!params["values"].isObject()) {
    throw Error{
        PhJsonRpcPeer::kInvalidParams, "'values' must be an object", {}};
  }

  for (const auto &[name, value] : params["values"].members()) {
    Json single = params;
    single.remove("values");
    single["property"] = name;
    single["value"] = value;
    setProperty(single);
  }
  return true;
}

Json PhReflectionRpc::describeObject(const Json &params) {
  const Target target = resolveTarget(params);
  PhTypeInfo *type = target.type;

  Json properties = Json::array();
  for (const auto &name : type->getAllPropertyNames())
    properties.push(describeProperty(target, name));

  Json methods = Json::array();
  for (const auto &name : type->getAllMethodNames())
    if (!isInternal(type, name))
      methods.push(describeMethod(type, name));

  Json result = Json::object({{"type", type->getName()},
                              {"baseTypes", baseTypesJson(*type)},
                              {"typeMetadata", typeMetadataJson(*type)},
                              {"properties", std::move(properties)},
                              {"methods", std::move(methods)},
                              {"signals", allSignalsJson(type)}});
  if (target.object) {
    result["id"] = target.object->getId();
    result["name"] = target.object->getName();
  }
  return result;
}

Json PhReflectionRpc::describe(const Json &params) {
  const std::string typeName = requireString(params, "type");
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  if (!type) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "unknown type: " + typeName, {}};
  }
  Json methods = Json::array();
  for (size_t i = 0; i < type->getMethodCount(); ++i) {
    const PhMethodInfo *method = type->getMethodAt(i);
    if (isInternal(type, method->getName()))
      continue;
    methods.push(methodJson(*method));
  }
  Json constructors = Json::array();
  for (size_t i = 0; i < type->getConstructorCount(); ++i) {
    const PhConstructorInfo *constructor = type->getConstructorAt(i);
    constructors.push(Json::object(
        {{"params", constructor->getParameterCount()},
         {"parameters", parametersJson(constructor->getParameters())}}));
  }
  Json properties = Json::array();
  for (size_t i = 0; i < type->getPropertyCount(); ++i) {
    const PhPropertyInfo *prop = type->getPropertyAt(i);
    Json item = Json::object(
        {{"name", prop->getName()},
         {"type", prop->getType() ? prop->getType()->getName() : std::string()},
         {"readOnly", prop->isReadOnly()}});
    if (const PhEnumInfo *enumInfo = enumInfoForProperty(*prop)) {
      const Json enumInfoJson = enumJson(*enumInfo);
      item["enumName"] = enumInfo->getName();
      item["enumFlags"] = enumInfo->isFlags();
      item["enumValues"] = enumInfoJson["values"];
      item["enumValueList"] = enumInfoJson["valueList"];
      item["enum"] = enumInfoJson;
    }
    Json metadata = propertyMetadataJson(*prop);
    if (!metadata.empty())
      item["metadata"] = std::move(metadata);
    properties.push(std::move(item));
  }
  Json result = Json::object({{"name", type->getName()},
                              {"baseTypes", baseTypesJson(*type)},
                              {"constructors", std::move(constructors)},
                              {"methods", std::move(methods)},
                              {"signals", directSignalsJson(*type)},
                              {"allSignals", allSignalsJson(type)},
                              {"properties", std::move(properties)},
                              {"abstract", type->isAbstract()},
                              {"singleton", type->isSingleton()},
                              {"enum", type->isEnum()}});
  if (type->isEnum()) {
    if (const PhEnumInfo *enumInfo = type->getEnumInfo()) {
      const Json enumInfoJson = enumJson(*enumInfo);
      result["enumInfo"] = enumInfoJson;
      result["enumValues"] = enumInfoJson["values"];
      result["enumValueList"] = enumInfoJson["valueList"];
    }
  }
  Json metadata = typeMetadataJson(*type);
  if (!metadata.empty())
    result["metadata"] = std::move(metadata);
  return result;
}

bool jsonBool(const Json &params, const char *camelName, const char *snakeName,
              bool fallback) {
  if (params.has(camelName))
    return params[camelName].asBool(fallback);
  if (params.has(snakeName))
    return params[snakeName].asBool(fallback);
  return fallback;
}

// Names in the order a reader looks them up in.
Json sortedNames(std::vector<std::string> names) {
  std::sort(names.begin(), names.end());
  return Json::arrayOf(names);
}

PhTypeInfo *baseTypeFromListParams(const Json &params) {
  if (params["base"].isNull())
    return nullptr;

  const std::string baseName = requireString(params, "base");
  PhTypeInfo *baseType = PhTypeRegistry::getTypeByName(baseName);
  if (!baseType) {
    throw Error{
        PhJsonRpcPeer::kInvalidParams, "unknown base type: " + baseName, {}};
  }
  return baseType;
}

Json PhReflectionRpc::listTypes(const Json &params) {
  PhTypeInfo *baseType = baseTypeFromListParams(params);
  const bool constructibleOnly =
      jsonBool(params, "constructibleOnly", "constructible_only", false);
  const bool includeAbstract =
      jsonBool(params, "includeAbstract", "include_abstract", true);
  const bool includeEnums =
      jsonBool(params, "includeEnums", "include_enums", true);

  std::vector<std::string> names;
  for (auto *type : PhTypeRegistry::getAllTypes()) {
    if (!type)
      continue;
    // int / float / string entries exist so property types resolve; they are
    // not types a caller can list, describe or construct.
    if (type->getKind() == PhTypeKind::Primitive)
      continue;
    if (baseType && type != baseType && !type->isDerivedFrom(baseType))
      continue;
    if (!includeEnums && type->isEnum())
      continue;
    if (!includeAbstract && type->isAbstract())
      continue;
    if (constructibleOnly &&
        (type->isAbstract() ||
         (!type->isSingleton() && type->getConstructorCount() == 0))) {
      continue;
    }
    names.push_back(type->getName());
  }
  return sortedNames(std::move(names));
}

Json PhReflectionRpc::listEnums(const Json &) {
  std::vector<std::string> names;
  for (auto *enumInfo : PhTypeRegistry::getAllEnums()) {
    if (enumInfo)
      names.push_back(enumInfo->getName());
  }
  return sortedNames(std::move(names));
}

Json PhReflectionRpc::describeEnum(const Json &params) {
  const std::string enumName = params.has("enum")
                                   ? requireString(params, "enum")
                                   : requireString(params, "name");
  PhEnumInfo *enumInfo = PhTypeRegistry::getEnumInfoByName(enumName);
  if (!enumInfo) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "unknown enum: " + enumName, {}};
  }
  return enumJson(*enumInfo);
}

Json PhReflectionRpc::listModules(const Json &) {
  std::vector<std::string> names;
  for (PhModuleInfo *module : PhTypeRegistry::getAllModules()) {
    if (module && !module->getName().empty())
      names.push_back(module->getName());
  }
  return sortedNames(std::move(names));
}

Json PhReflectionRpc::describeModule(const Json &params) {
  PhModuleInfo *module = requireModule(params);

  Json constants = Json::array();
  for (const PhConstantInfo &constant : module->getConstants())
    constants.push(constantJson(constant));

  Json functions = Json::array();
  for (const PhMethodInfo &function : module->getFunctions())
    if (!function.metaBool(PhMeta::Internal))
      functions.push(methodJson(function));

  Json types = Json::array();
  for (PhTypeInfo *type : module->getTypes())
    types.push(type->getName());

  Json submodules = Json::array();
  for (PhModuleInfo *sub : module->getSubmodules())
    submodules.push(sub->getName());

  return Json::object({{"name", module->getName()},
                       {"constants", std::move(constants)},
                       {"functions", std::move(functions)},
                       {"types", std::move(types)},
                       {"submodules", std::move(submodules)}});
}

Json PhReflectionRpc::getConstant(const Json &params) {
  PhModuleInfo *module = requireModule(params);
  const std::string name = requireString(params, "name");
  const PhConstantInfo *constant = module->getConstant(name);
  if (!constant) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "unknown constant: " + name, {}};
  }
  return constantJson(*constant);
}

Json PhReflectionRpc::callFunction(const Json &params) {
  PhModuleInfo *module = requireModule(params);
  const std::string name = params.has("function")
                               ? requireString(params, "function")
                               : requireString(params, "name");
  PhMethodInfo *function = module->getFunction(name);
  if (!function || function->metaBool(PhMeta::Internal)) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "unknown function: " + name, {}};
  }

  // Free functions are static methods, so the existing argument coercion path
  // applies unchanged; only the object pointer is absent.
  std::vector<PhVariant> args = argsFromJson(params, *function);
  PhInvokeResult result = function->tryCall(nullptr, args);
  if (!result.success) {
    throw Error{PhJsonRpcPeer::kInvalidParams, result.diagnostic, {}};
  }
  return toJson(result.value);
}

namespace {

// What watchSignal set up: one signal of one target, heard into a queue.
struct Watch {
  // A copy: the type's own goes when its plugin does.
  PhSignalInfo signal;
  void *instance = nullptr; // as the signal takes it
  uint64_t connection = 0;
  // How to tell the target is still the one connected to before touching it:
  // an object can be destroyed, a plugin's subsystem removed.
  std::string subsystem;
  std::string objectId;
  const void *target = nullptr;

  std::mutex mutex;
  std::condition_variable arrived;
  std::deque<Json> events;
  uint64_t dropped = 0;
  std::chrono::steady_clock::time_point lastAsked;
  bool closed = false;
};

struct Watches {
  std::mutex mutex;
  std::map<std::string, std::shared_ptr<Watch>> byId;
  uint64_t next = 0;
};

// Immortal: a signal can be told on a thread that outlives the statics.
Watches &watches() {
  static auto *instance = new Watches;
  return *instance;
}

constexpr size_t kMostQueued = 1000;
constexpr auto kForgottenAfter = std::chrono::minutes(10);
constexpr int64_t kLongestWaitMs = 30000;

bool stillThere(const Watch &watch) {
  if (!watch.subsystem.empty())
    return findService(watch.subsystem).instance == watch.target;
  return PhObjectRegistry::resolve(watch.objectId) == watch.target;
}

void closeWatch(Watch &watch) {
  {
    const std::lock_guard lock(watch.mutex);
    if (std::exchange(watch.closed, true))
      return;
  }
  watch.arrived.notify_all();
  if (stillThere(watch))
    watch.signal.disconnect(watch.instance, watch.connection);
}

// A caller that went away leaves nothing connected.
void forgetUnasked() {
  const auto now = std::chrono::steady_clock::now();
  std::vector<std::shared_ptr<Watch>> stale;
  {
    auto &all = watches();
    const std::lock_guard lock(all.mutex);
    std::erase_if(all.byId, [&](const auto &each) {
      const std::lock_guard watchLock(each.second->mutex);
      if (now - each.second->lastAsked < kForgottenAfter)
        return false;
      stale.push_back(each.second);
      return true;
    });
  }
  for (const auto &watch : stale)
    closeWatch(*watch);
}

std::shared_ptr<Watch> requireWatch(const Json &params) {
  const std::string id = requireString(params, "watch");
  auto &all = watches();
  const std::lock_guard lock(all.mutex);
  const auto it = all.byId.find(id);
  if (it == all.byId.end())
    throw Error{PhJsonRpcPeer::kInvalidParams,
                "no watch " + id +
                    " (unwatched, or forgotten after ten minutes unasked)",
                {}};
  return it->second;
}

} // namespace

Json PhReflectionRpc::watchSignal(const Json &params) {
  forgetUnasked();
  const Target target = resolveTarget(params);
  const std::string name = requireString(params, "signal");
  if (target.settings)
    throw Error{PhJsonRpcPeer::kInvalidParams,
                "a settings section tells nothing itself: watch "
                "SettingsServer's 'changed'",
                {}};
  void *owner = nullptr;
  const PhSignalInfo *signal =
      target.type->findSignal(name, target.instance, &owner);
  if (!signal) {
    std::string names;
    const Json signals = allSignalsJson(target.type);
    for (const auto &each : signals.elements())
      names += (names.empty() ? "" : ", ") + each.value("name", std::string());
    throw Error{PhJsonRpcPeer::kInvalidParams,
                target.type->getName() + " has no signal " + name +
                    " (it has: " + (names.empty() ? "none" : names) + ")",
                {}};
  }

  auto watch = std::make_shared<Watch>();
  watch->signal = *signal;
  watch->instance = owner;
  if (params.has("subsystem")) {
    watch->subsystem = requireString(params, "subsystem");
    watch->target = target.instance;
  } else {
    watch->objectId = target.object->getId();
    watch->target = target.object;
  }
  watch->lastAsked = std::chrono::steady_clock::now();
  const std::weak_ptr<Watch> heard = watch;
  watch->connection = signal->connect(owner, [heard](const void *event) {
    const auto watch = heard.lock();
    if (!watch)
      return;
    // A copy turned into JSON here, on the thread that told: the event itself
    // is only there for the call.
    Json each = toJson(watch->signal.copyEvent(event));
    {
      const std::lock_guard lock(watch->mutex);
      if (watch->closed)
        return;
      if (watch->events.size() >= kMostQueued) {
        watch->events.pop_front();
        ++watch->dropped;
      }
      watch->events.push_back(std::move(each));
    }
    watch->arrived.notify_all();
  });

  auto &all = watches();
  std::string id;
  {
    const std::lock_guard lock(all.mutex);
    id = "watch-" + std::to_string(++all.next);
    all.byId.emplace(id, watch);
  }
  return Json::object(
      {{"watch", id},
       {"signal", signal->getName()},
       {"eventType",
        reflectedTypeName(signal->getEventType(), signal->getEventTypeId())}});
}

Json PhReflectionRpc::watchedEvents(const Json &params) {
  forgetUnasked();
  const auto watch = requireWatch(params);
  const int64_t waitMs = std::clamp<int64_t>(
      params.value("wait_ms", int64_t{0}), 0, kLongestWaitMs);
  std::unique_lock lock(watch->mutex);
  watch->lastAsked = std::chrono::steady_clock::now();
  if (watch->events.empty() && waitMs > 0)
    watch->arrived.wait_for(lock, std::chrono::milliseconds(waitMs), [&] {
      return !watch->events.empty() || watch->closed;
    });
  watch->lastAsked = std::chrono::steady_clock::now();
  Json events = Json::array();
  for (auto &each : watch->events)
    events.push(std::move(each));
  watch->events.clear();
  return Json::object({{"events", std::move(events)},
                       {"dropped", std::exchange(watch->dropped, 0)}});
}

Json PhReflectionRpc::unwatchSignal(const Json &params) {
  const auto watch = requireWatch(params);
  {
    auto &all = watches();
    const std::lock_guard lock(all.mutex);
    all.byId.erase(requireString(params, "watch"));
  }
  closeWatch(*watch);
  return true;
}

void PhReflectionRpc::unwatchAll() {
  std::map<std::string, std::shared_ptr<Watch>> all;
  {
    auto &each = watches();
    const std::lock_guard lock(each.mutex);
    all.swap(each.byId);
  }
  for (const auto &[id, watch] : all)
    closeWatch(*watch);
}

void PhReflectionRpc::install(PhJsonRpcPeer &peer) {
  peer.setMethod("reflect.call", &PhReflectionRpc::callMethod);
  peer.setMethod("reflect.get", &PhReflectionRpc::getProperty);
  peer.setMethod("reflect.set", &PhReflectionRpc::setProperty);
  peer.setMethod("reflect.getMany", &PhReflectionRpc::getProperties);
  peer.setMethod("reflect.setMany", &PhReflectionRpc::setProperties);
  peer.setMethod("reflect.describeObject", &PhReflectionRpc::describeObject);
  peer.setMethod("reflect.describe", &PhReflectionRpc::describe);
  peer.setMethod("reflect.listTypes", &PhReflectionRpc::listTypes);
  peer.setMethod("reflect.listEnums", &PhReflectionRpc::listEnums);
  peer.setMethod("reflect.describeEnum", &PhReflectionRpc::describeEnum);
  peer.setMethod("reflect.listModules", &PhReflectionRpc::listModules);
  peer.setMethod("reflect.describeModule", &PhReflectionRpc::describeModule);
  peer.setMethod("reflect.getConstant", &PhReflectionRpc::getConstant);
  peer.setMethod("reflect.callFunction", &PhReflectionRpc::callFunction);
}
