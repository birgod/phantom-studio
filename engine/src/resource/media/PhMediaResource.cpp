#include "PhMediaResource.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  // Abstract, so no constructor: the registration exists so consumers can
  // declare "a reference to any media input" and have the picker offer the
  // four. Nothing here is a media resource by accident.
  PhType<PhMediaResource>("MediaResource")
      .module("Resource")
      .base_class<PhResource>();
}
