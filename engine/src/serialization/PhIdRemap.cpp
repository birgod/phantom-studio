#include "serialization/PhIdRemap.hpp"

#include "math/PhRandom.hpp"
#include "serialization/PhArchive.hpp"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <unordered_map>

namespace {

using IdMap = std::unordered_map<std::string, std::string>;

// Two FNV-1a hashes that begin apart, each stirred at the end, in the shape of
// the ids there are.
std::string derivedId(std::string_view seed, std::string_view old) {
  const auto hash = [&](uint64_t value) {
    for (const std::string_view part : {seed, std::string_view("/"), old})
      for (const char c : part) {
        value ^= static_cast<unsigned char>(c);
        value *= 0x100000001b3ull;
      }
    value ^= value >> 30;
    value *= 0xbf58476d1ce4e5b9ull;
    value ^= value >> 27;
    value *= 0x94d049bb133111ebull;
    return value ^ (value >> 31);
  };
  // A version 8 UUID: one of somebody's own making.
  const uint64_t high = (hash(0xcbf29ce484222325ull) & ~0xf000ull) | 0x8000ull;
  const uint64_t low =
      (hash(0x84222325cbf29ce4ull) & ~(0xc0ull << 56)) | (0x80ull << 56);
  return std::format("{:08x}-{:04x}-{:04x}-{:04x}-{:012x}", high >> 32,
                     (high >> 16) & 0xffff, high & 0xffff, low >> 48,
                     low & 0xffffffffffffull);
}

// Every object serializes its identity under "id"; collect them all first so
// forward/backward references resolve regardless of document order.
template <typename Make>
void collectIds(const PhArchive &node, IdMap &ids, const Make &make) {
  if (node.isObject()) {
    for (const auto &member : node.members()) {
      if (member.first == "id" && member.second.isString()) {
        const std::string old = member.second.asString();
        if (!old.empty() && !ids.count(old))
          ids[old] = make(old);
      }
      collectIds(member.second, ids, make);
    }
  } else if (node.isArray()) {
    for (const auto &element : node.elements())
      collectIds(element, ids, make);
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

void addMadeIds(PhArchive &archive, IdMap &ids) {
  const PhArchive *made = archive.find(PhIdRemap::kMadeIds);
  if (!made || !made->isArray())
    return;
  for (const PhArchive &each : made->elements())
    if (const auto of = ids.find(each.value("of", std::string()));
        of != ids.end())
      ids.emplace(each.value("was", std::string()),
                  derivedId(of->second, each.value("place", std::string())));
  archive.remove(PhIdRemap::kMadeIds);
}

} // namespace

std::unordered_map<std::string, std::string>
PhIdRemap::freshen(PhArchive &nodeArchive) {
  IdMap ids;
  collectIds(nodeArchive, ids,
             [](const std::string &) { return PhRandom::randId(); });
  addMadeIds(nodeArchive, ids);
  applyIds(nodeArchive, ids);
  return ids;
}

std::unordered_map<std::string, std::string>
PhIdRemap::derive(PhArchive &nodeArchive, std::string_view seed) {
  IdMap ids;
  collectIds(nodeArchive, ids,
             [&](const std::string &old) { return derivedId(seed, old); });
  addMadeIds(nodeArchive, ids);
  applyIds(nodeArchive, ids);
  return ids;
}

std::string PhIdRemap::derived(std::string_view seed, std::string_view name) {
  return derivedId(seed, name);
}
