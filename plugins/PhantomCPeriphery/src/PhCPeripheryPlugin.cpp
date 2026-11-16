#include "PhCPeripheryPlugin.hpp"

#include <reflection/PhReflection.hpp>

bool PhCPeripheryPlugin::initialize() { return true; }

void PhCPeripheryPlugin::finalize() {}

PH_REGISTRATION {
  PhType<PhCPeripheryPlugin>("CPeripheryPlugin")
      .module("CPeriphery")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhCPeripheryPlugin::initialize)
      .method("finalize", &PhCPeripheryPlugin::finalize);
}
