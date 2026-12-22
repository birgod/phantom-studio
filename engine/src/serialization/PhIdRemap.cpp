#include "serialization/PhIdRemap.hpp"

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

// A string that is an id, or an expression that names objects by theirs:
// "@[id].value * 2" (PhExpressionReference).
void applyIds(PhArchive &node, const IdMap &ids) {
  if (node.isString()) {
    std::string text = node.asString();
    if (auto it = ids.find(text); it != ids.end()) {
      node = PhArchive(it->second);
      return;
    }
    bool changed = false;
    for (size_t at = text.find("@["); at != std::string::npos;
         at = text.find("@[", at + 2)) {
      const size_t end = text.find(']', at);
      if (end == std::string::npos)
        break;
      const auto it = ids.find(text.substr(at + 2, end - at - 2));
      if (it == ids.end())
        continue;
      text.replace(at + 2, end - at - 2, it->second);
      changed = true;
    }
    if (changed)
      node = PhArchive(text);
  } else if (node.isObject()) {
    for (auto &member : node.members())
      applyIds(member.second, ids);
  } else if (node.isArray()) {
    for (auto &element : node.elements())
      applyIds(element, ids);
  }
}

} // namespace

std::unordered_map<std::string, std::string>
PhIdRemap::freshen(PhArchive &nodeArchive) {
  IdMap ids;
  collectIds(nodeArchive, ids);
  applyIds(nodeArchive, ids);
  return ids;
}
