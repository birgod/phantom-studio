#include "PhComponentCatalog.hpp"
#include "PhPropertyInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>
#include <memory>

namespace {

bool isConstructibleComponentType(PhTypeInfo *type, PhTypeInfo *base) {
  return type && base && !type->isAbstract() && type->isDerivedFrom(base) &&
         type->getConstructorCount() > 0;
}

std::map<std::string, PhVariant> metadataMap(PhTypeInfo *type) {
  std::map<std::string, PhVariant> result;
  if (!type)
    return result;
  for (const auto &[key, value] : type->getAllMetadata())
    result[key] = value;
  return result;
}

PhVariant propertyDescriptor(const PhPropertyInfo *property) {
  std::map<std::string, PhVariant> item;
  if (!property)
    return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
  item["name"] = property->getName();
  item["type"] = property->getType() ? property->getType()->getName()
                                     : std::string("<unknown>");
  item["readOnly"] = property->isReadOnly();

  std::map<std::string, PhVariant> metadata;
  for (const auto &key : property->getMetadataKeys())
    metadata[key] = property->getMetadata(key);
  item["metadata"] =
      std::make_shared<std::map<std::string, PhVariant>>(std::move(metadata));
  return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
}

std::vector<PhVariant> propertyDescriptors(PhTypeInfo *type) {
  std::vector<PhVariant> result;
  if (!type)
    return result;
  result.reserve(type->getPropertyCount());
  for (size_t i = 0; i < type->getPropertyCount(); ++i)
    result.push_back(propertyDescriptor(type->getPropertyAt(i)));
  return result;
}

std::string componentDisplayName(PhTypeInfo *type) {
  if (type && type->hasMetadata("nodePreset"))
    return type->getMetadata("nodePreset").toString();
  return type ? type->getName() : std::string();
}

std::string componentCategory(PhTypeInfo *type) {
  if (type && type->hasMetadata("presetCategory"))
    return type->getMetadata("presetCategory").toString();
  return "General";
}

} // namespace

std::vector<std::string> phComponentTypeNames(const std::string &baseName) {
  std::vector<std::string> names;
  auto *base = PhTypeRegistry::getTypeByName(baseName);
  if (!base)
    return names;
  // The base itself, when it can be built: a component that runs a script is
  // one of these with a script in its slot, and there is no separate class for
  // it to appear as.
  if (isConstructibleComponentType(base, base))
    names.push_back(base->getName());
  for (auto *type : PhTypeRegistry::getAllDerivedTypes(base))
    if (isConstructibleComponentType(type, base))
      names.push_back(type->getName());
  std::ranges::sort(names);
  return names;
}

std::map<std::string, PhVariant>
phDescribeComponentType(const std::string &baseName,
                        const std::string &typeName) {
  std::map<std::string, PhVariant> result;
  auto *base = PhTypeRegistry::getTypeByName(baseName);
  auto *type = PhTypeRegistry::getTypeByName(typeName);
  if (!isConstructibleComponentType(type, base))
    return result;

  result["typeName"] = type->getName();
  result["displayName"] = componentDisplayName(type);
  result["category"] = componentCategory(type);
  result["abstract"] = type->isAbstract();
  result["constructible"] = true;
  result["constructorCount"] =
      static_cast<int64_t>(type->getConstructorCount());
  result["propertyCount"] = static_cast<int64_t>(type->getPropertyCount());
  result["metadata"] =
      std::make_shared<std::map<std::string, PhVariant>>(metadataMap(type));
  result["properties"] =
      std::make_shared<std::vector<PhVariant>>(propertyDescriptors(type));
  return result;
}

std::vector<PhVariant> phComponentTypeCatalog(const std::string &baseName) {
  std::vector<PhVariant> catalog;
  for (const auto &typeName : phComponentTypeNames(baseName)) {
    auto description = phDescribeComponentType(baseName, typeName);
    if (!description.empty())
      catalog.emplace_back(std::make_shared<std::map<std::string, PhVariant>>(
          std::move(description)));
  }
  return catalog;
}
