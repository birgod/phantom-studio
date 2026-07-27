#include "PhComponentRules.hpp"
#include "PhMeta.hpp"
#include "PhTypeInfo.hpp"
#include <algorithm>
#include <cctype>
#include <utility>

std::vector<std::string> phComponentRoles(const PhTypeInfo *type) {
  if (!type || !type->hasMetadata(PhMeta::ExclusiveRoles))
    return {};
  std::vector<std::string> roles;
  std::string current;
  for (char c : type->metaString(PhMeta::ExclusiveRoles)) {
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!current.empty())
        roles.push_back(std::exchange(current, {}));
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty())
    roles.push_back(std::move(current));
  return roles;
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
