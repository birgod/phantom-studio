#include "PhReflectionRpc.hpp"

#include "PhConstructorInfo.hpp"
#include "PhJsonRpcPeer.hpp"
#include "PhMethodInfo.hpp"
#include "PhObject.hpp"
#include "PhObjectRegistry.hpp"
#include "PhParameterInfo.hpp"
#include "PhPropertyInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhTypeTraits.hpp"
#include "PhVariant.hpp"

#include <typeinfo>
#include <vector>

using Json = PhReflectionRpc::Json;
using Error = PhJsonRpcPeer::Error;

namespace {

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

// Coerce a JSON-derived value to a method's declared parameter type, since
// PhMethodInfo::call matches argument std::type_info exactly.
PhVariant coerce(const PhVariant &v, const std::type_info *target) {
  if (!target || v.isObjectRef() || v.isRawRef() || v.isNull() ||
      !v.isValid()) {
    return v;
  }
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
                                    const PhMethodInfo &info) {
  std::vector<PhVariant> args;
  if (params.contains("args") && params["args"].is_array()) {
    for (const auto &arg : params["args"]) {
      args.push_back(PhReflectionRpc::fromJson(arg));
    }
  }
  const auto &types = info.getParameterTypes();
  for (size_t i = 0; i < args.size() && i < types.size(); ++i) {
    args[i] = coerce(args[i], types[i]);
  }
  return args;
}

Json callOnObject(const Json &params) {
  const std::string id = params.at("object").get<std::string>();
  PhObject *object = PhObjectRegistry::resolve(id);
  if (!object) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "object not found: " + id, {}};
  }
  PhTypeInfo *type = PhTypeRegistry::getType(&typeid(*object));
  if (!type) {
    throw Error{PhJsonRpcPeer::kInternalError, "object type not reflected", {}};
  }
  const std::string method = params.at("method").get<std::string>();
  PhMethodInfo *info = findMethod(type, method);
  if (!info) {
    throw Error{PhJsonRpcPeer::kMethodNotFound, "no method: " + method, {}};
  }
  try {
    return PhReflectionRpc::toJson(
        info->call(static_cast<void *>(object), argsFromJson(params, *info)));
  } catch (const std::exception &e) {
    throw Error{PhJsonRpcPeer::kInvalidParams,
                std::string("invoke failed: ") + e.what(),
                {}};
  }
}

Json callOnType(const Json &params) {
  const std::string typeName = params.at("type").get<std::string>();
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  if (!type) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "unknown type: " + typeName, {}};
  }
  const std::string method = params.at("method").get<std::string>();
  PhMethodInfo *info = findMethod(type, method);
  if (!info) {
    throw Error{PhJsonRpcPeer::kMethodNotFound, "no method: " + method, {}};
  }
  try {
    return PhReflectionRpc::toJson(
        info->call(nullptr, argsFromJson(params, *info)));
  } catch (const std::exception &e) {
    throw Error{PhJsonRpcPeer::kInvalidParams,
                std::string("invoke failed: ") + e.what(),
                {}};
  }
}

PhPropertyInfo *resolveProperty(const Json &params, void *&adjusted) {
  const std::string id = params.at("object").get<std::string>();
  PhObject *object = PhObjectRegistry::resolve(id);
  if (!object) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "object not found: " + id, {}};
  }
  PhTypeInfo *type = PhTypeRegistry::getType(&typeid(*object));
  if (!type) {
    throw Error{PhJsonRpcPeer::kInternalError, "object type not reflected", {}};
  }
  const std::string name = params.at("property").get<std::string>();
  adjusted = object;
  PhPropertyInfo *prop = type->findProperty(name, object, &adjusted);
  if (!prop) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "no property: " + name, {}};
  }
  return prop;
}

std::string reflectedTypeName(const std::type_info *type) {
  if (!type)
    return {};
  if (auto *reflectedType = PhTypeRegistry::getType(type))
    return reflectedType->getName();
  return PhTypeTraits::demangle(type->name());
}

Json parametersJson(const std::vector<PhParameterInfo> &parameters) {
  Json result = Json::array();
  for (const auto &parameter : parameters) {
    Json item = {{"name", parameter.getName()},
                 {"type", reflectedTypeName(parameter.getType())}};
    if (parameter.hasDefaultValue())
      item["default"] = PhReflectionRpc::toJson(parameter.getDefaultValue());
    result.push_back(std::move(item));
  }
  return result;
}

} // namespace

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
    PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
    const std::string typeName = type ? type->getName() : std::string();
    void *ptr = value.getRawPtr();
    if (!ptr) {
      ptr = value.getObjectRef().get();
    }
    PhTypeInfo *objectBase = PhTypeRegistry::getTypeByName("PhObject");
    if (ptr && type && objectBase &&
        PhTypeRegistry::isDerivedFrom(type, objectBase)) {
      return Json{{"$ref", reinterpret_cast<PhObject *>(ptr)->getId()}};
    }
    return Json{{"$object", typeName}};
  }
  return nullptr;
}

PhVariant PhReflectionRpc::fromJson(const Json &value) {
  if (value.is_null()) {
    return PhVariant(nullptr);
  }
  if (value.is_boolean()) {
    return PhVariant(value.get<bool>());
  }
  if (value.is_number_integer() || value.is_number_unsigned()) {
    return PhVariant(value.get<int64_t>());
  }
  if (value.is_number_float()) {
    return PhVariant(value.get<double>());
  }
  if (value.is_string()) {
    return PhVariant(value.get<std::string>());
  }
  if (value.is_object() && value.contains("$ref")) {
    PhObject *object =
        PhObjectRegistry::resolve(value["$ref"].get<std::string>());
    return object ? PhVariant(object) : PhVariant(nullptr);
  }
  return PhVariant();
}

Json PhReflectionRpc::callMethod(const Json &params) {
  if (params.contains("object")) {
    return callOnObject(params);
  }
  if (params.contains("type")) {
    return callOnType(params);
  }
  throw Error{PhJsonRpcPeer::kInvalidParams, "missing 'object' or 'type'", {}};
}

Json PhReflectionRpc::getProperty(const Json &params) {
  void *adjusted = nullptr;
  PhPropertyInfo *prop = resolveProperty(params, adjusted);
  return toJson(prop->getValue(adjusted));
}

Json PhReflectionRpc::setProperty(const Json &params) {
  void *adjusted = nullptr;
  PhPropertyInfo *prop = resolveProperty(params, adjusted);
  return prop->setValue(adjusted, fromJson(params.at("value")));
}

Json PhReflectionRpc::describe(const Json &params) {
  const std::string typeName = params.at("type").get<std::string>();
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  if (!type) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "unknown type: " + typeName, {}};
  }
  Json methods = Json::array();
  for (size_t i = 0; i < type->getMethodCount(); ++i) {
    const PhMethodInfo *method = type->getMethodAt(i);
    methods.push_back(
        {{"name", method->getName()},
         {"params", method->getParameterCount()},
         {"parameters", parametersJson(method->getParameters())},
         {"returnType", reflectedTypeName(method->getReturnType())},
         {"static", method->isStatic()},
         {"const", method->isConst()}});
  }
  Json constructors = Json::array();
  for (size_t i = 0; i < type->getConstructorCount(); ++i) {
    const PhConstructorInfo *constructor = type->getConstructorAt(i);
    constructors.push_back(
        {{"params", constructor->getParameterCount()},
         {"parameters", parametersJson(constructor->getParameters())}});
  }
  Json properties = Json::array();
  for (size_t i = 0; i < type->getPropertyCount(); ++i) {
    const PhPropertyInfo *prop = type->getPropertyAt(i);
    properties.push_back(
        {{"name", prop->getName()}, {"readOnly", prop->isReadOnly()}});
  }
  return Json{{"name", type->getName()},
              {"constructors", constructors},
              {"methods", methods},
              {"properties", properties}};
}

Json PhReflectionRpc::listTypes(const Json &) {
  Json names = Json::array();
  for (auto *type : PhTypeRegistry::getAllTypes()) {
    names.push_back(type->getName());
  }
  return names;
}

void PhReflectionRpc::install(PhJsonRpcPeer &peer) {
  peer.setMethod("reflect.call", &PhReflectionRpc::callMethod);
  peer.setMethod("reflect.get", &PhReflectionRpc::getProperty);
  peer.setMethod("reflect.set", &PhReflectionRpc::setProperty);
  peer.setMethod("reflect.describe", &PhReflectionRpc::describe);
  peer.setMethod("reflect.listTypes", &PhReflectionRpc::listTypes);
}
