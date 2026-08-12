#include "PhHapPlugin.hpp"
#include <PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhHapPlugin>("HapPlugin")
      .module("Hap")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhHapPlugin::initialize)
      .method("finalize", &PhHapPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhHapPlugin)
