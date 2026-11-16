#include "reflection/PhTypeChain.hpp"

#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <deque>
#include <unordered_set>

namespace PhTypeChain {

void walk(PhTypeInfo *type, const std::function<bool(PhTypeInfo *)> &visit) {
  if (!type || !visit)
    return;

  std::deque<PhTypeInfo *> queue{type};
  std::unordered_set<PhTypeInfo *> seen{type};
  while (!queue.empty()) {
    PhTypeInfo *current = queue.front();
    queue.pop_front();
    if (visit(current))
      return;
    for (size_t i = 0; i < current->getBaseClassCount(); ++i) {
      const PhBaseClassInfo *base = current->getBaseClassAt(i);
      PhTypeInfo *baseType = base ? base->getType() : nullptr;
      if (baseType && seen.insert(baseType).second)
        queue.push_back(baseType);
    }
  }
}

void walk(const std::string &typeName,
          const std::function<bool(PhTypeInfo *)> &visit) {
  walk(PhTypeRegistry::getTypeByName(typeName), visit);
}

PhVariant findMetadata(PhTypeInfo *type, std::string_view key) {
  PhVariant found;
  walk(type, [&](PhTypeInfo *t) {
    if (!t->hasMetadata(key))
      return false;
    found = t->getMetadata(key);
    return true;
  });
  return found;
}

PhVariant findMetadata(const std::string &typeName, std::string_view key) {
  return findMetadata(PhTypeRegistry::getTypeByName(typeName), key);
}

std::string metadataString(PhTypeInfo *type, std::string_view key,
                           std::string fallback) {
  const PhVariant value = findMetadata(type, key);
  return value.isValid() ? value.toString() : std::move(fallback);
}

std::string metadataString(const std::string &typeName, std::string_view key,
                           std::string fallback) {
  return metadataString(PhTypeRegistry::getTypeByName(typeName), key,
                        std::move(fallback));
}

bool metadataBool(PhTypeInfo *type, std::string_view key, bool fallback) {
  const PhVariant value = findMetadata(type, key);
  return value.isValid() ? value.toBool() : fallback;
}

bool metadataBool(const std::string &typeName, std::string_view key,
                  bool fallback) {
  return metadataBool(PhTypeRegistry::getTypeByName(typeName), key, fallback);
}

void *upcast(PhTypeInfo *type, PhTypeInfo *target, void *ptr) {
  if (!type || !ptr)
    return nullptr;
  if (type == target)
    return ptr;
  for (size_t i = 0; i < type->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *base = type->getBaseClassAt(i);
    if (!base)
      continue;
    if (void *adjusted = upcast(base->getType(), target, base->cast(ptr)))
      return adjusted;
  }
  return nullptr;
}

bool derivesFrom(const std::string &typeName, std::string_view baseName) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getTypeByName(baseName);
  if (!type || !base)
    return false;
  return type == base || PhTypeRegistry::isDerivedFrom(type, base);
}

bool offeredFor(PhTypeInfo *type, PhTypeInfo *asked) {
  if (!type || !asked)
    return false;
  if (type == asked)
    return true;
  if (!PhTypeRegistry::isDerivedFrom(type, asked))
    return false;
  // A type between the two that asks to be named: asking for a base of it is
  // not asking for it.
  bool offered = true;
  walk(type, [&](PhTypeInfo *each) {
    if (each != asked && each->hasMetadata("offeredByName") &&
        PhTypeRegistry::isDerivedFrom(each, asked))
      offered = false;
    return !offered;
  });
  return offered;
}

} // namespace PhTypeChain
