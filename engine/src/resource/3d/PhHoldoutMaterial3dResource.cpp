#include "resource/3d/PhHoldoutMaterial3dResource.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhHoldoutMaterial3dResource>("HoldoutMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base<PhSurfaceMaterial3dResource>();
}
