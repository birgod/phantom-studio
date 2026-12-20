#include "scene/PhComponentCatalog.hpp"

#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <memory>

namespace {

bool isConstructibleComponentType(PhTypeInfo *type, PhTypeInfo *base) {
  return type && base && !type->isAbstract() && type->isDerivedFrom(base) &&
         type->constructorCount() > 0;
}

PhVariant metadataVariant(const PhMetadataHolder &holder) {
  return std::make_shared<std::map<std::string, PhVariant>>(
      holder.metadata().begin(), holder.metadata().end());
}

PhVariant propertyDescriptor(const PhPropertyInfo *property) {
  std::map<std::string, PhVariant> item;
  if (!property)
    return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
  item["name"] = property->name();
  item["type"] =
      property->type() ? property->type()->name() : std::string("<unknown>");
  item["readOnly"] = property->isReadOnly();

  item["metadata"] = metadataVariant(*property);
  return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
}

std::vector<PhVariant> propertyDescriptors(PhTypeInfo *type) {
  std::vector<PhVariant> result;
  if (!type)
    return result;
  result.reserve(type->propertyCount());
  for (size_t i = 0; i < type->propertyCount(); ++i)
    result.push_back(propertyDescriptor(type->getPropertyAt(i)));
  return result;
}

std::string componentDisplayName(PhTypeInfo *type) {
  const std::string preset = type->meta(PhMeta::NodePreset);
  return preset.empty() ? type->name() : preset;
}

} // namespace

std::vector<std::string> phComponentTypeNames(const std::string &baseName) {
  std::vector<std::string> names;
  auto *base = PhTypeRegistry::findType(baseName);
  if (!base)
    return names;
  // The base itself, when it can be built: a component that runs a script is
  // one of these with a script in its slot, and there is no separate class for
  // it to appear as.
  if (isConstructibleComponentType(base, base))
    names.push_back(base->name());
  for (auto *type : PhTypeRegistry::getAllDerivedTypes(base))
    if (isConstructibleComponentType(type, base))
      names.push_back(type->name());
  std::ranges::sort(names);
  return names;
}

std::map<std::string, PhVariant>
phDescribeComponentType(const std::string &baseName,
                        const std::string &typeName) {
  std::map<std::string, PhVariant> result;
  auto *base = PhTypeRegistry::findType(baseName);
  auto *type = PhTypeRegistry::findType(typeName);
  if (!isConstructibleComponentType(type, base))
    return result;

  result["typeName"] = type->name();
  result["displayName"] = componentDisplayName(type);
  result["category"] = type->meta(PhMeta::PresetCategory);
  result["abstract"] = type->isAbstract();
  result["constructible"] = true;
  result["constructorCount"] = static_cast<int64_t>(type->constructorCount());
  result["propertyCount"] = static_cast<int64_t>(type->propertyCount());
  result["metadata"] = metadataVariant(*type);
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

std::string phNodeComponentBase(const PhTypeInfo *nodeType) {
  return nodeType ? nodeType->inheritedMeta(PhMeta::ComponentBase) : "";
}

std::string phComponentFamily(const PhTypeInfo *componentType) {
  if (!componentType)
    return {};
  for (const auto &base : componentType->baseClasses()) {
    const PhTypeInfo *parent = base.type();
    if (!parent)
      continue;
    if (parent->name() == "Component")
      return componentType->name();
    if (std::string family = phComponentFamily(parent); !family.empty())
      return family;
  }
  return {};
}

std::vector<std::string> phNodeTransformProperties(const PhTypeInfo *nodeType) {
  std::vector<std::string> names;
  if (!nodeType)
    return names;
  const std::string list = nodeType->inheritedMeta(PhMeta::TransformProperties);
  size_t start = 0;
  while (start < list.size()) {
    size_t end = list.find(' ', start);
    if (end == std::string::npos)
      end = list.size();
    if (end > start)
      names.push_back(list.substr(start, end - start));
    start = end + 1;
  }
  return names;
}
