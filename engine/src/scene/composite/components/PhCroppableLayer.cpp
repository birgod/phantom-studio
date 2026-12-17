#include "scene/composite/components/PhCroppableLayer.hpp"

#include "reflection/PhReflection.hpp"

bool phIsCroppableLayer(PhTypeInfo *type) {
  PhPropertyInfo *crop = type ? type->getProperty("crop") : nullptr;
  return crop && crop->type() == PhTypeRegistry::getType<PhTextureCrop2d>();
}
