#include "scene/PhSceneIdRemap.hpp"

#include "math/PhRandom.hpp"
#include "serialization/PhArchive.hpp"

#include <string>
#include <unordered_map>

namespace {

using IdMap = std::unordered_map<std::string, std::string>;

// Every object serializes its identity under "id"; collect them all first so
// forward/backward references resolve regardless of document order.
void collectIds(const PhArchive &node, IdMap &ids) {
  if (node.isObject()) {
    for (const auto &member : node.members()) {
      if (member.first == "id" && member.second.isString()) {
        const std::string old = member.second.asString();
        if (!old.empty() && !ids.count(old))
          ids[old] = PhRandom::randId();
      }
      collectIds(member.second, ids);
    }
  } else if (node.isArray()) {
    for (const auto &element : node.elements())
      collectIds(element, ids);
  }
}

void applyIds(PhArchive &node, const IdMap &ids) {
  if (node.isObject()) {
    for (auto &member : node.members()) {
      if (member.second.isString()) {
        if (auto it = ids.find(member.second.asString()); it != ids.end())
          member.second = PhArchive(it->second);
      }
      applyIds(member.second, ids);
    }
  } else if (node.isArray()) {
    for (auto &element : node.elements()) {
      if (element.isString()) {
        if (auto it = ids.find(element.asString()); it != ids.end())
          element = PhArchive(it->second);
      }
      applyIds(element, ids);
    }
  }
}

} // namespace

std::unordered_map<std::string, std::string>
PhSceneIdRemap::freshen(PhArchive &nodeArchive) {
  IdMap ids;
  collectIds(nodeArchive, ids);
  applyIds(nodeArchive, ids);
  return ids;
}
