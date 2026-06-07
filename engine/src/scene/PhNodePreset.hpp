#pragma once

#include "PhApi.hpp"
#include "PhBaseClassInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <memory>
#include <string>
#include <vector>

// A node preset is a single reflected component type tagged with
// type_meta("nodePreset", <displayName>). The registry enumerates them so the
// editor can offer "create a node carrying this component" entries (Camera,
// Light, …) without any hand-maintained list — the same reflection-driven path
// that powers Add Component.
struct PhNodePreset {
  std::string componentTypeName; // reflected type, e.g. "PhCameraComponent3d"
  std::string displayName;       // type_meta("nodePreset"), e.g. "Camera"
  std::string category;          // type_meta("presetCategory"), e.g. "Rendering"
};

class PH_API PhNodePresetRegistry {
public:
  // Every constructible component type deriving from componentBase that
  // declares type_meta("nodePreset"). No manual registration.
  static std::vector<PhNodePreset> presets(PhTypeInfo *componentBase);
};

// Adjust a pointer of type `type` up to `target`, composing the per-level
// base-class casts. Handles multi-level inheritance (e.g. a component derived
// from another component). Returns null if `target` is not an ancestor.
inline void *phUpcastTo(PhTypeInfo *type, PhTypeInfo *target, void *ptr) {
  if (!type || !ptr)
    return nullptr;
  if (type == target)
    return ptr;
  for (size_t i = 0; i < type->getBaseClassCount(); ++i) {
    auto *bc = type->getBaseClassAt(i);
    if (void *r = phUpcastTo(bc->getType(), target, bc->cast(ptr)))
      return r;
  }
  return nullptr;
}

// Instantiate a reflected component by type name and return it as the requested
// component base pointer (adjusting for the base-class offset, across any number
// of inheritance levels). Returns null if the type is unknown, non-constructible,
// or not derived from Base.
template <typename Base>
std::shared_ptr<Base> phCreateComponentInstance(const std::string &typeName) {
  auto *typeInfo = PhTypeRegistry::getTypeByName(typeName);
  if (!typeInfo || typeInfo->getConstructorCount() == 0)
    return nullptr;

  auto *baseType = PhTypeRegistry::getType<Base>();
  if (!baseType)
    return nullptr;

  auto variant = typeInfo->create();
  auto sharedVoid = variant.getObjectRef();
  if (!sharedVoid)
    return nullptr;

  void *basePtrRaw = phUpcastTo(typeInfo, baseType, sharedVoid.get());
  if (!basePtrRaw)
    return nullptr;
  return std::shared_ptr<Base>(sharedVoid, static_cast<Base *>(basePtrRaw));
}
