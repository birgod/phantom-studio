#include "PhAssimpPlugin.hpp"

#include <reflection/PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhAssimpPlugin>("AssimpPlugin")
      .module("Assimp")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhAssimpPlugin::initialize)
      .method("finalize", &PhAssimpPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhAssimpPlugin)
