#include "scene/PhComponentRules.hpp"

#include "reflection/PhMeta.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scene/PhNodeComponent.hpp"
#include "scene/PhSceneNode.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace {
std::vector<std::string> splitWords(const std::string &list) {
  std::vector<std::string> words;
  std::string current;
  for (char c : list) {
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!current.empty())
        words.push_back(std::exchange(current, {}));
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty())
    words.push_back(std::move(current));
  return words;
}
} // namespace

std::vector<std::string> phComponentRoles(const PhTypeInfo *type) {
  if (!type || !type->hasMetadata(PhMeta::ExclusiveRoles))
    return {};
  return splitWords(type->metaString(PhMeta::ExclusiveRoles));
}

std::string phEditComponentFor(const PhTypeInfo *type) {
  return type ? type->metaString(PhMeta::EditComponent) : std::string{};
}

std::string
phComponentConflict(const PhTypeInfo *candidate,
                    const std::vector<const PhTypeInfo *> &present) {
  if (!candidate)
    return {};

  const bool unique = candidate->metaBool(PhMeta::Unique);
  const std::vector<std::string> roles = phComponentRoles(candidate);
  if (!unique && roles.empty())
    return {};

  for (const PhTypeInfo *existing : present) {
    if (!existing)
      continue;
    if (unique && existing == candidate)
      return existing->getName();
    for (const std::string &role : phComponentRoles(existing))
      if (std::find(roles.begin(), roles.end(), role) != roles.end())
        return existing->getName();
  }
  return {};
}

std::string
phComponentMissingRequirement(const PhTypeInfo *candidate,
                              const std::vector<const PhTypeInfo *> &present) {
  if (!candidate || !candidate->hasMetadata(PhMeta::RequiresComponents))
    return {};
  for (const std::string &name :
       splitWords(candidate->metaString(PhMeta::RequiresComponents))) {
    const PhTypeInfo *required = PhTypeRegistry::getTypeByName(name);
    const bool found =
        required && std::any_of(present.begin(), present.end(),
                                [&](const PhTypeInfo *existing) {
                                  return existing &&
                                         existing->isDerivedFrom(required);
                                });
    if (!found)
      return name;
  }
  return {};
}

std::vector<const PhTypeInfo *>
phPresentComponentTypes(const PhSceneNode &node) {
  std::vector<const PhTypeInfo *> present;
  for (auto *component : node.nodeComponents())
    if (component)
      present.push_back(component->getTypeInfo());
  return present;
}
