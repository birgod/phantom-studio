#include "scene/3d/PhLightSource3d.hpp"

#include "reflection/PhReflection.hpp"

void PhLightSource3d::setAffects(uint32_t layers) {
  if (_affects == layers)
    return;
  _affects = layers;
  notifyPropertyChanged("affects");
}

// No constructor: it is what a light source is, not something to instantiate.
// Registered so the concrete sources can name it as their base and so anything
// walking the type graph -- Add Component, the property panel, a script binding
// -- sees them as one family.
PH_REGISTRATION {
  PhType<PhLightSource3d>("LightSource3d")
      .module("Scene3d")
      .base<PhComponent3d>()
      .property("affects", &PhLightSource3d::affects,
                &PhLightSource3d::setAffects)
      .meta(PhMeta::Description,
            "Which nodes it reaches, by their Layer, a bit each. The others it "
            "neither lights nor has cast a shadow.");
}
