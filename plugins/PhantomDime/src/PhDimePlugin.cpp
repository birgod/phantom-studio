#include "PhDimePlugin.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhDimePlugin>("DimePlugin")
      .module("Dime")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhDimePlugin::initialize)
      .method("finalize", &PhDimePlugin::finalize);
}

PH_REGISTER_PLUGIN(PhDimePlugin)
