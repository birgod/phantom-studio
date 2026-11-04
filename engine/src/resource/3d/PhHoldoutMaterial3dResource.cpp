#include "PhHoldoutMaterial3dResource.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhHoldoutMaterial3dResource>("HoldoutMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhSurfaceMaterial3dResource>();
}
