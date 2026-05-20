#include "PhSerializer.hpp"
#include "PhBaseClassInfo.hpp"
#include "PhContainerInfo.hpp"
#include "PhEnumInfo.hpp"
#include "PhFile.hpp"
#include "PhPropertyInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <nlohmann/json.hpp>
#include <sstream>
#include <toml++/toml.hpp>
#include <yaml-cpp/yaml.h>

// ============================================================================
// Forward declarations
// ============================================================================

static toml::table serializeObjectToTable(void *obj, PhTypeInfo *typeInfo);
static void insertVariantIntoTable(toml::table &out, const std::string &key,
                                   const PhVariant &v,
                                   PhPropertyInfo *prop = nullptr);
static bool deserializeObjectFromTable(void *obj, PhTypeInfo *typeInfo,
                                       const toml::table &tbl);
static PhVariant tomlNodeToVariant(const toml::node &node,
                                   PhPropertyInfo *prop);

// ============================================================================
// Serialization helpers
// ============================================================================

static toml::array serializeSequential(void *ptr, PhTypeInfo *containerType) {
  auto *ci = containerType->getContainerInfo();
  toml::array arr;
  const size_t n = ci->getSize(ptr);
  for (size_t i = 0; i < n; ++i) {
    PhVariant elem = ci->getAt(ptr, i);
    toml::table tmp;
    insertVariantIntoTable(tmp, "__v", elem);
    if (auto *node = tmp.get("__v"))
      arr.push_back(*node);
  }
  return arr;
}

static toml::table serializeAssociative(void *ptr, PhTypeInfo *containerType) {
  auto *ci = containerType->getContainerInfo();
  toml::table tbl;
  for (const auto &k : ci->getKeys(ptr)) {
    PhVariant val = ci->getValue(ptr, k);
    insertVariantIntoTable(tbl, k.toString(), val);
  }
  return tbl;
}

static void insertVariantIntoTable(toml::table &out, const std::string &key,
                                   const PhVariant &v, PhPropertyInfo *prop) {
  if (!v.isValid() || v.isNull())
    return;

  // Enum: serialize as string using the property's type enum info
  if (prop) {
    PhTypeInfo *propType = prop->getType();
    if (propType && propType->isEnum()) {
      PhEnumInfo *ei = propType->getEnumInfo();
      if (ei) {
        out.insert_or_assign(key, ei->toString(v.toInteger()));
        return;
      }
    }
  }

  switch (v.getValueType()) {
  case PhVariant::ValueType::BOOL:
    out.insert_or_assign(key, v.toBool());
    return;
  case PhVariant::ValueType::INT8:
  case PhVariant::ValueType::INT16:
  case PhVariant::ValueType::INT32:
  case PhVariant::ValueType::INT64:
    out.insert_or_assign(key, v.toInteger());
    return;
  case PhVariant::ValueType::UINT8:
  case PhVariant::ValueType::UINT16:
  case PhVariant::ValueType::UINT32:
  case PhVariant::ValueType::UINT64:
    out.insert_or_assign(key, static_cast<int64_t>(v.toUInt64()));
    return;
  case PhVariant::ValueType::FLOAT:
  case PhVariant::ValueType::DOUBLE:
    out.insert_or_assign(key, v.toReal());
    return;
  case PhVariant::ValueType::STRING:
    out.insert_or_assign(key, v.toString());
    return;
  case PhVariant::ValueType::OBJECT_SHARED:
  case PhVariant::ValueType::OBJECT_WEAK: {
    auto ptr = v.getObjectRef();
    if (!ptr)
      return;
    PhTypeInfo *subType = PhTypeRegistry::getType(&v.getTypeInfo());
    if (!subType)
      return;
    if (subType->isContainer()) {
      auto *ci = subType->getContainerInfo();
      if (ci->getType() == PhContainerType::Sequential)
        out.insert_or_assign(key, serializeSequential(ptr.get(), subType));
      else if (ci->getType() == PhContainerType::Associative)
        out.insert_or_assign(key, serializeAssociative(ptr.get(), subType));
    } else if (subType->getPropertyCount() > 0) {
      out.insert_or_assign(key, serializeObjectToTable(ptr.get(), subType));
    }
    return;
  }
  case PhVariant::ValueType::OBJECT_RAW: {
    void *ptr = v.getRawPtr();
    if (!ptr)
      return;
    PhTypeInfo *subType = PhTypeRegistry::getType(&v.getTypeInfo());
    if (!subType)
      return;
    if (subType->isContainer()) {
      auto *ci = subType->getContainerInfo();
      if (ci->getType() == PhContainerType::Sequential)
        out.insert_or_assign(key, serializeSequential(ptr, subType));
      else if (ci->getType() == PhContainerType::Associative)
        out.insert_or_assign(key, serializeAssociative(ptr, subType));
    } else if (subType->getPropertyCount() > 0) {
      out.insert_or_assign(key, serializeObjectToTable(ptr, subType));
    }
    return;
  }
  default:
    return;
  }
}

// Walk a type's own properties plus all inherited base class properties
static void serializePropertiesInto(toml::table &tbl, void *obj,
                                    PhTypeInfo *typeInfo) {
  // Own properties
  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    PhPropertyInfo *prop = typeInfo->getPropertyAt(i);
    if (!prop || prop->getName().empty())
      continue;
    PhVariant val = prop->getValue(obj);
    insertVariantIntoTable(tbl, prop->getName(), val, prop);
  }
  // Base class properties (recursive upward)
  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *base = typeInfo->getBaseClassAt(i);
    if (!base)
      continue;
    PhTypeInfo *baseType = base->getType();
    if (!baseType)
      continue;
    void *basePtr = base->cast(obj);
    if (!basePtr)
      continue;
    serializePropertiesInto(tbl, basePtr, baseType);
  }
}

static toml::table serializeObjectToTable(void *obj, PhTypeInfo *typeInfo) {
  toml::table tbl;
  tbl.insert_or_assign("__type", typeInfo->getName());
  serializePropertiesInto(tbl, obj, typeInfo);
  return tbl;
}

// ============================================================================
// Deserialization helpers
// ============================================================================

static PhVariant tomlNodeToVariant(const toml::node &node,
                                   PhPropertyInfo *prop) {
  // Enum: deserialize from string using property type info
  if (prop && node.is_string()) {
    PhTypeInfo *propType = prop->getType();
    if (propType && propType->isEnum()) {
      PhEnumInfo *ei = propType->getEnumInfo();
      if (ei)
        return PhVariant(ei->fromString(std::string(*node.as_string())));
    }
  }

  if (node.is_boolean())
    return PhVariant(node.as_boolean()->get());
  if (node.is_integer())
    return PhVariant(static_cast<int64_t>(node.as_integer()->get()));
  if (node.is_floating_point())
    return PhVariant(node.as_floating_point()->get());
  if (node.is_string())
    return PhVariant(std::string(node.as_string()->get()));
  return PhVariant();
}

// Try to set a property by key on obj/typeInfo; returns false if not found
static bool trySetProperty(void *obj, PhTypeInfo *typeInfo,
                           const std::string &key, const toml::node &value) {
  PhPropertyInfo *prop = typeInfo->getProperty(key);
  if (!prop || prop->isReadOnly())
    return false;

  if (value.is_table()) {
    // Nested object: mutate in-place (no new instance created)
    PhVariant cur = prop->getValue(obj);
    void *subPtr = cur.isRawRef()      ? cur.getRawPtr()
                   : cur.isObjectRef() ? cur.getObjectRef().get()
                                       : nullptr;
    if (!subPtr)
      return false;
    PhTypeInfo *subType = PhTypeRegistry::getType(&cur.getTypeInfo());
    if (!subType)
      return false;
    if (subType->isContainer()) {
      auto *ci = subType->getContainerInfo();
      if (ci && ci->getType() == PhContainerType::Associative) {
        ci->clear(subPtr);
        for (auto &&[k, v] : *value.as_table()) {
          PhVariant vv = tomlNodeToVariant(v, nullptr);
          if (vv.isValid())
            ci->setValue(subPtr, PhVariant(std::string(k.str())), vv);
        }
        // If getter returned a shared_ptr copy, write it back via setter
        if (cur.isObjectRef())
          prop->setValue(obj, cur);
      }
    } else {
      deserializeObjectFromTable(subPtr, subType, *value.as_table());
    }
    return true;
  }

  if (value.is_array()) {
    PhVariant cur = prop->getValue(obj);
    void *subPtr = cur.isRawRef()      ? cur.getRawPtr()
                   : cur.isObjectRef() ? cur.getObjectRef().get()
                                       : nullptr;
    if (!subPtr)
      return false;
    PhTypeInfo *subType = PhTypeRegistry::getType(&cur.getTypeInfo());
    if (subType && subType->isContainer()) {
      auto *ci = subType->getContainerInfo();
      if (ci && ci->getType() == PhContainerType::Sequential) {
        ci->clear(subPtr);
        for (const auto &elem : *value.as_array()) {
          PhVariant ev = tomlNodeToVariant(elem, nullptr);
          if (ev.isValid())
            ci->pushBack(subPtr, ev);
        }
        // If getter returned a shared_ptr copy, write it back via setter
        if (cur.isObjectRef())
          prop->setValue(obj, cur);
        return true;
      }
    }
    return false;
  }

  PhVariant pv = tomlNodeToVariant(value, prop);
  if (pv.isValid()) {
    prop->setValue(obj, pv);
    return true;
  }
  return false;
}

static bool deserializeObjectFromTable(void *obj, PhTypeInfo *typeInfo,
                                       const toml::table &tbl) {
  for (auto &&[rawKey, value] : tbl) {
    const std::string key(rawKey.str());
    if (key == "__type")
      continue;

    // Try own properties first
    if (trySetProperty(obj, typeInfo, key, value))
      continue;

    // Walk base classes
    for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
      const PhBaseClassInfo *base = typeInfo->getBaseClassAt(i);
      if (!base)
        continue;
      PhTypeInfo *baseType = base->getType();
      if (!baseType)
        continue;
      void *basePtr = base->cast(obj);
      if (!basePtr)
        continue;
      if (trySetProperty(basePtr, baseType, key, value))
        break;
    }
  }
  return true;
}

// ============================================================================
// JSON <-> toml::table bridge (for Format::JSON)
// ============================================================================

static toml::table jsonToTomlTable(const nlohmann::json &j);

static void jsonValueIntoTable(toml::table &tbl, const std::string &key,
                               const nlohmann::json &j) {
  if (j.is_boolean())
    tbl.insert_or_assign(key, j.get<bool>());
  else if (j.is_number_integer())
    tbl.insert_or_assign(key, j.get<int64_t>());
  else if (j.is_number_float())
    tbl.insert_or_assign(key, j.get<double>());
  else if (j.is_string())
    tbl.insert_or_assign(key, j.get<std::string>());
  else if (j.is_object())
    tbl.insert_or_assign(key, jsonToTomlTable(j));
  else if (j.is_array()) {
    toml::array arr;
    for (const auto &elem : j) {
      toml::table tmp;
      jsonValueIntoTable(tmp, "__v", elem);
      if (auto *n = tmp.get("__v"))
        arr.push_back(*n);
    }
    tbl.insert_or_assign(key, std::move(arr));
  }
}

static toml::table jsonToTomlTable(const nlohmann::json &j) {
  toml::table tbl;
  for (auto it = j.begin(); it != j.end(); ++it)
    jsonValueIntoTable(tbl, it.key(), it.value());
  return tbl;
}

static nlohmann::json tomlNodeToJson(const toml::node &n);

static nlohmann::json tomlTableToJson(const toml::table &tbl) {
  nlohmann::json obj = nlohmann::json::object();
  for (auto &&[key, value] : tbl)
    obj[std::string(key.str())] = tomlNodeToJson(value);
  return obj;
}

static nlohmann::json tomlNodeToJson(const toml::node &n) {
  if (n.is_boolean())
    return n.as_boolean()->get();
  if (n.is_integer())
    return static_cast<int64_t>(n.as_integer()->get());
  if (n.is_floating_point())
    return n.as_floating_point()->get();
  if (n.is_string())
    return std::string(n.as_string()->get());
  if (n.is_table())
    return tomlTableToJson(*n.as_table());
  if (n.is_array()) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto &elem : *n.as_array())
      arr.push_back(tomlNodeToJson(elem));
    return arr;
  }
  return nullptr;
}

// ============================================================================
// YAML <-> toml::table bridge (for Format::YAML)
// ============================================================================

static toml::table yamlToTomlTable(const YAML::Node &node);

static void yamlNodeIntoTable(toml::table &tbl, const std::string &key,
                              const YAML::Node &n) {
  switch (n.Type()) {
  case YAML::NodeType::Scalar: {
    // Try numeric types before falling back to string
    try {
      tbl.insert_or_assign(key, n.as<bool>());
      return;
    } catch (...) {
    }
    try {
      tbl.insert_or_assign(key, n.as<int64_t>());
      return;
    } catch (...) {
    }
    try {
      tbl.insert_or_assign(key, n.as<double>());
      return;
    } catch (...) {
    }
    tbl.insert_or_assign(key, n.as<std::string>());
    return;
  }
  case YAML::NodeType::Map:
    tbl.insert_or_assign(key, yamlToTomlTable(n));
    return;
  case YAML::NodeType::Sequence: {
    toml::array arr;
    for (const auto &elem : n) {
      toml::table tmp;
      yamlNodeIntoTable(tmp, "__v", elem);
      if (auto *node = tmp.get("__v"))
        arr.push_back(*node);
    }
    tbl.insert_or_assign(key, std::move(arr));
    return;
  }
  default:
    return;
  }
}

static toml::table yamlToTomlTable(const YAML::Node &node) {
  toml::table tbl;
  for (const auto &kv : node)
    yamlNodeIntoTable(tbl, kv.first.as<std::string>(), kv.second);
  return tbl;
}

static YAML::Node tomlNodeToYaml(const toml::node &n);

static YAML::Node tomlTableToYaml(const toml::table &tbl) {
  YAML::Node out(YAML::NodeType::Map);
  for (auto &&[key, value] : tbl)
    out[std::string(key.str())] = tomlNodeToYaml(value);
  return out;
}

static YAML::Node tomlNodeToYaml(const toml::node &n) {
  if (n.is_boolean())
    return YAML::Node(n.as_boolean()->get());
  if (n.is_integer())
    return YAML::Node(static_cast<int64_t>(n.as_integer()->get()));
  if (n.is_floating_point())
    return YAML::Node(n.as_floating_point()->get());
  if (n.is_string())
    return YAML::Node(std::string(n.as_string()->get()));
  if (n.is_table())
    return tomlTableToYaml(*n.as_table());
  if (n.is_array()) {
    YAML::Node arr(YAML::NodeType::Sequence);
    for (const auto &elem : *n.as_array())
      arr.push_back(tomlNodeToYaml(elem));
    return arr;
  }
  return YAML::Node();
}

// ============================================================================
// PhSerializer public API
// ============================================================================

PhSerializer::Format PhSerializer::inferFormat(const std::string &path) {
  if (path.size() >= 5 && path.substr(path.size() - 5) == ".json")
    return Format::JSON;
  if (path.size() >= 5 && path.substr(path.size() - 5) == ".yaml")
    return Format::YAML;
  if (path.size() >= 4 && path.substr(path.size() - 4) == ".yml")
    return Format::YAML;
  return Format::TOML;
}

std::string PhSerializer::serializeToString(void *obj, PhTypeInfo *typeInfo,
                                            Format format) {
  toml::table tbl = serializeObjectToTable(obj, typeInfo);
  if (format == Format::JSON)
    return tomlTableToJson(tbl).dump(2);
  if (format == Format::YAML) {
    std::ostringstream oss;
    oss << tomlTableToYaml(tbl);
    return oss.str();
  }
  std::ostringstream oss;
  oss << tbl;
  return oss.str();
}

bool PhSerializer::saveToFile(void *obj, PhTypeInfo *typeInfo,
                              const std::string &path, Format format) {
  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(serializeToString(obj, typeInfo, format));
}

bool PhSerializer::deserializeFromString(void *obj, PhTypeInfo *typeInfo,
                                         const std::string &data,
                                         Format format) {
  try {
    toml::table tbl;
    if (format == Format::JSON)
      tbl = jsonToTomlTable(nlohmann::json::parse(data));
    else if (format == Format::YAML)
      tbl = yamlToTomlTable(YAML::Load(data));
    else
      tbl = toml::parse(data);
    return deserializeObjectFromTable(obj, typeInfo, tbl);
  } catch (...) {
    return false;
  }
}

bool PhSerializer::loadFromFile(void *obj, PhTypeInfo *typeInfo,
                                const std::string &path, Format format) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return false;
  return deserializeFromString(obj, typeInfo, file.readAll(), format);
}
