#include "PhReflectionRpc.hpp"

#include "PhBaseClassInfo.hpp"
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

#include <algorithm>
#include <map>
#include <string>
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
  const auto &types = info.getParameterTypes();

  if (!params.contains("kwargs")) {
    std::vector<PhVariant> args;
    if (params.contains("args") && params["args"].is_array()) {
      for (const auto &arg : params["args"]) {
        args.push_back(PhReflectionRpc::fromJson(arg));
      }
    }
    for (size_t i = 0; i < args.size() && i < types.size(); ++i) {
      args[i] = coerce(args[i], types[i]);
    }
    return args;
  }

  if (!params["kwargs"].is_object()) {
    throw Error{
        PhJsonRpcPeer::kInvalidParams, "'kwargs' must be an object", {}};
  }

  const size_t parameterCount = types.size();
  std::vector<PhVariant> values(parameterCount);
  std::vector<bool> supplied(parameterCount, false);
  size_t lastSupplied = 0;
  bool hasSupplied = false;

  auto markSupplied = [&](size_t index, PhVariant value) {
    values[index] =
        coerce(value, index < types.size() ? types[index] : nullptr);
    supplied[index] = true;
    lastSupplied = hasSupplied ? std::max(lastSupplied, index) : index;
    hasSupplied = true;
  };

  if (params.contains("args")) {
    if (!params["args"].is_array()) {
      throw Error{PhJsonRpcPeer::kInvalidParams, "'args' must be an array", {}};
    }
    if (params["args"].size() > parameterCount) {
      throw Error{
          PhJsonRpcPeer::kInvalidParams, "too many positional args", {}};
    }
    for (size_t i = 0; i < params["args"].size(); ++i)
      markSupplied(i, PhReflectionRpc::fromJson(params["args"][i]));
  }

  const auto &parameters = info.getParameters();
  for (auto it = params["kwargs"].begin(); it != params["kwargs"].end(); ++it) {
    const std::string name = it.key();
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
    markSupplied(index, PhReflectionRpc::fromJson(it.value()));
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

PhObject *resolveObject(const Json &params) {
  const std::string id = params.at("object").get<std::string>();
  PhObject *object = PhObjectRegistry::resolve(id);
  if (!object) {
    throw Error{PhJsonRpcPeer::kInvalidParams, "object not found: " + id, {}};
  }
  if (!PhTypeRegistry::getType(&typeid(*object))) {
    throw Error{PhJsonRpcPeer::kInternalError, "object type not reflected", {}};
  }
  return object;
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
    Json metadata = Json::object();
    for (const auto &key : parameter.getMetadataKeys())
      metadata[key] = PhReflectionRpc::toJson(parameter.getMetadata(key));
    if (!metadata.empty())
      item["metadata"] = std::move(metadata);
    result.push_back(std::move(item));
  }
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
      bases.push_back(base->getType()->getName());
  }
  return bases;
}

Json describeProperty(PhTypeInfo *type, PhObject *object,
                      const std::string &name) {
  void *adjusted = object;
  PhPropertyInfo *property =
      type ? type->findProperty(name, object, &adjusted) : nullptr;
  if (!property)
    return Json{{"name", name}};

  Json result = {
      {"name", name},
      {"type",
       property->getType() ? property->getType()->getName() : std::string()},
      {"readOnly", property->isReadOnly()},
      {"value", PhReflectionRpc::toJson(property->getValue(adjusted))}};
  Json metadata = propertyMetadataJson(*property);
  if (!metadata.empty())
    result["metadata"] = std::move(metadata);
  return result;
}

Json describeMethod(PhTypeInfo *type, const std::string &name) {
  PhMethodInfo *method = findMethod(type, name);
  if (!method)
    return Json{{"name", name}};

  Json result = {{"name", method->getName()},
                 {"params", method->getParameterCount()},
                 {"parameters", parametersJson(method->getParameters())},
                 {"returnType", reflectedTypeName(method->getReturnType())},
                 {"static", method->isStatic()},
                 {"const", method->isConst()}};
  Json metadata = methodMetadataJson(*method);
  if (!metadata.empty())
    result["metadata"] = std::move(metadata);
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
    if (auto values = value.getAs<std::vector<PhVariant>>()) {
      Json result = Json::array();
      for (const auto &item : *values)
        result.push_back(toJson(item));
      return result;
    }
    if (auto values = value.getAs<std::vector<int>>()) {
      Json result = Json::array();
      for (int item : *values)
        result.push_back(item);
      return result;
    }
    if (auto values = value.getAs<std::vector<double>>()) {
      Json result = Json::array();
      for (double item : *values)
        result.push_back(item);
      return result;
    }
    if (auto values = value.getAs<std::vector<std::string>>()) {
      Json result = Json::array();
      for (const auto &item : *values)
        result.push_back(item);
      return result;
    }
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
  if (value.is_array()) {
    auto values = std::make_shared<std::vector<PhVariant>>();
    values->reserve(value.size());
    for (const auto &item : value)
      values->push_back(fromJson(item));
    return PhVariant(std::move(values));
  }
  if (value.is_object()) {
    auto values = std::make_shared<std::map<std::string, PhVariant>>();
    for (auto it = value.begin(); it != value.end(); ++it)
      (*values)[it.key()] = fromJson(it.value());
    return PhVariant(std::move(values));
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

Json PhReflectionRpc::getProperties(const Json &params) {
  if (params.contains("properties") && !params["properties"].is_array()) {
    throw Error{
        PhJsonRpcPeer::kInvalidParams, "'properties' must be an array", {}};
  }

  PhObject *object = resolveObject(params);
  Json result = Json::object();
  auto propertyNames = object->getPropertyNames();
  if (params.contains("properties")) {
    propertyNames.clear();
    for (const auto &property : params["properties"])
      propertyNames.push_back(property.get<std::string>());
  }

  for (const auto &name : propertyNames) {
    Json single = {{"object", params.at("object")}, {"property", name}};
    result[name] = getProperty(single);
  }
  return result;
}

Json PhReflectionRpc::setProperties(const Json &params) {
  if (!params.contains("values") || !params["values"].is_object()) {
    throw Error{
        PhJsonRpcPeer::kInvalidParams, "'values' must be an object", {}};
  }

  for (auto it = params["values"].begin(); it != params["values"].end(); ++it) {
    Json single = {{"object", params.at("object")},
                   {"property", it.key()},
                   {"value", it.value()}};
    setProperty(single);
  }
  return true;
}

Json PhReflectionRpc::describeObject(const Json &params) {
  PhObject *object = resolveObject(params);
  PhTypeInfo *type = PhTypeRegistry::getType(&typeid(*object));

  Json properties = Json::array();
  for (const auto &name : object->getPropertyNames())
    properties.push_back(describeProperty(type, object, name));

  Json methods = Json::array();
  for (const auto &name : object->getMethodNames())
    methods.push_back(describeMethod(type, name));

  return Json{{"id", object->getId()},
              {"name", object->getName()},
              {"type", object->getTypeName()},
              {"baseTypes", baseTypesJson(*type)},
              {"typeMetadata", typeMetadataJson(*type)},
              {"properties", properties},
              {"methods", methods}};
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
    Json item = {{"name", method->getName()},
                 {"params", method->getParameterCount()},
                 {"parameters", parametersJson(method->getParameters())},
                 {"returnType", reflectedTypeName(method->getReturnType())},
                 {"static", method->isStatic()},
                 {"const", method->isConst()}};
    Json metadata = methodMetadataJson(*method);
    if (!metadata.empty())
      item["metadata"] = std::move(metadata);
    methods.push_back(std::move(item));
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
    Json item = {
        {"name", prop->getName()},
        {"type", prop->getType() ? prop->getType()->getName() : std::string()},
        {"readOnly", prop->isReadOnly()}};
    Json metadata = propertyMetadataJson(*prop);
    if (!metadata.empty())
      item["metadata"] = std::move(metadata);
    properties.push_back(std::move(item));
  }
  Json result = {
      {"name", type->getName()},         {"baseTypes", baseTypesJson(*type)},
      {"constructors", constructors},    {"methods", methods},
      {"properties", properties},        {"abstract", type->isAbstract()},
      {"singleton", type->isSingleton()}};
  Json metadata = typeMetadataJson(*type);
  if (!metadata.empty())
    result["metadata"] = std::move(metadata);
  return result;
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
  peer.setMethod("reflect.getMany", &PhReflectionRpc::getProperties);
  peer.setMethod("reflect.setMany", &PhReflectionRpc::setProperties);
  peer.setMethod("reflect.describeObject", &PhReflectionRpc::describeObject);
  peer.setMethod("reflect.describe", &PhReflectionRpc::describe);
  peer.setMethod("reflect.listTypes", &PhReflectionRpc::listTypes);
}
