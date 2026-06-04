#include "PhNodePreset.hpp"

std::vector<PhNodePreset>
PhNodePresetRegistry::presets(PhTypeInfo *componentBase) {
  std::vector<PhNodePreset> result;
  if (!componentBase)
    return result;

  for (auto *type : PhTypeRegistry::getAllDerivedTypes(componentBase)) {
    if (!type || type->getConstructorCount() == 0 ||
        !type->hasMetadata("nodePreset"))
      continue;

    PhNodePreset preset;
    preset.componentTypeName = type->getName();
    preset.displayName = type->getMetadata("nodePreset").toString();
    preset.category = type->hasMetadata("presetCategory")
                          ? type->getMetadata("presetCategory").toString()
                          : std::string("General");
    result.push_back(std::move(preset));
  }
  return result;
}
