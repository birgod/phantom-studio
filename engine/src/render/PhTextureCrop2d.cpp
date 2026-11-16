#include "render/PhTextureCrop2d.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhTextureCrop2d>("TextureCrop2d")
      .module("Render")
      .constructor<>()
      .property("left", &PhTextureCrop2d::left)
      .property("top", &PhTextureCrop2d::top)
      .property("right", &PhTextureCrop2d::right)
      .property("bottom", &PhTextureCrop2d::bottom);
}
