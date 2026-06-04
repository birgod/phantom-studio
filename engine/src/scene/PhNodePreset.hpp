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

// Instantiate a reflected component by type name and return it as the requested
// component base pointer (adjusting for the base-class offset). Returns null if
// the type is unknown, non-constructible, or not derived from Base.
template <typename Base>
std::shared_ptr<Base> phCreateComponentInstance(const std::string &typeName) {
  auto *typeInfo = PhTypeRegistry::getTypeByName(typeName);
  if (!typeInfo || typeInfo->getConstructorCount() == 0)
    return nullptr;

  auto *baseType = PhTypeRegistry::getType<Base>();
  if (!baseType)
    return nullptr;

  PhBaseClassInfo *baseClassInfo = nullptr;
  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    if (typeInfo->getBaseClassAt(i)->getType() == baseType) {
      baseClassInfo = typeInfo->getBaseClassAt(i);
      break;
    }
  }
  if (!baseClassInfo)
    return nullptr;

  auto variant = typeInfo->create();
  auto sharedVoid = variant.getObjectRef();
  if (!sharedVoid)
    return nullptr;

  void *basePtrRaw = baseClassInfo->cast(sharedVoid.get());
  return std::shared_ptr<Base>(sharedVoid, static_cast<Base *>(basePtrRaw));
}
