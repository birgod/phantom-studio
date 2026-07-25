#include "PhPlugin.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhPlugin>("PhPlugin")
      .module("Phantom.Plugin")
      .method("initialize", &PhPlugin::initialize)
      .method("finalize", &PhPlugin::finalize);
}
