#include "PhKimodoPlugin.hpp"
#include <PhReflection.hpp>

bool PhKimodoPlugin::initialize() { return true; }

void PhKimodoPlugin::finalize() {}

PH_REGISTRATION {
  PhType<PhKimodoPlugin>("KimodoPlugin")
      .module("Kimodo")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhKimodoPlugin::initialize)
      .method("finalize", &PhKimodoPlugin::finalize);
}
