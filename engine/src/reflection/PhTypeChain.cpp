#include "reflection/PhTypeChain.hpp"

#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhMeta.hpp"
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
    for (size_t i = 0; i < current->baseClassCount(); ++i) {
      const PhBaseClassInfo *base = current->getBaseClassAt(i);
      PhTypeInfo *baseType = base ? base->type() : nullptr;
      if (baseType && seen.insert(baseType).second)
        queue.push_back(baseType);
    }
  }
}

void walk(const std::string &typeName,
          const std::function<bool(PhTypeInfo *)> &visit) {
  walk(PhTypeRegistry::findType(typeName), visit);
}

void *upcast(PhTypeInfo *type, PhTypeInfo *target, void *ptr) {
  if (!type || !ptr)
    return nullptr;
  if (type == target)
    return ptr;
  for (size_t i = 0; i < type->baseClassCount(); ++i) {
    const PhBaseClassInfo *base = type->getBaseClassAt(i);
    if (!base)
      continue;
    if (void *adjusted = upcast(base->type(), target, base->cast(ptr)))
      return adjusted;
  }
  return nullptr;
}

bool derivesFrom(const std::string &typeName, std::string_view baseName) {
  PhTypeInfo *type = PhTypeRegistry::findType(typeName);
  PhTypeInfo *base = PhTypeRegistry::findType(baseName);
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
    if (each != asked && each->meta(PhMeta::OfferedByName) &&
        PhTypeRegistry::isDerivedFrom(each, asked))
      offered = false;
    return !offered;
  });
  return offered;
}

} // namespace PhTypeChain
