#include "PhPhysicsSettingsResource.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  // Abstract in spirit: it is only ever used through a provider's subclass, so
  // it takes no constructor and cannot be created as an asset on its own.
  PhType<PhPhysicsSettingsResource>("PhPhysicsSettingsResource")
      .module("Phantom.Resource")
      .type_meta(PhMeta::Category, "Physics")
      .base_class<PhResource>();
}
