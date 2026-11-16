#include "resource/3d/PhPhysicsSettingsResource.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  // Abstract in spirit: it is only ever used through a provider's subclass, so
  // it takes no constructor and cannot be created as an asset on its own.
  PhType<PhPhysicsSettingsResource>("PhysicsSettingsResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Physics")
      .base_class<PhResource>();
}
