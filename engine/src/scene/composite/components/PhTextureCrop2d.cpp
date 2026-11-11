#include "PhTextureCrop2d.hpp"
#include "PhReflection.hpp"

bool phIsCroppable2d(PhTypeInfo *type) {
  PhPropertyInfo *crop = type ? type->getProperty("crop") : nullptr;
  return crop && crop->getType() == PhTypeRegistry::getType<PhTextureCrop2d>();
}

PH_REGISTRATION {
  PhType<PhTextureCrop2d>("TextureCrop2d")
      .module("SceneComposite")
      .constructor<>()
      .property("left", &PhTextureCrop2d::left)
      .property("top", &PhTextureCrop2d::top)
      .property("right", &PhTextureCrop2d::right)
      .property("bottom", &PhTextureCrop2d::bottom);
}
