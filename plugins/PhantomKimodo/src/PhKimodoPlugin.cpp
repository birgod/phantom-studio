#include "PhKimodoPlugin.hpp"
#include "PhKimodoPerformerComponent3d.hpp"
#include <PhReflection.hpp>

bool PhKimodoPlugin::initialize() { return true; }

// Performers that stopped mid-generation finish it before the code goes.
void PhKimodoPlugin::finalize() { PhKimodoPerformerComponent3d::joinAll(); }

PH_REGISTRATION {
  PhType<PhKimodoPlugin>("KimodoPlugin")
      .module("Kimodo")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhKimodoPlugin::initialize)
      .method("finalize", &PhKimodoPlugin::finalize);
}
