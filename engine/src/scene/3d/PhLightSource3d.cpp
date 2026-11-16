#include "scene/3d/PhLightSource3d.hpp"

#include "reflection/PhReflection.hpp"

// No constructor: it is what a light source is, not something to instantiate.
// Registered so the concrete sources can name it as their base and so anything
// walking the type graph -- Add Component, the property panel, a script binding
// -- sees them as one family.
PH_REGISTRATION {
  PhType<PhLightSource3d>("LightSource3d")
      .module("Scene3d")
      .base_class<PhComponent3d>();
}
